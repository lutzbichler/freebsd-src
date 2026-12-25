/*
 * Copyright (c) 2026 Abdelkader Boudih <seuros@FreeBSD.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#ifndef _DEV_INTEL_MEIREG_H_
#define	_DEV_INTEL_MEIREG_H_

/* Memory-mapped registers, BAR0. */
#define	MEI_H_CB_WW		0x00	/* host circular buffer write window */
#define	MEI_H_CSR		0x04	/* host control and status */
#define	MEI_ME_CB_RW		0x08	/* ME circular buffer read window */
#define	MEI_ME_CSR_HA		0x0c	/* ME control and status, host access */

#define	MEI_H_CSR_CBD		0xff000000	/* circular buffer depth */
#define	MEI_H_CSR_CBD_SHIFT	24
#define	MEI_H_CSR_CBWP		0x00ff0000	/* write pointer */
#define	MEI_H_CSR_CBWP_SHIFT	16
#define	MEI_H_CSR_CBRP		0x0000ff00	/* read pointer */
#define	MEI_H_CSR_CBRP_SHIFT	8
#define	MEI_H_CSR_RST		0x00000010	/* host reset */
#define	MEI_H_CSR_RDY		0x00000008	/* host ready */
#define	MEI_H_CSR_IG		0x00000004	/* host interrupt generate */
#define	MEI_H_CSR_IS		0x00000002	/* host interrupt status */
#define	MEI_H_CSR_IE		0x00000001	/* host interrupt enable */

#define	MEI_ME_CSR_CBD		0xff000000
#define	MEI_ME_CSR_CBD_SHIFT	24
#define	MEI_ME_CSR_CBWP		0x00ff0000
#define	MEI_ME_CSR_CBWP_SHIFT	16
#define	MEI_ME_CSR_CBRP		0x0000ff00
#define	MEI_ME_CSR_CBRP_SHIFT	8
#define	MEI_ME_CSR_RST		0x00000010	/* ME reset */
#define	MEI_ME_CSR_RDY		0x00000008	/* ME ready */
#define	MEI_ME_CSR_IG		0x00000004
#define	MEI_ME_CSR_IS		0x00000002
#define	MEI_ME_CSR_IE		0x00000001

/* The circular buffers are addressed in 32-bit slots. */
#define	MEI_SLOT_SIZE		4
#define	MEI_SLOTS(len)		howmany((len), MEI_SLOT_SIZE)

/*
 * Message header, one slot wide.  Length is 9 bits, so a single packet
 * carries at most 511 bytes of payload.
 */
#define	MEI_HDR_ME_ADDR(h)	((h) & 0xff)
#define	MEI_HDR_HOST_ADDR(h)	(((h) >> 8) & 0xff)
#define	MEI_HDR_LENGTH(h)	(((h) >> 16) & 0x1ff)
#define	MEI_HDR_COMPLETE	0x80000000
#define	MEI_HDR_MAX_LENGTH	511

#define	MEI_HDR_FRAG(me, host, len, complete)				\
	(((me) & 0xff) | (((host) & 0xff) << 8) |			\
	    (((len) & 0x1ff) << 16) | ((complete) ? MEI_HDR_COMPLETE : 0))
#define	MEI_HDR(me, host, len)	MEI_HDR_FRAG(me, host, len, 1)

/* Host bus messages travel between address 0 on both sides. */
#define	MEI_HBM_ADDR		0

/* Host address this driver uses for its own client connections. */
#define	MEI_HOST_ADDR		1

/* Host bus message opcodes. */
#define	MEI_HBM_RES		0x80	/* set in a response opcode */
#define	MEI_HBM_OP_MSK		0x7f
#define	MEI_HBM_HOST_START	0x01
#define	MEI_HBM_HOST_STOP	0x02
#define	MEI_HBM_HOST_ENUM	0x04
#define	MEI_HBM_CLIENT_PROPS	0x05
#define	MEI_HBM_CLIENT_CONNECT	0x06
#define	MEI_HBM_CLIENT_DISCONN	0x07
#define	MEI_HBM_FLOW_CONTROL	0x08

/* Host bus message status codes. */
#define	MEI_HBM_SUCCESS		0

