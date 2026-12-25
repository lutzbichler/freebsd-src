/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Copyright (c) 2026 Lutz Bichler (Lutz.Bichler@gmail.com)
 */

#ifndef _LINUXKPI_LINUX_COMPONENT_H_
#define _LINUXKPI_LINUX_COMPONENT_H_

struct device;

struct component_ops {
    int (*bind)(struct device *, struct device *, void *);
    void (*unbind)(struct device *, struct device *, void *);
};

extern int lkpi_component_add_typed(struct device *,
    const struct component_ops *, int);
extern int lkpi_component_add(struct device *, const struct component_ops *);
extern void lkpi_component_del(struct device *, const struct component_ops *);

#define component_add_typed(_dev, _ops, _type) \
    lkpi_component_add_typed(_dev, _ops, _type)
#define component_add(_dev, _ops) \
    lkpi_component_add(_dev, _ops)
#define component_del(_dev, _ops) \
    lkpi_component_del(_dev, _ops)

struct lkpi_component_provider {
    int type;
    void (*on_component_add)(struct device *dev, const struct component_ops *ops);
    void (*on_component_del)(struct device *dev, const struct component_ops *ops);
};

extern int lkpi_register_component_provider(struct lkpi_component_provider *);
extern void lkpi_unregister_component_provider(struct lkpi_component_provider *);

#endif /* _LINUXKPI_LINUX_COMPONENT_H_ */