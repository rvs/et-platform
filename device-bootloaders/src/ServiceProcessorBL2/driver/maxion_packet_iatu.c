/* Copyright (c) 2026 Ainekko, Co.
 * SPDX-License-Identifier: Apache-2.0 */
/*
 * EXPERIMENTAL BOOT-ONLY VERIFICATION, NOT A SILICON CAPACITY CLAIM.
 * The generated register map describes iATU4, but implemented region count
 * is not established. This code is opt-in and requires parent hardware review.
 * A nonresponding MMIO access may still trap; no timeout can make that safe.
 */
#include "maxion_packet.h"
#include "config/mgmt_build_config.h"
#include "hwinc/pcie0_dbi_slv.h"
#include "maxion_packet_io.h"
#include "log.h"

#define IATU_POLL_LIMIT 1000u
#define IATU_WORD_COUNT 8u
#define PACKET_PCIE_DBI_BASE R_PCIE0_DBI_SLV_BASEADDR

/* Use generated addresses, not guessed unrolled strides. */
#define IATU_REGISTERS(n) { \
    PE0_DWC_EP_PCIE_CTL_DBI_SLAVE_PF0_ATU_CAP_IATU_REGION_CTRL_1_OFF_INBOUND_##n##_ADDRESS, \
    PE0_DWC_EP_PCIE_CTL_DBI_SLAVE_PF0_ATU_CAP_IATU_REGION_CTRL_2_OFF_INBOUND_##n##_ADDRESS, \
    PE0_DWC_EP_PCIE_CTL_DBI_SLAVE_PF0_ATU_CAP_IATU_LWR_BASE_ADDR_OFF_INBOUND_##n##_ADDRESS, \
    PE0_DWC_EP_PCIE_CTL_DBI_SLAVE_PF0_ATU_CAP_IATU_UPPER_BASE_ADDR_OFF_INBOUND_##n##_ADDRESS, \
    PE0_DWC_EP_PCIE_CTL_DBI_SLAVE_PF0_ATU_CAP_IATU_LIMIT_ADDR_OFF_INBOUND_##n##_ADDRESS, \
    PE0_DWC_EP_PCIE_CTL_DBI_SLAVE_PF0_ATU_CAP_IATU_LWR_TARGET_ADDR_OFF_INBOUND_##n##_ADDRESS, \
    PE0_DWC_EP_PCIE_CTL_DBI_SLAVE_PF0_ATU_CAP_IATU_UPPER_TARGET_ADDR_OFF_INBOUND_##n##_ADDRESS, \
    PE0_DWC_EP_PCIE_CTL_DBI_SLAVE_PF0_ATU_CAP_IATU_UPPR_LIMIT_ADDR_OFF_INBOUND_##n##_ADDRESS \
}

static const uintptr_t iatu_regs[5][IATU_WORD_COUNT] = {
    IATU_REGISTERS(0), IATU_REGISTERS(1), IATU_REGISTERS(2),
    IATU_REGISTERS(3), IATU_REGISTERS(4)
};
static uint32_t saved_active[4][IATU_WORD_COUNT];
static int map_attempted;
static int reserve_attempted;
static int region_reserved;
static int active_unchanged(void);

static int restore_dbi_guard(uint32_t original)
{
    const uintptr_t address = PACKET_PCIE_DBI_BASE +
        PE0_DWC_EP_PCIE_CTL_DBI_SLAVE_PF0_PORT_LOGIC_MISC_CONTROL_1_OFF_ADDRESS;
    iowrite32(address, original);
    maxion_packet_drain(address);
    return ioread32(address) == original;
}

