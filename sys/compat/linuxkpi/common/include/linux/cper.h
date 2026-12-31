/*-
* SPDX-License-Identifier: BSD-2-Clause
*
* Copyright (c) 2026 Lutz Bichler <lutz.bichler@gmail.com>
*
*/

#ifndef _LINUXKPI_LINUX_CPER_H_
#define _LINUXKPI_LINUX_CPER_H_

#include <linux/types.h>

enum {
	CPER_SEV_RECOVERABLE = 0,
	CPER_SEV_FATAL,
	CPER_SEV_INFORMATIONAL,
	CPER_SEV_CORRECTED,
};

#endif /* _LINUXKPI_LINUX_CPER_H_ */
