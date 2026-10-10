/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause)
 * Concurrent software backend; C atomics here model indivisible word I/O, NOT
 * a prescription for MMIO/peer AMOs in the portable core or platform backends.
 */
#include <stdatomic.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "transports/mxpacket/core.h"
#define FRAMES 20000u
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"%s:%d %s\n",__FILE__,__LINE__,#x); abort(); } } while (0)
struct device { _Atomic uint32_t word[1024]; };
struct endpoint { struct device *device; unsigned role; struct mxp core; };
static uint32_t rd(void *cookie, uint32_t off)
{
    struct endpoint *p = cookie;
    CHECK(off < 4096 && !(off & 3));
    return atomic_load_explicit(&p->device->word[off / 4], memory_order_seq_cst);
}
static void wr(void *cookie, uint32_t off, uint32_t value)
{
    struct endpoint *p = cookie;
    CHECK(off < 4096 && !(off & 3));
    CHECK(p->role ? ((off >= 0xc0 && off < 0xf0) || off >= 2304) :
        (off == 0x44 || (off >= 0x80 && off < 0xb0) || (off >= 512 && off < 2304)));
    atomic_store_explicit(&p->device->word[off / 4], value, memory_order_seq_cst);
}
static void barrier(void *cookie)
{
    (void)cookie;
    atomic_thread_fence(memory_order_seq_cst);
}
static const struct mxp_ops ops = {rd, wr, barrier, barrier};
static unsigned length(unsigned sequence)
{ return (sequence * 17) % 1500 + 1; }
static void fill(uint8_t *data, unsigned len, unsigned sequence, unsigned role)
{
    unsigned i;
    for (i = 0; i < len; ++i) data[i] = (uint8_t)(i * 37 + sequence * 13 + role * 47);
}
static void *run(void *cookie)
{
    struct endpoint *p = cookie;
    struct mxp_id id = {{0x01234567,0x89abcdef,0xfedcba98,0x76543210}};
    uint8_t tx[1500], rx[1500], expected[1500];
    unsigned sent = 0, received = 0, got, stall = 0;
    int result;
    id.word[0] += p->role;
    do result = mxp_attach(&p->core, &ops, p, p->role, &id);
    while (result == MXP_AGAIN);
    CHECK(result == MXP_OK);
    while (sent < FRAMES || received < FRAMES) {
        unsigned progress = 0;
        if (received < FRAMES) {
            result = mxp_recv(&p->core, rx, sizeof(rx), &got);
            if (result == MXP_OK) {
                CHECK(got == length(received));
                fill(expected, got, received, 1-p->role);
                CHECK(!memcmp(rx, expected, got));
                ++received; progress = 1;
            } else CHECK(result == MXP_AGAIN || result == MXP_NOT_UP);
        }
        if (sent < FRAMES) {
            fill(tx, length(sent), sent, p->role);
            result = mxp_send(&p->core, tx, length(sent));
            if (result == MXP_OK) { ++sent; progress = 1; }
            else CHECK(result == MXP_AGAIN || result == MXP_NOT_UP);
        }
        if (!progress) { CHECK(++stall < 10000000); sched_yield(); }
        else stall = 0;
    }
    return NULL;
}
int main(void)
{
    static struct device dev;
    static struct endpoint p[2];
    static const uint32_t metadata[17] = {
        0x3150584d,1,4096,512,1792,32,1500,1,
        0x12345678,0x9abcdef0,0xfedcba98,0x76543210,512,2304,4,0,1
    };
    pthread_t thread[2]; unsigned i;
    for (i = 0; i < 17; ++i) atomic_store(&dev.word[i], metadata[i]);
    for (i = 0; i < 2; ++i) {
        p[i].device = &dev; p[i].role = i;
        CHECK(!pthread_create(&thread[i], NULL, run, &p[i]));
    }
    for (i = 0; i < 2; ++i) CHECK(!pthread_join(thread[i], NULL));
    for (i = 0; i < 2; ++i) {
        CHECK(p[i].core.diag.tx_packets == FRAMES && p[i].core.diag.rx_packets == FRAMES);
        CHECK(!p[i].core.diag.faults);
    }
    puts("PASS: concurrent two-endpoint word backend, 40000 bidirectional frames");
    return 0;
}
