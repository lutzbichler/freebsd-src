/*
 * Copyright (c) 2026 Abdelkader Boudih <seuros@FreeBSD.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * mei(4) - Intel Management Engine Interface (MEI/HECI) host interface.
 *
 * Brings up the BAR0 circular buffer, completes the host bus message
 * handshake, enumerates firmware clients, and demultiplexes concurrent
 * in-kernel client sessions.
 */

#include <sys/param.h>
#include <sys/bus.h>
#include <sys/kernel.h>
#include <sys/lock.h>
#include <sys/malloc.h>
#include <sys/module.h>
#include <sys/mutex.h>
#include <sys/queue.h>
#include <sys/rman.h>
#include <sys/sx.h>
#include <sys/sysctl.h>

#include <machine/bus.h>
#include <machine/resource.h>

#include <dev/pci/pcivar.h>
#include <dev/pci/pcireg.h>
#include <dev/ichwd/ichwd.h>

#include <dev/intel/mei.h>
#include <dev/intel/meireg.h>
#include <dev/intel/meivar.h>

#define MEI_HBM_TIMEOUT 2 /* seconds to wait for HBM responses */

static MALLOC_DEFINE(M_MEI, "mei", "Intel MEI driver");

struct mei_notifier {
	mei_notify_cb_t mn_attach;
	mei_notify_cb_t mn_detach;
	void *mn_arg;
	TAILQ_ENTRY(mei_notifier) mn_link;
};

static TAILQ_HEAD(, mei_notifier) mei_notifiers = TAILQ_HEAD_INITIALIZER(
    mei_notifiers);
static TAILQ_HEAD(, mei_softc) mei_devices_list = TAILQ_HEAD_INITIALIZER(
    mei_devices_list);
static struct sx mei_notify_lock;
SX_SYSINIT(mei_notify_lock, &mei_notify_lock, "mei_notify");

static const struct mei_device mei_devices[] = {
	{ 0x1c3a, "Intel 6 Series/C200 MEI", 2 },
	{ 0x1e3a, "Intel 7 Series MEI", 2 },
	{ 0xa870, "Intel Lunar Lake-M MEI", 2 },
};

static const struct mei_device *
mei_find_device(device_t dev)
{
	uint16_t devid;

	devid = pci_get_device(dev);
	for (u_int i = 0; i < nitems(mei_devices); i++) {
		if (mei_devices[i].md_devid == devid)
			return (&mei_devices[i]);
	}
	return (NULL);
}

static uint32_t
mei_read(struct mei_softc *sc, bus_size_t off)
{

	return (bus_read_4(sc->sc_mem, off));
}

static void
mei_write(struct mei_softc *sc, bus_size_t off, uint32_t val)
{

	bus_write_4(sc->sc_mem, off, val);
}

static uint32_t
mei_hcsr_read(struct mei_softc *sc)
{

	return (mei_read(sc, MEI_H_CSR));
}

/*
 * Update H_CSR without disturbing the interrupt status bit, which is
 * cleared by writing it back.
 */
static void
mei_hcsr_set(struct mei_softc *sc, uint32_t hcsr)
{

	mei_write(sc, MEI_H_CSR, hcsr & ~MEI_H_CSR_IS);
}

static u_int
mei_hbuf_empty_slots(struct mei_softc *sc)
{
	uint32_t hcsr;
	u_int depth;
	uint8_t filled;

	hcsr = mei_hcsr_read(sc);
	depth = (hcsr & MEI_H_CSR_CBD) >> MEI_H_CSR_CBD_SHIFT;
	filled = (uint8_t)(((hcsr & MEI_H_CSR_CBWP) >> MEI_H_CSR_CBWP_SHIFT) -
	    ((hcsr & MEI_H_CSR_CBRP) >> MEI_H_CSR_CBRP_SHIFT));
	if (filled > depth)
		return (0);
	return (depth - filled);
}

static int
mei_write_msg_frag(struct mei_softc *sc, uint8_t me_addr, uint8_t host_addr,
    const void *data, size_t len, bool complete)
{
	const uint8_t *p = data;
	uint32_t slot;
	size_t i, rem;
	u_int need;

	if (len > MEI_HDR_MAX_LENGTH)
		return (EMSGSIZE);

	need = MEI_SLOTS(len) + 1;
	if (need > mei_hbuf_empty_slots(sc))
		return (EBUSY);

	mei_write(sc, MEI_H_CB_WW,
		MEI_HDR_FRAG(me_addr, host_addr, len, complete));
	for (i = 0; i + MEI_SLOT_SIZE <= len; i += MEI_SLOT_SIZE) {
		memcpy(&slot, &p[i], MEI_SLOT_SIZE);
		mei_write(sc, MEI_H_CB_WW, slot);
	}
	rem = len - i;
	if (rem != 0) {
		slot = 0;
		memcpy(&slot, &p[i], rem);
		mei_write(sc, MEI_H_CB_WW, slot);
	}

	mei_hcsr_set(sc, mei_hcsr_read(sc) | MEI_H_CSR_IG);
	return (0);
}

static int
mei_write_msg(struct mei_softc *sc, uint8_t me_addr, uint8_t host_addr,
	const void *data, size_t len)
{
	return (mei_write_msg_frag(sc, me_addr, host_addr, data, len, true));
}

