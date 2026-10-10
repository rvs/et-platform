/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Optional Linux point-to-point IP frontend for the UNCHANGED mxpacket v1 core.
 * One process-context pump owns packet I/O; ndo_start_xmit only queues SKBs.
 * The caller owns core/io_lock/cookie until stop + unregister have completed.
 */
#ifndef ET_TRANSPORTS_MXPACKET_NETDEV_H
#define ET_TRANSPORTS_MXPACKET_NETDEV_H

#include <linux/err.h>
#include <linux/errno.h>
#include <linux/mutex.h>
#include "core.h"

#define MXP_NET_POLL_US_DEFAULT 250
#define MXP_NET_POLL_US_MIN 50
#define MXP_NET_POLL_US_MAX 10000

struct device;
struct mxp_net;

struct mxp_net_ops {
	/* io_lock held. Freshly UP: 0; transient/negotiating: -EAGAIN;
	 * stop/fault: another negative errno. Deferred guest attach lives here.
	 */
	int (*service)(void *cookie);
	/* io_lock held, following send/recv. Refresh the frontend's cached
	 * status and latch terminal errors, without scheduling its raw worker.
	 */
	void (*result)(void *cookie, int result);
};

#if IS_ENABLED(CONFIG_NET)
#include <linux/if_arp.h>
#include <linux/if_ether.h>
#include <linux/interrupt.h>
#include <linux/kthread.h>
#include <linux/ktime.h>
#include <linux/netdevice.h>
#include <linux/sched.h>
#include <linux/skbuff.h>
#include <linux/wait.h>

#define MXP_NET_TX_SLOTS 32
#define MXP_NET_BUDGET 8
#define MXP_NET_BUDGET_NS 500000ULL
#define MXP_NET_TX_TIMEOUT_NS 5000000000ULL

struct mxp_net {
	struct net_device *dev;
	struct mutex *io_lock;
	struct mxp *core;
	const struct mxp_net_ops *ops;
	void *cookie;
	struct task_struct *task;
	wait_queue_head_t wait;
	atomic_t kicks;
	struct sk_buff_head txq;
	/* txq.lock protects stats and running/dead against atomic xmit.
	 * Changes to running/dead additionally hold io_lock. Only the pump,
	 * ndo_stop and terminal stop remove SKBs, all under io_lock.
	 */
	struct rtnl_link_stats64 stats;
	bool running, dead;
	unsigned int poll_us;
	u8 tx_buf[MXP_MAX_PAYLOAD];
	u8 rx_discard[MXP_MAX_PAYLOAD];
};

struct mxp_net_skb_cb {
	u64 queued_ns;
};
#define MXP_NET_CB(skb) ((struct mxp_net_skb_cb *)((skb)->cb))

static inline void mxp_net_kick(struct mxp_net *n)
{
	atomic_inc(&n->kicks);
	wake_up_interruptible(&n->wait);
}

/* Pure raw-IP envelope check. No checksum/offload claim: Linux validates IP.
 * Equality rejects padding, truncation and IPv6 jumbograms (v1 max is 1500).
 */
static inline __be16 mxp_net_ip_protocol(const u8 *data, unsigned int length)
{
	unsigned int bytes;

	if (length >= 20 && data[0] >> 4 == 4) {
		bytes = (data[0] & 15) * 4;
		if (bytes >= 20 && bytes <= length &&
		    (((unsigned int)data[2] << 8) | data[3]) == length)
			return htons(ETH_P_IP);
	} else if (length >= 40 && data[0] >> 4 == 6) {
		bytes = ((unsigned int)data[4] << 8) | data[5];
		if (bytes + 40 == length)
			return htons(ETH_P_IPV6);
	}
	return 0;
}

/* io_lock held. ndo_start_xmit's enqueue/stop and this dequeue/wake use the
 * same queue lock: a producer cannot stop the queue after a lost credit wake.
 */
