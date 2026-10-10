/* Copyright (c) 2026 Ainekko, Co.
 * SPDX-License-Identifier: Apache-2.0 */
#include "maxion_packet.h"
#include "maxion_packet_io.h"
#include "config/mgmt_dir_regs.h"

#include "crc32.h"
#include "log.h"
#include "transports/mxpacket/abi.h"
#include "transports/mxpacket/discovery.h"
#include "hwinc/sp_cru_reset.h"
#include <stddef.h>

/* Canonical firmware-owned fault allocation must be agreed by the ABI owner.
 * Do not substitute writes to peer-owned state, PAGE_FLAGS, or reserved words. */
#ifndef MXP_M_FW_FAULT
#error "MX packet firmware lifecycle fault allocation requires ABI-owner integration"
#endif

static int init_attempted;
static volatile int page_initialized; /* observed by the DM task after initial publication */
static int host_map_ready;
static volatile int packet_faulted; /* DM task can terminate the session during late PCI setup */
static int discovery_published;
/* Immutable validated operator-CSPRNG token; no Vault, DMA, timer or fallback. */
static uint32_t firmware_id[4];
static uint32_t dir_crc_words[SP_DEV_INTF_SIZE / sizeof(uint32_t)];

static_assert(MXP_PAGE_BYTES == R_PU_MBOX_PC_MX_SIZE, "PC-MX reservation must be a complete page");
static_assert(ET_PACKET_CAP_PAGE_BYTES == MXP_PAGE_BYTES, "capability must describe the full ABI page");
static_assert(ET_PACKET_CAP_IATU == 4u && ET_PACKET_CAP_BAR == 0u,
              "this implementation qualifies only iATU4 in the unchanged BAR0 aperture");
static_assert(ET_PACKET_CAP_BYTES % 4u == 0, "capability requires aligned words");
static_assert(sizeof(SP_DEV_INTF_REG_s) + ET_PACKET_CAP_BYTES <= SP_DEV_INTF_SIZE,
              "capability must not enter SP SQ");
static_assert(sizeof(SP_DEV_INTF_REG_s) == ET_PACKET_CAP_DIR_OLD_BYTES,
              "existing DIR ABI must remain unchanged");
static_assert(sizeof(SP_DEV_INTF_REG_s) + ET_PACKET_CAP_BYTES == ET_PACKET_CAP_DIR_NEW_BYTES,
              "shared capability total size mismatch");
static_assert(ET_PACKET_CAP_DEVICE_BASE == R_PU_MBOX_PC_MX_BASEADDR, "capability target mismatch");
static_assert(ET_PACKET_CAP_BAR_OFFSET == SP_DEV_INTF_BAR0_SIZE - MXP_PAGE_BYTES,
              "capability must reserve only the untranslated BAR0 final page");

static void packet_write(uint32_t off, uint32_t value)
{
    iowrite32(R_PU_MBOX_PC_MX_BASEADDR + off, value);
}

static void packet_drain(void)
{
    maxion_packet_drain(R_PU_MBOX_PC_MX_BASEADDR + MXP_M_MAGIC);
}

int Maxion_Packet_Initialized(void)
{
    return page_initialized;
}

