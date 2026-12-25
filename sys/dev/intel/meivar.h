/*
 * Copyright (c) 2026 Abdelkader Boudih <seuros@FreeBSD.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#ifndef _DEV_INTEL_MEIVAR_H_
#define	_DEV_INTEL_MEIVAR_H_

/* The enumeration bitmap can describe 256 clients; cap what is reported. */
#define	MEI_CLIENTS_MAX		32

/* Longest reassembled message payload supported per session. */
#define	MEI_RX_MAX		32768

/* Host address 0 is reserved for HBM. */
#define	MEI_HOST_ADDR_MIN	1
#define	MEI_HOST_ADDR_MAX	254

struct mei_client {
	uint8_t		mc_me_addr;
	uint8_t		mc_uuid[16];
	uint8_t		mc_prot_version;
	uint8_t		mc_max_conns;
	uint8_t		mc_fixed_address;
	uint8_t		mc_flags;
	uint32_t	mc_max_msg_length;
};

struct mei_device {
	uint16_t	md_devid;
	const char	*md_name;
	int		md_ready_timeout;	/* seconds to wait for ME_RDY */
};

struct mei_softc;

struct mei_session {
	struct mei_softc	*ms_sc;
	uint8_t			ms_me_addr;
	uint8_t			ms_host_addr;
	bool			ms_connected;

	uint8_t			ms_rx_buf[MEI_RX_MAX];
	size_t			ms_rx_len;
	size_t			ms_rx_offset;
	bool			ms_rx_ready;
	int			ms_tx_credits;

	TAILQ_ENTRY(mei_session)	ms_link;
};

struct mei_softc {
	device_t		sc_dev;
	const struct mei_device	*sc_id;
	struct resource		*sc_mem;
	struct resource		*sc_irq;
	void			*sc_ih;
	int			sc_msi;

	struct sx		sc_lock;	/* one transaction at a time */
	struct mtx		sc_mtx;		/* receive completion state */

	u_int			sc_hbuf_depth;	/* host buffer slots */
	uint8_t			sc_hbm_major;
	uint8_t			sc_hbm_minor;

	struct mei_session	sc_hbm_sess;
	TAILQ_HEAD(, mei_session)	sc_sessions;
	uint8_t			sc_next_host_addr;
	bool			sc_detaching;

	struct mei_client	sc_clients[MEI_CLIENTS_MAX];
	u_int			sc_nclients;

	char			sc_fw_version[32];
	TAILQ_ENTRY(mei_softc)	sc_link;
};

#endif /* _DEV_INTEL_MEIVAR_H_ */