static struct mei_session *
mei_find_session_locked(struct mei_softc *sc, uint8_t me_addr,
	uint8_t host_addr)
{
	struct mei_session *ms;

	mtx_assert(&sc->sc_mtx, MA_OWNED);

	if (me_addr == MEI_HBM_ADDR && host_addr == MEI_HBM_ADDR)
		return (&sc->sc_hbm_sess);

	TAILQ_FOREACH(ms, &sc->sc_sessions, ms_link) {
		if (ms->ms_me_addr == me_addr && ms->ms_host_addr == host_addr)
			return (ms);
	}
	return (NULL);
}

static int
mei_intr_filter(void *arg)
{
	struct mei_softc *sc = arg;
	uint32_t hcsr;

	hcsr = mei_hcsr_read(sc);
	if ((hcsr & MEI_H_CSR_IS) == 0)
		return (FILTER_STRAY);

	/* Acknowledge by writing the status bit back. */
	mei_write(sc, MEI_H_CSR, hcsr);
	return (FILTER_SCHEDULE_THREAD);
}

static void
mei_intr(void *arg)
{
	struct mei_softc *sc = arg;
	struct mei_session *ms;
	uint32_t mecsr, hdr, slot;
	size_t i, len;
	u_int depth, slots;
	uint8_t filled, me_addr, host_addr;
	bool complete, drained = false;

	for (;;) {
		mecsr = mei_read(sc, MEI_ME_CSR_HA);
		depth = (mecsr & MEI_ME_CSR_CBD) >> MEI_ME_CSR_CBD_SHIFT;
		filled = (uint8_t)(((mecsr & MEI_ME_CSR_CBWP) >>
		    MEI_ME_CSR_CBWP_SHIFT) -
		    ((mecsr & MEI_ME_CSR_CBRP) >> MEI_ME_CSR_CBRP_SHIFT));
		if (filled == 0 || filled > depth)
			break;

		hdr = mei_read(sc, MEI_ME_CB_RW);
		me_addr = MEI_HDR_ME_ADDR(hdr);
		host_addr = MEI_HDR_HOST_ADDR(hdr);
		len = MEI_HDR_LENGTH(hdr);
		slots = MEI_SLOTS(len);
		complete = (hdr & MEI_HDR_COMPLETE) != 0;
		drained = true;

		if (len > MEI_RX_MAX) {
			device_printf(sc->sc_dev,
			    "dropping %zu byte message from me_addr %u\n", len,
			    me_addr);
			for (i = 0; i < slots; i++)
				(void)mei_read(sc, MEI_ME_CB_RW);
			continue;
		}

		slot = slots != 0 ? mei_read(sc, MEI_ME_CB_RW) : 0;

		/*
		 * Route flow control credits directly to the target session
		 * without disturbing waiting transactions.
		 */
		if (me_addr == MEI_HBM_ADDR && host_addr == MEI_HBM_ADDR &&
		    (slot & 0xff) == MEI_HBM_FLOW_CONTROL) {
			uint8_t fc_me = (slot >> 8) & 0xff;
			uint8_t fc_host = (slot >> 16) & 0xff;

			for (i = 1; i < slots; i++)
				(void)mei_read(sc, MEI_ME_CB_RW);

			mtx_lock(&sc->sc_mtx);
			ms = mei_find_session_locked(sc, fc_me, fc_host);
			if (ms != NULL) {
				ms->ms_tx_credits++;
				wakeup(&ms->ms_tx_credits);
			}
			mtx_unlock(&sc->sc_mtx);
			continue;
		}

		mtx_lock(&sc->sc_mtx);
		ms = mei_find_session_locked(sc, me_addr, host_addr);
		if (ms == NULL || !ms->ms_connected) {
			mtx_unlock(&sc->sc_mtx);
			for (i = 1; i < slots; i++)
				(void)mei_read(sc, MEI_ME_CB_RW);
			continue;
		}

		if (ms->ms_rx_offset + len > MEI_RX_MAX) {
			device_printf(sc->sc_dev,
			    "dropping overflowing %zu byte fragment (offset %zu) for (%u,%u)\n",
			    len, ms->ms_rx_offset, me_addr, host_addr);
			ms->ms_rx_offset = 0;
			mtx_unlock(&sc->sc_mtx);
			for (i = 1; i < slots; i++)
				(void)mei_read(sc, MEI_ME_CB_RW);
			continue;
		}

		for (i = 0; i < slots; i++) {
			if (i != 0)
				slot = mei_read(sc, MEI_ME_CB_RW);
			memcpy(
			    &ms->ms_rx_buf[ms->ms_rx_offset + i * MEI_SLOT_SIZE],
			    &slot, MIN(MEI_SLOT_SIZE, len - i * MEI_SLOT_SIZE));
		}
		ms->ms_rx_offset += len;

		if (complete) {
			ms->ms_rx_len = ms->ms_rx_offset;
			ms->ms_rx_offset = 0;
			ms->ms_rx_ready = true;
			wakeup(&ms->ms_rx_buf);
		}
		mtx_unlock(&sc->sc_mtx);
	}

	if (drained) {
		/* Tell the firmware the slots are free again. */
		mei_hcsr_set(sc, mei_hcsr_read(sc) | MEI_H_CSR_IG);
	}
}

