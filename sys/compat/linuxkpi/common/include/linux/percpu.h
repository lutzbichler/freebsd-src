/*-
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Copyright (c) 2026 Lutz Bichler
 */

#ifndef _LINUXKPI_LINUX_PERCPU_H_
#define	_LINUXKPI_LINUX_PERCPU_H_

#include <sys/pcpu.h>
#include <sys/sched.h>

struct lkpi_percpu {
	void	*_ptr[MAXCPU];
};

void	*lkpi_alloc_percpu(size_t size, size_t align);
void	 lkpi_free_percpu(void *ptr);

#define	alloc_percpu(type)						\
	(type *)lkpi_alloc_percpu(sizeof(type), __alignof__(type))
#define	free_percpu(ptr)						\
	lkpi_free_percpu(ptr)

#define	per_cpu_ptr(ptr, cpu)						\
({									\
	const struct lkpi_percpu *__pcpu =				\
	    (const struct lkpi_percpu *)(uintptr_t)(ptr);		\
	(__typeof__(ptr))(__pcpu->_ptr[(cpu)]);				\
})

#define	get_cpu_ptr(ptr)						\
({									\
	critical_enter();						\
	per_cpu_ptr(ptr, curcpu);					\
})

#define	put_cpu_ptr(ptr)						\
do {									\
	(void)(ptr);							\
	critical_exit();						\
} while (0)

#endif /* _LINUXKPI_LINUX_PERCPU_H_ */
