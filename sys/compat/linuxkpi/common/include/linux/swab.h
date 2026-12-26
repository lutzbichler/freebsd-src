/*
 * Copyright (c) 2026 Lutz Bichler
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#ifndef _LINUXKPI_LINUX_SWAB_H_
#define _LINUXKPI_LINUX_SWAB_H_

#include <sys/endian.h>

#define	swab16(x)	bswap16(x)
#define	swab32(x)	bswap32(x)
#define	swab64(x)	bswap64(x)

#endif /* _LINUXKPI_LINUX_SWAB_H_ */