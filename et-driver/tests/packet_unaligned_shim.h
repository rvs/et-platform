/* SPDX-License-Identifier: GPL-2.0 */
/* Supplied ONLY by the version-appropriate unaligned header in the test runner. */
#ifndef ET_PACKET_UNALIGNED_SHIM_H
#define ET_PACKET_UNALIGNED_SHIM_H
#include "packet_kernel_shim.h"
static inline void put_unaligned_le32(u32 value,void *address) {
    u8 *p=address; p[0]=value; p[1]=value>>8; p[2]=value>>16; p[3]=value>>24;
}
static inline u32 get_unaligned_le32(const void *address) {
    const u8 *p=address;
    return (u32)p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);
}
#endif
