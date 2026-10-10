/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause)
 * Independent byte model: no core serializers, ring helpers or CRC functions.
 */
#ifndef MXPACKET_TEST_MODEL_H
#define MXPACKET_TEST_MODEL_H
#include <stdint.h>
#include <string.h>
#include <assert.h>
static uint32_t model_crc_table[256];
static uint32_t model_reverse(uint32_t x, unsigned bits)
{
    uint32_t y = 0;
    while (bits--) { y = y * 2 + x % 2; x /= 2; }
    return y;
}
static void model_init_crc(void)
{
    unsigned i, j;
    for (i = 0; i < 256; ++i) {
        uint32_t v = i << 24;
        for (j = 0; j < 8; ++j)
            v = (v & 0x80000000u) ? (v << 1) ^ 0x1edc6f41u : v << 1;
        model_crc_table[model_reverse(i, 8)] = model_reverse(v, 32);
    }
}
static uint32_t model_crc(const uint8_t *p, unsigned bytes, int record)
{
    uint32_t state = UINT32_MAX;
    unsigned i;
    for (i = 0; i < bytes; ++i) {
        unsigned octet = record && i >= 12 && i < 16 ? 0 : p[i];
        state = model_crc_table[(state ^ octet) & 255] ^ (state / 256);
    }
    return ~state;
}
static uint32_t model_get(const uint8_t *p)
{
    uint32_t v = 0;
    unsigned i = 4;
    while (i--) v = v * 256 + p[i];
    return v;
}
static void model_put(uint8_t *p, uint32_t v)
{
    unsigned i;
    for (i = 0; i < 4; ++i) { p[i] = v % 256; v /= 256; }
}
static unsigned model_size(unsigned length)
{ return 32 + ((length + 3) / 4) * 4; }
static void model_record(uint8_t *dst, const uint8_t *data, unsigned length,
                         uint32_t seq, const uint32_t nonce[4])
{
    unsigned i, bytes = model_size(length);
    memset(dst, 0, bytes);
    memcpy(dst, "MXR1", 4);
    dst[4] = length % 256; dst[5] = length / 256;
    dst[6] = 1; dst[7] = 1;
    model_put(dst + 8, seq);
    for (i = 0; i < 4; ++i) model_put(dst + 16 + i * 4, nonce[i]);
    memcpy(dst + 32, data, length);
    model_put(dst + 12, model_crc(dst, bytes, 1));
}
static void model_ring_store(uint8_t *ring, unsigned start,
                             const uint8_t *record, unsigned bytes)
{
    unsigned i;
    for (i = 0; i < bytes; ++i) ring[(start + i) % 1792] = record[i];
}
static void model_ring_load(uint8_t *dst, const uint8_t *ring,
                            unsigned start, unsigned bytes)
{
    unsigned i;
    for (i = 0; i < bytes; ++i) dst[i] = ring[(start + i) % 1792];
}
static void model_firmware_init(uint8_t page[4096])
{
    static const uint32_t words[16] = {
        0x3150584d, 1, 4096, 512, 1792, 32, 1500, 1,
        0xdeadbeef, 0x76543210, 0x12345678, 0xfedcba98,
        512, 2304, 4, 0
    };
    unsigned i;
    memset(page, 0, 4096);
    for (i = 0; i < 16; ++i) model_put(page + 4 * i, words[i]);
    model_put(page + 64, 1);
}
#endif
