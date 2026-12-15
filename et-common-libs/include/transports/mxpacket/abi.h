/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause)
 * Maxion packet mailbox v1. See adjacent protocol.md for lifecycle.
 * Byte offsets only: no physical address, BAR or discovery allocation here.
 * Every access is an aligned 32-bit little-endian device-I/O transaction.
 * Do not overlay a C struct on MMIO or use peer-visible atomic operations.
 */
#ifndef ET_TRANSPORTS_MXPACKET_ABI_H
#define ET_TRANSPORTS_MXPACKET_ABI_H

#define MXP_ABI_VERSION          1u
#define MXP_PAGE_MAGIC           0x3150584du /* serialized bytes "MXP1" */
#define MXP_RECORD_MAGIC         0x3152584du /* serialized bytes "MXR1" */
#define MXP_PAGE_BYTES           4096u
#define MXP_META_BYTES           512u
#define MXP_RING_BYTES           1792u
#define MXP_RING_WORDS           448u
#define MXP_HEADER_BYTES         32u
#define MXP_MIN_PAYLOAD          1u
#define MXP_MAX_PAYLOAD          1500u
#define MXP_GAP_BYTES            4u
#define MXP_MAX_USED             1788u
#define MXP_MAX_RECORD           1532u
#define MXP_H2G_BASE             0x200u
#define MXP_G2H_BASE             0x900u
#define MXP_FEATURE_CRC32C       0x00000001u
#define MXP_V1_FEATURES          MXP_FEATURE_CRC32C

/* Firmware immutable words: frozen before PAGE_INIT publication. */
#define MXP_M_MAGIC              0x000u
#define MXP_M_ABI                0x004u
#define MXP_M_PAGE_BYTES         0x008u
#define MXP_M_META_BYTES         0x00cu
#define MXP_M_RING_BYTES         0x010u
#define MXP_M_HEADER_BYTES       0x014u
#define MXP_M_MAX_PAYLOAD        0x018u
#define MXP_M_FEATURES           0x01cu
#define MXP_M_FW_ID              0x020u /* four words, little word first */
#define MXP_M_H2G_BASE            0x030u
#define MXP_M_G2H_BASE            0x034u
#define MXP_M_GAP_BYTES          0x038u
#define MXP_M_RESERVED           0x03cu /* zero */
#define MXP_M_PAGE_FLAGS         0x040u /* firmware, one-shot publish */
#define MXP_M_FW_FAULT           0x048u /* firmware: zero -> terminal nonzero */
#define MXP_M_HOST_MAP           0x044u /* host, one-shot publish */
#define MXP_PAGE_INITIALIZED     1u
#define MXP_HOST_MAPPING_READY   1u
/* [0x04c,0x080), [0x0b0,0x0c0), [0x0f0,0x200) stay zero. */

/* Endpoint-owned words. Firmware is the only initial zero writer. */
#define MXP_H_STATE              0x080u
#define MXP_H_NONCE              0x084u /* four words */
#define MXP_H_GUEST_ACK          0x094u /* four guest boot-ID words */
#define MXP_H_TX_HEAD            0x0a4u /* H2G producer */
#define MXP_H_RX_TAIL            0x0a8u /* G2H consumer */
#define MXP_H_FAULT              0x0acu
#define MXP_G_STATE              0x0c0u
#define MXP_G_BOOT_ID            0x0c4u /* four words */
#define MXP_G_HOST_ACK           0x0d4u /* four host nonce words */
#define MXP_G_TX_HEAD            0x0e4u /* G2H producer */
#define MXP_G_RX_TAIL            0x0e8u /* H2G consumer */
#define MXP_G_FAULT              0x0ecu

#define MXP_STATE_DOWN           0u
#define MXP_STATE_OFFER          1u /* host only */
#define MXP_STATE_ACCEPT         2u /* guest only */
#define MXP_STATE_UP             3u
#define MXP_STATE_QUIESCING      4u /* terminal; requires cold recovery */
#define MXP_STATE_FAULT          5u /* terminal; requires cold recovery */

#define MXP_FAULT_NONE           0u
#define MXP_FAULT_METADATA       1u
#define MXP_FAULT_STATE          2u
#define MXP_FAULT_IDENTITY       3u
#define MXP_FAULT_OFFSET         4u
#define MXP_FAULT_HEADER         5u
#define MXP_FAULT_CRC            6u
#define MXP_FAULT_SEQUENCE       7u
#define MXP_FAULT_PEER           8u
#define MXP_FAULT_INITIAL        9u
#define MXP_FAULT_FIRMWARE       10u

/* Record offsets (relative to ring cursor; all wrap modulo RING_BYTES). */
#define MXP_R_MAGIC              0u
#define MXP_R_FORMAT             4u /* bits 0..15 len, 16..23 type, 24..31 ver */
#define MXP_R_SEQUENCE           8u
#define MXP_R_CRC                12u
#define MXP_R_SESSION            16u /* four host nonce words */
#define MXP_RECORD_VERSION       1u
#define MXP_TYPE_PACKET          1u
#define MXP_FORMAT_LENGTH_MASK   0x0000ffffu
#define MXP_FORMAT_TYPE_SHIFT    16u
#define MXP_FORMAT_VERSION_SHIFT 24u
#define MXP_CRC32C_POLY          0x82f63b78u /* reflected Castagnoli */
#define MXP_CRC32C_INITIAL       0xffffffffu
#define MXP_CRC32C_XOROUT        0xffffffffu
#define MXP_CRC32C_CHECK         0xe3069283u /* ASCII "123456789" */

#endif /* ET_TRANSPORTS_MXPACKET_ABI_H */
