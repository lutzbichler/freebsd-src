/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Copyright (c) 2026 Lutz Bichler (Lutz.Bichler@gmail.com)
 */

#include <sys/param.h>
#include <sys/kernel.h>
#include <sys/lock.h>
#include <sys/malloc.h>
#include <sys/sx.h>
#include <sys/queue.h>

#include <linux/component.h>

static MALLOC_DEFINE(M_LKPICOMP, "lkpicomp", "LinuxKPI component framework");

struct lkpi_component_entry {
    struct device *dev;
    const struct component_ops *ops;
    int type;

    TAILQ_ENTRY(lkpi_component_entry) entries;
};

struct lkpi_provider_entry {
    struct lkpi_component_provider *prov;

    TAILQ_ENTRY(lkpi_provider_entry) entries;
};

static TAILQ_HEAD(, lkpi_component_entry) lkpi_components_head =
    TAILQ_HEAD_INITIALIZER(lkpi_components_head);
static TAILQ_HEAD(, lkpi_provider_entry) lkpi_providers_head =
    TAILQ_HEAD_INITIALIZER(lkpi_providers_head);

static struct sx lkpi_components_lock;
SX_SYSINIT(lkpi_components_lock, &lkpi_components_lock, "lkpi_components_list");

static int
_lkpi_component_add(struct device *dev, const struct component_ops *ops,
    int type)
{
    struct lkpi_component_entry *ce;
    struct lkpi_provider_entry *pe;

    ce = malloc(sizeof(*ce), M_LKPICOMP, M_WAITOK|M_ZERO);
    ce->dev = dev;
    ce->ops = ops;
    ce->type = type;

    sx_xlock(&lkpi_components_lock);
    TAILQ_INSERT_TAIL(&lkpi_components_head, ce, entries);

    TAILQ_FOREACH(pe, &lkpi_providers_head, entries) {
        if (pe->prov->type == type && pe->prov->on_component_add != NULL)
            pe->prov->on_component_add(dev, ops);
    }
    sx_xunlock(&lkpi_components_lock);

    return (0);
}

int
lkpi_component_add(struct device *dev, const struct component_ops *ops)
{
    return (_lkpi_component_add(dev, ops, 0));
}

int
lkpi_component_add_typed(struct device *dev, const struct component_ops *ops,
    int type)
{
    return (_lkpi_component_add(dev, ops, type));
}

void
lkpi_component_del(struct device *dev, const struct component_ops *ops)
{
    struct lkpi_component_entry *ce, *tmp;
    struct lkpi_provider_entry *pe;

    sx_xlock(&lkpi_components_lock);
    TAILQ_FOREACH_SAFE(ce, &lkpi_components_head, entries, tmp) {
        if (ce->dev == dev && ce->ops == ops) {
            TAILQ_FOREACH(pe, &lkpi_providers_head, entries) {
                if (pe->prov->type == ce->type &&
                    pe->prov->on_component_del != NULL)
                    pe->prov->on_component_del(dev, ops);
            }
            TAILQ_REMOVE(&lkpi_components_head, ce, entries);
            free(ce, M_LKPICOMP);
            break;
        }
    }
    sx_xunlock(&lkpi_components_lock);
}

int
lkpi_register_component_provider(struct lkpi_component_provider *prov)
{
    struct lkpi_component_entry *ce;
    struct lkpi_provider_entry *pe;

    if (prov == NULL)
        return (-EINVAL);

    pe = malloc(sizeof(*pe), M_LKPICOMP, M_WAITOK|M_ZERO);
    pe->prov = prov;

    sx_xlock(&lkpi_components_lock);
    TAILQ_INSERT_TAIL(&lkpi_providers_head, pe, entries);

    TAILQ_FOREACH(ce, &lkpi_components_head, entries) {
        if (ce->type == prov->type && prov->on_component_add != NULL)
            prov->on_component_add(ce->dev, ce->ops);
    }
    sx_xunlock(&lkpi_components_lock);

    return (0);
}

void
lkpi_unregister_component_provider(struct lkpi_component_provider *prov)
{
    struct lkpi_provider_entry *pe, *tmp;

    sx_xlock(&lkpi_components_lock);
    TAILQ_FOREACH_SAFE(pe, &lkpi_providers_head, entries, tmp) {
        if (pe->prov == prov) {
            TAILQ_REMOVE(&lkpi_providers_head, pe, entries);
            free(pe, M_LKPICOMP);
            break;
        }
    }
    sx_xunlock(&lkpi_components_lock);    
}