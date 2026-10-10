/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause) */
/* OFFLINE tests of the actual netdev.h, with unchanged real mxpacket core.
 * No test.c inclusion: its struct device conflicts with Linux's device.
 * model.h independently initializes firmware metadata and CRC/record bytes.
 * Kernel/SKB/scheduler behavior is a mock; see the final printed limitations. */
#include "netdev_kernel_shim.h"
#include "transports/mxpacket/netdev.h"
#include "model.h"

struct mailbox;
struct backend { struct mailbox *m; unsigned role; u64 reads, writes, orders, drains; };
struct mailbox {
    u8 page[4096]; struct backend io[2]; struct mxp core[2];
    unsigned mutate_read_off, mutate_write_off, mutate_target;
};
struct fixture {
    struct mailbox m;
    struct mutex lock;
    struct device parent;
    struct mxp_net *n;
    unsigned services, results, ok_results;
    int service_errno, last_result;
    void (*service_hook)(struct fixture *);
};
static unsigned tests;
static const struct mxp_id ids[2] = { {{11,22,33,44}}, {{55,66,77,88}} };
static u64 io_events(const struct fixture *f) {
    u64 total = 0;
    for (unsigned i = 0; i < 2; ++i) total += f->m.io[i].reads + f->m.io[i].writes + f->m.io[i].orders + f->m.io[i].drains;
    return total;
}
static uint32_t read_word(void *cookie, uint32_t off) {
    struct backend *b = cookie; CHECK(off < 4096 && !(off & 3)); ++b->reads;
    if (b->role == 0 && b->m->mutate_read_off && off == b->m->mutate_read_off) { b->m->mutate_read_off = 0; b->m->page[b->m->mutate_target] ^= 1; }
    return model_get(b->m->page + off);
}
static void write_word(void *cookie, uint32_t off, uint32_t word) {
    struct backend *b = cookie; CHECK(off < 4096 && !(off & 3)); ++b->writes; model_put(b->m->page + off, word);
    if (b->role == 0 && b->m->mutate_write_off && off == b->m->mutate_write_off) { b->m->mutate_write_off = 0; b->m->page[b->m->mutate_target] ^= 1; }
}
static void order_words(void *cookie) { ++((struct backend *)cookie)->orders; }
static void drain_words(void *cookie) { ++((struct backend *)cookie)->drains; }
static const struct mxp_ops core_ops = {read_word, write_word, order_words, drain_words};
static int service(void *cookie) {
    struct fixture *f = cookie; int r;
    CHECK(f->lock.held); ++f->services;
    if (f->service_hook) f->service_hook(f);
    if (f->service_errno) return f->service_errno;
    r = mxp_service(&f->m.core[0]);
    if (r == MXP_OK && f->m.core[0].local_state == MXP_STATE_UP && f->m.core[0].peer_state == MXP_STATE_UP) return 0;
    if (r == MXP_NOT_UP || r == MXP_AGAIN) {
        if (f->m.core[0].local_state == MXP_STATE_QUIESCING || f->m.core[0].peer_state == MXP_STATE_QUIESCING) return -ESHUTDOWN;
        return -EAGAIN;
    }
    return -EIO;
}
static void result(void *cookie, int r) {
    struct fixture *f = cookie; CHECK(f->lock.held); ++f->results; f->last_result = r; if (r == MXP_OK) ++f->ok_results;
}
static const struct mxp_net_ops net_ops = {service, result};
static void join(struct fixture *f) {
    memset(f, 0, sizeof(*f)); model_firmware_init(f->m.page);
    for (unsigned i = 0; i < 2; ++i) { f->m.io[i].m = &f->m; f->m.io[i].role = i; CHECK(mxp_attach(&f->m.core[i], &core_ops, &f->m.io[i], i ? MXP_GUEST : MXP_HOST, &ids[i]) == MXP_OK); }
    for (unsigned i = 0; i < 8; ++i) for (unsigned role = 0; role < 2; ++role) CHECK(mxp_service(&f->m.core[role]) != MXP_FAULTED);
    CHECK(mxp_service(&f->m.core[0]) == MXP_OK && mxp_service(&f->m.core[1]) == MXP_OK);
}
static void pump(struct fixture *f) { mutex_lock(&f->lock); mxp_net_pump(f->n); mutex_unlock(&f->lock); }
static int open_dev(struct fixture *f) { int r = f->n->dev->netdev_ops->ndo_open(f->n->dev); if (!r) f->n->dev->opened = true; return r; }
static void close_dev(struct fixture *f) { CHECK(f->n->dev->netdev_ops->ndo_stop(f->n->dev) == 0); f->n->dev->opened = false; }
static void init(struct fixture *f) {
    CHECK(!shim_devs && !shim_tasks && !shim_skbs); shim_clock_step = 0; shim_now = 1000000;
    join(f); f->n = mxp_net_create(&f->parent, "test%d", &f->lock, &f->m.core[0], &net_ops, f, 250);
    CHECK(!IS_ERR(f->n)); CHECK(open_dev(f) == 0); CHECK(f->n->dev->stopped && !f->n->dev->carrier); pump(f);
    CHECK(f->n->dev->carrier && !f->n->dev->stopped);
}
static void finish(struct fixture *f) {
    u64 before = io_events(f); mxp_net_destroy(f->n); f->n = NULL;
    CHECK(io_events(f) == before); CHECK(!shim_skbs && !shim_devs && !shim_tasks && !shim_bh && !f->lock.held); ++tests;
}
static void ip_packet(u8 *p, unsigned len, unsigned version, unsigned tag) {
    CHECK(len >= (version == 4 ? 20U : 40U) && len <= 1500);
    for (unsigned i = 0; i < len; ++i) p[i] = (u8)(i * 37 + tag);
    if (version == 4) { p[0] = 0x45; p[2] = len >> 8; p[3] = len; }
    else { p[0] = 0x60; p[4] = (len - 40) >> 8; p[5] = len - 40; }
    p[len - 1] = tag;
}
static struct sk_buff *packet_skb(const u8 *p, unsigned len, unsigned version, unsigned split) {
    struct sk_buff *s = shim_alloc_skb(len); skb_put(s, len); memcpy(s->data, p, len);
    s->protocol = htons(version == 4 ? ETH_P_IP : ETH_P_IPV6);
    memset(s->cb, 0xa5, sizeof(s->cb));
    if (split && split < len) { s->linear_len = split; s->frag = malloc(len - split); CHECK(s->frag); memcpy(s->frag, p + split, len - split); memset(s->data + split, 0x99, len - split); }
    return s;
}
static netdev_tx_t enqueue(struct fixture *f, struct sk_buff *s) {
    u64 before = io_events(f); unsigned services = f->services, results = f->results, held = f->lock.held;
    netdev_tx_t r = f->n->dev->netdev_ops->ndo_start_xmit(s, f->n->dev);
    CHECK(io_events(f) == before && f->services == services && f->results == results && f->lock.held == held); return r;
}
static void send_peer(struct fixture *f, const u8 *p, unsigned len) { CHECK(mxp_service(&f->m.core[1]) == MXP_OK); CHECK(mxp_send(&f->m.core[1], p, len) == MXP_OK); }
static void recv_peer(struct fixture *f, const u8 *expected, unsigned len) {
    u8 out[1500]; mxp_u32 got = 0; CHECK(mxp_service(&f->m.core[1]) == MXP_OK); CHECK(mxp_recv(&f->m.core[1], out, sizeof(out), &got) == MXP_OK); CHECK(got == len && !memcmp(out, expected, len));
}
static void check_wire(struct fixture *f, const u8 *data, unsigned length, unsigned cursor, uint32_t sequence) {
    u8 actual[1532], expected[1532]; model_record(expected, data, length, sequence, ids[0].word);
    model_ring_load(actual, f->m.page + 512, cursor, model_size(length)); CHECK(!memcmp(actual, expected, model_size(length)));
}
static void test_setup_and_lengths(void) {
    static const unsigned lengths[] = {20,21,23,40,41,63,1499,1500};
    struct fixture f; u8 p[1500]; init(&f);
    struct net_device *d = f.n->dev;
    CHECK(d->parent == &f.parent && d->type == ARPHRD_NONE && d->flags == (IFF_POINTOPOINT | IFF_NOARP | IFF_MULTICAST));
    CHECK(!d->hard_header_len && !d->addr_len && !d->vlan_features && (d->priv_flags & IFF_DISABLE_NETPOLL));
    struct net_device pre_registration = {0}; mxp_net_setup(&pre_registration);
    CHECK(!pre_registration.features && !pre_registration.hw_features && !pre_registration.vlan_features);
    CHECK(pre_registration.priv_flags & IFF_DISABLE_NETPOLL);
    CHECK(d->features & NETIF_F_SOFT_FEATURES); CHECK(d->hw_features & NETIF_F_SOFT_FEATURES_OFF);
    CHECK(!((d->features | d->hw_features | d->vlan_features) & SHIM_TRANSPORT_OFFLOADS));
    CHECK(d->mtu == 1500 && d->min_mtu == 68 && d->max_mtu == 1500 && d->tx_queue_len == 32);
    for (unsigned v = 4; v <= 6; v += 2) for (unsigned i = 0; i < sizeof(lengths)/sizeof(*lengths); ++i) {
        unsigned len = lengths[i], old_head = f.m.core[0].tx_head; uint32_t seq = f.m.core[0].tx_sequence;
        if (v == 6 && len < 40) continue;
        ip_packet(p, len, v, i + 1); CHECK(enqueue(&f, packet_skb(p, len, v, 0)) == NETDEV_TX_OK); pump(&f);
        check_wire(&f, p, len, old_head, seq); recv_peer(&f, p, len);
        unsigned delivered = shim_rx_delivered; send_peer(&f, p, len); pump(&f);
        CHECK(shim_rx_delivered == delivered + 1 && shim_rx_length == len && shim_rx_protocol == htons(v == 4 ? ETH_P_IP : ETH_P_IPV6)); CHECK(!memcmp(shim_rx_bytes, p, len));
    }
    struct rtnl_link_stats64 stats; d->netdev_ops->ndo_get_stats64(d, &stats);
    CHECK(stats.tx_packets == 13 && stats.rx_packets == 13 && !stats.tx_errors && !stats.rx_errors && f.results == 26);
    finish(&f);
}
/* Each malformed IP envelope traverses the real core successfully; IP envelope
 * rejection belongs to the netdev helper, and is NOT a core CRC failure. */
