/* Copyright (c) 2026 Ainekko, Co.
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef MAXION_PACKET_H
#define MAXION_PACKET_H

#include <stdint.h>

#ifndef MAXION_PACKET_ENABLE
#define MAXION_PACKET_ENABLE 0
#endif

#if MAXION_PACKET_ENABLE
/* Physical SP-UART challenge, once per boot, DEFAULT SKIP. This is NOT a DM,
 * flash or retained flag. No risky access is allowed until it succeeds. */
int Maxion_Packet_Request_Arm(void);
int Maxion_Packet_Runtime_Requested(void);
/* 0 on success; unavailable until SECOND arm response verifies. Token hex bytes
 * in textual order become four little-endian numeric wire words. */
int Maxion_Packet_Get_Initialization_ID(uint32_t out[4]);
/* Boot-only reservation/initialization. Never call after releasing Maxion cores. */
int Maxion_Packet_Init(void);
int Maxion_Packet_Initialized(void);
/* Reject an already-active candidate translation BEFORE any SRAM clearing. */
int Maxion_Packet_Reserve(void);
/* Boot-only iATU4 verification: 0 success, -1 unavailable, -2 preservation/disable failure.
 * DBI write-enable must already be set by PCI setup; existing regions are never written. */
int Maxion_Packet_Map(uint64_t bar0_base, uint64_t dram_extent);
int Maxion_Packet_Configure_Host_Map(uint64_t bar0_base, uint64_t dram_extent);
/* Publish discovery only after ordinary PCI/MSI startup has completed. */
void Maxion_Packet_Publish(void);
/* One-way session fault; does not reset any peer-owned state or data. */
void Maxion_Packet_Failstop(void);
/* Preserve an entirely unclaimed page for cold hello -> staged Linux. Never
 * reset any word. A claimed/partial/uncertain page becomes terminal instead. */
void Maxion_Packet_After_Stop(void);
void Maxion_Packet_Before_Stop(void);
void Maxion_Packet_Before_Wake(void);
#else
static inline void Maxion_Packet_Failstop(void) {}
static inline void Maxion_Packet_After_Stop(void) {}
static inline void Maxion_Packet_Before_Stop(void) {}
static inline void Maxion_Packet_Before_Wake(void) {}
#endif

#endif