int Maxion_Packet_Init(void)
{
    static const uint32_t immutable[16] = {
        MXP_PAGE_MAGIC, MXP_ABI_VERSION, MXP_PAGE_BYTES, MXP_META_BYTES,
        MXP_RING_BYTES, MXP_HEADER_BYTES, MXP_MAX_PAYLOAD, MXP_V1_FEATURES,
        0, 0, 0, 0, MXP_H2G_BASE, MXP_G2H_BASE, MXP_GAP_BYTES, 0
    };

    if (!Maxion_Packet_Runtime_Requested())
    {
        return -1; /* SKIP is not initialization failure; ordinary boot is still allowed */
    }
    if (init_attempted || packet_faulted)
    {
        return -1; /* sole initializer, never clear even an apparently idle old session */
    }
    init_attempted = 1;
    if (Maxion_Packet_Get_Initialization_ID(firmware_id) != 0 ||
        !(firmware_id[0] | firmware_id[1] | firmware_id[2] | firmware_id[3]))
    {
        Log_Write(LOG_LEVEL_ERROR, "MXPK: no verified fresh operator identity; leave cap absent\r\n");
        return -1; /* no candidate access or page clear without the verified ID */
    }
    /* Complete the caller's reset-assert write before reservation or SRAM access.
     * This is register readback evidence, not a proof of all silicon quiescence. */
    maxion_packet_order();
    uint32_t core_reset = ioread32(R_SP_CRU_BASEADDR + RESET_MANAGER_RM_MAX_WARM_OFFSET);
    maxion_packet_order();
    if (RESET_MANAGER_RM_MAX_WARM_CORE_RSTN_GET(core_reset) != 0)
    {
        Log_Write(LOG_LEVEL_ERROR, "MXPK: cores not held in reset; refusing initialization\r\n");
        return -1;
    }
    int reservation = Maxion_Packet_Reserve();
    if (reservation != 0)
    {
        return reservation;
    }

    /* PC-MX is exclusively reserved by this opt-in build. No host translation yet,
     * Maxion cores still reset. EVERY word must acquire valid parity before any read. */
    for (uint32_t off = 0; off < MXP_PAGE_BYTES; off += 4)
    {
        packet_write(off, 0);
    }
    packet_drain();
    for (uint32_t off = 0; off < MXP_PAGE_BYTES; off += 4)
    {
        if (ioread32(R_PU_MBOX_PC_MX_BASEADDR + off) != 0)
        {
            Log_Write(LOG_LEVEL_ERROR, "MXPK: full-page initialization readback failed off=%x\r\n", off);
            return -1;
        }
    }
    for (uint32_t word = 0; word < 16; word++)
    {
        packet_write(4u * word, immutable[word]);
    }
    for (uint32_t word = 0; word < 4; word++)
    {
        packet_write(MXP_M_FW_ID + 4u * word, firmware_id[word]);
    }
    packet_drain();
    for (uint32_t word = 0; word < 16; word++)
    {
        uint32_t expected = (word >= MXP_M_FW_ID / 4u && word < MXP_M_FW_ID / 4u + 4u) ?
                            firmware_id[word - MXP_M_FW_ID / 4u] : immutable[word];
        if (ioread32(R_PU_MBOX_PC_MX_BASEADDR + 4u * word) != expected)
        {
            return -1;
        }
    }
    packet_write(MXP_M_PAGE_FLAGS, MXP_PAGE_INITIALIZED);
    packet_drain();
    if (ioread32(R_PU_MBOX_PC_MX_BASEADDR + MXP_M_PAGE_FLAGS) != MXP_PAGE_INITIALIZED)
    {
        return -1;
    }
    page_initialized = 1;
    Log_Write(LOG_LEVEL_CRITICAL, "MXPK: full page parity initialized before Maxion release\r\n");
    return 0;
}

int Maxion_Packet_Configure_Host_Map(uint64_t bar0_base, uint64_t dram_extent)
{
    int result;
    if (!page_initialized || packet_faulted)
    {
        return -1;
    }
    result = Maxion_Packet_Map(bar0_base, dram_extent);
    host_map_ready = result == 0;
    if (result != 0)
    {
        Maxion_Packet_Failstop();
    }
    return result;
}

void Maxion_Packet_Failstop(void)
{
    if (packet_faulted)
    {
        return;
    }
    packet_faulted = 1;
    if (page_initialized)
    {
        /* Firmware owns only this one-way fault word. Preserve both peer states,
         * nonces, acknowledgements, cursors, payloads, and immutable generation. */
        packet_write(MXP_M_FW_FAULT, MXP_FAULT_FIRMWARE);
        packet_drain();
    }
}

