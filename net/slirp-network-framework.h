/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef NET_SLIRP_NETWORK_FRAMEWORK_H
#define NET_SLIRP_NETWORK_FRAMEWORK_H

/* Called only from the main loop when a usernet backend is added/removed. */
bool slirp_network_framework_acquire(void);
void slirp_network_framework_release(void);

#endif
