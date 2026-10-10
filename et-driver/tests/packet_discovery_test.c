/* SPDX-License-Identifier: GPL-2.0 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "et_packet_discovery.h"

static struct et_packet_resource resources[6] = {
	{0x100000000000ULL, 0x800000000ULL}, {0, 0},
	{0x200000000000ULL, 0x4000}, {0, 0}, {0, 0}, {0, 0},
};
static unsigned checks;
static unsigned char dir[512], saved[512];
static unsigned size;
#define CHECK(x) do { assert(x); checks++; } while (0)

static void le16(unsigned char *p, unsigned n) { p[0] = n; p[1] = n >> 8; }
static void le32(unsigned char *p, unsigned n) { le16(p, n); le16(p + 2, n >> 16); }
static void le64(unsigned char *p, unsigned long long n) { le32(p, n); le32(p + 4, n >> 32); }
static void crc(void)
{
	unsigned header = et_packet_le16(dir);
	le32(dir + 16, et_packet_dir_crc(dir + header, size - header));
}
static void region(unsigned char *r, unsigned type, unsigned access, unsigned bar,
		   unsigned long long off, unsigned long long len)
{
	le16(r, 32); r[2] = type; r[3] = bar;
	le32(r + 4, access); le64(r + 8, off); le64(r + 16, len);
}
static void valid(void)
{
	unsigned char *cap = dir + 136;

	memset(dir, 0, sizeof(dir));
	size = 200;
	le16(dir, 80); le16(dir + 2, 2); le16(dir + 4, size);
	le16(dir + 6, 2); le16(dir + 44, 12); le16(dir + 80, 24);
	region(dir + 104, 0, 1, 2, 0x1000, 0x200);
	region(cap, ET_PACKET_CAP_TYPE, 0, ET_PACKET_CAP_BAR,
		ET_PACKET_CAP_BAR_OFFSET, ET_PACKET_CAP_PAGE_BYTES);
	le16(cap, ET_PACKET_CAP_BYTES);
	le64(cap + 24, ET_PACKET_CAP_DEVICE_BASE);
	le32(cap + 32, ET_PACKET_CAP_MAGIC); le32(cap + 36, ET_PACKET_CAP_VERSION);
	le32(cap + 40, ET_PACKET_CAP_READY_FLAGS); le32(cap + 44, ET_PACKET_CAP_IATU);
	le32(cap + 48, 1); le32(cap + 52, 2); le32(cap + 56, 3); le32(cap + 60, 4);
	crc();
}
static int parse(void)
{
	struct mxp_id id;

	return et_packet_check_dir(dir, size, 1, 12, resources, &id);
}
static void bad_word(unsigned off, unsigned value)
{
	valid(); le32(dir + off, value); crc(); CHECK(parse() == -1);
}
int main(void)
{
	unsigned n, bit;
	unsigned long long old;
	mxp_u64 first, last;
	struct mxp_id id;

	CHECK(et_packet_dir_crc((const mxp_u8 *)"123456789", 9) == 0xcbf43926);
	valid(); CHECK(parse() == 1);
	/* Actual current management header is 72 bytes; 80 is append-only extension. */
	memmove(dir + 72, dir + 80, 120); size = 192; le16(dir, 72); le16(dir + 4, size); crc();
	CHECK(parse() == 1);
	valid();
	CHECK(et_packet_check_dir(dir, size, 1, 12, resources, &id) == 1);
	CHECK(id.word[0] == 1 && id.word[1] == 2 && id.word[2] == 3 && id.word[3] == 4);
	/* Feature absent: no mapping permission, old management still valid. */
	valid(); size = 136; le16(dir + 4, size); le16(dir + 6, 1); crc(); CHECK(parse() == 0);
	/* Exact production shape: header72 + VQ24 + eight legacy regions + cap64. */
	valid(); memcpy(saved, dir + 136, 64); memset(dir, 0, sizeof(dir));
	size = ET_PACKET_CAP_DIR_NEW_BYTES;
	le16(dir, 72); le16(dir + 2, 2); le16(dir + 4, size);
	le16(dir + 6, 9); le16(dir + 44, 12); le16(dir + 72, 24);
	for (n = 0; n < 8; n++) region(dir + 96 + n * 32, n, 1, 2, n * 512, 512);
	memcpy(dir + ET_PACKET_CAP_DIR_OLD_BYTES, saved, 64); crc();
	CHECK(size == 416 && parse() == 1);
	size = ET_PACKET_CAP_DIR_OLD_BYTES; le16(dir + 4, size); le16(dir + 6, 8); crc();
	CHECK(size == 352 && parse() == 0);
	valid(); memcpy(saved, dir, sizeof(saved));
	/* Every single-byte/bit wire corruption fails CRC or structural checks. */
	for (n = 0; n < size; n++) for (bit = 0; bit < 8; bit++) {
		memcpy(dir, saved, sizeof(dir)); dir[n] ^= 1U << bit;
		if (n >= 80 || n < 8 || n == 44 || n == 45 || (n >= 16 && n < 20))
			CHECK(parse() == -1);
	}
	bad_word(136 + 4, 1); /* unsafe IO access (would be WC on BAR0) */
	bad_word(136 + 4, 1U << 17); /* P2P alias */
	bad_word(136 + 32, ET_PACKET_CAP_MAGIC ^ 1);
	bad_word(136 + 36, 2); bad_word(136 + 40, 0); bad_word(136 + 40, 7);
	bad_word(136 + 44, 0); bad_word(136 + 44, 5);
	valid(); memset(dir + 136 + 48, 0, 16); crc(); CHECK(parse() == -1);
	valid(); le64(dir + 136 + 24, 0); crc(); CHECK(parse() == -1);
	/* All region attribute sizes (no OOB, including zero/no progress). */
	for (n = 0; n <= 65535; n++) {
		valid(); le16(dir + 104, n); crc();
		if (n != 32) CHECK(parse() == -1);
	}
	/* Unknown region, disabled IO host-managed, and P2P coverage all reject. */
	for (n = 0; n < 3; n++) {
		valid(); region(dir + 104, n == 0 ? 99 : 1, n == 2 ? 1U << 17 : 0,
			0, ET_PACKET_CAP_BAR_OFFSET - 4, ET_PACKET_CAP_PAGE_BYTES + 4);
		crc(); CHECK(parse() == -1);
	}
	valid(); region(dir + 104, 1, 0, 0, 0, ET_PACKET_CAP_BAR_OFFSET); crc(); CHECK(parse() == 1);
	/* Exact boundary is allowed, one byte overlap is not. */
	valid(); region(dir + 104, 1, 0, 0, 0, ET_PACKET_CAP_BAR_OFFSET + 1); crc(); CHECK(parse() == -1);
	valid(); dir[104 + 3] = 6; crc(); CHECK(parse() == -1);
	valid(); le64(dir + 104 + 16, ~0ULL); crc(); CHECK(parse() == -1);
	valid(); le64(dir + 104 + 8, ~0ULL); crc(); CHECK(parse() == -1);
	valid(); le64(dir + 136 + 8, ET_PACKET_CAP_BAR_OFFSET - 4); crc(); CHECK(parse() == -1);
	valid(); le64(dir + 136 + 16, 4092); crc(); CHECK(parse() == -1);
	valid(); size = 264; memcpy(dir + 200, dir + 136, 64); le16(dir + 4, size);
	le16(dir + 6, 3); crc(); CHECK(parse() == -1); /* duplicate cap */
	valid(); old = resources[0].length; resources[0].length--; CHECK(parse() == -1); resources[0].length = old;
	valid(); old = resources[0].start; resources[0].start = ~0ULL - 3; CHECK(parse() == -1); resources[0].start = old;
	/* Physical aliases across different BARs are still conflicts. */
	valid(); old = resources[2].start; resources[2].start = resources[0].start + ET_PACKET_CAP_BAR_OFFSET - 0x1000;
	CHECK(parse() == -1); resources[2].start = old;
	CHECK(et_packet_range(&resources[0], ET_PACKET_CAP_BAR_OFFSET, 4096, &first, &last));
	CHECK(last - first == 4095);
	CHECK(!et_packet_range(&resources[0], ET_PACKET_CAP_BAR_OFFSET, 4097, &first, &last));
	/* Every truncated snapshot must refuse before descriptor reads. */
	valid(); for (n = 0; n < size; n++) CHECK(et_packet_check_dir(dir, n, 1, 12, resources, &id) == -1);
	/* Operations DIR shares the bounded decoder but never advertises host cap. */
	memset(dir, 0, sizeof(dir)); size = 80;
	le16(dir, 16); le16(dir + 2, 1); le16(dir + 4, size); le16(dir + 6, 1);
	le16(dir + 8, 8); le16(dir + 16, 32); region(dir + 48, 1, 0, 0, 0, ET_PACKET_CAP_BAR_OFFSET);
	le32(dir + 10, et_packet_dir_crc(dir + 16, size - 16));
	CHECK(et_packet_check_dir(dir, size, 0, 8, resources, NULL) == 0);
	le64(dir + 48 + 16, ET_PACKET_CAP_BAR_OFFSET + 4);
	le32(dir + 10, et_packet_dir_crc(dir + 16, size - 16));
	CHECK(et_packet_check_dir(dir, size, 0, 8, resources, NULL) == -1);
	printf("packet discovery: %u checks passed\n", checks);
	return 0;
}
