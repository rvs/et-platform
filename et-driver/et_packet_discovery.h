/* SPDX-License-Identifier: GPL-2.0 */
/* Pure bounded decoding of already-safe DIR snapshots; no MMIO in this file. */
#ifndef ET_PACKET_DISCOVERY_H
#define ET_PACKET_DISCOVERY_H
#include "transports/mxpacket/discovery.h"
#include "transports/mxpacket/api.h"

struct et_packet_resource {
	mxp_u64 start, length;
};

static inline mxp_u32 et_packet_le16(const mxp_u8 *p)
{
	return (mxp_u32)p[0] | ((mxp_u32)p[1] << 8);
}

static inline mxp_u32 et_packet_le32(const mxp_u8 *p)
{
	return et_packet_le16(p) | (et_packet_le16(p + 2) << 16);
}

static inline mxp_u64 et_packet_le64(const mxp_u8 *p)
{
	return (mxp_u64)et_packet_le32(p) | ((mxp_u64)et_packet_le32(p + 4) << 32);
}

static inline mxp_u32 et_packet_dir_crc(const mxp_u8 *p, mxp_u32 size)
{
	mxp_u32 crc = ~0U, i;

	while (size--) {
		crc ^= *p++;
		for (i = 0; i < 8; i++)
			crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1)));
	}
	return ~crc;
}

static inline int et_packet_range(const struct et_packet_resource *r,
				 mxp_u64 offset, mxp_u64 size,
				 mxp_u64 *start, mxp_u64 *end)
{
	mxp_u64 max = ~(mxp_u64)0;

	if (!r->length || !size || offset >= r->length || size > r->length - offset ||
	    r->start > max - offset)
		return 0;
	*start = r->start + offset;
	if (*start > max - (size - 1))
		return 0;
	*end = *start + size - 1;
	return 1;
}

/* Returns -1 malformed/unsafe, 0 absent, 1 exact supported capability.
 * Every descriptor (including unknown and non-IO/DMA/P2P regions) is checked
 * against the candidate, not merely the regions mapped by the old driver.
 * CRC, sizes, and stable publication are checked before any candidate access.
 */
static inline int et_packet_check_dir(const mxp_u8 *dir, mxp_u32 size,
				     int mgmt, mxp_u32 expected_ready,
				     const struct et_packet_resource resource[6],
				     struct mxp_id *firmware)
{
	mxp_u32 header, vqueue, nreg, off, n, attr, cap_seen = 0;
	mxp_u64 page_start, page_end, start, end;
	const mxp_u8 *reg;

	if (size < (mgmt ? 96U : 48U) || size > 512 || (size & 3) ||
	    et_packet_le16(dir + 4) != size ||
	    et_packet_le16(dir + 2) != (mgmt ? 2U : 1U))
		return -1;
	header = et_packet_le16(dir);
	if (header < (mgmt ? 72U : 16U) || header > size - (mgmt ? 24U : 32U) ||
	    (header & 3) || et_packet_le16(dir + (mgmt ? 44 : 8)) != expected_ready ||
	    et_packet_le32(dir + (mgmt ? 16 : 10)) !=
		et_packet_dir_crc(dir + header, size - header))
		return -1;
	vqueue = et_packet_le16(dir + header);
	if (vqueue < (mgmt ? 24U : 32U) || vqueue > size - header || (vqueue & 3))
		return -1;
	off = header + vqueue;
	nreg = et_packet_le16(dir + 6);
	if (!et_packet_range(&resource[ET_PACKET_CAP_BAR], ET_PACKET_CAP_BAR_OFFSET,
			     ET_PACKET_CAP_PAGE_BYTES, &page_start, &page_end))
		return -1;
	for (n = 0; n < nreg; n++) {
		if (off > size || size - off < 32)
			return -1;
		reg = dir + off;
		attr = et_packet_le16(reg);
		if (attr < 32 || attr > size - off || (attr & 3) || reg[3] >= 6)
			return -1;
		if (!et_packet_range(&resource[reg[3]], et_packet_le64(reg + 8),
				     et_packet_le64(reg + 16), &start, &end))
			return -1;
		if (mgmt && reg[2] == ET_PACKET_CAP_TYPE) {
			mxp_u32 nonzero = 0, i;

			if (++cap_seen != 1 || attr != ET_PACKET_CAP_BYTES ||
			    reg[3] != ET_PACKET_CAP_BAR || et_packet_le32(reg + 4) ||
			    et_packet_le64(reg + 8) != ET_PACKET_CAP_BAR_OFFSET ||
			    et_packet_le64(reg + 16) != ET_PACKET_CAP_PAGE_BYTES ||
			    et_packet_le64(reg + 24) != ET_PACKET_CAP_DEVICE_BASE ||
			    et_packet_le32(reg + ET_PACKET_CAP_MAGIC_OFF) != ET_PACKET_CAP_MAGIC ||
			    et_packet_le32(reg + ET_PACKET_CAP_VERSION_OFF) != ET_PACKET_CAP_VERSION ||
			    et_packet_le32(reg + ET_PACKET_CAP_FLAGS_OFF) != ET_PACKET_CAP_READY_FLAGS ||
			    et_packet_le32(reg + ET_PACKET_CAP_IATU_OFF) != ET_PACKET_CAP_IATU)
				return -1;
			for (i = 0; i < 4; i++) {
				mxp_u32 id = et_packet_le32(reg + ET_PACKET_CAP_FW_ID_OFF + 4 * i);

				nonzero |= id;
				if (firmware)
					firmware->word[i] = id;
			}
			if (!nonzero)
				return -1;
		} else if (start <= page_end && end >= page_start) {
			return -1; /* also rejects WC aliases and host-managed coverage */
		}
		off += attr;
	}
	if (off != size)
		return -1;
	return cap_seen;
}
#endif
