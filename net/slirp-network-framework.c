/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "qemu/main-loop.h"
#include "slirp-network-framework.h"
#include "trace.h"
#include <Network/Network.h>
#include <dispatch/dispatch.h>

/* One host path monitor, shared by all unrestricted usernet backends. */
static nw_path_monitor_t monitor;
static dispatch_queue_t queue;
static dispatch_semaphore_t cancelled;
static unsigned int users;

bool slirp_network_framework_acquire(void)
{
    if (users) {
        users++;
        return true;
    }

    monitor = nw_path_monitor_create();
    if (!monitor) {
        return false;
    }

    queue = dispatch_queue_create("org.qemu.slirp.network-path",
                                  DISPATCH_QUEUE_SERIAL);
    cancelled = dispatch_semaphore_create(0);
    nw_path_monitor_set_queue(monitor, queue);
    nw_path_monitor_set_update_handler(monitor, ^(nw_path_t path) {
        /* Do not access SLIRP state or guest devices on the dispatch queue. */
        trace_slirp_host_path_update(nw_path_get_status(path),
                                     nw_path_has_ipv4(path),
                                     nw_path_has_ipv6(path));
        qemu_notify_event();
    });
    nw_path_monitor_set_cancel_handler(monitor, ^{
        dispatch_semaphore_signal(cancelled);
    });

    users = 1;
    nw_path_monitor_start(monitor);
    return true;
}

void slirp_network_framework_release(void)
{
    assert(users);
    if (--users) {
        return;
    }

    /* The cancel callback runs on our private queue and never takes BQL. */
    nw_path_monitor_cancel(monitor);
    dispatch_semaphore_wait(cancelled, DISPATCH_TIME_FOREVER);
    nw_release(monitor);
    dispatch_release(cancelled);
    dispatch_release(queue);
    monitor = NULL;
    cancelled = NULL;
    queue = NULL;
}