static void packet_check_unclaimed(void)
{
    uint32_t stable_passes = 0;
    if (!page_initialized || packet_faulted)
    {
        return;
    }
    /* Host nonce staging/OFFER is not a guest claim. No guest word may be
     * touched, including partial ID/ACK staging before ACCEPT. Sample twice
     * across I/O ordering; a host DOWN->OFFER transition may retry, not revoke.
     *
     * These observations are NOT a proof that a reset drained every old NoC
     * store. Leave every old word intact, and recheck before release. A late
     * partial claim visible to the next guest's read-only attach preflight makes
     * it fail; no reset/rearm can erase that evidence. An arbitrarily delayed
     * store past that preflight cannot be ruled out by sampling. Physical incoming
     * completion remains a parent-reviewed silicon qualification requirement. */
    for (uint32_t attempt = 0; attempt < 3 && stable_passes < 2; attempt++)
    {
        maxion_packet_order();
        uint32_t host_state = ioread32(R_PU_MBOX_PC_MX_BASEADDR + MXP_H_STATE);
        if ((host_state != MXP_STATE_DOWN && host_state != MXP_STATE_OFFER) ||
            ioread32(R_PU_MBOX_PC_MX_BASEADDR + MXP_M_FW_FAULT) != 0)
        {
            Maxion_Packet_Failstop();
            return;
        }
        for (uint32_t off = MXP_G_STATE; off < 0x100u; off += 4)
        {
            if (ioread32(R_PU_MBOX_PC_MX_BASEADDR + off) != 0)
            {
                Maxion_Packet_Failstop();
                return;
            }
        }
        for (uint32_t off = MXP_G2H_BASE; off < MXP_PAGE_BYTES; off += 4)
        {
            if (ioread32(R_PU_MBOX_PC_MX_BASEADDR + off) != 0)
            {
                Maxion_Packet_Failstop();
                return;
            }
        }
        /* ACK/index/fault evidence from the host also means a joined or damaged
         * session, even if its UP publication has not yet become visible here. */
        for (uint32_t off = MXP_H_GUEST_ACK; off <= MXP_H_FAULT; off += 4)
        {
            if (ioread32(R_PU_MBOX_PC_MX_BASEADDR + off) != 0)
            {
                Maxion_Packet_Failstop();
                return;
            }
        }
        maxion_packet_order();
        uint32_t final_host = ioread32(R_PU_MBOX_PC_MX_BASEADDR + MXP_H_STATE);
        if ((final_host != MXP_STATE_DOWN && final_host != MXP_STATE_OFFER) ||
            ioread32(R_PU_MBOX_PC_MX_BASEADDR + MXP_G_STATE) != MXP_STATE_DOWN)
        {
            Maxion_Packet_Failstop();
            return;
        }
        stable_passes = host_state == final_host ? stable_passes + 1u : 0u;
    }
    if (stable_passes != 2)
    {
        Maxion_Packet_Failstop();
    }
}

void Maxion_Packet_After_Stop(void)
{
    if (!page_initialized || packet_faulted)
    {
        return;
    }
    maxion_packet_order();
    uint32_t reset = ioread32(R_SP_CRU_BASEADDR + RESET_MANAGER_RM_MAX_WARM_OFFSET);
    maxion_packet_order();
    if (RESET_MANAGER_RM_MAX_WARM_CORE_RSTN_GET(reset) != 0)
    {
        Maxion_Packet_Failstop();
        return;
    }
    packet_drain();
    packet_check_unclaimed();
}

void Maxion_Packet_Before_Stop(void)
{
    /* Revoke a visible active/partial claim BEFORE resetting its cores. An
     * unclaimed page is only provisionally allowed: inspect again after stop. */
    packet_check_unclaimed();
}

void Maxion_Packet_Before_Wake(void)
{
    /* Wake is not a restart/clear. Still revoke any already-claimed session, but
     * an unclaimed cold-boot page can remain available for the initial guest. */
    packet_check_unclaimed();
}