static void test_envelopes(void) {
    struct fixture f; u8 p[100]; init(&f);
    for (unsigned c = 0; c < 12; ++c) {
        unsigned len = 61, version = 4; ip_packet(p, len, version, c);
        switch (c) {
        case 0: len = 0; break;
        case 1: len = 19; break;
        case 2: p[0] = 0x44; break;
        case 3: p[0] = 0x4f; len = 59; p[3] = len; break;
        case 4: p[3] = 60; break;
        case 5: p[3] = 62; break;
        case 6: p[0] = 0x70; break;
        case 7: version = 6; len = 39; p[0] = 0x60; break;
        case 8: version = 6; ip_packet(p, len, version, c); p[5]++; break;
        case 9: version = 6; ip_packet(p, len, version, c); p[4] = p[5] = 0; break;
        case 10: len = 69; ip_packet(p, len, version, c); f.n->dev->mtu = 68; break;
        case 11: break; /* mismatched skb protocol, valid RX */
        }
        struct sk_buff *s = packet_skb(p, len, version, 0); if (c == 11) s->protocol = htons(ETH_P_IPV6);
        u64 drops = f.n->stats.tx_dropped, errors = f.n->stats.tx_errors; uint32_t seq = f.m.core[0].tx_sequence;
        CHECK(enqueue(&f, s) == NETDEV_TX_OK); pump(&f);
        CHECK(f.n->stats.tx_dropped == drops + 1 && f.n->stats.tx_errors == errors + 1 && !f.n->txq.qlen && f.m.core[0].tx_sequence == seq && !f.n->dead);
        if (len && c != 11) {
            unsigned delivered = shim_rx_delivered; u64 rd = f.n->stats.rx_dropped, re = f.n->stats.rx_length_errors;
            send_peer(&f, p, len); pump(&f); CHECK(shim_rx_delivered == delivered && f.n->stats.rx_dropped == rd + 1 && f.n->stats.rx_length_errors == re + 1);
        }
        f.n->dev->mtu = 1500;
    }
    /* IPv4 options and exactly forty-byte IPv6 with zero payload are valid. */
    ip_packet(p, 61, 4, 1); p[0] = 0x46; CHECK(enqueue(&f, packet_skb(p, 61, 4, 0)) == NETDEV_TX_OK); pump(&f); recv_peer(&f, p, 61);
    ip_packet(p, 40, 6, 1); CHECK(enqueue(&f, packet_skb(p, 40, 6, 0)) == NETDEV_TX_OK); pump(&f); recv_peer(&f, p, 40);
    finish(&f);
}
static void test_skb_fallbacks(void) {
    struct fixture f; u8 p[1500]; init(&f); ip_packet(p, 1500, 6, 9);
    struct sk_buff *s = packet_skb(p, 1500, 6, 7); s->ip_summed = CHECKSUM_PARTIAL;
    unsigned checksum = shim_checksum_calls, copies = shim_copy_calls;
    CHECK(enqueue(&f, s) == NETDEV_TX_OK && shim_checksum_calls == checksum && shim_copy_calls == copies);
    unsigned hwoffload = shim_csum_hwoffload_calls, crc32c = shim_crc32c_calls;
    pump(&f); CHECK(shim_csum_hwoffload_calls == hwoffload + 1 && shim_checksum_calls == checksum + 1 && shim_crc32c_calls == crc32c && shim_copy_calls == copies + 1); recv_peer(&f, p, 1500);
    /* SCTP-style CHECKSUM_PARTIAL uses CRC32c, not the Internet checksum. */
    s = packet_skb(p, 1500, 6, 7); s->ip_summed = CHECKSUM_PARTIAL; s->csum_not_inet = true;
    CHECK(enqueue(&f, s) == NETDEV_TX_OK); pump(&f);
    CHECK(shim_csum_hwoffload_calls == hwoffload + 2 && shim_crc32c_calls == crc32c + 1 && shim_checksum_calls == checksum + 1); recv_peer(&f, p, 1500);
    s = packet_skb(p, 1500, 6, 7); s->ip_summed = CHECKSUM_PARTIAL; s->csum_not_inet = true; s->checksum_error = -EINVAL;
    uint32_t failed_sequence = f.m.core[0].tx_sequence;
    CHECK(enqueue(&f, s) == NETDEV_TX_OK); pump(&f);
    CHECK(shim_csum_hwoffload_calls == hwoffload + 3 && shim_crc32c_calls == crc32c + 2 && shim_checksum_calls == checksum + 1 && f.n->stats.tx_errors == 1 && f.n->stats.tx_dropped == 1 && f.m.core[0].tx_sequence == failed_sequence);
    for (unsigned c = 0; c < 5; ++c) {
        s = packet_skb(p, 1500, 6, 7);
        if (c == 0) s->gso = true;
        if (c == 1) { s->ip_summed = CHECKSUM_PARTIAL; s->checksum_error = -EINVAL; }
        if (c == 2) s->copy_error = -EFAULT;
        if (c == 3) { s->len = 1501; } /* rejected before copying */
        if (c == 4) { f.n->dev->mtu = 1499; }
        u64 drops = f.n->stats.tx_dropped; uint32_t seq = f.m.core[0].tx_sequence;
        CHECK(enqueue(&f, s) == NETDEV_TX_OK); pump(&f); CHECK(f.n->stats.tx_dropped == drops + 1 && f.m.core[0].tx_sequence == seq);
    }
    finish(&f);
}
static void block_ring(struct fixture *f, u8 p[1500]) {
    ip_packet(p, 1500, 4, 99); mutex_lock(&f->lock); CHECK(mxp_send(&f->m.core[0], p, 1500) == MXP_OK); mutex_unlock(&f->lock);
}
static void test_backpressure_fifo_rx(void) {
    struct fixture f; u8 full[1500], p[300], incoming[41]; init(&f); block_ring(&f, full);
    for (unsigned i = 0; i < 32; ++i) { ip_packet(p, sizeof(p), 4, i); CHECK(enqueue(&f, packet_skb(p, sizeof(p), 4, 0)) == NETDEV_TX_OK); }
    CHECK(f.n->txq.qlen == 32 && f.n->dev->stopped);
    struct sk_buff *busy = packet_skb(p, sizeof(p), 4, 7), saved = *busy; u8 cb[48]; memcpy(cb, busy->cb, sizeof(cb)); unsigned frees = shim_frees;
    CHECK(enqueue(&f, busy) == NETDEV_TX_BUSY); CHECK(!memcmp(&saved, busy, sizeof(saved)) && !memcmp(cb, busy->cb, sizeof(cb)) && shim_frees == frees); CHECK(!memcmp(busy->data, p, 7) && !memcmp(busy->frag, p + 7, sizeof(p) - 7)); dev_kfree_skb_any(busy);
    struct sk_buff *head = skb_peek(&f.n->txq); uint32_t seq = f.m.core[0].tx_sequence;
    for (unsigned i = 0; i < 3; ++i) pump(&f);
    CHECK(f.n->txq.qlen == 32 && skb_peek(&f.n->txq) == head && f.m.core[0].tx_sequence == seq && f.n->dev->stopped);
    ip_packet(incoming, sizeof(incoming), 6, 77); unsigned rx = shim_rx_delivered;
    send_peer(&f, incoming, sizeof(incoming)); pump(&f); CHECK(shim_rx_delivered == rx + 1 && !memcmp(shim_rx_bytes, incoming, sizeof(incoming)) && f.n->txq.qlen == 32);
    recv_peer(&f, full, sizeof(full)); /* new credit, no new local enqueue */
    unsigned wakes = f.n->dev->wakes; pump(&f); CHECK(f.n->txq.qlen == 28 && !f.n->dev->stopped && f.n->dev->wakes > wakes);
    for (unsigned i = 0; i < 32; ++i) {
        ip_packet(p, sizeof(p), 4, i); recv_peer(&f, p, sizeof(p)); pump(&f);
    }
    CHECK(!f.n->txq.qlen && f.n->stats.tx_packets == 32 && !f.n->stats.tx_errors);
    finish(&f);
}
static void test_expiry_and_transient(void) {
    struct fixture f; u8 full[1500], p[300]; init(&f); block_ring(&f, full); ip_packet(p, sizeof(p), 4, 8);
    for (unsigned i = 0; i < 32; ++i) CHECK(enqueue(&f, packet_skb(p, sizeof(p), 4, 0)) == NETDEV_TX_OK);
    f.service_errno = -EAGAIN; shim_now += MXP_NET_TX_TIMEOUT_NS - 1; pump(&f); CHECK(f.n->txq.qlen == 32);
    ++shim_now; pump(&f); CHECK(!f.n->txq.qlen && f.n->stats.tx_dropped == 32 && f.n->stats.tx_errors == 32 && !f.n->dev->stopped && !f.n->dead);
    f.service_errno = 0; recv_peer(&f, full, sizeof(full)); pump(&f); CHECK(f.n->dev->carrier);
    finish(&f);
}
static void test_rx_drops_and_admin(void) {
    struct fixture f; u8 p[41]; init(&f); ip_packet(p, sizeof(p), 6, 19);
    shim_rx_alloc_fail = 1; unsigned delivered = shim_rx_delivered; send_peer(&f, p, sizeof(p)); pump(&f);
    CHECK(shim_rx_delivered == delivered && f.n->stats.rx_dropped == 1 && !f.n->stats.rx_errors && !f.n->core->rx_used);
    shim_rx_result = NET_RX_DROP; send_peer(&f, p, sizeof(p)); pump(&f);
    CHECK(f.n->stats.rx_dropped == 1 && f.n->dev->rx_dropped == 1 && !f.n->stats.rx_packets && shim_rx_delivered == delivered);
    struct rtnl_link_stats64 helper_stats, combined_stats;
    f.n->dev->netdev_ops->ndo_get_stats64(f.n->dev, &helper_stats);
    CHECK(helper_stats.rx_dropped == 1 && dev_get_stats(f.n->dev, &combined_stats)->rx_dropped == 2);
    shim_rx_result = NET_RX_SUCCESS;
    CHECK(enqueue(&f, packet_skb(p, sizeof(p), 6, 0)) == NETDEV_TX_OK);
    struct mxp snapshot = f.m.core[0]; u8 page[4096]; memcpy(page, f.m.page, sizeof(page)); u64 events = io_events(&f);
    close_dev(&f); CHECK(!memcmp(&snapshot, &f.m.core[0], sizeof(snapshot)) && !memcmp(page, f.m.page, sizeof(page)) && io_events(&f) == events);
    CHECK(!f.n->running && !f.n->txq.qlen && !f.n->dead && f.n->dev->stopped && !f.n->dev->carrier && f.n->stats.tx_dropped == 1);
    CHECK(enqueue(&f, packet_skb(p, sizeof(p), 6, 0)) == NETDEV_TX_OK && !f.n->txq.qlen && f.n->stats.tx_dropped == 2);
    delivered = shim_rx_delivered; send_peer(&f, p, sizeof(p)); pump(&f); CHECK(shim_rx_delivered == delivered && f.n->stats.rx_dropped == 2 && !f.n->core->rx_used);
    snapshot = f.m.core[0]; events = io_events(&f); CHECK(open_dev(&f) == 0); CHECK(!memcmp(&snapshot, &f.m.core[0], sizeof(snapshot)) && io_events(&f) == events);
    CHECK(f.n->dev->stopped && !f.n->dev->carrier); pump(&f); CHECK(f.n->dev->carrier && !f.n->dev->stopped);
    send_peer(&f, p, sizeof(p)); pump(&f); CHECK(f.n->stats.rx_packets == 1 && dev_get_stats(f.n->dev, &combined_stats)->rx_dropped == 3);
    finish(&f);
}
static void test_budget(void) {
    struct fixture f; u8 p[41]; init(&f); ip_packet(p, sizeof(p), 6, 5);
    for (unsigned i = 0; i < 12; ++i) { CHECK(enqueue(&f, packet_skb(p, sizeof(p), 6, 0)) == NETDEV_TX_OK); send_peer(&f, p, sizeof(p)); }
    unsigned results = f.results; pump(&f); CHECK(f.results == results + 8 && f.n->stats.tx_packets == 4 && f.n->stats.rx_packets == 4 && f.n->txq.qlen == 8);
    shim_clock_step = MXP_NET_BUDGET_NS; results = f.results; pump(&f); shim_clock_step = 0;
    CHECK(f.results == results + 2 && f.n->stats.tx_packets == 5 && f.n->stats.rx_packets == 5 && f.n->txq.qlen == 7);
    finish(&f);
}
static void assert_terminal(struct fixture *f) {
    CHECK(f->n->dead && f->n->dev->stopped && !f->n->dev->carrier && !f->n->txq.qlen);
    u64 events = io_events(f); unsigned services = f->services, results = f->results;
    pump(f); CHECK(io_events(f) == events && f->services == services && f->results == results);
    CHECK(open_dev(f) == -ENODEV); CHECK(io_events(f) == events);
    u8 p[21]; ip_packet(p, sizeof(p), 4, 3); u64 dropped = f->n->stats.tx_dropped;
    CHECK(enqueue(f, packet_skb(p, sizeof(p), 4, 0)) == NETDEV_TX_OK && f->n->stats.tx_dropped == dropped + 1);
    unsigned stops = shim_stop_calls; mxp_net_stop(f->n); mxp_net_stop(f->n);
    CHECK(!f->n->task && shim_stop_calls == stops + 1 && io_events(f) == events);
}
static void test_terminal_and_core_faults(void) {
    /* CRC is detected in actual recv after allocation; other header/session
     * corruption may be caught by real core service before allocating. */
    static const unsigned reasons[] = {MXP_FAULT_CRC, MXP_FAULT_METADATA, MXP_FAULT_IDENTITY, MXP_FAULT_SEQUENCE, MXP_FAULT_HEADER, MXP_FAULT_PEER};
    for (unsigned c = 0; c < sizeof(reasons)/sizeof(*reasons); ++c) {
        struct fixture f; u8 p[41], record[76]; init(&f); ip_packet(p, sizeof(p), 6, 6);
        CHECK(enqueue(&f, packet_skb(p, sizeof(p), 6, 0)) == NETDEV_TX_OK); send_peer(&f, p, sizeof(p));
        unsigned delivered = shim_rx_delivered, results = f.results;
        uint32_t tail = model_get(f.m.page + MXP_H_RX_TAIL), sequence = f.m.core[0].rx_sequence;
        model_ring_load(record, f.m.page + 2304, tail, model_size(sizeof(p)));
        switch (c) {
        case 0: record[32] ^= 1; break;
        case 1: f.m.page[32] ^= 1; break; /* firmware generation */
        case 2: record[16] ^= 1; break; /* prior-session record, with valid CRC */
        case 3: record[8] ^= 1; break;
        case 4: record[73] = 1; break; /* nonzero odd-length padding */
        case 5: model_put(f.m.page + MXP_G_STATE, MXP_STATE_FAULT); break;
        }
        if (c == 2 || c == 3 || c == 4) model_put(record + 12, model_crc(record, model_size(sizeof(p)), 1));
        if (c != 1 && c != 5) model_ring_store(f.m.page + 2304, tail, record, model_size(sizeof(p)));
        pump(&f);
        CHECK(f.m.core[0].local_state == MXP_STATE_FAULT && f.m.core[0].diag.fault_reason == reasons[c]);
        CHECK(shim_rx_delivered == delivered && model_get(f.m.page + MXP_H_RX_TAIL) == tail && f.m.core[0].rx_sequence == sequence && f.n->stats.tx_dropped == 1);
        if (c == 0 || c == 4) CHECK(f.results == results + 1 && f.last_result == MXP_FAULTED);
        assert_terminal(&f); finish(&f);
    }
    for (unsigned c = 0; c < 3; ++c) {
        struct fixture f; u8 p[21]; init(&f); ip_packet(p, sizeof(p), 4, 1); CHECK(enqueue(&f, packet_skb(p, sizeof(p), 4, 0)) == NETDEV_TX_OK);
        if (c == 0) { mutex_lock(&f.lock); CHECK(mxp_shutdown(&f.m.core[0]) == MXP_OK); mutex_unlock(&f.lock); f.service_errno = -ESHUTDOWN; }
        if (c == 1) CHECK(mxp_shutdown(&f.m.core[1]) == MXP_OK);
        if (c == 2) f.service_errno = -ENODEV; /* frontend fences inaccessible MMIO */
        u64 before = io_events(&f); pump(&f); if (c != 1) CHECK(io_events(&f) == before);
        assert_terminal(&f); finish(&f);
    }
    /* Stop itself is terminal without quiescing/resetting the real core. */
    struct fixture f; u8 p[21]; init(&f); ip_packet(p, sizeof(p), 4, 1); CHECK(enqueue(&f, packet_skb(p, sizeof(p), 4, 0)) == NETDEV_TX_OK);
    struct mxp snapshot = f.m.core[0]; u64 before = io_events(&f); mxp_net_stop(f.n); CHECK(!memcmp(&snapshot, &f.m.core[0], sizeof(snapshot)) && io_events(&f) == before);
    CHECK(f.n->dead && f.n->stats.tx_dropped == 1 && open_dev(&f) == -ENODEV); mxp_net_stop(f.n); finish(&f);
    mxp_net_stop(NULL); mxp_net_destroy(NULL);
}
/* Faults occurring inside send/recv must use result(), purge the driver-owned
 * head exactly once, and never publish the failed packet/return RX credit. */
