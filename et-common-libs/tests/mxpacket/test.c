/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause) */
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <inttypes.h>
#include "transports/mxpacket/core.h"
#include "transports/mxpacket/discovery.h"
#include "transports/mxpacket/uapi.h"
#include "model.h"

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); abort(); \
} } while (0)
struct pending { unsigned off; uint32_t word; };
struct device;
struct backend {
    struct device *dev;
    unsigned role, n;
    uint64_t reads, writes, orders, drains;
    unsigned last_event;
    struct pending pending[1024];
};
struct device {
    uint8_t page[4096];
    struct backend io[2];
    struct mxp ctx[2];
    unsigned observe, in_hook, flip_on_data_write, flip_on_data_read;
    unsigned race_off, race_reads, advance_on_head;
    unsigned step_active, step_at, step_count, step_fired, step_owner, step_send;
    unsigned first_sent[2];
    uint8_t *copy_dest;
    const uint8_t *copy_expected;
    unsigned copy_len, copy_role;
};
static const struct mxp_id host_id = {{0xdecafbad,0x01234567,0x89abcdef,0xfedcba98}};
static const struct mxp_id guest_id = {{0x11223344,0x55667788,0x99aabbcc,0xddeeff00}};

/* Deterministically schedule one complete peer progress step at every source
 * I/O boundary, including each word becoming visible during a drain. */
