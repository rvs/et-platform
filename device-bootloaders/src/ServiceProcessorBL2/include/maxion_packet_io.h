/* Copyright (c) 2026 Ainekko, Co.
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef MAXION_PACKET_IO_H
#define MAXION_PACKET_IO_H

#include "etsoc/isa/io.h"

/* The override is used only by the offline MMIO-model test. Production always
 * emits a full device-I/O + local-memory fence, not a CPU acquire/release fence. */
#ifndef MAXION_PACKET_ORDER
#define MAXION_PACKET_ORDER() __asm__ volatile("fence iorw, iorw" ::: "memory")
#endif

static inline void maxion_packet_order(void)
{
    MAXION_PACKET_ORDER();
}

static inline void maxion_packet_drain(uintptr_t same_target)
{
    maxion_packet_order();
    (void)ioread32(same_target);
    maxion_packet_order();
}

#endif