static int
mei_xfer(struct mei_softc *sc, uint8_t me_addr, uint8_t host_addr,
    const void *req, size_t reqlen, void *res, size_t *reslen)
{
	struct mei_session *ms = &sc->sc_hbm_sess;
	int error;

	sx_xlock(&sc->sc_lock);

	mtx_lock(&sc->sc_mtx);
	ms->ms_rx_ready = false;
	ms->ms_rx_offset = 0;
	mtx_unlock(&sc->sc_mtx);

	error = mei_write_msg(sc, me_addr, host_addr, req, reqlen);
	if (error != 0) {
		sx_xunlock(&sc->sc_lock);
		return (error);
	}

	mtx_lock(&sc->sc_mtx);
	while (!ms->ms_rx_ready) {
		error = msleep(&ms->ms_rx_buf, &sc->sc_mtx, 0, "meixfer",
		    hz * MEI_HBM_TIMEOUT);
		if (error != 0) {
			mtx_unlock(&sc->sc_mtx);
			sx_xunlock(&sc->sc_lock);
			return (ETIMEDOUT);
		}
	}
	if (res != NULL) {
		if (*reslen > ms->ms_rx_len)
			*reslen = ms->ms_rx_len;
		memcpy(res, ms->ms_rx_buf, *reslen);
	}
	mtx_unlock(&sc->sc_mtx);

	sx_xunlock(&sc->sc_lock);
	return (0);
}

static int
mei_hw_reset(struct mei_softc *sc)
{
	uint32_t hcsr;

	hcsr = mei_hcsr_read(sc);
	hcsr |= MEI_H_CSR_RST | MEI_H_CSR_IG | MEI_H_CSR_IS;
	hcsr &= ~(MEI_H_CSR_RDY | MEI_H_CSR_IE);
	mei_write(sc, MEI_H_CSR, hcsr);

	/* Read back so the posted write lands before the reset is released. */
	hcsr = mei_hcsr_read(sc);
	if ((hcsr & MEI_H_CSR_RST) == 0) {
		device_printf(sc->sc_dev, "reset not accepted (H_CSR %#x)\n",
		    hcsr);
		return (EIO);
	}

	hcsr |= MEI_H_CSR_IG;
	hcsr &= ~MEI_H_CSR_RST;
	mei_hcsr_set(sc, hcsr);
	return (0);
}

static int
mei_hw_start(struct mei_softc *sc)
{
	uint32_t hcsr, mecsr;
	int i, timeout;

	timeout = sc->sc_id->md_ready_timeout * hz;
	for (i = 0; i < timeout; i++) {
		mecsr = mei_read(sc, MEI_ME_CSR_HA);
		if ((mecsr & MEI_ME_CSR_RDY) != 0)
			break;
		pause("meirdy", 1);
	}
	if (i == timeout) {
		device_printf(sc->sc_dev,
		    "firmware never became ready (ME_CSR_HA %#x)\n", mecsr);
		return (ETIMEDOUT);
	}

	hcsr = mei_hcsr_read(sc);
	hcsr |= MEI_H_CSR_IE | MEI_H_CSR_IG | MEI_H_CSR_RDY;
	mei_hcsr_set(sc, hcsr);

	sc->sc_hbuf_depth = (mei_hcsr_read(sc) & MEI_H_CSR_CBD) >>
	    MEI_H_CSR_CBD_SHIFT;
	if (sc->sc_hbuf_depth == 0) {
		device_printf(sc->sc_dev, "host buffer has no slots\n");
		return (ENXIO);
	}
	return (0);
}

static void
mei_hw_stop(struct mei_softc *sc)
{
	uint32_t hcsr;

	hcsr = mei_hcsr_read(sc);
	hcsr &= ~(MEI_H_CSR_IE | MEI_H_CSR_RDY);
	hcsr |= MEI_H_CSR_RST | MEI_H_CSR_IG;
	mei_write(sc, MEI_H_CSR, hcsr);
}

static int
mei_hbm_host_start(struct mei_softc *sc)
{
	struct mei_hbm_version_req req;
	struct mei_hbm_version_res res;
	size_t reslen = sizeof(res);
	int error;

	memset(&req, 0, sizeof(req));
	req.cmd = MEI_HBM_HOST_START;
	req.major = MEI_HBM_MAJOR;
	req.minor = MEI_HBM_MINOR;

	error = mei_xfer(sc, MEI_HBM_ADDR, MEI_HBM_ADDR, &req, sizeof(req),
	    &res, &reslen);
	if (error != 0)
		return (error);
	if (reslen < sizeof(res) ||
	    res.cmd != (MEI_HBM_HOST_START | MEI_HBM_RES))
		return (EIO);

	if (res.supported != 0) {
		sc->sc_hbm_major = MEI_HBM_MAJOR;
		sc->sc_hbm_minor = MEI_HBM_MINOR;
	} else {
		sc->sc_hbm_major = res.me_major;
		sc->sc_hbm_minor = res.me_minor;
	}
	return (0);
}

static void
mei_hbm_host_stop(struct mei_softc *sc, uint8_t reason)
{
	struct mei_hbm_stop_req req;

	memset(&req, 0, sizeof(req));
	req.cmd = MEI_HBM_HOST_STOP;
	req.reason = reason;

	/* The firmware may not answer; the reset that follows is enough. */
	(void)mei_xfer(sc, MEI_HBM_ADDR, MEI_HBM_ADDR, &req, sizeof(req),
	    NULL, NULL);
}

static int
mei_hbm_client_props(struct mei_softc *sc, uint8_t me_addr,
    struct mei_client *mc)
{
	struct mei_hbm_props_req req;
	struct mei_hbm_props_res res;
	size_t reslen = sizeof(res);
	int error;

	memset(&req, 0, sizeof(req));
	req.cmd = MEI_HBM_CLIENT_PROPS;
	req.me_addr = me_addr;

	error = mei_xfer(sc, MEI_HBM_ADDR, MEI_HBM_ADDR, &req, sizeof(req),
	    &res, &reslen);
	if (error != 0)
		return (error);
	if (reslen < sizeof(res) ||
	    res.cmd != (MEI_HBM_CLIENT_PROPS | MEI_HBM_RES))
		return (EIO);
	if (res.status != MEI_HBM_SUCCESS)
		return (EIO);

