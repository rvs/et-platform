/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause)
 * Pure wire constants for the append-only, existing-DIR-CRC-covered capability.
 * These values are parent/firmware/host approved for implementation, NOT a
 * hardware enable authorization. Never read the candidate page to discover it.
 */
#ifndef ET_TRANSPORTS_MXPACKET_DISCOVERY_H
#define ET_TRANSPORTS_MXPACKET_DISCOVERY_H
#define ET_PACKET_CAP_TYPE          8u
#define ET_PACKET_CAP_BYTES         64u
#define ET_PACKET_CAP_MAGIC         0x3143584du /* LE "MXC1" */
#define ET_PACKET_CAP_VERSION       1u
#define ET_PACKET_CAP_PAGE_INIT     1u
#define ET_PACKET_CAP_MAP_READY     2u
#define ET_PACKET_CAP_READY_FLAGS   3u
/* Standard DIR prefix: u16 size, u8 type/bar, u32 access, three u64. */
#define ET_PACKET_CAP_ATTR_SIZE_OFF  0u /* u16 = 64 */
#define ET_PACKET_CAP_TYPE_OFF       2u /* u8 = 8 */
#define ET_PACKET_CAP_BAR_OFF        3u /* u8 = 0 */
#define ET_PACKET_CAP_ACCESS_OFF     4u /* u32 = 0; NOT generic-mapped */
#define ET_PACKET_CAP_OFFSET_OFF     8u /* u64 = BAR offset */
#define ET_PACKET_CAP_SIZE_OFF       16u /* u64 = 4096 */
#define ET_PACKET_CAP_DEV_ADDR_OFF   24u /* u64 = device address */
#define ET_PACKET_CAP_MAGIC_OFF      32u
#define ET_PACKET_CAP_VERSION_OFF    36u
#define ET_PACKET_CAP_FLAGS_OFF      40u
#define ET_PACKET_CAP_IATU_OFF       44u
#define ET_PACKET_CAP_FW_ID_OFF      48u /* four LE words, fresh boot initialization ID */
#define ET_PACKET_CAP_IATU           4u
#define ET_PACKET_CAP_BAR            0u
#define ET_PACKET_CAP_BAR_OFFSET     0x7fffff000ULL
#define ET_PACKET_CAP_PAGE_BYTES     4096u
#define ET_PACKET_CAP_DEVICE_BASE    0x30001000ULL
#define ET_PACKET_CAP_DIR_OLD_BYTES  352u
#define ET_PACKET_CAP_DIR_NEW_BYTES  416u
#endif