static void handshake_payload(uint8_t data[17], unsigned role)
{
    unsigned i;
    for (i = 0; i < 17; ++i) data[i] = (uint8_t)(role * 53 + i * 17 + 11);
}
static void peer_step(struct device *d, unsigned source)
{
    unsigned peer = 1-source;
    int result;
    uint8_t data[17];
    if (!d->step_active || d->in_hook || source != d->step_owner) return;
    if (d->step_count++ != d->step_at || d->step_fired) return;
    d->step_fired = 1;
    CHECK(d->ctx[peer].attached);
    d->in_hook = 1;
    result = mxp_service(&d->ctx[peer]);
    CHECK(result == MXP_OK || result == MXP_NOT_UP || result == MXP_AGAIN);
    if (result == MXP_OK && d->step_send && !d->first_sent[peer]) {
        handshake_payload(data, peer);
        CHECK(mxp_send(&d->ctx[peer], data, 17) == MXP_OK);
        d->first_sent[peer] = 1;
    }
    d->in_hook = 0;
}
static uint32_t dev_read(void *cookie, uint32_t off)
{
    struct backend *b = cookie;
    struct device *d = b->dev;
    CHECK(off < 4096 && !(off % 4));
    peer_step(d, b->role);
    ++b->reads; b->last_event = 1;
    if (d->flip_on_data_read && off >= 512) {
        d->flip_on_data_read = 0;
        d->page[32] ^= 1;
    }
    if (d->advance_on_head && off == 0xe4) {
        uint8_t packet = 42;
        d->advance_on_head = 0;
        CHECK(mxp_service(&d->ctx[1]) == MXP_OK);
        CHECK(mxp_send(&d->ctx[1], &packet, 1) == MXP_OK);
    }
    if (d->race_off && off == d->race_off && ++d->race_reads == 2)
        model_put(d->page + off, 4);
    return model_get(d->page + off);
}
static void validate_head(struct device *d, unsigned role, uint32_t new_head)
{
    uint8_t record[1532];
    unsigned hoff = role ? 0xe4 : 0xa4, toff = role ? 0xa8 : 0xe8;
    unsigned base = role ? 2304 : 512, old = model_get(d->page + hoff);
    unsigned len, bytes, free;
    model_ring_load(record, d->page + base, old, 32);
    CHECK(memcmp(record, "MXR1", 4) == 0);
    len = record[4] + 256 * record[5];
    CHECK(len >= 1 && len <= 1500 && record[6] == 1 && record[7] == 1);
    bytes = model_size(len);
    free = 1788 - ((old + 1792 - model_get(d->page + toff)) % 1792);
    CHECK(bytes <= free && new_head == (old + bytes) % 1792);
    model_ring_load(record, d->page + base, old, bytes);
    CHECK(model_get(record + 12) == model_crc(record, bytes, 1));
    CHECK(memcmp(record + 16, d->page + 0x84, 16) == 0);
    while (32 + len < bytes) CHECK(record[32 + len++] == 0);
}
static void dev_write(void *cookie, uint32_t off, uint32_t word)
{
    struct backend *b = cookie;
    struct device *d = b->dev;
    unsigned state = b->role ? 0xc0 : 0x80;
    unsigned head = b->role ? 0xe4 : 0xa4, tail = b->role ? 0xe8 : 0xa8;
    peer_step(d, b->role);
    CHECK(off < 4096 && !(off % 4));
    CHECK(b->role ? ((off >= 0xc0 && off < 0xf0) || off >= 2304) :
        (off == 0x44 || (off >= 0x80 && off < 0xb0) || (off >= 512 && off < 2304)));
    if (off == state || off == head || off == tail) {
        /* Publication must be issued AFTER completion, not in the same batch. */
        CHECK(b->n == 0);
        if (off == head) validate_head(d, b->role, word);
        if (off == tail) {
            CHECK(b->last_event == 3); /* full order immediately before credit */
            if (d->copy_dest && d->copy_role == b->role)
                CHECK(memcmp(d->copy_dest, d->copy_expected, d->copy_len) == 0);
        }
        if (off == state && word != 4 && word != 5) {
            if (b->role && word >= 2) {
                CHECK(memcmp(d->page + 0xc4, "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 16));
                CHECK(memcmp(d->page + 0xd4, d->page + 0x84, 16) == 0);
            }
            if (!b->role && word == 3)
                CHECK(memcmp(d->page + 0x94, d->page + 0xc4, 16) == 0);
        }
    }
    CHECK(b->n < 1024);
    b->pending[b->n].off = off; b->pending[b->n++].word = word;
    ++b->writes; b->last_event = 2;
}
static void dev_order(void *cookie)
{
    struct backend *b = cookie;
    ++b->orders; b->last_event = 3;
    peer_step(b->dev, b->role);
}
static void dev_drain(void *cookie)
{
    struct backend *b = cookie;
    struct device *d = b->dev;
    ++b->drains;
    peer_step(d, b->role);
    /* Adversarial ordering inside a batch: all writes remain invisible until
     * drain, then become visible in REVERSE issue order, word by word. */
    while (b->n) {
        struct pending w = b->pending[--b->n];
        model_put(d->page + w.off, w.word);
        peer_step(d, b->role);
        if (d->flip_on_data_write && w.off >= 512) {
            d->flip_on_data_write = 0; d->page[32] ^= 1;
        }
        if (d->observe && !d->in_hook && d->ctx[1 - b->role].attached) {
            int result;
            d->in_hook = 1;
            result = mxp_service(&d->ctx[1 - b->role]);
            CHECK(result != MXP_FAULTED);
            d->in_hook = 0;
        }
    }
    b->last_event = 4;
}
static const struct mxp_ops ops = {dev_read, dev_write, dev_order, dev_drain};
static void dev_init(struct device *d)
{
    unsigned i;
    memset(d, 0, sizeof(*d)); model_firmware_init(d->page);
    for (i = 0; i < 2; ++i) { d->io[i].dev = d; d->io[i].role = i; }
}
static void join(struct device *d, unsigned guest_first, unsigned observe)
{
    unsigned i;
    dev_init(d);
    if (guest_first) CHECK(mxp_attach(&d->ctx[1], &ops, &d->io[1], MXP_GUEST, &guest_id) == MXP_OK);
    CHECK(mxp_attach(&d->ctx[0], &ops, &d->io[0], MXP_HOST, &host_id) == MXP_OK);
    if (!guest_first) CHECK(mxp_attach(&d->ctx[1], &ops, &d->io[1], MXP_GUEST, &guest_id) == MXP_OK);
    d->observe = observe;
    for (i = 0; i < 8; ++i) {
        CHECK(mxp_service(&d->ctx[1]) != MXP_FAULTED);
        CHECK(mxp_service(&d->ctx[0]) != MXP_FAULTED);
    }
    CHECK(d->ctx[0].local_state == 3 && d->ctx[1].local_state == 3);
    CHECK(mxp_service(&d->ctx[0]) == MXP_OK && mxp_service(&d->ctx[1]) == MXP_OK);
    CHECK(!d->io[0].n && !d->io[1].n);
}
/* Test-only cursor injection AFTER a real handshake, for exhaustive positions.
 * Neither firmware nor production attach accepts nonzero initial indexes. */
static void set_empty_cursor(struct device *d, unsigned role, unsigned cursor, uint32_t seq)
{
    struct mxp *s = &d->ctx[role], *r = &d->ctx[1 - role];
    s->tx_head = s->peer_tail = r->rx_tail = r->peer_head = cursor;
    s->tx_free = 1788; r->rx_used = 0;
    s->tx_sequence = r->rx_sequence = seq;
    model_put(d->page + (role ? 0xe4 : 0xa4), cursor);
    model_put(d->page + (role ? 0xa8 : 0xe8), cursor);
}
static void payload_fill(uint8_t *dst, unsigned len, unsigned seed)
{
    unsigned i;
    for (i = 0; i < len; ++i) dst[i] = (uint8_t)(seed + i * 37 + (i / 13) * 11);
}

static void test_exhaustive(void)
{
    static struct device d;
    uint8_t payload[1500], out[1500], record[1532], ring[1792];
    uint64_t cases = 0;
    unsigned role, start, len, got, tail;
    join(&d, 1, 0);
    for (role = 0; role < 2; ++role) {
        for (len = 1; len <= 1500; ++len) {
            for (start = 0; start < 1792; start += 4) {
                struct mxp *s = &d.ctx[role], *r = &d.ctx[1-role];
                unsigned base = role ? 2304 : 512;
                uint32_t seq = UINT32_MAX - (len + start);
                set_empty_cursor(&d, role, start, seq);
                payload_fill(payload, len, len + start + role);
                memset(d.page + base, 0xa5, 1792); memset(ring, 0xa5, sizeof(ring));
                model_record(record, payload, len, seq, host_id.word);
                model_ring_store(ring, start, record, model_size(len));
                CHECK(mxp_send(s, payload, len) == MXP_OK);
                CHECK(memcmp(ring, d.page + base, 1792) == 0);
                CHECK(model_get(d.page + (role ? 0xe4 : 0xa4)) == (start + model_size(len)) % 1792);
                memset(out, 0x5a, sizeof(out)); tail = r->rx_tail;
                CHECK(mxp_recv(r, out, len - 1, &got) == MXP_SHORT);
                CHECK(got == len && r->rx_tail == tail && r->rx_sequence == seq && out[0] == 0x5a);
                d.copy_dest = out; d.copy_expected = payload; d.copy_len = len; d.copy_role = 1-role;
                CHECK(mxp_recv(r, out, sizeof(out), &got) == MXP_OK);
                d.copy_dest = NULL;
                CHECK(got == len && memcmp(out, payload, len) == 0);
                CHECK(r->rx_sequence == seq + 1 && s->tx_sequence == seq + 1);
                CHECK(mxp_service(s) == MXP_OK && s->tx_free == 1788);
                CHECK(mxp_service(r) == MXP_OK && r->rx_used == 0);
                ++cases;
            }
        }
    }
    printf("exhaustive: %" PRIu64 " cases (448 starts x1500 lengths x2 directions)\n", cases);
}

struct fifo_item { unsigned len; uint8_t data[1500]; };
struct fifo {
    struct fifo_item item[64];
    unsigned first, count, used, head, tail;
    uint32_t sequence;
    uint8_t ring[1792];
};
static uint32_t random_state = 0x12345678;
static unsigned rnd(void)
{
    random_state ^= random_state << 13; random_state ^= random_state >> 17;
    random_state ^= random_state << 5; return random_state;
}
static void test_model_pressure(void)
{
    static struct device d;
    static struct fifo f[2];
    uint8_t payload[1500], out[1500], record[1532];
    unsigned i, role, len, bytes, got;
    join(&d, 0, 1); memset(f, 0, sizeof(f));
    for (i = 0; i < 60000; ++i) {
        struct fifo *q;
        role = rnd() % 2; q = &f[role];
        if ((rnd() % 3) != 0) {
            struct mxp *s = &d.ctx[role];
            len = rnd() % 1500 + 1; bytes = model_size(len);
            payload_fill(payload, len, i);
            if (q->used + bytes > 1788) CHECK(mxp_send(s, payload, len) == MXP_AGAIN);
            else {
                struct fifo_item *item = &q->item[(q->first + q->count) % 64];
                CHECK(q->count < 64);
                model_record(record, payload, len, q->sequence, host_id.word);
                model_ring_store(q->ring, q->head, record, bytes);
                CHECK(mxp_send(s, payload, len) == MXP_OK);
                CHECK(memcmp(q->ring, d.page + (role ? 2304 : 512), 1792) == 0);
                item->len = len; memcpy(item->data, payload, len);
                ++q->count; q->used += bytes; q->head = (q->head + bytes) % 1792;
                ++q->sequence;
            }
        } else {
            struct mxp *r = &d.ctx[1-role];
            if (!q->count) CHECK(mxp_recv(r, out, 1500, &got) == MXP_AGAIN && got == 0);
            else {
                struct fifo_item *item = &q->item[q->first];
                if (rnd() % 4 == 0) {
                    CHECK(mxp_recv(r, NULL, 0, &got) == MXP_SHORT && got == item->len);
                } else {
                    d.copy_dest = out; d.copy_expected = item->data;
                    d.copy_len = item->len; d.copy_role = 1-role;
                    CHECK(mxp_recv(r, out, 1500, &got) == MXP_OK);
                    d.copy_dest = NULL;
                    CHECK(got == item->len && memcmp(out, item->data, got) == 0);
                    bytes = model_size(got); q->used -= bytes;
                    q->tail = (q->tail + bytes) % 1792;
                    q->first = (q->first + 1) % 64; --q->count;
                }
            }
        }
        CHECK(model_get(d.page + (role ? 0xe4 : 0xa4)) == q->head);
        CHECK(model_get(d.page + (role ? 0xa8 : 0xe8)) == q->tail);
        CHECK(!d.io[0].n && !d.io[1].n);
    }
    puts("independent FIFO/delayed-write bidirectional pressure: 60000 operations");
}
static void expect_rx_fault(struct device *d, unsigned role)
{
    uint8_t out[1500]; unsigned len = 99, tail = d->ctx[role].rx_tail;
    unsigned i, tail_off = role ? 0xe8 : 0xa8;
    uint32_t sequence = d->ctx[role].rx_sequence;
    uint32_t shared_tail = model_get(d->page + tail_off);
    memset(out, 0x5a, sizeof(out));
    CHECK(mxp_recv(&d->ctx[role], out, sizeof(out), &len) == MXP_FAULTED);
    CHECK(len == 0 && out[0] == 0x5a && d->ctx[role].rx_tail == tail);
    for (i = 0; i < sizeof(out); ++i) CHECK(out[i] == 0x5a);
    CHECK(d->ctx[role].rx_sequence == sequence);
    CHECK(model_get(d->page + tail_off) == shared_tail);
    CHECK(mxp_readiness(&d->ctx[role], 1) == (MXP_READY_ERROR | MXP_READY_HUP));
    CHECK(d->ctx[role].diag.faults == 1);
}
static void test_corruption(void)
{
    static struct device d;
    uint8_t payload[1500], record[1532];
    unsigned role, i, bit, len, head_off, base, start;
    payload_fill(payload, 1500, 45);
    for (role = 0; role < 2; ++role) {
        base = role ? 2304 : 512; head_off = role ? 0xe4 : 0xa4;
        for (start = 0; start <= 1788; start += 1788) {
            /* Every bit, including the stored CRC and all three pad bytes,
             * in both directions with contiguous and wrapped headers. */
            for (i = 0; i < model_size(17); ++i)
                for (bit = 0; bit < 8; ++bit) {
                    join(&d, 0, 0); set_empty_cursor(&d, role, start, 0);
                    CHECK(mxp_send(&d.ctx[role], payload, 17) == MXP_OK);
                    d.page[base + (start + i) % 1792] ^= (uint8_t)(1u << bit);
                    expect_rx_fault(&d, 1-role);
                }
        }
        join(&d, 0, 0); set_empty_cursor(&d, role, 1788, 0);
        model_put(d.page + head_off, 12); /*16-byte partial header across wrap*/
        expect_rx_fault(&d, 1-role);
        for (i = 4; i < 32; i += 4) {
            join(&d, 0, 0); model_put(d.page + head_off, i);
            expect_rx_fault(&d, 1-role);
        }
        join(&d, 0, 0); CHECK(mxp_send(&d.ctx[role], payload, 1500) == MXP_OK);
        model_put(d.page + head_off, 36); expect_rx_fault(&d, 1-role);
        /* Padding is checked independently even if attacker recalculates CRC. */
        for (len = 1; len <= 3; ++len) {
            join(&d, 0, 0); CHECK(mxp_send(&d.ctx[role], payload, len) == MXP_OK);
            memcpy(record, d.page + base, 36); record[35] = 9;
            model_put(record + 12, model_crc(record, 36, 1));
            memcpy(d.page + base, record, 36); expect_rx_fault(&d, 1-role);
            CHECK(d.ctx[1-role].diag.fault_reason == MXP_FAULT_HEADER);
        }
        /* Invalid lengths including the arithmetic-overflow trap. */
        for (i = 0; i < 4; ++i) {
            static const unsigned lengths[] = {0, 1501, 65535, 32768};
            join(&d, 0, 0); CHECK(mxp_send(&d.ctx[role], payload, 17) == MXP_OK);
            model_put(d.page + base + 4, lengths[i] | 0x01010000u);
            expect_rx_fault(&d, 1-role);
        }
    }
    puts("record corruption, CRC, padding, partial publication, bounded lengths: pass");
}
static void test_metadata_lifecycle(void)
{
    static struct device d;
    unsigned i, role, off;
    uint64_t writes;
    for (i = 0; i < 16; ++i) {
        join(&d, 0, 0); writes = d.io[0].writes; d.page[i * 4] ^= 1;
        CHECK(mxp_service(&d.ctx[0]) == MXP_FAULTED && d.io[0].writes == writes);
        CHECK(mxp_service(&d.ctx[0]) == MXP_FAULTED && d.ctx[0].diag.faults == 1);
    }
    for (off = 0x4c; off < 512; off += 4) {
        if ((off >= 0x80 && off < 0xb0) || (off >= 0xc0 && off < 0xf0)) continue;
        join(&d, 0, 0); writes = d.io[1].writes; d.page[off] = 1;
        CHECK(mxp_service(&d.ctx[1]) == MXP_FAULTED && d.io[1].writes == writes);
    }
    for (role = 0; role < 2; ++role) {
        static const uint32_t bad[] = {1, 1792, 1796, UINT32_MAX};
        for (i = 0; i < sizeof(bad)/sizeof(*bad); ++i) {
            join(&d, 0, 0); model_put(d.page + (role ? 0xa4 : 0xe4), bad[i]);
            CHECK(mxp_service(&d.ctx[role]) == MXP_FAULTED);
        }
        join(&d, 0, 0); model_put(d.page + (role ? 0xa8 : 0xe8), 4);
        CHECK(mxp_service(&d.ctx[role]) == MXP_FAULTED); /* excess credit */
        join(&d, 0, 0); model_put(d.page + (role ? 0xa4 : 0xe4), 1792 - 0);
        CHECK(mxp_service(&d.ctx[role]) == MXP_FAULTED);
        join(&d, 0, 0); model_put(d.page + (role ? 0x80 : 0xc0), 0);
        CHECK(mxp_service(&d.ctx[role]) == MXP_FAULTED); /* peer reboot */
        join(&d, 0, 0); d.page[role ? 0x84 : 0xc4] ^= 1;
        CHECK(mxp_service(&d.ctx[role]) == MXP_FAULTED); /* frozen peer ID */
        join(&d, 0, 0); d.page[role ? 0x94 : 0xd4] ^= 1;
        CHECK(mxp_service(&d.ctx[role]) == MXP_FAULTED); /* peer ack */
        join(&d, 0, 0); d.page[role ? 0xc4 : 0x84] ^= 1;
        CHECK(mxp_service(&d.ctx[role]) == MXP_FAULTED); /* own metadata change */
        join(&d, 0, 0); model_put(d.page + 0x44, 0);
        CHECK(mxp_service(&d.ctx[role]) == MXP_FAULTED);
        join(&d, 0, 0); writes = d.io[role].writes;
        model_put(d.page + 0x48, 0xdead);
        CHECK(mxp_service(&d.ctx[role]) == MXP_FAULTED && d.io[role].writes == writes);
        CHECK(d.ctx[role].diag.fault_reason == MXP_FAULT_FIRMWARE);
        dev_init(&d); memset(d.page + 0x20, 0, 16);
        CHECK(mxp_attach(&d.ctx[role], &ops, &d.io[role], role,
                         role ? &guest_id : &host_id) == MXP_FAULTED);
        CHECK(d.io[role].writes == 0); /*no constant/zero firmware ID*/
        dev_init(&d); model_put(d.page + 0x48, 1);
        CHECK(mxp_attach(&d.ctx[role], &ops, &d.io[role], role,
                         role ? &guest_id : &host_id) == MXP_FAULTED);
        CHECK(d.io[role].writes == 0);
        join(&d, 0, 0); writes = d.io[role].writes;
        CHECK(mxp_attach(&d.ctx[role], &ops, &d.io[role], role,
                         role ? &guest_id : &host_id) == MXP_FAULTED);
        CHECK(d.io[role].writes == writes); /* no stale UP stealing */
    }
    /* Late partial guest claim survives DOWN and forbids a second attachment. */
    dev_init(&d); model_put(d.page + 0xc4, 1);
    CHECK(mxp_attach(&d.ctx[1], &ops, &d.io[1], MXP_GUEST, &guest_id) == MXP_FAULTED);
    CHECK(d.io[1].writes == 0);
    join(&d, 0, 0); CHECK(mxp_shutdown(&d.ctx[0]) == MXP_OK);
    CHECK(mxp_service(&d.ctx[1]) == MXP_NOT_UP && d.ctx[1].local_state == 4);
    CHECK(mxp_readiness(&d.ctx[1], 1) == MXP_READY_HUP);
    writes = d.io[1].writes; CHECK(mxp_shutdown(&d.ctx[1]) == MXP_OK);
    CHECK(d.io[1].writes == writes && model_get(d.page + 0xa4) == 0);
    /* Stable-snapshot race: bounded retry, then terminal quiescence. */
    join(&d, 0, 0); d.race_off = 0xc0;
    CHECK(mxp_service(&d.ctx[0]) == MXP_AGAIN && d.ctx[0].local_state == 3);
    d.race_off = 0; CHECK(mxp_service(&d.ctx[0]) == MXP_NOT_UP);
    /* Peer UP + packet head advances AFTER the first stable ACCEPT snapshot. */
    dev_init(&d);
    CHECK(mxp_attach(&d.ctx[0], &ops, &d.io[0], MXP_HOST, &host_id) == MXP_OK);
    CHECK(mxp_attach(&d.ctx[1], &ops, &d.io[1], MXP_GUEST, &guest_id) == MXP_OK);
    CHECK(mxp_service(&d.ctx[1]) == MXP_NOT_UP);
    CHECK(mxp_service(&d.ctx[0]) == MXP_NOT_UP && d.ctx[0].local_state == 3);
    d.advance_on_head = 1;
    CHECK(mxp_service(&d.ctx[0]) == MXP_AGAIN && d.ctx[0].local_state == 3);
    CHECK(mxp_service(&d.ctx[0]) == MXP_OK && d.ctx[0].rx_used == 36);
    puts("metadata, generation, fw revocation, indexes, identities, stale UP, shutdown: pass");
}
static void setup_handshake_phase(struct device *d, unsigned scenario)
{
    unsigned phase;
    dev_init(d);
    if (scenario == 8) {
        CHECK(mxp_attach(&d->ctx[1], &ops, &d->io[1], MXP_GUEST, &guest_id) == MXP_OK);
        return; /* exercise host attach while guest already waits DOWN */
    }
    CHECK(mxp_attach(&d->ctx[0], &ops, &d->io[0], MXP_HOST, &host_id) == MXP_OK);
    if (scenario == 9) return; /* exercise guest attach while host offers */
    CHECK(mxp_attach(&d->ctx[1], &ops, &d->io[1], MXP_GUEST, &guest_id) == MXP_OK);
    phase = scenario / 2;
    if (phase >= 1) CHECK(mxp_service(&d->ctx[1]) == MXP_NOT_UP);
    if (phase >= 2) CHECK(mxp_service(&d->ctx[0]) == MXP_NOT_UP);
    if (phase >= 3) CHECK(mxp_service(&d->ctx[1]) == MXP_OK);
}
static void test_handshake_interleavings(void)
{
    static struct device d;
    uint8_t data[17], out[17];
    unsigned scenario, action, cut, role, i, len;
    unsigned trials = 0;
    int result;
    for (scenario = 0; scenario < 10; ++scenario) {
        for (action = 0; action < 2; ++action) {
            for (cut = 0; ; ++cut) {
                setup_handshake_phase(&d, scenario);
                d.step_active = 1; d.step_at = cut; d.step_send = action;
                d.step_owner = scenario == 8 ? 0 : scenario == 9 ? 1 : scenario % 2;
                if (scenario >= 8) {
                    role = d.step_owner;
                    result = mxp_attach(&d.ctx[role], &ops, &d.io[role], role,
                                        role ? &guest_id : &host_id);
                } else result = mxp_service(&d.ctx[d.step_owner]);
                d.step_active = 0;
                CHECK(result == MXP_OK || result == MXP_NOT_UP || result == MXP_AGAIN);
                if (!d.step_fired) break; /* all source boundaries enumerated */
                CHECK(cut < 1000);
                ++trials;
                /* Finish without hooks; every legal injected progression must
                 * converge, preserve both identities, and deliver first TX. */
                for (i = 0; i < 8; ++i) {
                    CHECK(mxp_service(&d.ctx[0]) != MXP_FAULTED);
                    CHECK(mxp_service(&d.ctx[1]) != MXP_FAULTED);
                }
                for (role = 0; role < 2; ++role) {
                    CHECK(d.ctx[role].local_state == MXP_STATE_UP);
                    CHECK(!d.ctx[role].diag.faults);
                    handshake_payload(data, role);
                    if (!d.first_sent[role]) CHECK(mxp_send(&d.ctx[role], data, 17) == MXP_OK);
                }
                for (role = 0; role < 2; ++role) {
                    handshake_payload(data, 1-role);
                    CHECK(mxp_recv(&d.ctx[role], out, 17, &len) == MXP_OK);
                    CHECK(len == 17 && !memcmp(out, data, len));
                    CHECK(mxp_recv(&d.ctx[role], out, 17, &len) == MXP_AGAIN && len == 0);
                    CHECK(!d.io[role].n);
                }
            }
        }
    }
    /* Stable non-UP cursors remain corruption, not a retry exemption. */
    setup_handshake_phase(&d, 4); /*host UP, guest ACCEPT*/
    model_put(d.page + 0xe4, 36);
    CHECK(mxp_service(&d.ctx[0]) == MXP_FAULTED);
    CHECK(d.ctx[0].diag.fault_reason == MXP_FAULT_OFFSET);
    setup_handshake_phase(&d, 2); /*host OFFER, guest ACCEPT*/
    model_put(d.page + 0xa4, 36);
    CHECK(mxp_service(&d.ctx[1]) == MXP_FAULTED);
    CHECK(d.ctx[1].diag.fault_reason == MXP_FAULT_OFFSET);
    printf("handshake boundary schedules: %u trials across10 scenarios x2 peer actions; pass\n", trials);
}
static void test_mid_operation_faults(void)
{
    static struct device d;
    uint8_t payload[1500], out[1500]; unsigned got;
    payload_fill(payload, 1500, 1);
    join(&d, 0, 0); d.flip_on_data_write = 1;
    CHECK(mxp_send(&d.ctx[0], payload, 1500) == MXP_FAULTED);
    CHECK(model_get(d.page + 0xa4) == 0 && d.ctx[0].tx_sequence == 0);
    join(&d, 0, 0); CHECK(mxp_send(&d.ctx[0], payload, 1500) == MXP_OK);
    d.flip_on_data_read = 1; memset(out, 0x5a, sizeof(out));
    CHECK(mxp_recv(&d.ctx[1], out, 1500, &got) == MXP_FAULTED);
    CHECK(out[0] == 0x5a && got == 0 && model_get(d.page + 0xe8) == 0);
    puts("generation change mid-send/mid-receive: no publication/delivery");
}
static void test_full_and_wrap(void)
{
    static struct device d;
    uint8_t data[1500], out[1500]; unsigned got, i, role;
    payload_fill(data, 1500, 3); join(&d, 1, 1);
    for (role = 0; role < 2; ++role) {
        CHECK(mxp_send(&d.ctx[role], data, 1500) == MXP_OK);
        CHECK(mxp_send(&d.ctx[role], data, 1500) == MXP_AGAIN);
    }
    for (role = 0; role < 2; ++role) {
        CHECK(mxp_readiness(&d.ctx[role], 1500) == MXP_READY_READ);
        CHECK(mxp_readiness(&d.ctx[role], 1) == (MXP_READY_READ | MXP_READY_WRITE));
    }
    for (role = 0; role < 2; ++role) CHECK(mxp_recv(&d.ctx[role], out, 1500, &got) == MXP_OK);
    join(&d, 0, 0);
    for (i = 0; i < 49; ++i) CHECK(mxp_send(&d.ctx[0], data, 1) == MXP_OK);
    CHECK(mxp_send(&d.ctx[0], data, 1) == MXP_AGAIN);
    for (i = 0; i < 49; ++i) CHECK(mxp_recv(&d.ctx[1], out, 1500, &got) == MXP_OK);
    CHECK(mxp_recv(&d.ctx[1], out, 1500, &got) == MXP_AGAIN);
    CHECK(mxp_service(&d.ctx[0]) == MXP_OK && d.ctx[0].tx_free == 1788);
    join(&d, 0, 0);
    set_empty_cursor(&d, 0, 1788, UINT32_MAX);
    for (i = 0; i < 3; ++i) {
        CHECK(mxp_send(&d.ctx[0], data, 17) == MXP_OK);
        CHECK(mxp_recv(&d.ctx[1], out, 1500, &got) == MXP_OK && got == 17);
    }
    CHECK(d.ctx[0].tx_sequence == 2 && d.ctx[1].rx_sequence == 2);
    puts("full/empty, deferred credits, MTU pressure, independent sequence wrap: pass");
}
static void test_api_and_discovery(void)
{
    static struct device d;
    struct mxp_id zero = {{0,0,0,0}};
    struct mxp_status status; struct mxp_diag diag;
    unsigned length = 0; uint8_t byte = 1; uint64_t reads;
    CHECK(sizeof(struct mxp_info) == 192 && offsetof(struct mxp_info, raw_time) == 96);
    CHECK(offsetof(struct mxp_info, tx_packets) == 104);
    CHECK(_IOC_SIZE(MXP_IOC_GET_INFO) == 192 && _IOC_NR(MXP_IOC_GET_INFO) == 0x70);
    CHECK(ET_PACKET_CAP_BYTES == 64 && ET_PACKET_CAP_DIR_NEW_BYTES == 416);
    {
        static const uint8_t golden[40] = {0x4d,0x58,0x52,0x31,0x05,0x00,0x01,0x01,0xff,0xff,0xff,0xff,0xb0,0x2b,0xfd,0xde,0x67,0x45,0x23,0x01,0xef,0xcd,0xab,0x89,0x98,0xba,0xdc,0xfe,0x10,0x32,0x54,0x76,0x01,0x23,0x45,0x67,0x89,0x00,0x00,0x00};
        uint8_t bytes[40];
        static const uint32_t nonce[4] = {0x01234567,0x89abcdef,0xfedcba98,0x76543210};
        model_record(bytes, golden + 32, 5, UINT32_MAX, nonce);
        CHECK(memcmp(bytes, golden, sizeof(bytes)) == 0);
        CHECK(mxp_record_crc(golden, 40) == 0xdefd2bb0u);
    }
    CHECK(model_crc((const uint8_t *)"123456789", 9, 0) == 0xe3069283);
    CHECK(mxp_crc32c("123456789", 9) == 0xe3069283);
    dev_init(&d);
    CHECK(mxp_attach(&d.ctx[0], &ops, &d.io[0], MXP_HOST, &zero) == MXP_INVALID);
    CHECK(d.io[0].reads == 0 && d.io[0].writes == 0);
    CHECK(mxp_attach(&d.ctx[0], &ops, &d.io[0], MXP_HOST, &host_id) == MXP_OK);
    CHECK(mxp_send(&d.ctx[0], &byte, 1) == MXP_NOT_UP);
    CHECK(mxp_readiness(&d.ctx[0], 1) == 0);
    join(&d, 0, 0); reads = d.io[0].reads;
    CHECK(mxp_send(&d.ctx[0], &byte, 0) == MXP_INVALID);
    CHECK(mxp_send(&d.ctx[0], &byte, 1501) == MXP_INVALID);
    CHECK(mxp_send(&d.ctx[0], NULL, 1) == MXP_INVALID);
    CHECK(mxp_recv(&d.ctx[0], NULL, 1, &length) == MXP_INVALID);
    CHECK(mxp_recv(&d.ctx[0], &byte, 1, NULL) == MXP_INVALID);
    CHECK(d.io[0].reads == reads && !d.ctx[0].diag.tx_packets);
    mxp_get_status(&d.ctx[0], &status); mxp_get_diag(&d.ctx[0], &diag);
    CHECK(status.local_state == 3 && status.peer_state == 3 && status.tx_free == 1788);
    CHECK(mxp_id_equal(&status.host_nonce, &host_id));
    CHECK(mxp_id_equal(&status.guest_boot_id, &guest_id));
    CHECK(!diag.faults && !diag.tx_packets && !diag.rx_packets && d.io[0].reads == reads);
    CHECK(mxp_service(NULL) == MXP_INVALID && mxp_shutdown(NULL) == MXP_INVALID);
    CHECK(mxp_readiness(NULL, 1) == (MXP_READY_ERROR | MXP_READY_HUP));
    dev_init(&d); d.ctx[0].ops = ops; d.ctx[0].local_id = host_id;
    CHECK(mxp_attach(&d.ctx[0], &d.ctx[0].ops, &d.io[0], MXP_HOST,
                     &d.ctx[0].local_id) == MXP_OK);
    puts("portable API, independent CRC vector, shared ioctl/discovery layout: pass");
}
int main(int argc, char **argv)
{
    model_init_crc();
    test_api_and_discovery();
    test_full_and_wrap();
    test_corruption();
    test_metadata_lifecycle();
    test_handshake_interleavings();
    test_mid_operation_faults();
    test_model_pressure();
    if (argc < 2 || strcmp(argv[1], "--quick")) test_exhaustive();
    puts("PASS: software invariants only; no physical ordering claim");
    return 0;
}
