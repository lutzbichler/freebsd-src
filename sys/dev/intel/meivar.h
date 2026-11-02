/*
 * Copyright (c) 2026 Abdelkader Boudih <seuros@FreeBSD.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#ifndef _DEV_INTEL_MEIVAR_H_
#define	_DEV_INTEL_MEIVAR_H_

/* The enumeration bitmap can describe 256 clients; cap what is reported. */
#define	MEI_CLIENTS_MAX		32

/* Longest payload this driver reads in one packet. */
#define	MEI_RX_MAX		512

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

	uint8_t			sc_rxbuf[MEI_RX_MAX];
	size_t			sc_rxlen;
	uint8_t			sc_rx_me_addr;
	uint8_t			sc_rx_host_addr;
	bool			sc_rxready;
	bool			sc_flowctl;	/* firmware granted a credit */

	struct mei_client	sc_clients[MEI_CLIENTS_MAX];
	u_int			sc_nclients;

	char			sc_fw_version[32];
};

#endif /* _DEV_INTEL_MEIVAR_H_ */
