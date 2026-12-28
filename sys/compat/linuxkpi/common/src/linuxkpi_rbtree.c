/*-
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Copyright (c) 2026 Lutz Bichler (Lutz.Bichler@gmail.com)
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice unmodified, this list of conditions, and the following
 *    disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
 * IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 * OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
 * IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
 * INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
 * NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
 * THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include <sys/param.h>
#include <sys/pcpu.h>
#include <sys/systm.h>

struct rb_node;
static bool lkpi_rb_augment_check(struct rb_node *node);
#define	RB_AUGMENT_CHECK(elm)	lkpi_rb_augment_check(elm)

#include <linux/rbtree_augmented.h>

#undef RB_ROOT
#define	RB_ROOT(head)	(head)->rbh_root

static const struct rb_augment_callbacks *lkpi_rb_aug_cb[MAXCPU];

static bool
lkpi_rb_augment_check(struct rb_node *node)
{
	const struct rb_augment_callbacks *cb;

	if (node == NULL)
		return (false);
	cb = lkpi_rb_aug_cb[curcpu];
	if (cb != NULL && cb->propagate != NULL) {
		cb->propagate(node, rb_parent(node));
		return (true);
	}
	return (false);
}

RB_HEAD(linux_aug_root, rb_node);
RB_PROTOTYPE_INSERT_COLOR(linux_aug_root, rb_node, static);
RB_PROTOTYPE_REMOVE_COLOR(linux_aug_root, rb_node, static);
RB_PROTOTYPE_REMOVE(linux_aug_root, rb_node, static);

RB_GENERATE_INSERT_COLOR(linux_aug_root, rb_node, __entry, static);
RB_GENERATE_REMOVE_COLOR(linux_aug_root, rb_node, __entry, static);
RB_GENERATE_REMOVE(linux_aug_root, rb_node, __entry, static);

void
lkpi_rb_insert_augmented(struct rb_node *node, struct rb_root *root,
			 const struct rb_augment_callbacks *callbacks)
{
	struct rb_node *parent;

	critical_enter();
	lkpi_rb_aug_cb[curcpu] = callbacks;
	parent = rb_parent(node);
	if (parent != NULL)
		linux_aug_root_RB_INSERT_COLOR((struct linux_aug_root *)root,
					       parent, node);
	if (callbacks != NULL && callbacks->propagate != NULL)
		callbacks->propagate(node, NULL);
	lkpi_rb_aug_cb[curcpu] = NULL;
	critical_exit();
}

void
lkpi_rb_erase_augmented(struct rb_node *node, struct rb_root *root,
			const struct rb_augment_callbacks *callbacks)
{
	critical_enter();
	lkpi_rb_aug_cb[curcpu] = callbacks;
	linux_aug_root_RB_REMOVE((struct linux_aug_root *)root, node);
	lkpi_rb_aug_cb[curcpu] = NULL;
	critical_exit();
}
