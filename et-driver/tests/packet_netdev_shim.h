/* SPDX-License-Identifier: GPL-2.0 */
/* Contract-only native API stub. The real frontend/core are tested, NOT the
 * shared netdev's SKBs, kernel thread, queue, expiry or kernel networking.
 */
#ifndef ET_PACKET_NETDEV_SHIM_H
#define ET_PACKET_NETDEV_SHIM_H
#include "packet_kernel_shim.h"
#include "transports/mxpacket/core.h"
#define MXP_NET_POLL_US_DEFAULT 250
#define MXP_NET_POLL_US_MIN 50
#define MXP_NET_POLL_US_MAX 10000
struct mxp_net_ops {
	int (*service)(void *cookie);
	void (*result)(void *cookie, int result);
};
struct mxp_net {
	struct mutex *io_lock;
	struct mxp *core;
	const struct mxp_net_ops *ops;
	void *cookie;
	bool stopped;
	atomic_int running;
};
static int mock_net_create_error;
static unsigned mock_net_creates, mock_net_stops, mock_net_destroys;
static unsigned mock_net_poll_us;
static void (*mock_net_stop_hook)(struct mxp_net *);
static void (*mock_net_destroy_hook)(struct mxp_net *);
static struct mxp_net *mxp_net_create(struct device *parent, const char *name,
				    struct mutex *io_lock, struct mxp *core,
				    const struct mxp_net_ops *ops, void *cookie,
				    unsigned int poll_us)
{
	assert(parent && !strcmp(name, "etmx%d"));
	assert(io_lock && core && ops && cookie);
	assert(poll_us >= MXP_NET_POLL_US_MIN && poll_us <= MXP_NET_POLL_US_MAX);
	struct mxp_status status;
	mxp_get_status(core, &status);
	assert(status.local_state == MXP_STATE_OFFER);
	mock_net_creates++;
	mock_net_poll_us = poll_us;
	if (mock_net_create_error)
		return ERR_PTR(mock_net_create_error);
	struct mxp_net *n = calloc(1, sizeof(*n));
	assert(n);
	n->io_lock = io_lock; n->core = core; n->ops = ops; n->cookie = cookie;
	atomic_init(&n->running, 0);
	return n;
}
static void mxp_net_stop(struct mxp_net *n)
{
	if (!n)
		return;
	mock_net_stops++;
	/* stop itself does no core/MMIO; observe that the parent passed it a
	 * terminal service gate before unmapping, and released io_lock.
	 */
	int result = pthread_mutex_trylock(&n->io_lock->value);
	assert(result == 0);
	unsigned reads = mock_packet_reads, writes = mock_packet_writes;
	assert(n->ops->service(n->cookie) < 0);
	assert(reads == mock_packet_reads && writes == mock_packet_writes);
	pthread_mutex_unlock(&n->io_lock->value);
	n->stopped = true;
	if (mock_net_stop_hook)
		mock_net_stop_hook(n);
	unsigned spins = 0;
	while (atomic_load(&n->running)) {
		assert(++spins < 10000000);
		sched_yield();
	}
}
static void mxp_net_destroy(struct mxp_net *n)
{
	if (!n)
		return;
	assert(n->stopped && !atomic_load(&n->running));
	if (mock_net_destroy_hook)
		mock_net_destroy_hook(n);
	mxp_net_stop(n);
	mock_net_destroys++;
	free(n);
}
#endif