/* Host bus protocol version this driver speaks. */
#define	MEI_HBM_MAJOR		1
#define	MEI_HBM_MINOR		0

/* Host enumeration request flags, honoured from HBM 2.0 on. */
#define	MEI_HBM_ENUM_ALLOW_ADD		0x01
#define	MEI_HBM_ENUM_IMMEDIATE		0x02

#define	MEI_HBM_ENUM_BITMAP_LEN	32

struct mei_hbm_version_req {
	uint8_t		cmd;
	uint8_t		reserved;
	uint8_t		minor;
	uint8_t		major;
} __packed;

struct mei_hbm_version_res {
	uint8_t		cmd;
	uint8_t		supported;
	uint8_t		me_minor;
	uint8_t		me_major;
} __packed;

struct mei_hbm_stop_req {
	uint8_t		cmd;
	uint8_t		reason;
	uint8_t		reserved[2];
} __packed;

struct mei_hbm_enum_req {
	uint8_t		cmd;
	uint8_t		flags;
	uint8_t		reserved[2];
} __packed;

struct mei_hbm_enum_res {
	uint8_t		cmd;
	uint8_t		reserved[3];
	uint8_t		valid_addrs[MEI_HBM_ENUM_BITMAP_LEN];
} __packed;

struct mei_hbm_props_req {
	uint8_t		cmd;
	uint8_t		me_addr;
	uint8_t		reserved[2];
} __packed;

struct mei_hbm_props_res {
	uint8_t		cmd;
	uint8_t		me_addr;
	uint8_t		status;
	uint8_t		reserved;
	uint8_t		uuid[16];
	uint8_t		prot_version;
	uint8_t		max_conns;
	uint8_t		fixed_address;
	uint8_t		flags;
	uint32_t	max_msg_length;
} __packed;

#define	MEI_CLIENT_SINGLE_RECV_BUF	0x01
#define	MEI_CLIENT_VT_SUPPORTED		0x02

struct mei_hbm_connect_req {
	uint8_t		cmd;
	uint8_t		me_addr;
	uint8_t		host_addr;
	uint8_t		reserved;
} __packed;

struct mei_hbm_connect_res {
	uint8_t		cmd;
	uint8_t		me_addr;
	uint8_t		host_addr;
	uint8_t		status;
} __packed;

struct mei_hbm_flow_control {
	uint8_t		cmd;
	uint8_t		me_addr;
	uint8_t		host_addr;
	uint8_t		reserved[5];
} __packed;

/* Stop reasons, as used by the host stop request. */
#define	MEI_STOP_DRIVER		0x00
#define	MEI_STOP_S3		0x06

/* Management Engine Kernel Host Interface. */
#define	MKHI_GROUP_GEN		0xff
#define	MKHI_GEN_GET_FW_VERSION	0x02

struct mkhi_hdr {
	uint8_t		group_id;
	uint8_t		command;
	uint8_t		reserved;
	uint8_t		result;
} __packed;

/* One version block per firmware partition; the first is the code partition. */
struct mkhi_fw_version_part {
	uint16_t	minor;
	uint8_t		major;
	uint8_t		platform;
	uint16_t	build;
	uint16_t	hotfix;
} __packed;

struct mkhi_fw_version_req {
	struct mkhi_hdr			hdr;
} __packed;

struct mkhi_fw_version_res {
	struct mkhi_hdr			hdr;
	struct mkhi_fw_version_part	code;
} __packed;

/* Protocol identifiers for the MKHI client; firmware answers to either. */
#define	MKHI_UUID_A							\
	{ 0x15, 0x67, 0x6a, 0x8e, 0xbc, 0x9a, 0x43, 0x40,		\
	  0x88, 0xef, 0x9e, 0x39, 0xc6, 0xf6, 0x3e, 0x0f }
#define	MKHI_UUID_B							\
	{ 0x84, 0x35, 0x21, 0x55, 0x29, 0x9a, 0x16, 0x49,		\
	  0xba, 0xdf, 0x0f, 0xb7, 0xed, 0x68, 0x2a, 0xeb }

#endif /* _DEV_INTEL_MEIREG_H_ */

