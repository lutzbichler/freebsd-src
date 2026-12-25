/*
 * Copyright (c) 2026 Lutz Bichler <Lutz.Bichler@gmail.com>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#ifndef _DEV_INTEL_MEI_H_
#define	_DEV_INTEL_MEI_H_

#include <sys/types.h>
#include <sys/bus.h>

struct mei_session;

typedef void (*mei_notify_cb_t)(device_t, void *);

int mei_register_notify(mei_notify_cb_t attach_cb, mei_notify_cb_t detach_cb,
    void *arg);
void mei_unregister_notify(mei_notify_cb_t attach_cb,
    mei_notify_cb_t detach_cb, void *arg);

int mei_client_connect(device_t dev, const uint8_t uuid[16],
    struct mei_session **sess);
void mei_client_disconnect(struct mei_session *sess);

int mei_client_send(struct mei_session *sess, const void *buf, size_t len,
    int timeout);
int mei_client_recv(struct mei_session *sess, void *buf, size_t len,
    size_t *got, int timeout);

#endif /* _DEV_INTEL_MEI_H_ */