static inline void mxp_net_wake_tx_locked(struct mxp_net *n)
{
	if (n->running && !n->dead && netif_carrier_ok(n->dev) &&
	    n->txq.qlen < MXP_NET_TX_SLOTS)
		netif_wake_queue(n->dev);
}

static inline void mxp_net_purge(struct mxp_net *n)
{
	struct sk_buff *skb;

	spin_lock_bh(&n->txq.lock);
	while ((skb = __skb_dequeue(&n->txq))) {
		n->stats.tx_dropped++;
		dev_kfree_skb_any(skb);
	}
	spin_unlock_bh(&n->txq.lock);
}

static inline void mxp_net_dead(struct mxp_net *n)
{
	spin_lock_bh(&n->txq.lock);
	n->dead = true;
	netif_stop_queue(n->dev);
	netif_carrier_off(n->dev);
	spin_unlock_bh(&n->txq.lock);
	mxp_net_purge(n);
}

/* The finite lifetime applies to driver-owned software TX, not already
 * published SRAM records. V1 cannot detect a silently stopped remote CPU.
 */
static inline void mxp_net_expire(struct mxp_net *n)
{
	struct sk_buff *skb;
	u64 now = ktime_get_ns();

	spin_lock_bh(&n->txq.lock);
	while ((skb = skb_peek(&n->txq)) &&
	       now - MXP_NET_CB(skb)->queued_ns >= MXP_NET_TX_TIMEOUT_NS) {
		__skb_dequeue(&n->txq);
		n->stats.tx_dropped++;
		n->stats.tx_errors++;
		dev_kfree_skb_any(skb);
	}
	mxp_net_wake_tx_locked(n);
	spin_unlock_bh(&n->txq.lock);
}

static inline bool mxp_net_terminal(struct mxp_net *n, int result)
{
	n->ops->result(n->cookie, result);
	if ((result != MXP_OK && result != MXP_AGAIN && result != MXP_NOT_UP) ||
	    n->core->local_state == MXP_STATE_FAULT ||
	    n->core->peer_state == MXP_STATE_FAULT ||
	    n->core->local_state == MXP_STATE_QUIESCING ||
	    n->core->peer_state == MXP_STATE_QUIESCING) {
		mxp_net_dead(n);
		return true;
	}
	return false;
}

/* io_lock held. No allocation after successful core receive and before
 * submission: core copies directly to the already-allocated SKB and performs
 * all generation/CRC checks and copy-before-credit completion itself.
 */
static inline bool mxp_net_rx_one(struct mxp_net *n)
{
	struct sk_buff *skb = NULL;
	u8 *data = n->rx_discard;
	mxp_u32 length = 0;
	__be16 protocol;
	int result, delivered;

	if (!n->core->rx_used)
		return false;
	if (n->running) {
		skb = netdev_alloc_skb(n->dev, MXP_MAX_PAYLOAD);
		if (skb)
			data = skb_put(skb, MXP_MAX_PAYLOAD);
	}
	result = mxp_recv(n->core, data, MXP_MAX_PAYLOAD, &length);
	if (mxp_net_terminal(n, result) || result != MXP_OK) {
		dev_kfree_skb_any(skb);
		return false;
	}
	protocol = mxp_net_ip_protocol(data, length);
	if (!skb || !protocol || length > READ_ONCE(n->dev->mtu)) {
		spin_lock_bh(&n->txq.lock);
		n->stats.rx_dropped++;
		if (!protocol || length > READ_ONCE(n->dev->mtu)) {
			n->stats.rx_errors++;
			n->stats.rx_length_errors++;
		}
		spin_unlock_bh(&n->txq.lock);
		dev_kfree_skb_any(skb);
		return true;
	}
	skb_trim(skb, length);
	skb->dev = n->dev;
	skb->protocol = protocol;
	skb->pkt_type = PACKET_HOST;
	skb->ip_summed = CHECKSUM_NONE;
	skb_reset_network_header(skb);
	/* netif_rx is usable with BH disabled on both host 5.15 and guest 6.12.
	 * No mutex-taking network callback: our atomic xmit only takes txq.lock.
	 * io_lock serializes this submission against ndo_stop/terminal fencing.
	 */
	local_bh_disable();
	delivered = netif_rx(skb);
	local_bh_enable();
	spin_lock_bh(&n->txq.lock);
	if (delivered == NET_RX_SUCCESS) {
		n->stats.rx_packets++;
		n->stats.rx_bytes += length;
	}
	/* Backlog rejection is already counted by the networking core and
	 * added to ndo_get_stats64's counters. Do not count that drop twice.
	 */
	spin_unlock_bh(&n->txq.lock);
	return true;
}

