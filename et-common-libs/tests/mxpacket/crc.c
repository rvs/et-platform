/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause)
 * Differential CRC tests. The oracle is bitwise, with literal ABI-v1
 * constants/offsets, and never calls core CRC or serialization helpers.
 * The full mailbox suite separately uses a non-reflected polynomial model.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "transports/mxpacket/core.h"

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); abort(); \
} } while (0)

static uint32_t reference_byte(uint32_t accumulator, uint8_t byte)
{
    unsigned bit;
    accumulator ^= byte;
    for (bit = 0; bit < 8; ++bit) {
        if (accumulator & 1u)
            accumulator = (accumulator >> 1) ^ UINT32_C(0x82f63b78);
        else
            accumulator >>= 1;
    }
    return accumulator;
}

static uint32_t reference_crc(const uint8_t *data, unsigned length, int record)
{
    unsigned i;
    uint32_t accumulator = UINT32_C(0xffffffff);
    for (i = 0; i < length; ++i)
        accumulator = reference_byte(accumulator,
            record && i >= 12 && i < 16 ? 0 : data[i]);
    return accumulator ^ UINT32_C(0xffffffff);
}

static uint32_t random_word(uint32_t *state)
{
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

static void test_byte_accumulators(void)
{
    unsigned byte, bit, low, i;
    uint32_t state = UINT32_C(0x193a74b5);
    for (byte = 0; byte < 256; ++byte) {
        CHECK(mxp_crc_byte(0, (uint8_t)byte) ==
              reference_byte(0, (uint8_t)byte));
        CHECK(mxp_crc_byte(UINT32_MAX, (uint8_t)byte) ==
              reference_byte(UINT32_MAX, (uint8_t)byte));
        /* Exercise each accumulator basis bit and its complement with every
         * byte, including all upper bits carried through the shift. */
        for (bit = 0; bit < 32; ++bit) {
            uint32_t basis = UINT32_C(1) << bit;
            CHECK(mxp_crc_byte(basis, (uint8_t)byte) ==
                  reference_byte(basis, (uint8_t)byte));
            CHECK(mxp_crc_byte(~basis, (uint8_t)byte) ==
                  reference_byte(~basis, (uint8_t)byte));
        }
        /* Exhaustive low 16 accumulator bits x all byte values, with
         * independently varied upper bits (not only initialized CRCs). */
        for (low = 0; low < 65536; ++low) {
            uint32_t accumulator =
                (random_word(&state) & UINT32_C(0xffff0000)) | low;
            CHECK(mxp_crc_byte(accumulator, (uint8_t)byte) ==
                  reference_byte(accumulator, (uint8_t)byte));
        }
    }
    for (i = 0; i < 1000000; ++i) {
        uint32_t accumulator = random_word(&state);
        uint8_t octet = (uint8_t)random_word(&state);
        CHECK(mxp_crc_byte(accumulator, octet) ==
              reference_byte(accumulator, octet));
    }
    puts("CRC byte differential: 17794112 arbitrary accumulator/byte cases");
}

static void check_buffer(unsigned length, unsigned offset, unsigned pattern)
{
    uint8_t *allocation = calloc(length + offset + 1, 1);
    uint8_t *data;
    unsigned i;
    uint32_t state = UINT32_C(0x4d3c2b1a) ^ length;
    CHECK(allocation);
    /* End exactly at the ASan allocation boundary to catch overreads, even
     * for unaligned inputs and lengths ending inside the CRC word. */
    data = allocation + offset + 1;
    for (i = 0; i < length; ++i)
        data[i] = pattern == 0 ? 0 : pattern == 1 ? 255 :
                  (uint8_t)random_word(&state);
    CHECK(mxp_crc32c(data, length) == reference_crc(data, length, 0));
    CHECK(mxp_record_crc(data, length) == reference_crc(data, length, 1));
    free(allocation);
}

static void test_lengths(void)
{
    unsigned length, pattern, offset;
    CHECK(mxp_crc32c(NULL, 0) == 0);
    CHECK(mxp_record_crc(NULL, 0) == 0);
    CHECK(mxp_crc32c("123456789", 9) == UINT32_C(0xe3069283));
    for (pattern = 0; pattern < 3; ++pattern)
        for (length = 0; length <= 4096; ++length)
            check_buffer(length, length % 4, pattern);
    for (offset = 0; offset < 4; ++offset)
        for (pattern = 0; pattern < 3; ++pattern) {
            check_buffer(65535, offset, pattern);
            check_buffer(65536, offset, pattern);
            check_buffer(65537, offset, pattern);
        }
    puts("CRC length differential: 0..4096, 65535..65537; zero/ones/random; unaligned");
}

static void test_record_coverage(void)
{
    static const unsigned lengths[] = {1, 2, 3, 4, 5, 17, 1500};
    uint8_t data[1532], saved[1532];
    uint32_t state = UINT32_C(0x735bd246);
    unsigned n, i, bit;
    for (n = 0; n < sizeof(lengths) / sizeof(lengths[0]); ++n) {
        unsigned bytes = 32 + ((lengths[n] + 3) / 4) * 4;
        uint32_t expected;
        for (i = 0; i < bytes; ++i)
            data[i] = (uint8_t)random_word(&state);
        for (i = 32 + lengths[n]; i < bytes; ++i) data[i] = 0;
        memcpy(saved, data, bytes);
        expected = reference_crc(data, bytes, 1);
        CHECK(mxp_record_crc(data, bytes) == expected);
        CHECK(memcmp(data, saved, bytes) == 0);
        for (i = 0; i < bytes; ++i) {
            for (bit = 0; bit < 8; ++bit) {
                uint32_t actual;
                data[i] ^= (uint8_t)(1u << bit);
                actual = mxp_record_crc(data, bytes);
                CHECK(actual == reference_crc(data, bytes, 1));
                /* ONLY the four CRC bytes are logically zero. Every bit
                 * of header, payload and padding must affect the checksum. */
                CHECK((actual == expected) == (i >= 12 && i < 16));
                data[i] ^= (uint8_t)(1u << bit);
            }
        }
        CHECK(memcmp(data, saved, bytes) == 0);
    }
    puts("CRC coverage: every record bit; CRC word ignored, padding included, no mutation");
}

int main(void)
{
    CHECK(MXP_CRC32C_POLY == UINT32_C(0x82f63b78));
    CHECK(MXP_CRC32C_INITIAL == UINT32_MAX);
    CHECK(MXP_CRC32C_XOROUT == UINT32_MAX);
    CHECK(MXP_R_CRC == 12);
    test_byte_accumulators();
    test_lengths();
    test_record_coverage();
    puts("PASS: independent bitwise CRC differential");
    return 0;
}