	mc->mc_me_addr = me_addr;
	memcpy(mc->mc_uuid, res.uuid, sizeof(mc->mc_uuid));
	mc->mc_prot_version = res.prot_version;
	mc->mc_max_conns = res.max_conns;
	mc->mc_fixed_address = res.fixed_address;
	mc->mc_flags = res.flags;
	mc->mc_max_msg_length = le32toh(res.max_msg_length);
	return (0);
}

static int
mei_hbm_enumerate(struct mei_softc *sc)
{
	struct mei_hbm_enum_req req;
	struct mei_hbm_enum_res res;
	size_t reslen = sizeof(res);
	u_int addr, offered;
	int error;

	memset(&req, 0, sizeof(req));
	req.cmd = MEI_HBM_HOST_ENUM;
	if (sc->sc_hbm_major >= 2)
		req.flags = MEI_HBM_ENUM_IMMEDIATE;

	error = mei_xfer(sc, MEI_HBM_ADDR, MEI_HBM_ADDR, &req, sizeof(req),
	    &res, &reslen);
	if (error != 0)
		return (error);
	if (reslen < sizeof(res) ||
	    res.cmd != (MEI_HBM_HOST_ENUM | MEI_HBM_RES))
		return (EIO);

	offered = 0;
	for (addr = 0; addr < (NBBY * MEI_HBM_ENUM_BITMAP_LEN); addr++) {
		if ((res.valid_addrs[addr / NBBY] & (1 << (addr % NBBY))) == 0)
			continue;
		offered++;
		if (sc->sc_nclients >= MEI_CLIENTS_MAX)
			continue;
		if (mei_hbm_client_props(sc, addr,
		    &sc->sc_clients[sc->sc_nclients]) == 0)
			sc->sc_nclients++;
	}

	if (offered > MEI_CLIENTS_MAX) {
		device_printf(sc->sc_dev,
		    "firmware offers %u clients, reporting %u\n", offered,
		    MEI_CLIENTS_MAX);
	}
	return (0);
}

static int
mei_hbm_client_connect(struct mei_softc *sc, uint8_t me_addr, uint8_t host_addr)
{
	struct mei_hbm_connect_req req;
	struct mei_hbm_connect_res res;
	size_t reslen = sizeof(res);
	int error;

	memset(&req, 0, sizeof(req));
	req.cmd = MEI_HBM_CLIENT_CONNECT;
	req.me_addr = me_addr;
	req.host_addr = host_addr;

	error = mei_xfer(sc, MEI_HBM_ADDR, MEI_HBM_ADDR, &req, sizeof(req),
	    &res, &reslen);
	if (error != 0)
		return (error);
	if (reslen < sizeof(res) ||
	    res.cmd != (MEI_HBM_CLIENT_CONNECT | MEI_HBM_RES))
		return (EIO);
	if (res.status != MEI_HBM_SUCCESS)
		return (EBUSY);
	return (0);
}

static void
mei_hbm_client_disconnect(struct mei_softc *sc, uint8_t me_addr,
    uint8_t host_addr)
{
	struct mei_hbm_connect_req req;

	memset(&req, 0, sizeof(req));
	req.cmd = MEI_HBM_CLIENT_DISCONN;
	req.me_addr = me_addr;
	req.host_addr = host_addr;

	(void)mei_xfer(sc, MEI_HBM_ADDR, MEI_HBM_ADDR, &req, sizeof(req),
	    NULL, NULL);
}

static int
mei_hbm_flow_control(struct mei_softc *sc, uint8_t me_addr, uint8_t host_addr)
{
	struct mei_hbm_flow_control req;
	int error;

	memset(&req, 0, sizeof(req));
	req.cmd = MEI_HBM_FLOW_CONTROL;
	req.me_addr = me_addr;
	req.host_addr = host_addr;

	sx_xlock(&sc->sc_lock);
	error = mei_write_msg(sc, MEI_HBM_ADDR, MEI_HBM_ADDR, &req,
	    sizeof(req));
	sx_xunlock(&sc->sc_lock);
	return (error);
}

static const struct mei_client *
mei_find_client(struct mei_softc *sc, const uint8_t *uuid)
{

	for (u_int i = 0; i < sc->sc_nclients; i++) {
		if (memcmp(sc->sc_clients[i].mc_uuid, uuid, 16) == 0)
			return (&sc->sc_clients[i]);
	}
	return (NULL);
}

static void
mei_read_fw_version(struct mei_softc *sc)
{
	static const uint8_t uuids[2][16] = { MKHI_UUID_A, MKHI_UUID_B };
	struct mkhi_fw_version_req req;
	struct mkhi_fw_version_res res;
	struct mei_session *ms = NULL;
	size_t reslen = sizeof(res);
	int error = ENOENT;

	for (u_int i = 0; i < nitems(uuids); i++) {
		error = mei_client_connect(sc->sc_dev, uuids[i], &ms);
		if (error == 0)
			break;
	}
	if (ms == NULL) {
		device_printf(sc->sc_dev,
		    "firmware offers no management interface client\n");
		return;
	}

	memset(&req, 0, sizeof(req));
	req.hdr.group_id = MKHI_GROUP_GEN;
	req.hdr.command = MKHI_GEN_GET_FW_VERSION;

	error = mei_client_send(ms, &req, sizeof(req), MEI_HBM_TIMEOUT);
	if (error != 0)
		goto out;

	error = mei_client_recv(ms, &res, sizeof(res), &reslen, MEI_HBM_TIMEOUT);
	if (error != 0)
		goto out;
	if (reslen < sizeof(res) || res.hdr.result != 0) {
		error = EIO;
		goto out;
	}

	snprintf(sc->sc_fw_version, sizeof(sc->sc_fw_version), "%u.%u.%u.%u",
	    res.code.major, le16toh(res.code.minor), le16toh(res.code.hotfix),
	    le16toh(res.code.build));
out:
	if (error != 0) {
		device_printf(sc->sc_dev,
		    "could not read the firmware version: %d\n", error);
	}
	mei_client_disconnect(ms);
}

