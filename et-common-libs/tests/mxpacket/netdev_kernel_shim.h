/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause) */
#ifndef MXP_NETDEV_KERNEL_SHIM_H
#define MXP_NETDEV_KERNEL_SHIM_H
/* Deterministic, single-threaded Linux API model. The production pump/thread
 * run unchanged; waits expose controlled scheduling cuts, not pthread races. */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <arpa/inet.h>
#ifndef CONFIG_NET
#define CONFIG_NET 1
#endif
#define IS_ENABLED(x) (x)
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); abort(); } } while (0)
typedef uint8_t u8;
typedef uint64_t u64;
typedef uint16_t __be16;
typedef u64 netdev_features_t;
#define ERR_PTR(e) ((void *)(intptr_t)(e))
#define PTR_ERR(p) ((int)(intptr_t)(p))
#define IS_ERR(p) ((uintptr_t)(p) >= (uintptr_t)-4095)
#define READ_ONCE(x) (x)
#define BUILD_BUG_ON(x) _Static_assert(!(x), "BUILD_BUG_ON")
#define max(a,b) ((a) > (b) ? (a) : (b))
struct device { int unused; };
struct mutex { unsigned held; };
static void mutex_lock(struct mutex *m) { CHECK(!m->held); m->held = 1; }
static void mutex_unlock(struct mutex *m) { CHECK(m->held); m->held = 0; }
typedef struct { unsigned held; } spinlock_t;
static void spin_lock_bh(spinlock_t *l) { CHECK(!l->held); l->held = 1; }
static void spin_unlock_bh(spinlock_t *l) { CHECK(l->held); l->held = 0; }
typedef struct { int value; } atomic_t;
static void atomic_set(atomic_t *a, int v) { a->value = v; }
static int atomic_read(atomic_t *a) { return a->value; }
static void atomic_inc(atomic_t *a) { ++a->value; }
static u64 shim_now = 1000000, shim_clock_step;
static u64 ktime_get_ns(void) { u64 t = shim_now; shim_now += shim_clock_step; return t; }
#define ns_to_ktime(x) (x)
typedef struct { unsigned wakes; } wait_queue_head_t;
static void init_waitqueue_head(wait_queue_head_t *w) { w->wakes = 0; }
static void wake_up_interruptible(wait_queue_head_t *w) { ++w->wakes; }
static unsigned shim_waits, shim_sleeps, shim_wait_limit;
static bool shim_should_stop;
static unsigned shim_reschedules;
static void cond_resched(void) { ++shim_reschedules; }
static u64 shim_last_delay;
static void (*shim_wait_hook)(void);
static bool kthread_should_stop(void) { return shim_should_stop; }
static void shim_before_wait(void) { if (shim_wait_hook) shim_wait_hook(); }
static void shim_after_wait(bool ready, u64 delay) {
    ++shim_waits; shim_last_delay = delay;
    if (!ready) { ++shim_sleeps; shim_now += delay; }
    if (shim_waits >= shim_wait_limit) shim_should_stop = true;
}
#define wait_event_interruptible_hrtimeout(w, cond, delay) \
    do { (void)(w); shim_before_wait(); bool ready_ = !!(cond); shim_after_wait(ready_, delay); } while (0)
#define wait_event_interruptible(w, cond) wait_event_interruptible_hrtimeout(w, cond, 0)
struct task_struct { int (*fn)(void *); void *cookie; };
static unsigned shim_tasks, shim_stop_calls;
static int shim_thread_fail;
static struct task_struct *kthread_run(int (*fn)(void *), void *cookie, const char *fmt, ...) {
    struct task_struct *t; (void)fmt;
    if (shim_thread_fail) return ERR_PTR(shim_thread_fail);
    t = calloc(1, sizeof(*t)); CHECK(t); t->fn = fn; t->cookie = cookie; ++shim_tasks; return t;
}
static void kthread_stop(struct task_struct *t) { CHECK(t); ++shim_stop_calls; --shim_tasks; free(t); }
#define ETH_P_IP 0x0800
#define ETH_P_IPV6 0x86dd
#define ARPHRD_NONE 0xfffe
#define IFF_POINTOPOINT 0x10
#define IFF_NOARP 0x80
#define IFF_MULTICAST 0x1000
#define IFF_DISABLE_NETPOLL (1U << 7)
/* Symbolic mock masks, not Linux ABI bit positions. Model stack-added generic
 * software features separately from transport hardware/segmentation types. */
