/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause) */
#ifndef ET_TRANSPORTS_MXPACKET_API_H
#define ET_TRANSPORTS_MXPACKET_API_H
#include "abi.h"
#ifdef __KERNEL__
#include <linux/types.h>
typedef u8 mxp_u8;
typedef u32 mxp_u32;
typedef u64 mxp_u64;
#else
#include <stdint.h>
typedef uint8_t mxp_u8;
typedef uint32_t mxp_u32;
typedef uint64_t mxp_u64;
#endif

/* Callbacks return host-order integers representing LE wire words.
 * order() is a full I/O AND local-memory barrier.
 * drain() orders and completes all earlier mailbox writes at the peer-visible
 * SRAM, with same-target safe readback. It must also order subsequent I/O.
 * No callback can fail: an inaccessible device must be fenced by the caller.
 */
struct mxp_ops {
    mxp_u32 (*read32)(void *cookie, mxp_u32 byte_offset);
    void (*write32)(void *cookie, mxp_u32 byte_offset, mxp_u32 word);
    void (*order)(void *cookie);
    void (*drain)(void *cookie);
};
struct mxp_id { mxp_u32 word[4]; };
enum mxp_role { MXP_HOST = 0, MXP_GUEST = 1 };
/* Portable result codes, deliberately independent of Linux errno. */
enum mxp_result {
    MXP_OK = 0, MXP_AGAIN = 1, MXP_SHORT = 2, MXP_NOT_UP = 3,
    MXP_INVALID = 4, MXP_FAULTED = 5
};
#define MXP_READY_READ  1u
#define MXP_READY_WRITE 2u
#define MXP_READY_ERROR 4u
#define MXP_READY_HUP   8u
struct mxp_diag {
    mxp_u64 tx_packets, rx_packets, tx_bytes, rx_bytes;
    mxp_u64 tx_full, rx_empty, rx_short, faults;
    mxp_u32 fault_reason;
};
struct mxp_status {
    mxp_u32 local_state, peer_state, fault_reason, ready;
    mxp_u32 tx_free, rx_used, tx_sequence, rx_sequence;
    struct mxp_id firmware_id, host_nonce, guest_boot_id;
};
/* Header-only implementation and struct mxp live in core.h.
 * Frozen API signatures are specified in protocol.md. No system errno,
 * allocator, locks, ISA helpers, physical mapping or global state are needed.
 */
#endif /* ET_TRANSPORTS_MXPACKET_API_H */