static void
mei_uuid_str(const uint8_t *uuid, char *buf, size_t len)
{

	snprintf(buf, len,
	    "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-"
	    "%02x%02x%02x%02x%02x%02x",
	    uuid[3], uuid[2], uuid[1], uuid[0], uuid[5], uuid[4],
	    uuid[7], uuid[6], uuid[8], uuid[9], uuid[10], uuid[11],
	    uuid[12], uuid[13], uuid[14], uuid[15]);
}

static int
mei_sysctl_uuid(SYSCTL_HANDLER_ARGS)
{
	struct mei_client *mc = arg1;
	char buf[40];

	mei_uuid_str(mc->mc_uuid, buf, sizeof(buf));
	return (sysctl_handle_string(oidp, buf, sizeof(buf), req));
}

static int
mei_sysctl_hbm_version(SYSCTL_HANDLER_ARGS)
{
	struct mei_softc *sc = arg1;
	char buf[16];

	snprintf(buf, sizeof(buf), "%u.%u", sc->sc_hbm_major,
	    sc->sc_hbm_minor);
	return (sysctl_handle_string(oidp, buf, sizeof(buf), req));
}

static int
mei_sysctl_csr(SYSCTL_HANDLER_ARGS)
{
	struct mei_softc *sc = arg1;
	uint32_t val;

	val = mei_read(sc, arg2);
	return (sysctl_handle_32(oidp, &val, 0, req));
}

static void
mei_sysctl_attach(struct mei_softc *sc)
{
	struct sysctl_ctx_list *ctx;
	struct sysctl_oid_list *children, *cchildren;
	struct sysctl_oid *tree, *node;
	char name[8];

	ctx = device_get_sysctl_ctx(sc->sc_dev);
	children = SYSCTL_CHILDREN(device_get_sysctl_tree(sc->sc_dev));

	SYSCTL_ADD_STRING(ctx, children, OID_AUTO, "fw_version", CTLFLAG_RD,
	    sc->sc_fw_version, 0, "Management Engine firmware version");
	SYSCTL_ADD_PROC(ctx, children, OID_AUTO, "hbm_version",
	    CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_MPSAFE, sc, 0,
	    mei_sysctl_hbm_version, "A",
	    "Negotiated host bus message protocol version");
	SYSCTL_ADD_UINT(ctx, children, OID_AUTO, "hbuf_depth", CTLFLAG_RD,
	    &sc->sc_hbuf_depth, 0, "Host circular buffer depth in slots");
	SYSCTL_ADD_UINT(ctx, children, OID_AUTO, "client_count", CTLFLAG_RD,
	    &sc->sc_nclients, 0, "Firmware clients enumerated");
	SYSCTL_ADD_PROC(ctx, children, OID_AUTO, "h_csr",
	    CTLTYPE_U32 | CTLFLAG_RD | CTLFLAG_MPSAFE, sc, MEI_H_CSR,
	    mei_sysctl_csr, "IU", "Host control and status register (live)");
	SYSCTL_ADD_PROC(ctx, children, OID_AUTO, "me_csr",
	    CTLTYPE_U32 | CTLFLAG_RD | CTLFLAG_MPSAFE, sc, MEI_ME_CSR_HA,
	    mei_sysctl_csr, "IU", "ME control and status register (live)");

	if (sc->sc_nclients == 0)
		return;

	tree = SYSCTL_ADD_NODE(ctx, children, OID_AUTO, "clients",
	    CTLFLAG_RD | CTLFLAG_MPSAFE, NULL, "Enumerated firmware clients");
	for (u_int i = 0; i < sc->sc_nclients; i++) {
		struct mei_client *mc = &sc->sc_clients[i];

		snprintf(name, sizeof(name), "%u", i);
		node = SYSCTL_ADD_NODE(ctx, SYSCTL_CHILDREN(tree), OID_AUTO,
		    name, CTLFLAG_RD | CTLFLAG_MPSAFE, NULL, "");
		cchildren = SYSCTL_CHILDREN(node);

		SYSCTL_ADD_PROC(ctx, cchildren, OID_AUTO, "uuid",
		    CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_MPSAFE, mc, 0,
		    mei_sysctl_uuid, "A", "Client protocol UUID");
		SYSCTL_ADD_U8(ctx, cchildren, OID_AUTO, "me_addr", CTLFLAG_RD,
		    &mc->mc_me_addr, 0, "Client address in the firmware");
		SYSCTL_ADD_U8(ctx, cchildren, OID_AUTO, "protocol_version",
		    CTLFLAG_RD, &mc->mc_prot_version, 0,
		    "Client protocol version");
		SYSCTL_ADD_U8(ctx, cchildren, OID_AUTO, "max_connections",
		    CTLFLAG_RD, &mc->mc_max_conns, 0,
		    "Concurrent connections the client accepts");
		SYSCTL_ADD_U8(ctx, cchildren, OID_AUTO, "fixed_address",
		    CTLFLAG_RD, &mc->mc_fixed_address, 0,
		    "Client address is fixed rather than dynamic");
		SYSCTL_ADD_U32(ctx, cchildren, OID_AUTO, "max_msg_length",
		    CTLFLAG_RD, &mc->mc_max_msg_length, 0,
		    "Largest message the client accepts");
	}
}