int Maxion_Packet_Reserve(void)
{
    const uint32_t enable =
        PE0_DWC_EP_PCIE_CTL_DBI_SLAVE_PF0_ATU_CAP_IATU_REGION_CTRL_2_OFF_INBOUND_4_REGION_EN_SET((uint32_t)1u);
    const uintptr_t guard_address = PACKET_PCIE_DBI_BASE +
        PE0_DWC_EP_PCIE_CTL_DBI_SLAVE_PF0_PORT_LOGIC_MISC_CONTROL_1_OFF_ADDRESS;
    static const uint32_t patterns[IATU_WORD_COUNT][2] = {
        {0, PE0_DWC_EP_PCIE_CTL_DBI_SLAVE_PF0_ATU_CAP_IATU_REGION_CTRL_1_OFF_INBOUND_4_INCREASE_REGION_SIZE_SET(1u)},
        {0, PE0_DWC_EP_PCIE_CTL_DBI_SLAVE_PF0_ATU_CAP_IATU_REGION_CTRL_2_OFF_INBOUND_4_MATCH_MODE_SET(1u)},
        {0x1000u, 0x2000u}, {1u, 2u}, {0x1fffu, 0x2fffu},
        {0x1000u, 0x2000u}, {1u, 2u}, {1u, 2u}
    };
    uint32_t candidate[IATU_WORD_COUNT];
    uint32_t original_guard;
    uint32_t open_guard;
    int result = 0;

    if (!Maxion_Packet_Runtime_Requested())
    {
        return -1; /* no candidate or even diagnostic controller reads while SKIPPED */
    }
    if (reserve_attempted)
    {
        return -1;
    }
    reserve_attempted = 1;
    /* A late alias comparison would discover corruption after ACTIVE translation
     * writes. Qualify index independence now, while ALL legacy windows are disabled.
     * No legacy window is disabled or restored here: a retained one aborts boot. */
    for (uint32_t region = 0; region < 4; region++)
    {
        for (uint32_t word = 0; word < IATU_WORD_COUNT; word++)
        {
            saved_active[region][word] =
                ioread32(PACKET_PCIE_DBI_BASE + iatu_regs[region][word]);
        }
        if (saved_active[region][1] & enable)
        {
            Log_Write(LOG_LEVEL_ERROR, "MXPK: retained iATU%u; cold boot required\r\n", region);
            return -2;
        }
    }
    for (uint32_t word = 0; word < IATU_WORD_COUNT; word++)
    {
        candidate[word] = ioread32(PACKET_PCIE_DBI_BASE + iatu_regs[4][word]);
    }
    if (candidate[1] & enable)
    {
        Log_Write(LOG_LEVEL_ERROR, "MXPK: active iATU4, refusing SRAM initialization\r\n");
        return -2;
    }
    if (!active_unchanged())
    {
        return -2;
    }
    for (uint32_t word = 0; word < IATU_WORD_COUNT; word++)
    {
        if (candidate[word] == UINT32_MAX ||
            ioread32(PACKET_PCIE_DBI_BASE + iatu_regs[4][word]) != candidate[word])
        {
            return -1;
        }
    }
    original_guard = ioread32(guard_address);
    if (original_guard == UINT32_MAX || ioread32(guard_address) != original_guard)
    {
        return -1;
    }
    open_guard =
        PE0_DWC_EP_PCIE_CTL_DBI_SLAVE_PF0_PORT_LOGIC_MISC_CONTROL_1_OFF_DBI_RO_WR_EN_MODIFY(
            original_guard, 1u);
    iowrite32(guard_address, open_guard);
    maxion_packet_drain(guard_address);
    if (ioread32(guard_address) != open_guard)
    {
        return restore_dbi_guard(original_guard) ? -1 : -2;
    }

    for (uint32_t word = 0; word < IATU_WORD_COUNT && result == 0; word++)
    {
        for (uint32_t pattern = 0; pattern < 2; pattern++)
        {
            iowrite32(PACKET_PCIE_DBI_BASE + iatu_regs[4][word], patterns[word][pattern]);
            maxion_packet_order();
            uint32_t observed = ioread32(PACKET_PCIE_DBI_BASE + iatu_regs[4][word]);
            if (!active_unchanged() ||
                (ioread32(PACKET_PCIE_DBI_BASE + iatu_regs[4][1]) & enable))
            {
                result = -2; /* never write possibly aliased translations again */
                break;
            }
            if (observed != patterns[word][pattern])
            {
                result = -1;
                break;
            }
        }
        if (result == -2)
        {
            break;
        }
        /* Candidate was disabled throughout; restore exact original field before
         * testing the next one. Do not adopt a retained disabled configuration. */
        iowrite32(PACKET_PCIE_DBI_BASE + iatu_regs[4][word], candidate[word]);
        maxion_packet_order();
        if (!active_unchanged() ||
            ioread32(PACKET_PCIE_DBI_BASE + iatu_regs[4][word]) != candidate[word] ||
            (ioread32(PACKET_PCIE_DBI_BASE + iatu_regs[4][1]) & enable))
        {
            result = -2;
        }
    }
    if (!restore_dbi_guard(original_guard))
    {
        result = -2;
    }
    if (result != 0)
    {
        Log_Write(LOG_LEVEL_ERROR, "MXPK: cold disabled-register qualification failed %d\r\n", result);
        return result;
    }
    region_reserved = 1;
    Log_Write(LOG_LEVEL_CRITICAL, "MXPK: cold iATU4 independence verified/restored; legacy0..3 disabled\r\n");
    return 0;
}

static void packet_iatu_fence(void)
{
    maxion_packet_order();
}

static int active_unchanged(void)
{
    for (uint32_t region = 0; region < 4; region++)
    {
        for (uint32_t word = 0; word < IATU_WORD_COUNT; word++)
        {
            if (ioread32(PACKET_PCIE_DBI_BASE + iatu_regs[region][word]) != saved_active[region][word])
            {
                Log_Write(LOG_LEVEL_ERROR, "MXPK: iATU%u word%u changed; abort boot\r\n", region, word);
                return 0;
            }
        }
    }
    return 1;
}

