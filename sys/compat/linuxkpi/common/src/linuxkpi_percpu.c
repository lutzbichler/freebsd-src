/*-
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Copyright (c) 2026 Lutz Bichler (Lutz.Bichler@gmail.com)
 *
 */

#include <sys/param.h>
#include <sys/kernel.h>
#include <sys/malloc.h>
#include <sys/proc.h>
#include <sys/smp.h>

#include <linux/percpu.h>

static MALLOC_DEFINE(M_LKPI_PCPU, "lkpipcpu", "LinuxKPI percpu compat");

void *
lkpi_alloc_percpu(size_t size, size_t align)
{
	struct lkpi_percpu *pcpu;
	int i;

	if (size == 0)
		return (NULL);
	if (align < sizeof(void *))
		align = sizeof(void *);

	pcpu = malloc(sizeof(*pcpu), M_LKPI_PCPU, M_WAITOK | M_ZERO);

	for (i = 0; i <= mp_maxid; i++) {
		if (!CPU_ISSET(i, &all_cpus))
			continue;
		pcpu->_ptr[i] = malloc_aligned(size, align, M_LKPI_PCPU,
		    M_WAITOK | M_ZERO);
	}

	return (pcpu);
}

void
lkpi_free_percpu(void *ptr)
{
	struct lkpi_percpu *pcpu;
	int i;

	if (ptr == NULL)
		return;

	pcpu = ptr;

	for (i = 0; i <= mp_maxid; i++) {
		if (pcpu->_ptr[i] != NULL)
			free(pcpu->_ptr[i], M_LKPI_PCPU);
	}

	free(pcpu, M_LKPI_PCPU);
}