static int
mei_alloc_host_addr_locked(struct mei_softc *sc, uint8_t *addrp)
{
	struct mei_session *ms;
	uint8_t cand;
	bool used;

	mtx_assert(&sc->sc_mtx, MA_OWNED);
	for (u_int tries = 0;
	    tries < (MEI_HOST_ADDR_MAX - MEI_HOST_ADDR_MIN + 1); tries++) {
		cand = sc->sc_next_host_addr++;
		if (sc->sc_next_host_addr > MEI_HOST_ADDR_MAX ||
		    sc->sc_next_host_addr < MEI_HOST_ADDR_MIN)
			sc->sc_next_host_addr = MEI_HOST_ADDR_MIN;
		used = false;

		TAILQ_FOREACH(ms, &sc->sc_sessions, ms_link) {
			if (ms->ms_host_addr == cand) {
				used = true;
				break;
			}
		}

		if (!used) {
			*addrp = cand;
			return (0);
		}
	}

	return (EBUSY);
}

int
mei_register_notify(mei_notify_cb_t attach_cb, mei_notify_cb_t detach_cb,
	void *arg)
{
	struct mei_notifier *mn;
	struct mei_softc *sc;

	mn = malloc(sizeof(*mn), M_MEI, M_WAITOK | M_ZERO);
	mn->mn_attach = attach_cb;
	mn->mn_detach = detach_cb;
	mn->mn_arg = arg;

	sx_xlock(&mei_notify_lock);
	TAILQ_INSERT_TAIL(&mei_notifiers, mn, mn_link);
	if (attach_cb != NULL) {
		TAILQ_FOREACH(sc, &mei_devices_list, sc_link)
			attach_cb(sc->sc_dev, arg);
	}
	sx_xunlock(&mei_notify_lock);

	return (0);
}

void
mei_unregister_notify(mei_notify_cb_t attach_cb, mei_notify_cb_t detach_cb,
	void *arg)
{
	struct mei_notifier *mn, *tmp;

	sx_xlock(&mei_notify_lock);
	TAILQ_FOREACH_SAFE(mn, &mei_notifiers, mn_link, tmp) {
		if (mn->mn_attach == attach_cb && mn->mn_detach == detach_cb &&
		    mn->mn_arg == arg) {
			TAILQ_REMOVE(&mei_notifiers, mn, mn_link);
			free(mn, M_MEI);
			break;
		}
	}
	sx_xunlock(&mei_notify_lock);
}

int
mei_client_connect(device_t dev, const uint8_t uuid[16],
	struct mei_session **sess)
{
	struct mei_softc *sc;
	const struct mei_client *mc;
	struct mei_session *ms;
	int error;

	if (dev == NULL || uuid == NULL || sess == NULL)
		return (EINVAL);

	sc = device_get_softc(dev);
	if (sc == NULL)
		return (ENODEV);

	mc = mei_find_client(sc, uuid);
	if (mc == NULL)
		return (ENOENT);

	ms = malloc(sizeof(*ms), M_MEI, M_WAITOK | M_ZERO);
	ms->ms_sc = sc;
	ms->ms_me_addr = mc->mc_me_addr;

	mtx_lock(&sc->sc_mtx);
	error = mei_alloc_host_addr_locked(sc, &ms->ms_host_addr);
	if (error != 0) {
		mtx_unlock(&sc->sc_mtx);
		free(ms, M_MEI);
		return (error);
	}

	ms->ms_connected = true;
	TAILQ_INSERT_TAIL(&sc->sc_sessions, ms, ms_link);
	mtx_unlock(&sc->sc_mtx);

	error = mei_hbm_client_connect(sc, ms->ms_me_addr, ms->ms_host_addr);
	if (error != 0)
		goto fail;

	/* Grant firmware an initial RX flow-control credit */
	error = mei_hbm_flow_control(sc, ms->ms_me_addr, ms->ms_host_addr);
	if (error != 0) {
		mei_hbm_client_disconnect(sc, ms->ms_me_addr, ms->ms_host_addr);
		goto fail;
	}

	*sess = ms;

	return (0);

fail:
	mtx_lock(&sc->sc_mtx);
	TAILQ_REMOVE(&sc->sc_sessions, ms, ms_link);
	mtx_unlock(&sc->sc_mtx);
	free(ms, M_MEI);

	return (error);
}

void
mei_client_disconnect(struct mei_session *ms)
{
	struct mei_softc *sc;
	bool was_connected;
	if (ms == NULL)
		return;
	sc = ms->ms_sc;
	mtx_lock(&sc->sc_mtx);
	was_connected = ms->ms_connected;
	ms->ms_connected = false;
	TAILQ_REMOVE(&sc->sc_sessions, ms, ms_link);
	mtx_unlock(&sc->sc_mtx);
	if (was_connected)
		mei_hbm_client_disconnect(sc, ms->ms_me_addr, ms->ms_host_addr);
	free(ms, M_MEI);
}