int Maxion_Packet_Map(uint64_t bar0_base, uint64_t dram_extent)
{
    const uint64_t page_size = R_PU_MBOX_PC_MX_SIZE;
    const uint64_t offset = SP_DEV_INTF_BAR0_SIZE - page_size;
    const uint32_t enable =
        PE0_DWC_EP_PCIE_CTL_DBI_SLAVE_PF0_ATU_CAP_IATU_REGION_CTRL_2_OFF_INBOUND_4_REGION_EN_SET((uint32_t)1u);
    uint64_t base;
    uint64_t limit;
    uint32_t expected[IATU_WORD_COUNT];
    uint32_t readback = 0;

    if (!Maxion_Packet_Runtime_Requested() || !region_reserved || map_attempted)
    {
        return -1; /* never retarget/recover a live translation */
    }
    map_attempted = 1;
    if (!bar0_base || (bar0_base & (SP_DEV_INTF_BAR0_SIZE - 1)) ||
        bar0_base > UINT64_MAX - SP_DEV_INTF_BAR0_SIZE ||
        !dram_extent || dram_extent > offset)
    {
        Log_Write(LOG_LEVEL_ERROR, "MXPK: BAR0/DDR reservation bounds rejected\r\n");
        return -1;
    }
    base = bar0_base + offset;
    limit = base + page_size - 1;
    for (uint32_t region = 0; region < 4; region++)
    {
        for (uint32_t word = 0; word < IATU_WORD_COUNT; word++)
        {
            saved_active[region][word] = ioread32(PACKET_PCIE_DBI_BASE + iatu_regs[region][word]);
        }
    }
    if (ioread32(PACKET_PCIE_DBI_BASE + iatu_regs[4][1]) & enable)
    {
        Log_Write(LOG_LEVEL_ERROR, "MXPK: iATU4 already enabled, refusing ownership\r\n");
        return -1;
    }
    expected[0] =
        PE0_DWC_EP_PCIE_CTL_DBI_SLAVE_PF0_ATU_CAP_IATU_REGION_CTRL_1_OFF_INBOUND_4_INCREASE_REGION_SIZE_SET(1);
    expected[1] = enable; /* address-match mode, memory TLP type0 */
    expected[2] = (uint32_t)base;
    expected[3] = (uint32_t)(base >> 32);
    expected[4] = (uint32_t)limit;
    expected[5] = (uint32_t)R_PU_MBOX_PC_MX_BASEADDR;
    expected[6] = (uint32_t)((uint64_t)R_PU_MBOX_PC_MX_BASEADDR >> 32);
    expected[7] = (uint32_t)(limit >> 32);


    for (uint32_t word = 0; word < IATU_WORD_COUNT; word++)
    {
        if (word == 1)
        {
            continue; /* enable only after every address field verifies */
        }
        iowrite32(PACKET_PCIE_DBI_BASE + iatu_regs[4][word], expected[word]);
        packet_iatu_fence();
        readback = ioread32(PACKET_PCIE_DBI_BASE + iatu_regs[4][word]);
        if (!active_unchanged())
        {
            return -2; /* do not write possibly-aliased registers again */
        }
        if (readback != expected[word])
        {
            Log_Write(LOG_LEVEL_ERROR, "MXPK: iATU4 word%u readback %x expected %x\r\n",
                      word, readback, expected[word]);
            return -1; /* still disabled */
        }
    }
    iowrite32(PACKET_PCIE_DBI_BASE + iatu_regs[4][1], enable);
    packet_iatu_fence();
    for (uint32_t poll = 0; poll < IATU_POLL_LIMIT; poll++)
    {
        readback = ioread32(PACKET_PCIE_DBI_BASE + iatu_regs[4][1]);
        if (readback == enable)
        {
            break;
        }
    }
    if (!active_unchanged())
    {
        return -2;
    }
    for (uint32_t word = 0; word < IATU_WORD_COUNT; word++)
    {
        if (ioread32(PACKET_PCIE_DBI_BASE + iatu_regs[4][word]) != expected[word])
        {
            /* Our previously-disabled region only. No active region0..3 writes. */
            iowrite32(PACKET_PCIE_DBI_BASE + iatu_regs[4][1], 0);
            packet_iatu_fence();
            uint32_t disabled = enable;
            for (uint32_t poll = 0; poll < IATU_POLL_LIMIT; poll++)
            {
                disabled = ioread32(PACKET_PCIE_DBI_BASE + iatu_regs[4][1]);
                if (!(disabled & enable))
                {
                    break;
                }
            }
            Log_Write(LOG_LEVEL_ERROR, "MXPK: iATU4 enable/fields failed ctrl2=%x disable=%x\r\n",
                      readback, disabled);
            return active_unchanged() && !(disabled & enable) ? -1 : -2;
        }
    }
    Log_Write(LOG_LEVEL_CRITICAL,
              "MXPK: boot-verified iATU4 base=%lx limit=%lx target=%x ctrl2=%x preserved0..3\r\n",
              base, limit, (uint32_t)R_PU_MBOX_PC_MX_BASEADDR, readback);
    return 0;
}