static inline bool mxp_net_tx_one(struct mxp_net *n)
{
	struct sk_buff *skb;
	unsigned int length;
	bool invalid;
	int result;

	if (!n->running)
		return false;
	spin_lock_bh(&n->txq.lock);
	skb = skb_peek(&n->txq);
	spin_unlock_bh(&n->txq.lock);
	if (!skb)
		return false;
	/* The head stays queued across AGAIN, preserving order and the hard
	 * bound even if a producer appends while this pump is inside core I/O.
	 */
	length = skb->len;
	invalid = !length || length > READ_ONCE(n->dev->mtu) ||
		  length > MXP_MAX_PAYLOAD || skb_is_gso(skb);
	if (!invalid && skb->ip_summed == CHECKSUM_PARTIAL)
		/* Also handles CHECKSUM_PARTIAL + csum_not_inet (e.g. SCTP CRC). */
		invalid = skb_csum_hwoffload_help(skb, 0) != 0;
	if (!invalid)
		invalid = skb_copy_bits(skb, 0, n->tx_buf, length) != 0 ||
			  mxp_net_ip_protocol(n->tx_buf, length) != skb->protocol ||
			  !mxp_net_ip_protocol(n->tx_buf, length);
	if (!invalid) {
		if (n->core->tx_free < mxp_record_bytes(length))
			return false;
		result = mxp_send(n->core, n->tx_buf, length);
		if (mxp_net_terminal(n, result))
			return false; /* terminal purge already owns/freed skb */
		if (result != MXP_OK)
			return false;
	}
	spin_lock_bh(&n->txq.lock);
	__skb_dequeue(&n->txq);
	if (invalid) {
		n->stats.tx_dropped++;
		n->stats.tx_errors++;
	} else {
		n->stats.tx_packets++; /* core enqueue, not peer delivery */
		n->stats.tx_bytes += length;
	}
	mxp_net_wake_tx_locked(n);
	spin_unlock_bh(&n->txq.lock);
	dev_kfree_skb_any(skb);
	return true;
}

/* Exactly one process-context caller, io_lock held. A pass attempts both
 * directions before checking time, so expensive RX cannot starve TX. The time
 * budget cannot preempt one bounded core operation; it is not a WCET promise.
 */
static inline void mxp_net_pump(struct mxp_net *n)
{
	u64 start = ktime_get_ns();
	unsigned int budget = MXP_NET_BUDGET;
	int result;
	bool progress;

	if (n->dead)
		return;
	mxp_net_expire(n);
	result = n->ops->service(n->cookie);
	if (result) {
		if (result != -EAGAIN)
			mxp_net_dead(n);
		return;
	}
	spin_lock_bh(&n->txq.lock);
	if (n->running) {
		netif_carrier_on(n->dev);
		mxp_net_wake_tx_locked(n);
	}
	spin_unlock_bh(&n->txq.lock);
	do {
		progress = mxp_net_rx_one(n);
		if (n->dead)
			break;
		if (mxp_net_tx_one(n))
			progress = true;
		budget -= 2; /* also bounds failed/no-credit attempts */
	} while (!n->dead && progress && budget &&
		 ktime_get_ns() - start < MXP_NET_BUDGET_NS);
}