void Maxion_Packet_Publish(void)
{
    uint32_t descriptor[ET_PACKET_CAP_BYTES / 4u] = {0};
    uint32_t crc = 0;
    const uint32_t old_size = (uint32_t)sizeof(SP_DEV_INTF_REG_s);
    const uint32_t total_size = old_size + ET_PACKET_CAP_BYTES;
    const uint32_t generic_size = (uint32_t)sizeof(SP_DEV_INTF_GENERIC_ATTR_s);
    uint32_t header;

    if (!page_initialized || !host_map_ready || packet_faulted || discovery_published)
    {
        return;
    }
    header = ioread32(SP_DEV_INTF_BASE_ADDR + 4u);
    if ((header & 0xffffu) != old_size ||
        (header >> 16) != SP_DEV_INTF_MEM_REGION_TYPE_NUM ||
        SP_DEV_INTF_MEM_REGION_TYPE_NUM != ET_PACKET_CAP_TYPE)
    {
        Maxion_Packet_Failstop();
        return;
    }
    descriptor[0] = ET_PACKET_CAP_BYTES | (ET_PACKET_CAP_TYPE << 16) | (ET_PACKET_CAP_BAR << 24);
    descriptor[1] = 0; /* Never generic-map as WC, management memory, DMA or P2P. */
    descriptor[2] = (uint32_t)ET_PACKET_CAP_BAR_OFFSET;
    descriptor[3] = (uint32_t)(ET_PACKET_CAP_BAR_OFFSET >> 32);
    descriptor[4] = ET_PACKET_CAP_PAGE_BYTES;
    descriptor[6] = (uint32_t)ET_PACKET_CAP_DEVICE_BASE;
    descriptor[7] = (uint32_t)(ET_PACKET_CAP_DEVICE_BASE >> 32);
    descriptor[ET_PACKET_CAP_MAGIC_OFF / 4u] = ET_PACKET_CAP_MAGIC;
    descriptor[ET_PACKET_CAP_VERSION_OFF / 4u] = ET_PACKET_CAP_VERSION;
    descriptor[ET_PACKET_CAP_FLAGS_OFF / 4u] = ET_PACKET_CAP_READY_FLAGS;
    descriptor[ET_PACKET_CAP_IATU_OFF / 4u] = ET_PACKET_CAP_IATU;
    for (uint32_t word = 0; word < 4; word++)
    {
        descriptor[ET_PACKET_CAP_FW_ID_OFF / 4u + word] = firmware_id[word];
    }
    for (uint32_t word = 0; word < ET_PACKET_CAP_BYTES / 4u; word++)
    {
        iowrite32(SP_DEV_INTF_BASE_ADDR + old_size + 4u * word, descriptor[word]);
    }
    maxion_packet_drain(SP_DEV_INTF_BASE_ADDR);
    /* Existing CRC convention excludes generic attributes. Copy via aligned32 I/O,
     * rather than letting crc32 perform byte reads of parity-protected SRAM. */
    for (uint32_t off = generic_size; off < total_size; off += 4)
    {
        dir_crc_words[(off - generic_size) / 4u] = ioread32(SP_DEV_INTF_BASE_ADDR + off);
    }
    crc32(dir_crc_words, total_size - generic_size, &crc);
    iowrite32(SP_DEV_INTF_BASE_ADDR + offsetof(SP_DEV_INTF_GENERIC_ATTR_s, crc32), crc);
    maxion_packet_drain(SP_DEV_INTF_BASE_ADDR);
    iowrite32(SP_DEV_INTF_BASE_ADDR + 4u,
              total_size | ((SP_DEV_INTF_MEM_REGION_TYPE_NUM + 1u) << 16));
    maxion_packet_drain(SP_DEV_INTF_BASE_ADDR);
    discovery_published = 1;
    Log_Write(LOG_LEVEL_CRITICAL, "MXPK: safe SP DIR capability published size=%u count=%u\r\n",
              total_size, SP_DEV_INTF_MEM_REGION_TYPE_NUM + 1u);
}
