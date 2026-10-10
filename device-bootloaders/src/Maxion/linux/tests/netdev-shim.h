/* SPDX-License-Identifier: GPL-2.0-only */
/* Frontend-only substitute for the parent-tested shared Linux helper.
 * No emulated net stack/thread/SKB behavior is claimed by these tests.
 */
#ifndef MXP_GUEST_NETDEV_SHIM_H
#define MXP_GUEST_NETDEV_SHIM_H
#include "kernel-shim.h"
#include "core.h"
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
    unsigned int poll_us;
};
static unsigned mock_net_creates, mock_net_stops, mock_net_destroys;
static int mock_net_create_error;
static void (*mock_net_create_probe)(struct mxp_net *);
static void (*mock_net_stop_probe)(void *);
static void (*mock_net_destroy_probe)(void *);
static inline struct mxp_net *mxp_net_create(struct device *parent,
    const char *name, struct mutex *io_lock, struct mxp *core,
    const struct mxp_net_ops *ops, void *cookie, unsigned int poll_us)
{
    assert(parent && !strcmp(name,"mxp%d"));
    assert(!mock_misc_registered); /* never expose control before assignment */
    assert(poll_us>=MXP_NET_POLL_US_MIN && poll_us<=MXP_NET_POLL_US_MAX);
    assert(ops->service && ops->result && io_lock && core && cookie);
    mock_net_creates++;
    if(mock_net_create_error) return ERR_PTR(mock_net_create_error);
    struct mxp_net *n=calloc(1,sizeof(*n)); assert(n);
    n->io_lock=io_lock; n->core=core; n->ops=ops; n->cookie=cookie; n->poll_us=poll_us;
    if(mock_net_create_probe) mock_net_create_probe(n);
    return n;
}
static inline void mxp_net_stop(struct mxp_net *n)
{
    if(!n) return;
    /* Joining a callback while holding io_lock would deadlock in the kernel. */
    assert(pthread_mutex_trylock(&n->io_lock->value)==0);
    mutex_unlock(n->io_lock);
    mock_net_stops++;
    if(mock_net_stop_probe) mock_net_stop_probe(n->cookie);
    n->stopped=true;
}
static inline void mxp_net_destroy(struct mxp_net *n)
{
    if(!n) return;
    mxp_net_stop(n);
    mock_net_destroys++;
    if(mock_net_destroy_probe) mock_net_destroy_probe(n->cookie);
    free(n);
}
#endif