int
mei_client_send(struct mei_session *ms, const void *buf, size_t len,
	int timeout)
{
	struct mei_softc *sc;
	const uint8_t *p = buf;
	size_t off = 0;
	int error;

	if (ms == NULL || timeout <= 0 || (buf == NULL && len != 0))
		return (EINVAL);

	sc = ms->ms_sc;
	
	mtx_lock(&sc->sc_mtx);
	if (!ms->ms_connected) {
		mtx_unlock(&sc->sc_mtx);
		return (ENOTCONN);
	}

	while (ms->ms_tx_credits == 0) {
		error = msleep(&ms->ms_tx_credits, &sc->sc_mtx, 0, "meitx",
			hz * timeout);
		if (!ms->ms_connected) {
			mtx_unlock(&sc->sc_mtx);
			return (ENOTCONN);
		}
		if (error != 0) {
			mtx_unlock(&sc->sc_mtx);
			return (ETIMEDOUT);
		}
	}
	ms->ms_tx_credits--;
	ms->ms_rx_ready = false;
	ms->ms_rx_offset = 0;
	mtx_unlock(&sc->sc_mtx);

	while (off < len) {
		size_t max_payload = MIN(MEI_HDR_MAX_LENGTH,
			(sc->sc_hbuf_depth - 1) * MEI_SLOT_SIZE);
		size_t chunk = MIN(len - off, max_payload);
		bool complete = (off + chunk == len);

		while (MEI_SLOTS(chunk) + 1 > mei_hbuf_empty_slots(sc))
			pause("meihbuf", 1);

		sx_xlock(&sc->sc_lock);
		error = mei_write_msg_frag(sc, ms->ms_me_addr, ms->ms_host_addr,
		    p + off, chunk, complete);
		sx_xunlock(&sc->sc_lock);
	
		if (error != 0) {
			return (error);
		}

		off += chunk;
	}

	return (0);
}

int
mei_client_recv(struct mei_session *ms, void *buf, size_t len, size_t *got,
	int timeout)
{
	struct mei_softc *sc;
	size_t copied;
	int error;

	if (ms == NULL || got == NULL || timeout <= 0 ||
		(buf == NULL && len != 0))
		return (EINVAL);

	sc = ms->ms_sc;

	mtx_lock(&sc->sc_mtx);
	if (!ms->ms_connected) {
		mtx_unlock(&sc->sc_mtx);
		return (ENOTCONN);
	}

	while (!ms->ms_rx_ready) {
		error = msleep(&ms->ms_rx_buf, &sc->sc_mtx, 0, "meirx",
		    hz * timeout);
		if (!ms->ms_connected) {
			mtx_unlock(&sc->sc_mtx);
			return (ENOTCONN);
		}
		if (error != 0) {
			mtx_unlock(&sc->sc_mtx);
			return (ETIMEDOUT);
		}
	}

	copied = MIN(len, ms->ms_rx_len);
	memcpy(buf, ms->ms_rx_buf, copied);
	ms->ms_rx_ready = false;
	ms->ms_rx_offset = 0;
	mtx_unlock(&sc->sc_mtx);

	/* Replenish RX flow-control credit for the next message. */
	error = mei_hbm_flow_control(sc, ms->ms_me_addr, ms->ms_host_addr);
	if (error != 0)
		return (error);

	*got = copied;

	return (0);
}

static int
mei_probe(device_t dev)
{
	const struct mei_device *id;

	if (pci_get_vendor(dev) != VENDORID_INTEL)
		return (ENXIO);

	id = mei_find_device(dev);
	if (id == NULL)
		return (ENXIO);

	device_set_desc(dev, id->md_name);

	/* Outrank hfsts(4), which only decodes PCI config space. */
	return (BUS_PROBE_DEFAULT);
}

static int
mei_attach(device_t dev)
{
	struct mei_softc *sc;
	struct mei_notifier *mn;
	int error, rid;

	sc = device_get_softc(dev);
	sc->sc_dev = dev;
	sc->sc_id = mei_find_device(dev);
	if (sc->sc_id == NULL)
		return (ENXIO);

	sx_init(&sc->sc_lock, "mei");
	mtx_init(&sc->sc_mtx, "mei rx", NULL, MTX_DEF);
	TAILQ_INIT(&sc->sc_sessions);
	sc->sc_next_host_addr = MEI_HOST_ADDR_MIN;
	sc->sc_hbm_sess.ms_sc = sc;
	sc->sc_hbm_sess.ms_me_addr = MEI_HBM_ADDR;
	sc->sc_hbm_sess.ms_host_addr = MEI_HBM_ADDR;
	sc->sc_hbm_sess.ms_connected = true;

	rid = PCIR_BAR(0);
	sc->sc_mem = bus_alloc_resource_any(dev, SYS_RES_MEMORY, &rid,
	    RF_ACTIVE);
	if (sc->sc_mem == NULL) {
		device_printf(dev, "cannot allocate BAR0\n");
		error = ENXIO;
		goto fail;
	}

	pci_enable_busmaster(dev);

	sc->sc_msi = 1;
	rid = 1;
	if (pci_alloc_msi(dev, &sc->sc_msi) != 0) {
		sc->sc_msi = 0;
		rid = 0;
	}
	sc->sc_irq = bus_alloc_resource_any(dev, SYS_RES_IRQ, &rid,
	    RF_ACTIVE | (sc->sc_msi != 0 ? 0 : RF_SHAREABLE));
	if (sc->sc_irq == NULL) {
		device_printf(dev, "cannot allocate interrupt\n");
		error = ENXIO;
		goto fail;
	}
	error = bus_setup_intr(dev, sc->sc_irq, INTR_TYPE_MISC | INTR_MPSAFE,
	    mei_intr_filter, mei_intr, sc, &sc->sc_ih);
	if (error != 0) {
		device_printf(dev, "cannot set up interrupt\n");
		goto fail;
	}

	error = mei_hw_reset(sc);
	if (error != 0)
		goto fail;
	error = mei_hw_start(sc);
	if (error != 0)
		goto fail;

	error = mei_hbm_host_start(sc);
	if (error != 0) {
		device_printf(dev, "host start failed: %d\n", error);
		goto fail;
	}

	error = mei_hbm_enumerate(sc);
	if (error != 0) {
		device_printf(dev, "client enumeration failed: %d\n", error);
		goto fail;
	}

	mei_read_fw_version(sc);

	device_printf(dev, "HBM version %u.%u, %u slots, %u clients\n",
	    sc->sc_hbm_major, sc->sc_hbm_minor, sc->sc_hbuf_depth,
	    sc->sc_nclients);
	if (sc->sc_fw_version[0] != '\0')
		device_printf(dev, "firmware version %s\n", sc->sc_fw_version);

	mei_sysctl_attach(sc);

	sx_xlock(&mei_notify_lock);
	TAILQ_INSERT_TAIL(&mei_devices_list, sc, sc_link);
	TAILQ_FOREACH(mn, &mei_notifiers, mn_link) {
		if (mn->mn_attach != NULL)
			mn->mn_attach(dev, mn->mn_arg);
	}
	sx_xunlock(&mei_notify_lock);

	return (0);

fail:
	if (sc->sc_ih != NULL)
		bus_teardown_intr(dev, sc->sc_irq, sc->sc_ih);
	if (sc->sc_irq != NULL)
		bus_free_resource(dev, SYS_RES_IRQ, sc->sc_irq);
	if (sc->sc_msi != 0)
		pci_release_msi(dev);
	if (sc->sc_mem != NULL)
		bus_free_resource(dev, SYS_RES_MEMORY, sc->sc_mem);
	mtx_destroy(&sc->sc_mtx);
	sx_destroy(&sc->sc_lock);
	return (error);
}