static void test_faults_during_actual_io(void) {
    for (unsigned rx = 0; rx < 2; ++rx) for (unsigned identity = 0; identity < 2; ++identity) {
        struct fixture f; u8 p[41]; init(&f); ip_packet(p, sizeof(p), 6, 7);
        CHECK(enqueue(&f, packet_skb(p, sizeof(p), 6, 0)) == NETDEV_TX_OK);
        if (rx) send_peer(&f, p, sizeof(p));
        f.m.mutate_target = identity ? MXP_G_BOOT_ID : MXP_M_FW_ID;
        if (rx) f.m.mutate_read_off = MXP_G2H_BASE + 32;
        else f.m.mutate_write_off = MXP_H2G_BASE + 32;
        unsigned results = f.results, delivered = shim_rx_delivered;
        uint32_t head = model_get(f.m.page + MXP_H_TX_HEAD), tail = model_get(f.m.page + MXP_H_RX_TAIL);
        uint32_t tx_sequence = f.m.core[0].tx_sequence, rx_sequence = f.m.core[0].rx_sequence;
        pump(&f);
        CHECK(f.results == results + 1 && f.last_result == MXP_FAULTED && f.m.core[0].diag.fault_reason == (identity ? MXP_FAULT_IDENTITY : MXP_FAULT_METADATA));
        CHECK(model_get(f.m.page + MXP_H_TX_HEAD) == head && model_get(f.m.page + MXP_H_RX_TAIL) == tail);
        CHECK(f.m.core[0].tx_sequence == tx_sequence && f.m.core[0].rx_sequence == rx_sequence && shim_rx_delivered == delivered);
        CHECK(f.n->stats.tx_dropped == 1 && !f.n->stats.tx_packets && !f.n->stats.rx_packets);
        assert_terminal(&f); finish(&f);
    }
}
static void expect_create_error(struct fixture *f, struct mutex *lock, struct mxp *core, const struct mxp_net_ops *ops, unsigned poll, int error) {
    u64 before = io_events(f); struct mxp_net *n = mxp_net_create(&f->parent, "bad%d", lock, core, ops, f, poll);
    CHECK(IS_ERR(n) && PTR_ERR(n) == error && !shim_devs && !shim_tasks && !shim_skbs && io_events(f) == before);
}
static void test_create_failures(void) {
    struct fixture f; join(&f);
    expect_create_error(&f, &f.lock, &f.m.core[0], &net_ops, 49, -EINVAL);
    expect_create_error(&f, &f.lock, &f.m.core[0], &net_ops, 10001, -EINVAL);
    expect_create_error(&f, NULL, &f.m.core[0], &net_ops, 250, -EINVAL);
    expect_create_error(&f, &f.lock, NULL, &net_ops, 250, -EINVAL);
    expect_create_error(&f, &f.lock, &f.m.core[0], NULL, 250, -EINVAL);
    struct mxp_net_ops invalid = net_ops; invalid.service = NULL; expect_create_error(&f, &f.lock, &f.m.core[0], &invalid, 250, -EINVAL);
    invalid = net_ops; invalid.result = NULL; expect_create_error(&f, &f.lock, &f.m.core[0], &invalid, 250, -EINVAL);
    shim_dev_alloc_fail = true; expect_create_error(&f, &f.lock, &f.m.core[0], &net_ops, 250, -ENOMEM); shim_dev_alloc_fail = false;
    unsigned registered = shim_registers, unregistered = shim_unregisters;
    shim_register_fail = -EEXIST; expect_create_error(&f, &f.lock, &f.m.core[0], &net_ops, 250, -EEXIST); shim_register_fail = 0;
    CHECK(shim_registers == registered && shim_unregisters == unregistered);
    shim_thread_fail = -ENOMEM; expect_create_error(&f, &f.lock, &f.m.core[0], &net_ops, 250, -ENOMEM); shim_thread_fail = 0;
    CHECK(shim_registers == registered + 1 && shim_unregisters == unregistered + 1);
    for (unsigned poll = 50; poll <= 10000; poll += 9950) {
        f.n = mxp_net_create(&f.parent, "ok%d", &f.lock, &f.m.core[0], &net_ops, &f, poll); CHECK(!IS_ERR(f.n) && f.n->poll_us == poll && !f.n->running && !f.n->dead && !f.n->dev->carrier); finish(&f);
    }
}
static struct fixture *schedule_fixture;
static unsigned schedule_injections;
static void inject_wait_enqueue(void) {
    if (schedule_injections++) return;
    struct fixture *f = schedule_fixture; u8 p[21]; ip_packet(p, sizeof(p), 4, 17);
    CHECK(!f->lock.held && !f->n->stats.tx_packets); CHECK(enqueue(f, packet_skb(p, sizeof(p), 4, 0)) == NETDEV_TX_OK);
}
static void inject_service_enqueue(struct fixture *f) {
    if (schedule_injections++) return;
    u8 p[21]; ip_packet(p, sizeof(p), 4, 17); CHECK(enqueue(f, packet_skb(p, sizeof(p), 4, 0)) == NETDEV_TX_OK);
}
static void inject_kick_storm(struct fixture *f) { mxp_net_kick(f->n); }
static void inject_expiry(void) { if (!schedule_injections++) shim_now += MXP_NET_TX_TIMEOUT_NS; }
static void inject_peer_credit(void) {
    if (schedule_injections++) return;
    u8 p[1500]; ip_packet(p, sizeof(p), 4, 99); recv_peer(schedule_fixture, p, sizeof(p));
}
static void controlled_thread(struct fixture *f, unsigned waits, void (*hook)(void)) {
    shim_waits = shim_sleeps = 0; shim_wait_limit = waits; shim_should_stop = false;
    shim_last_delay = 0; schedule_fixture = f; schedule_injections = 0; shim_wait_hook = hook;
    unsigned reschedules = shim_reschedules;
    CHECK(f->n->task->fn == mxp_net_thread && f->n->task->cookie == f->n);
    CHECK(f->n->task->fn(f->n->task->cookie) == 0); CHECK(shim_waits == waits && shim_reschedules == reschedules + waits);
    shim_wait_hook = NULL; shim_should_stop = false; schedule_fixture = NULL;
}
static void test_actual_thread_controlled_scheduler(void) {
    for (unsigned cut = 0; cut < 2; ++cut) {
        struct fixture f; u8 p[21]; init(&f);
        if (cut == 0) f.service_hook = inject_service_enqueue;
        unsigned services = f.services; controlled_thread(&f, 3, cut == 1 ? inject_wait_enqueue : NULL);
        CHECK(f.services == services + 3 && shim_sleeps == 2 && shim_last_delay == 250000 && f.n->stats.tx_packets == 1 && !f.n->txq.qlen);
        ip_packet(p, sizeof(p), 4, 17); recv_peer(&f, p, sizeof(p)); f.service_hook = NULL; finish(&f);
    }
    /* All waits can be bypassed by kick storms: the actual loop must still
     * cond_resched every pass, including CONFIG_PREEMPT_NONE-like scheduling. */
    struct fixture storm; init(&storm); storm.service_hook = inject_kick_storm;
    unsigned storm_services = storm.services; controlled_thread(&storm, 12, NULL);
    CHECK(!shim_sleeps && storm.services == storm_services + 12 && !storm.n->stats.tx_packets);
    storm.service_hook = NULL; finish(&storm);
    /* A queued packet behind a full peer ring must not be the wait predicate. */
    struct fixture f; u8 full[1500], p[300]; init(&f); block_ring(&f, full); ip_packet(p, sizeof(p), 4, 10);
    CHECK(enqueue(&f, packet_skb(p, sizeof(p), 4, 0)) == NETDEV_TX_OK); unsigned services = f.services;
    controlled_thread(&f, 4, NULL); CHECK(f.services == services + 4 && shim_sleeps == 4 && f.n->txq.qlen == 1 && !f.n->stats.tx_packets);
    controlled_thread(&f, 3, inject_expiry); CHECK(shim_sleeps == 3 && !f.n->txq.qlen && f.n->stats.tx_dropped == 1 && f.n->stats.tx_errors == 1); finish(&f);
    init(&f); block_ring(&f, full); CHECK(enqueue(&f, packet_skb(p, sizeof(p), 4, 0)) == NETDEV_TX_OK);
    controlled_thread(&f, 3, inject_peer_credit); CHECK(shim_sleeps == 3 && !f.n->txq.qlen && f.n->stats.tx_packets == 1); recv_peer(&f, p, sizeof(p)); finish(&f);
    init(&f); close_dev(&f); f.n->poll_us = 50; controlled_thread(&f, 2, NULL); CHECK(shim_sleeps == 2 && shim_last_delay == 2000000); finish(&f);
    init(&f); f.n->poll_us = 10000; controlled_thread(&f, 2, NULL); CHECK(shim_last_delay == 10000000); finish(&f);
    init(&f); f.service_errno = -ENODEV; services = f.services; u64 events = io_events(&f);
    controlled_thread(&f, 3, NULL); CHECK(f.n->dead && f.services == services + 1 && io_events(&f) == events && shim_sleeps == 3 && !shim_last_delay); finish(&f);
}
int main(void) {
    model_init_crc();
    test_setup_and_lengths(); test_envelopes(); test_skb_fallbacks(); test_backpressure_fifo_rx();
    test_expiry_and_transient(); test_rx_drops_and_admin(); test_budget(); test_terminal_and_core_faults();
    test_faults_during_actual_io(); test_create_failures(); test_actual_thread_controlled_scheduler();
    CHECK(shim_registers == shim_unregisters && !shim_skbs && !shim_tasks && !shim_devs);
    printf("PASS: %u fixture groups, actual netdev.h + unchanged core.h; native IP/FIFO/fault/lifecycle/budget/thread coverage\n", tests);
    puts("MOCK-ONLY GAPS: deterministic scheduler cuts, not parallel Linux/kthread/RTNL/BH races or real task joins; skb_csum_hwoffload_help Internet/SCTP success/error branching mocked, not checksum mathematics; linear+one-fragment copy model, not Linux fragment ownership; immediate word-memory backend does not prove PCIe/NoC ordering, MMIO safety or hardware atomicity. No hardware/SSH/deployment.");
    return 0;
}
