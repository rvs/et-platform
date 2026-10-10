/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause)
 * Identical Linux packet ioctl on host and guest; fixed width, no pointers.
 */
#ifndef ET_TRANSPORTS_MXPACKET_UAPI_H
#define ET_TRANSPORTS_MXPACKET_UAPI_H
#include <linux/types.h>
#include <linux/ioctl.h>
#define MXP_INFO_VERSION 1u
#define MXP_INFO_BYTES 192u
#define MXP_INFO_RAW_TIME_VALID 1u /* guest CSR_TIME sample, never host TSC */
struct mxp_info {
    __u32 version, size, role, local_state;
    __u32 peer_state, fault_reason, ready, flags;
    __u32 firmware_id[4], host_nonce[4], guest_boot_id[4];
    __u32 tx_free, rx_used, tx_sequence, rx_sequence;
    __aligned_u64 raw_time;
    __aligned_u64 tx_packets, rx_packets, tx_bytes, rx_bytes;
    __aligned_u64 tx_full, rx_empty, rx_short, faults;
    __u32 reserved[6]; /* output zero; extensibility requires new version */
};
#define MXP_IOC_GET_INFO _IOR('M', 0x70, struct mxp_info)
/* One-way local shutdown: drain, stop all packet MMIO/work and wake waiters.
 * No peer reset, page clear, renegotiation or core/card reset. GET_INFO remains
 * available on an existing fd; packet delivery across shutdown is not promised.
 */
#define MXP_IOC_QUIESCE _IO('M', 0x71)
#endif