#define NETIF_F_GSO (1ULL << 0)
#define NETIF_F_GRO (1ULL << 1)
#define NETIF_F_GRO_FRAGLIST (1ULL << 2)
#define NETIF_F_GRO_UDP_FWD (1ULL << 3)
#define NETIF_F_NOCACHE_COPY (1ULL << 4)
#define NETIF_F_SOFT_FEATURES (NETIF_F_GSO | NETIF_F_GRO)
#define NETIF_F_SOFT_FEATURES_OFF (NETIF_F_GRO_FRAGLIST | NETIF_F_GRO_UDP_FWD)
#define NETIF_F_SG (1ULL << 8)
#define NETIF_F_HW_CSUM (1ULL << 9)
#define NETIF_F_IP_CSUM (1ULL << 10)
#define NETIF_F_IPV6_CSUM (1ULL << 11)
#define NETIF_F_SCTP_CRC (1ULL << 12)
#define NETIF_F_TSO (1ULL << 13)
#define NETIF_F_TSO6 (1ULL << 14)
#define NETIF_F_GSO_UDP_L4 (1ULL << 15)
#define SHIM_TRANSPORT_OFFLOADS (NETIF_F_SG | NETIF_F_HW_CSUM | NETIF_F_IP_CSUM | NETIF_F_IPV6_CSUM | NETIF_F_SCTP_CRC | NETIF_F_TSO | NETIF_F_TSO6 | NETIF_F_GSO_UDP_L4)
#define PACKET_HOST 0
#define CHECKSUM_NONE 0
#define CHECKSUM_PARTIAL 3
#define NET_RX_SUCCESS 0
#define NET_RX_DROP 1
#define NET_NAME_UNKNOWN 0
typedef int netdev_tx_t;
#define NETDEV_TX_OK 0
#define NETDEV_TX_BUSY 1
struct net_device;
struct sk_buff {
    struct sk_buff *next;
    u8 *data, *frag;
    unsigned len, capacity, linear_len;
    _Alignas(8) u8 cb[48];
    struct net_device *dev;
    __be16 protocol;
    int pkt_type, ip_summed;
    bool gso, network_reset, csum_not_inet;
    int copy_error, checksum_error;
};
struct sk_buff_head { struct sk_buff *head, *tail; unsigned qlen; spinlock_t lock; };
static unsigned shim_skbs, shim_frees, shim_checksum_calls, shim_copy_calls;
static unsigned shim_csum_hwoffload_calls, shim_crc32c_calls;
static unsigned shim_rx_alloc_fail, shim_rx_delivered, shim_bh;
static int shim_rx_result;
static u8 shim_rx_bytes[1500];
static unsigned shim_rx_length;
static __be16 shim_rx_protocol;
static struct sk_buff *shim_alloc_skb(unsigned bytes) {
    struct sk_buff *s = calloc(1, sizeof(*s)); CHECK(s);
    s->data = malloc(bytes ? bytes : 1); CHECK(s->data); s->capacity = bytes;
    ++shim_skbs; return s;
}
static struct sk_buff *netdev_alloc_skb(struct net_device *d, unsigned bytes) {
    (void)d; if (shim_rx_alloc_fail) { --shim_rx_alloc_fail; return NULL; } return shim_alloc_skb(bytes);
}
static u8 *skb_put(struct sk_buff *s, unsigned bytes) { CHECK(s->len + bytes <= s->capacity); u8 *p = s->data + s->len; s->len += bytes; s->linear_len = s->len; return p; }
static void skb_trim(struct sk_buff *s, unsigned bytes) { CHECK(bytes <= s->len); s->len = s->linear_len = bytes; }
static void skb_reset_network_header(struct sk_buff *s) { s->network_reset = true; }
static bool skb_is_gso(struct sk_buff *s) { return s->gso; }
static int skb_checksum_help(struct sk_buff *s) { ++shim_checksum_calls; if (s->checksum_error) return s->checksum_error; s->ip_summed = CHECKSUM_NONE; return 0; }
static int skb_crc32c_csum_help(struct sk_buff *s) { ++shim_crc32c_calls; if (s->checksum_error) return s->checksum_error; s->ip_summed = CHECKSUM_NONE; return 0; }
static int skb_csum_hwoffload_help(struct sk_buff *s, const netdev_features_t features) {
    CHECK(features == 0 && s->ip_summed == CHECKSUM_PARTIAL); ++shim_csum_hwoffload_calls;
    /* Branching model only, intentionally no checksum/CRC mathematics. */
    return s->csum_not_inet ? skb_crc32c_csum_help(s) : skb_checksum_help(s);
}
static int skb_copy_bits(struct sk_buff *s, unsigned off, void *dst, unsigned bytes) {
    ++shim_copy_calls; CHECK(off == 0 && bytes <= s->len);
    if (s->copy_error) return s->copy_error;
    memcpy(dst, s->data, s->linear_len);
    if (bytes > s->linear_len) memcpy((u8 *)dst + s->linear_len, s->frag, bytes - s->linear_len);
    return 0;
}
static void dev_kfree_skb_any(struct sk_buff *s) { if (!s) return; CHECK(shim_skbs); --shim_skbs; ++shim_frees; free(s->data); free(s->frag); free(s); }
static void skb_queue_head_init(struct sk_buff_head *q) { memset(q, 0, sizeof(*q)); }
static void __skb_queue_tail(struct sk_buff_head *q, struct sk_buff *s) { CHECK(q->lock.held); s->next = NULL; if (q->tail) q->tail->next = s; else q->head = s; q->tail = s; ++q->qlen; }
static struct sk_buff *skb_peek(struct sk_buff_head *q) { return q->head; }
static struct sk_buff *__skb_dequeue(struct sk_buff_head *q) { struct sk_buff *s = q->head; CHECK(q->lock.held); if (s) { q->head = s->next; if (!q->head) q->tail = NULL; --q->qlen; s->next = NULL; } return s; }
static void local_bh_disable(void) { ++shim_bh; }
static void local_bh_enable(void) { CHECK(shim_bh); --shim_bh; }
struct rtnl_link_stats64 { u64 tx_packets, tx_bytes, tx_dropped, tx_errors, rx_packets, rx_bytes, rx_dropped, rx_errors, rx_length_errors; };
struct net_device_ops {
    int (*ndo_open)(struct net_device *);
    int (*ndo_stop)(struct net_device *);
    netdev_tx_t (*ndo_start_xmit)(struct sk_buff *, struct net_device *);
    void (*ndo_get_stats64)(struct net_device *, struct rtnl_link_stats64 *);
};
struct net_device {
    const struct net_device_ops *netdev_ops;
    unsigned type, flags, priv_flags, hard_header_len, addr_len, mtu, min_mtu, max_mtu, tx_queue_len;
    u64 features, hw_features, vlan_features, rx_dropped;
    bool carrier, stopped, registered, opened;
    unsigned wakes;
    char name[32];
    struct device *parent;
    void *priv;
};
static int netif_rx(struct sk_buff *s) {
    CHECK(shim_bh && s->network_reset && s->ip_summed == CHECKSUM_NONE && s->pkt_type == PACKET_HOST && s->dev);
    CHECK(s->len <= sizeof(shim_rx_bytes)); memcpy(shim_rx_bytes, s->data, s->len);
    shim_rx_length = s->len; shim_rx_protocol = s->protocol;
    if (shim_rx_result == NET_RX_SUCCESS) ++shim_rx_delivered;
    else { CHECK(shim_rx_result == NET_RX_DROP); ++s->dev->rx_dropped; }
    dev_kfree_skb_any(s); return shim_rx_result;
}
static struct rtnl_link_stats64 *dev_get_stats(struct net_device *d, struct rtnl_link_stats64 *stats) {
    memset(stats, 0, sizeof(*stats)); d->netdev_ops->ndo_get_stats64(d, stats);
    stats->rx_dropped += d->rx_dropped; return stats;
}
static unsigned shim_devs, shim_registers, shim_unregisters;
static bool shim_dev_alloc_fail;
static int shim_register_fail;
static void *netdev_priv(struct net_device *d) { return d->priv; }
static struct net_device *alloc_netdev(size_t bytes, const char *name, int kind, void (*setup)(struct net_device *)) {
    struct net_device *d; (void)kind; if (shim_dev_alloc_fail) return NULL;
    d = calloc(1, sizeof(*d)); CHECK(d); d->priv = calloc(1, bytes); CHECK(d->priv);
    snprintf(d->name, sizeof(d->name), "%s", name); ++shim_devs; setup(d); return d;
}
#define SET_NETDEV_DEV(d,p) ((d)->parent = (p))
static int register_netdev(struct net_device *d) {
    if (shim_register_fail) return shim_register_fail;
    CHECK(!d->registered);
    /* Model the generic registration additions (Linux 5.15 dev.c), rather than
     * incorrectly demanding feature words remain zero after registration. */
    d->features |= NETIF_F_SOFT_FEATURES;
    d->hw_features |= NETIF_F_SOFT_FEATURES | NETIF_F_SOFT_FEATURES_OFF | NETIF_F_NOCACHE_COPY;
    d->registered = true; ++shim_registers; return 0;
}
static void unregister_netdev(struct net_device *d) { CHECK(d->registered); d->registered = false; ++shim_unregisters; /* Match the synchronous callback on an administratively UP device. */ if (d->opened) { d->opened = false; CHECK(d->netdev_ops->ndo_stop(d) == 0); } }
static void free_netdev(struct net_device *d) { CHECK(!d->registered); --shim_devs; free(d->priv); free(d); }
static void netif_carrier_off(struct net_device *d) { d->carrier = false; }
static void netif_carrier_on(struct net_device *d) { d->carrier = true; }
static bool netif_carrier_ok(struct net_device *d) { return d->carrier; }
static void netif_stop_queue(struct net_device *d) { d->stopped = true; }
static void netif_tx_disable(struct net_device *d) { d->stopped = true; }
static void netif_wake_queue(struct net_device *d) { d->stopped = false; ++d->wakes; }
#endif
