/* Copyright (c) 2026 Ainekko, Co.
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef MODEL_IO_H
#define MODEL_IO_H
#include <stdint.h>
uint32_t model_read32(uintptr_t addr);
void model_write32(uintptr_t addr, uint32_t value);
void model_order(void);
static inline uint32_t ioread32(uintptr_t addr) { return model_read32(addr); }
static inline void iowrite32(uintptr_t addr, uint32_t value) { model_write32(addr,value); }
#define MAXION_PACKET_ORDER() model_order()
#endif