static inline int mxp_net_thread(void *cookie)
{
	struct mxp_net *n = cookie;

	while (!kthread_should_stop()) {
		int seen = atomic_read(&n->kicks);
		unsigned int delay;
		bool dead;

		mutex_lock(n->io_lock);
		mxp_net_pump(n);
		dead = n->dead;
		delay = n->running ? n->poll_us : max(n->poll_us, 2000U);
		mutex_unlock(n->io_lock);
		/* A continuous enqueue/ACK stream can change kicks on every pass.
		 * Explicitly yield even then (including CONFIG_PREEMPT_NONE).
		 */
		cond_resched();
		if (dead) {
			/* Keep task alive until kthread_stop joins it. No further
			 * polling/MMIO and no naturally-exited task pointer race.
			 */
			wait_event_interruptible(n->wait, kthread_should_stop());
		} else {
			/* Never predicate this wait on "TX nonempty": a full peer
			 * ring must sleep too. The pre-pump sequence closes the
			 * enqueue-between-service-and-sleep lost-wakeup window.
			 */
			wait_event_interruptible_hrtimeout(n->wait,
				kthread_should_stop() ||
				atomic_read(&n->kicks) != seen,
				ns_to_ktime((u64)delay * 1000));
		}
	}
	return 0;
}

static inline int mxp_net_open(struct net_device *dev)
{
	struct mxp_net *n = netdev_priv(dev);
	int result = 0;

	mutex_lock(n->io_lock);
	spin_lock_bh(&n->txq.lock);
	if (n->dead) {
		result = -ENODEV;
	} else {
		n->running = true;
		netif_carrier_off(dev);
		netif_stop_queue(dev); /* fresh service supplies the first wake */
	}
	spin_unlock_bh(&n->txq.lock);
	mutex_unlock(n->io_lock);
	mxp_net_kick(n);
	return result;
}

static inline int mxp_net_close(struct net_device *dev)
{
	struct mxp_net *n = netdev_priv(dev);

	netif_tx_disable(dev);
	mutex_lock(n->io_lock);
	spin_lock_bh(&n->txq.lock);
	n->running = false;
	netif_stop_queue(dev);
	netif_carrier_off(dev);
	spin_unlock_bh(&n->txq.lock);
	mxp_net_purge(n);
	mutex_unlock(n->io_lock);
	mxp_net_kick(n);
	return 0; /* administrative DOWN, not a transport reset/quiesce */
}

static inline netdev_tx_t mxp_net_xmit(struct sk_buff *skb, struct net_device *dev)
{
	struct mxp_net *n = netdev_priv(dev);

	spin_lock_bh(&n->txq.lock);
	if (!n->running || n->dead) {
		n->stats.tx_dropped++;
		spin_unlock_bh(&n->txq.lock);
		dev_kfree_skb_any(skb);
		return NETDEV_TX_OK;
	}
	if (n->txq.qlen >= MXP_NET_TX_SLOTS) {
		netif_stop_queue(dev);
		spin_unlock_bh(&n->txq.lock);
		return NETDEV_TX_BUSY; /* untouched, unretained, unfreed */
	}
	MXP_NET_CB(skb)->queued_ns = ktime_get_ns();
	__skb_queue_tail(&n->txq, skb);
	if (n->txq.qlen >= MXP_NET_TX_SLOTS)
		netif_stop_queue(dev);
	spin_unlock_bh(&n->txq.lock);
	mxp_net_kick(n);
	return NETDEV_TX_OK;
}

static inline void mxp_net_stats(struct net_device *dev,
				 struct rtnl_link_stats64 *stats)
{
	struct mxp_net *n = netdev_priv(dev);

	spin_lock_bh(&n->txq.lock);
	*stats = n->stats;
	spin_unlock_bh(&n->txq.lock);
}

static const struct net_device_ops mxp_net_device_ops = {
	.ndo_open = mxp_net_open,
	.ndo_stop = mxp_net_close,
	.ndo_start_xmit = mxp_net_xmit,
	.ndo_get_stats64 = mxp_net_stats,
};