static int
mei_detach(device_t dev)
{
	struct mei_softc *sc;
	struct mei_notifier *mn;
	struct mei_session *ms;

	sc = device_get_softc(dev);

	sx_xlock(&mei_notify_lock);
	TAILQ_FOREACH(mn, &mei_notifiers, mn_link) {
		if (mn->mn_detach != NULL)
			mn->mn_detach(dev, mn->mn_arg);
	}
	TAILQ_REMOVE(&mei_devices_list, sc, sc_link);
	sx_xunlock(&mei_notify_lock);
	/* Mark any remaining sessions disconnected and wake blocked threads */
	mtx_lock(&sc->sc_mtx);
	TAILQ_FOREACH(ms, &sc->sc_sessions, ms_link) {
		ms->ms_connected = false;
		wakeup(&ms->ms_tx_credits);
		wakeup(&ms->ms_rx_buf);
	}
	mtx_unlock(&sc->sc_mtx);

	mei_hbm_host_stop(sc, MEI_STOP_DRIVER);
	mei_hw_stop(sc);

	if (sc->sc_ih != NULL)
		bus_teardown_intr(dev, sc->sc_irq, sc->sc_ih);
	if (sc->sc_irq != NULL)
		bus_free_resource(dev, SYS_RES_IRQ, sc->sc_irq);
	if (sc->sc_msi != 0)
		pci_release_msi(dev);
	if (sc->sc_mem != NULL)
		bus_free_resource(dev, SYS_RES_MEMORY, sc->sc_mem);

	mtx_destroy(&sc->sc_mtx);
	sx_destroy(&sc->sc_lock);
	return (0);
}

static int
mei_suspend(device_t dev)
{
	struct mei_softc *sc;

	sc = device_get_softc(dev);
	mei_hbm_host_stop(sc, MEI_STOP_S3);
	mei_hw_stop(sc);
	return (0);
}

static int
mei_resume(device_t dev)
{
	struct mei_softc *sc;
	struct mei_session *ms;
	int error;

	sc = device_get_softc(dev);

	/* The firmware drops all host state across suspend. */
	mtx_lock(&sc->sc_mtx);
	TAILQ_FOREACH(ms, &sc->sc_sessions, ms_link) {
		ms->ms_connected = false;
		ms->ms_tx_credits = 0;
		ms->ms_rx_ready = false;
		ms->ms_rx_offset = 0;
		wakeup(&ms->ms_tx_credits);
		wakeup(&ms->ms_rx_buf);
	}
	mtx_unlock(&sc->sc_mtx);
	
	sc->sc_nclients = 0;
	sc->sc_fw_version[0] = '\0';

	error = mei_hw_reset(sc);
	if (error == 0)
		error = mei_hw_start(sc);
	if (error == 0)
		error = mei_hbm_host_start(sc);
	if (error == 0)
		error = mei_hbm_enumerate(sc);
	if (error != 0) {
		device_printf(dev, "resume failed: %d\n", error);
		return (error);
	}

	mei_read_fw_version(sc);
	return (0);
}

static device_method_t mei_methods[] = {
	DEVMETHOD(device_probe,		mei_probe),
	DEVMETHOD(device_attach,	mei_attach),
	DEVMETHOD(device_detach,	mei_detach),
	DEVMETHOD(device_suspend,	mei_suspend),
	DEVMETHOD(device_resume,	mei_resume),

	DEVMETHOD_END
};

static driver_t mei_driver = {
	"mei",
	mei_methods,
	sizeof(struct mei_softc),
};

DRIVER_MODULE(mei, pci, mei_driver, 0, 0);
MODULE_VERSION(mei, 1);
MODULE_DEPEND(mei, pci, 1, 1, 1);