static inline void mxp_net_setup(struct net_device *dev)
{
	dev->netdev_ops = &mxp_net_device_ops;
	dev->type = ARPHRD_NONE;
	dev->flags = IFF_POINTOPOINT | IFF_NOARP | IFF_MULTICAST;
	/* Our BH-safe queue lock is not hard-IRQ safe. Netconsole/netpoll
	 * must not interrupt a pump holding it and recursively call xmit.
	 */
	dev->priv_flags |= IFF_DISABLE_NETPOLL;
	dev->hard_header_len = 0;
	dev->addr_len = 0;
	dev->mtu = MXP_MAX_PAYLOAD;
	dev->min_mtu = 68;
	dev->max_mtu = MXP_MAX_PAYLOAD;
	dev->tx_queue_len = MXP_NET_TX_SLOTS;
	/* No driver scatter/gather, checksum or segmentation offload advertised.
	 * Registration may add generic stack software GSO/GRO features; those
	 * are not hardware GSO types and do not bypass software segmentation.
	 * skb_copy_bits still safely handles a nonlinear SKB from local callers.
	 */
	dev->features = 0;
	dev->hw_features = 0;
	dev->vlan_features = 0;
}

static inline struct mxp_net *
mxp_net_create(struct device *parent, const char *name, struct mutex *io_lock,
	       struct mxp *core, const struct mxp_net_ops *ops, void *cookie,
	       unsigned int poll_us)
{
	struct net_device *dev;
	struct mxp_net *n;
	int result;

	if (poll_us < MXP_NET_POLL_US_MIN || poll_us > MXP_NET_POLL_US_MAX ||
	    !io_lock || !core || !ops || !ops->service || !ops->result)
		return ERR_PTR(-EINVAL);
	BUILD_BUG_ON(sizeof(struct mxp_net_skb_cb) > sizeof(((struct sk_buff *)0)->cb));
	dev = alloc_netdev(sizeof(*n), name, NET_NAME_UNKNOWN, mxp_net_setup);
	if (!dev)
		return ERR_PTR(-ENOMEM);
	n = netdev_priv(dev);
	n->dev = dev;
	n->io_lock = io_lock;
	n->core = core;
	n->ops = ops;
	n->cookie = cookie;
	n->poll_us = poll_us;
	init_waitqueue_head(&n->wait);
	atomic_set(&n->kicks, 0);
	skb_queue_head_init(&n->txq);
	SET_NETDEV_DEV(dev, parent);
	netif_carrier_off(dev);
	result = register_netdev(dev);
	if (result)
		goto free;
	n->task = kthread_run(mxp_net_thread, n, "mxp/%s", dev->name);
	if (IS_ERR(n->task)) {
		result = PTR_ERR(n->task);
		n->task = NULL;
		unregister_netdev(dev);
		goto free;
	}
	return n;
free:
	free_netdev(dev);
	return ERR_PTR(result);
}

/* Parent stop_lock held, parent io_lock NOT held, frontend already fenced.
 * No core call: AER/removal must not access an inaccessible mailbox.
 */
static inline void mxp_net_stop(struct mxp_net *n)
{
	if (!n)
		return;
	mutex_lock(n->io_lock);
	mxp_net_dead(n);
	mutex_unlock(n->io_lock);
	if (n->task) {
		kthread_stop(n->task);
		n->task = NULL;
	}
}

static inline void mxp_net_destroy(struct mxp_net *n)
{
	if (!n)
		return;
	mxp_net_stop(n);
	unregister_netdev(n->dev);
	free_netdev(n->dev);
}

#else /* raw endpoint remains buildable on a host without CONFIG_NET */
static inline struct mxp_net *
mxp_net_create(struct device *parent, const char *name, struct mutex *io_lock,
	       struct mxp *core, const struct mxp_net_ops *ops, void *cookie,
	       unsigned int poll_us)
{
	return ERR_PTR(-EOPNOTSUPP);
}
static inline void mxp_net_stop(struct mxp_net *n) { }
static inline void mxp_net_destroy(struct mxp_net *n) { }
#endif
#endif
