/************************************************************************
* Copyright (c) 2025 Ainekko, Co.
* SPDX-License-Identifier: Apache-2.0
************************************************************************/
/*! \file maxion_configuration.c
    \brief A C module that implements the maxion shire configuration services.

    Public interfaces:
    Maxion_Shire_Channel_Enable
    Maxion_Set_BootVector
    Maxion_Init
    Maxion_Fill_Bootram_With_Nops
    Maxion_Initialize_Boot_Code
    Maxion_Set_Boot_Params
    Maxion_Clear_Boot_Status
    Maxion_Read_Mtime
    Maxion_Load_Next_Stage
    Maxion_Report_Boot_Status
    Maxion_Boot

    Boot protocol (see src/Maxion/Bootrom/bootrom.S for the authoritative
    description): the SP copies the boot stub into the 8 KiB Maxion boot RAM,
    writes a parameter block at boot RAM + MAXION_BOOT_PARAM_OFFSET (next-stage
    entry, DTB, hart mask, flags, probe address), clears the Maxion->SP mailbox
    and releases the Maxion core resets.  The stub reports progress, CPU ids
    and any trap into the mailbox, prints a banner on PU UART1 and jumps to the
    next stage (e.g. OpenSBI) with a0 = hartid, a1 = DTB.
*/
/***********************************************************************/
#include "log.h"

#include "hwinc/etsoc_shire_other_esr.h"
#include "hwinc/etsoc_shire_cache_esr.h"
#include "hwinc/hal_device.h"
#include "hwinc/sp_cru_reset.h"
#include "hwinc/sp_misc.h"
#include "esr.h"

#include "bl2_sp_pll.h"
#include "bl2_pmic_controller.h"
#include "bl2_reset.h"
#include "thermal_pwr_mgmt.h"
#include "bl_error_code.h"
#include "bl2_flash_fs.h"
#include "bl2_firmware_loader.h"
#include "etsoc/isa/io.h"
#include "etsoc/drivers/serial/serial.h"
#include "bl2_main.h"
#include "FreeRTOS.h"
#include "task.h"

#include "delays.h"
#include <string.h>
#include <stddef.h>

#include "maxion_configuration.h"
#include "maxion_packet.h"
#include "maxion_packet_io.h"
#include "maxion_bootrom.h"
#include "bl2_cache_control.h" /* SC_BANK_NUM */

/*! \def SC_BANK_BROADCAST
    \brief Shire cache bank broadcast ID
*/
#ifndef SC_BANK_BROADCAST
#define SC_BANK_BROADCAST 0xFu
#endif

/*! \def SC_BANK_SIZE
    \brief Shire cache bank size (1MB)
*/
#ifndef SC_BANK_SIZE
#define SC_BANK_SIZE 0x400u
#endif

/*! \def SHIRE_ID_IOSHIRE
    \brief Shire ID for IOSHIRE (254)
*/
#ifndef SHIRE_ID_IOSHIRE
#define SHIRE_ID_IOSHIRE 0xFE
#endif

#ifndef SUB_REGION_ADDR
#define SUB_REGION_ADDR 0x02
#endif

#ifndef MASK_ALL_NEIGHBOURHOODS
#define MASK_ALL_NEIGHBOURHOODS 0xF
#endif

#define RISCV_NOP_INSTRUCTION_ENCODING (uint32_t)0x00000013

/* A failed eviction is terminal until full-card reset. */
static int maxion_eviction_failed;

inline __attribute__((always_inline)) uint8_t get_highest_set_bit_offset(uint64_t shire_mask)
{
    return (uint8_t)(63 - __builtin_clzl(shire_mask));
}

void Maxion_Shire_Channel_Enable(void)
{
    /* Maxion Shire Channel enable*/

    volatile uint64_t *pEsr = esr_address_new(PP_MACHINE, SHIRE_ID_IOSHIRE, REGION_OTHER,
                                              SUB_REGION_ADDR,
                                              ETSOC_SHIRE_OTHER_ESR_SHIRE_CONFIG_ADDRESS, 0x0);

    *pEsr = ETSOC_SHIRE_OTHER_ESR_SHIRE_CONFIG_RESET_VALUE |
            ETSOC_SHIRE_OTHER_ESR_SHIRE_CONFIG_NEIGH_EN_SET(MASK_ALL_NEIGHBOURHOODS) |
            ETSOC_SHIRE_OTHER_ESR_SHIRE_CONFIG_CACHE_EN_SET(1) |
            ETSOC_SHIRE_OTHER_ESR_SHIRE_CONFIG_SHIRE_ID_SET(SHIRE_ID_IOSHIRE);
}

void Maxion_Shire_Cache_Partition(void)
{
    volatile uint64_t *pEsr;

    uint64_t scp_ctl_value;
    uint64_t l2_ctl_value;
    uint64_t l3_ctl_value;
    uint16_t set_mask;
    uint16_t tag_mask;
    uint8_t high_bit;

    /* Disable L3 and SCP */
    scp_ctl_value = ETSOC_SHIRE_CACHE_ESR_SC_SCP_CACHE_CTL_ESR_SC_SCP_SET_SIZE_SET(0);
    l3_ctl_value = ETSOC_SHIRE_CACHE_ESR_SC_L3_CACHE_CTL_ESR_SC_L3_SET_SIZE_SET(0);

    /* L2 calculation */
    high_bit = get_highest_set_bit_offset((uint64_t)SC_BANK_SIZE);
    set_mask = (uint16_t)((0x1u << high_bit) - 0x1u);
    tag_mask = ((0x1u << high_bit) == SC_BANK_SIZE) ?
                   (uint16_t)((0x1u << high_bit) - 0x1u) :
                   (uint16_t)((0x1u << (high_bit - 0x1u)) - 0x1u);

    l2_ctl_value = ETSOC_SHIRE_CACHE_ESR_SC_L2_CACHE_CTL_ESR_SC_L2_SET_BASE_SET(0) |
                   ETSOC_SHIRE_CACHE_ESR_SC_L2_CACHE_CTL_ESR_SC_L2_SET_SIZE_SET(SC_BANK_SIZE) |
                   ETSOC_SHIRE_CACHE_ESR_SC_L2_CACHE_CTL_ESR_SC_L2_SET_MASK_SET(set_mask) |
                   ETSOC_SHIRE_CACHE_ESR_SC_L2_CACHE_CTL_ESR_SC_L2_TAG_MASK_SET(tag_mask);

    /* Set scp cache ctrl */
    write_esr_new(PP_MACHINE, SHIRE_ID_IOSHIRE, REGION_OTHER, ESR_OTHER_SUBREGION_CACHE,
                  ETSOC_SHIRE_CACHE_ESR_SC_SCP_CACHE_CTL_ADDRESS, scp_ctl_value, SC_BANK_BROADCAST);

    /* Set l2 cache ctrl */
    write_esr_new(PP_MACHINE, SHIRE_ID_IOSHIRE, REGION_OTHER, ESR_OTHER_SUBREGION_CACHE,
                  ETSOC_SHIRE_CACHE_ESR_SC_L2_CACHE_CTL_ADDRESS, l2_ctl_value, SC_BANK_BROADCAST);

    /* Set l3 cache ctrl */
    write_esr_new(PP_MACHINE, SHIRE_ID_IOSHIRE, REGION_OTHER, ESR_OTHER_SUBREGION_CACHE,
                  ETSOC_SHIRE_CACHE_ESR_SC_L3_CACHE_CTL_ADDRESS, l3_ctl_value, SC_BANK_BROADCAST);

    /* Print out cache ctrl registers */
    pEsr = esr_address_new(PP_MACHINE, SHIRE_ID_IOSHIRE, REGION_OTHER, ESR_OTHER_SUBREGION_CACHE,
                           ETSOC_SHIRE_CACHE_ESR_SC_L2_CACHE_CTL_ADDRESS, 0x0);
    Log_Write(LOG_LEVEL_DEBUG, "\tSC_L2_CACHE_CTL: 0x%lx\r\n", *pEsr);
    pEsr = esr_address_new(PP_MACHINE, SHIRE_ID_IOSHIRE, REGION_OTHER, ESR_OTHER_SUBREGION_CACHE,
                           ETSOC_SHIRE_CACHE_ESR_SC_L3_CACHE_CTL_ADDRESS, 0x0);
    Log_Write(LOG_LEVEL_DEBUG, "\tSC_L3_CACHE_CTL: 0x%lx\r\n", *pEsr);
    pEsr = esr_address_new(PP_MACHINE, SHIRE_ID_IOSHIRE, REGION_OTHER, ESR_OTHER_SUBREGION_CACHE,
                           ETSOC_SHIRE_CACHE_ESR_SC_SCP_CACHE_CTL_ADDRESS, 0x0);
    Log_Write(LOG_LEVEL_DEBUG, "\tSC_SCP_CACHE_CTL: 0x%lx\r\n", *pEsr);
}

void Maxion_Set_BootVector(uint64_t address)
{
    iowrite32(R_SP_MISC_BASEADDR + SPIO_MISC_ESR_MAX_RESET_BOOT_VECTOR_LO_OFFSET,
              (uint32_t)(address & 0xFFFFFFFF));
    iowrite32(R_SP_MISC_BASEADDR + SPIO_MISC_ESR_MAX_RESET_BOOT_VECTOR_HI_OFFSET,
              (uint32_t)((address >> 32) & 0xFFFFFFFF));
}

void Maxion_Fill_Bootram_With_Nops(void)
{
    for (uint32_t *pInstr = (uint32_t *)R_MX_ROM_BASEADDR;
         pInstr < (uint32_t *)(R_MX_ROM_BASEADDR + R_MX_ROM_SIZE); pInstr++)
    {
        *pInstr = RISCV_NOP_INSTRUCTION_ENCODING;
    }
}

void Maxion_SetVoltage(uint8_t voltage)
{
    pmic_set_voltage(MODULE_MAXION, voltage);
    US_DELAY_GENERIC(5000)
    pmic_get_voltage(MODULE_MAXION, &voltage);
    Log_Write(LOG_LEVEL_INFO, "Overriding MAXION -> 850mV(0x%X)\n", voltage);
}

int Maxion_Configure_PLL_Core(uint8_t mode)
{
    return configure_maxion_pll_core(mode);
}

int Maxion_Configure_PLL_Uncore(uint8_t mode)
{
    return configure_maxion_pll_uncore(mode);
}

int Maxion_Init(uint8_t pllModeUncore, uint8_t pllModeCore)
{
    int status = 0;

    /* Setting the MAXION voltages */
    if (Thermal_Pwr_Mgmt_Validate_Vmin_Lut((const char *)&(
            get_service_processor_bl2_data()
                ->flash_fs_bl2_info.asset_config_data.persistent_config.vmin_lut[0])) ==
        STATUS_SUCCESS)
    {
        Maxion_SetVoltage(flash_fs_get_mxn_boot_voltage());
    }
    else
    {
        Log_Write(LOG_LEVEL_WARNING,
                  "Invalid VMIN LUT! System will use predefined default boot voltages!\n");
        Maxion_SetVoltage(MXN_DEFAULT_BOOT_VOLTAGE);
    }

    Maxion_Reset_Cold_Release();

    Maxion_Reset_Warm_Uncore_Release();

    Maxion_Shire_Channel_Enable();

    Maxion_Shire_Cache_Partition();

    Maxion_Reset_PLL_Uncore_Release();

    Maxion_Reset_PLL_Core_Release();

    status = Maxion_Configure_PLL_Uncore(pllModeUncore);
    if (SUCCESS != status)
    {
        Log_Write(LOG_LEVEL_ERROR, "Error programming Maxion Uncore PLL\r\n");
        return status;
    }

    status = Maxion_Configure_PLL_Core(pllModeCore);
    if (SUCCESS != status)
    {
        Log_Write(LOG_LEVEL_ERROR, "Error programming Maxion Core PLL\r\n");
        return status;
    }

    return SUCCESS;
}

void Maxion_Initialize_Boot_Code(void)
{
    memcpy((void *)R_MX_ROM_BASEADDR, gs_maxion_bootrom_bin, gs_maxion_bootrom_bin_len);
}

void Maxion_Check_If_Booted(void)
{
    volatile uint32_t *pCheck = (uint32_t *)(R_PU_MBOX_MX_SP_BASEADDR);
    if (*pCheck == 0xDEADBEEF)
    {
        Log_Write(LOG_LEVEL_CRITICAL, "MAXION has booted!\r\n");
    }
    else
    {
        Log_Write(LOG_LEVEL_CRITICAL, "MAXION did not boot!\r\n");
    }
}

/* Parameter block consumed by the boot stub (bootrom.S), boot RAM + 0x1F80. */
#define MAXION_BOOT_PARAM_OFFSET 0x1F80u
#define MAXION_BOOT_PARAM_MAGIC  0x3150544F4F42584DULL /* "MXBOOTP1" */

/* Mailbox (R_PU_MBOX_MX_SP) layout written by the boot stub. */
#define MAXION_MB_MAGIC      0x000u
#define MAXION_MB_STAGE      0x008u /* u64[4], slot = mhartid & 3 */
#define MAXION_MB_HARTID     0x028u /* u64[4] raw mhartid per slot */
#define MAXION_MB_TRAP_HART  0x048u
#define MAXION_MB_TRAP_CAUSE 0x050u
#define MAXION_MB_TRAP_EPC   0x058u
#define MAXION_MB_TRAP_TVAL  0x060u
#define MAXION_MB_TRAP_COUNT 0x068u
#define MAXION_MB_AMO        0x0B0u
#define MAXION_MB_LRSC       0x0B8u
#define MAXION_MB_NEXT_MARK  0x0F0u /* next stage progress marker (u32) + 0xF8 mcause, 0x100 mepc, 0x108 mtval */
#define MAXION_MB_PROBE      0x080u
#define MAXION_MB_MISA       0x088u
#define MAXION_MB_MVENDORID  0x090u
#define MAXION_MB_MARCHID    0x098u
#define MAXION_MB_MIMPID     0x0A0u
#define MAXION_MB_MTIME      0x0A8u
#define MAXION_MB_CSRTEST    0x120u /* 13 x {u64 status, u64 value|mcause}, see bootrom.S step 5b */
#define MAXION_MB_MTVEC      0x0C0u
#define MAXION_MB_TRAP_SEEN  0x0C8u
#define MAXION_MB_DRET       0x0D0u /* u32[4] per hart: 0xD1 before, 0xD2 after the stub's dret */
#define MAXION_MB_CSRTEST_N  14u
#define MAXION_MB_STATUS_SIZE 0x200u

#define MAXION_MTIME_ADDR (R_MX_CLINT_BASEADDR + 0xBFF8u)

static inline uint64_t mbox_read64(uint32_t offset)
{
    /* the mailbox SRAM is used with 32-bit accesses everywhere else */
    uint64_t lo = ioread32(R_PU_MBOX_MX_SP_BASEADDR + offset);
    uint64_t hi = ioread32(R_PU_MBOX_MX_SP_BASEADDR + offset + 4);
    return lo | (hi << 32);
}

void Maxion_Set_Boot_Params(uint64_t entry, uint64_t dtb, uint64_t hartmask, uint64_t flags,
                            uint64_t probe)
{
    volatile uint64_t *p = (volatile uint64_t *)(R_MX_ROM_BASEADDR + MAXION_BOOT_PARAM_OFFSET);

    p[0] = 0; /* invalidate while updating */
    p[1] = entry;
    p[2] = dtb;
    p[3] = hartmask;
    p[4] = flags;
    p[5] = probe;
    p[0] = MAXION_BOOT_PARAM_MAGIC;
}

int Maxion_Wake_Harts(uint64_t hartmask)
{
#if MAXION_PACKET_ENABLE
    if (Maxion_Packet_Runtime_Requested() && !Maxion_Packet_Initialized())
    {
        return -1;
    }
#endif
    if (maxion_eviction_failed)
    {
        return -1;
    }
    /* Secondary harts sleep in wfi inside the boot stub; a pending CLINT software
       interrupt ends the wfi (they never take it, mstatus.MIE == 0). */
    for (uint32_t hart = 0; hart < 4; hart++)
    {
        if (hartmask & (1u << hart))
        {
            iowrite32(R_MX_CLINT_BASEADDR + 4u * hart, 1);
        }
    }
    return 0;
}

void Maxion_Clear_Boot_Status(void)
{
    for (uint32_t off = 0; off < MAXION_MB_STATUS_SIZE; off += 4)
    {
        iowrite32(R_PU_MBOX_MX_SP_BASEADDR + off, 0);
    }
}

uint64_t Maxion_Read_Mtime(void)
{
    return ioread64(MAXION_MTIME_ADDR);
}

/* Shire-cache index-op state machine (SC_IDX_COP_SM_CTL), same encoding the Master
   Minion uses on its own shire (device-minion-runtime .../shire_cache.h). */
#define SC_COP_OPCODE_L2_EVICT 3u /* write back + invalidate every L2 index */
#define SC_COP_STATE_IDLE      (1u << 2)
#define SC_COP_WAIT_LOOPS      2000000u /* ~ >100 ms of ESR polling, far above the few ms an evict needs */

static int maxion_sc_wait_idle(volatile uint64_t *ctl)
{
    for (uint32_t i = 0; i < SC_COP_WAIT_LOOPS; i++)
    {
        if (((*ctl >> 24) & 0xFFu) == SC_COP_STATE_IDLE)
        {
            return 0;
        }
    }
    return -1;
}

int Maxion_Shire_Cache_Evict(void)
{
    /* The I/O-shire cache is the Maxions' L2 (Maxion_Shire_Cache_Partition()). Write back and
       invalidate all of it, bank by bank, so that a re-booted core never fetches lines of a
       previous run and no dirty line of a previous run is written back over an image the host
       stages afterwards. Only called with the cores held in reset. */
    int status = 0;

    for (uint8_t bank = 0; bank < SC_BANK_NUM; bank++)
    {
        volatile uint64_t *ctl =
            esr_address_new(PP_MACHINE, SHIRE_ID_IOSHIRE, REGION_OTHER, ESR_OTHER_SUBREGION_CACHE,
                            ETSOC_SHIRE_CACHE_ESR_SC_IDX_COP_SM_CTL_ADDRESS, bank);

        if (0 != maxion_sc_wait_idle(ctl))
        {
            Log_Write(LOG_LEVEL_ERROR, "MAXION: I/O-shire cache bank %u not idle (0x%lx)\r\n", bank, *ctl);
            status = -1;
            continue;
        }
        *ctl = ETSOC_SHIRE_CACHE_ESR_SC_IDX_COP_SM_CTL_GO_SET(1) |
               ETSOC_SHIRE_CACHE_ESR_SC_IDX_COP_SM_CTL_OPCODE_SET(SC_COP_OPCODE_L2_EVICT);
        if (0 != maxion_sc_wait_idle(ctl))
        {
            Log_Write(LOG_LEVEL_ERROR, "MAXION: I/O-shire cache bank %u evict timed out (0x%lx)\r\n", bank, *ctl);
            status = -1;
        }
    }
    return status;
}

/* An incomplete eviction cannot be recovered by retrying STOP: a dirty line may already
   have raced a caller's DDR write. Require a full-card reset after any eviction failure. */
int Maxion_Stop(void)
{
    /* Hold the four cores in warm reset (uncore, PLLs, clocks and the debug module keep their
       state) and clean their L2.  Idempotent. */
    Maxion_Packet_Before_Stop(); /* terminal revoke before reset if already claimed */
    Maxion_Reset_Warm_Core_Assert();
#if MAXION_PACKET_ENABLE
    if (Maxion_Packet_Runtime_Requested())
    {
        maxion_packet_order();
        uint32_t reset = ioread32(R_SP_CRU_BASEADDR + RESET_MANAGER_RM_MAX_WARM_OFFSET);
        maxion_packet_order();
        if (RESET_MANAGER_RM_MAX_WARM_CORE_RSTN_GET(reset) != 0)
        {
            maxion_eviction_failed = 1;
            Maxion_Packet_Failstop();
            return -1;
        }
    }
#endif
    if (maxion_eviction_failed || Maxion_Shire_Cache_Evict() != 0)
    {
        maxion_eviction_failed = 1;
        Maxion_Packet_Failstop();
        return -1;
    }
    Maxion_Packet_After_Stop();
    return 0;
}

int Maxion_Start(uint64_t entry, uint64_t dtb, uint64_t hartmask, uint64_t flags, uint64_t probe,
                 uint32_t settle_ms)
{
    uint64_t mtime_before;

#if MAXION_PACKET_ENABLE
    if (Maxion_Packet_Runtime_Requested() && !Maxion_Packet_Initialized())
    {
        Maxion_Reset_Warm_Core_Assert();
        return -1;
    }
#endif

    if (Maxion_Stop() != 0)
    {
        Log_Write(LOG_LEVEL_ERROR, "MAXION: refusing DDR restage/release after failed eviction\r\n");
        return -1;
    }
    Maxion_Initialize_Boot_Code();
    Maxion_Clear_Boot_Status();

    if (entry == 0)
    {
        /* nothing staged by the host: (re)load whatever the MAXION_BL1 flash region holds */
        (void)Maxion_Load_Next_Stage(&entry);
    }
    if (probe == 0)
    {
        probe = entry;
    }
    Maxion_Set_Boot_Params(entry, dtb, entry ? hartmask : 0, flags & 0xFFu, probe);

    /* The Maxion console (PU UART1) lives in the PU and is not reset with the cores: whatever
       the previous run left in it stays (Linux' 8250 driver reprograms the divisor when the
       port is opened, e.g. 9600 baud -> the stub and OpenSBI output of the next run arrives as
       NULs).  Back to 115200 8N1, FIFOs reset, interrupts off. */
    SERIAL_init(PU_UART1);

    mtime_before = Maxion_Read_Mtime();
    Maxion_Packet_After_Stop(); /* preserve late claim evidence before a new guest can attach */
    Maxion_Reset_Warm_Core_Release();
    if (entry)
    {
        Maxion_Wake_Harts(hartmask & ~1ull);
    }
    if (settle_ms)
    {
        vTaskDelay(settle_ms);
    }
    Log_Write(LOG_LEVEL_CRITICAL, "MAXION: (re)started, entry 0x%lx hartmask 0x%lx flags 0x%lx\r\n", entry,
              hartmask, flags);
    Maxion_Report_Boot_Status(mtime_before, settle_ms);
    return entry ? 0 : -1;
}

void Maxion_Get_Status(struct maxion_status_t *st)
{
#if MAXION_PACKET_ENABLE
    if (Maxion_Packet_Runtime_Requested() && !Maxion_Packet_Initialized())
    {
        /* Boot was refused before parameter/status SRAM initialization. Ordinary DM
         * STATUS must remain usable without reading potentially parity-invalid SRAM. */
        memset(st, 0, sizeof(*st));
        st->rm_max_warm = ioread32(R_SP_CRU_BASEADDR + RESET_MANAGER_RM_MAX_WARM_OFFSET);
        st->rm_max_cold = ioread32(R_SP_CRU_BASEADDR + RESET_MANAGER_RM_MAX_COLD_OFFSET);
        st->mtime = Maxion_Read_Mtime();
        return;
    }
#endif
    const volatile uint64_t *p = (const volatile uint64_t *)(R_MX_ROM_BASEADDR + MAXION_BOOT_PARAM_OFFSET);
    uint8_t *mb = (uint8_t *)st + offsetof(struct maxion_status_t, mailbox);

    st->rm_max_warm = ioread32(R_SP_CRU_BASEADDR + RESET_MANAGER_RM_MAX_WARM_OFFSET);
    st->rm_max_cold = ioread32(R_SP_CRU_BASEADDR + RESET_MANAGER_RM_MAX_COLD_OFFSET);
    st->mtime = Maxion_Read_Mtime();
    st->entry = (p[0] == MAXION_BOOT_PARAM_MAGIC) ? p[1] : 0;
    st->hartmask = (p[0] == MAXION_BOOT_PARAM_MAGIC) ? p[3] : 0;
    st->flags = (p[0] == MAXION_BOOT_PARAM_MAGIC) ? p[4] : 0;
    for (uint32_t off = 0; off < sizeof(st->mailbox); off += 4) /* the mailbox SRAM: 32-bit accesses */
    {
        uint32_t v = ioread32(R_PU_MBOX_MX_SP_BASEADDR + off);
        memcpy(mb + off, &v, sizeof(v));
    }
}

int Maxion_Load_Next_Stage(uint64_t *entry)
{
    const SERVICE_PROCESSOR_BL2_DATA_t *bl2_data = get_service_processor_bl2_data();
    const FLASH_FS_BL2_INFO_t *fs = &bl2_data->flash_fs_bl2_info;
    uint32_t part = fs->active_partition;
    uint32_t idx;

    *entry = 0;

    if (part > 1)
    {
        return -1;
    }
    idx = fs->partition_info[part].maxion_bl1_region_index;
    if (idx >= ESPERANTO_MAX_REGIONS_COUNT ||
        fs->partition_info[part].regions_table[idx].region_id != ESPERANTO_FLASH_REGION_ID_MAXION_BL1)
    {
        Log_Write(LOG_LEVEL_INFO, "MAXION: no MAXION_BL1 region in flash partition %u\r\n", part);
        return -1;
    }

    if (0 != load_firmware(ESPERANTO_IMAGE_TYPE_MAXION_BL1))
    {
        Log_Write(LOG_LEVEL_ERROR, "MAXION: failed to load MAXION_BL1 image!\r\n");
        return -1;
    }

    *entry = ((uint64_t)bl2_data->maxion_bl1_header.info.image_info_and_signaure.info.secret_info
                  .exec_address_hi
              << 32) |
             bl2_data->maxion_bl1_header.info.image_info_and_signaure.info.secret_info
                 .exec_address_lo;
    Log_Write(LOG_LEVEL_CRITICAL, "MAXION: MAXION_BL1 image loaded, entry 0x%lx\r\n", *entry);
    return 0;
}

void Maxion_Report_Boot_Status(uint64_t mtime_before, uint32_t elapsed_ms)
{
    uint64_t mtime_after = Maxion_Read_Mtime();
    uint64_t ticks = mtime_after - mtime_before;
    uint64_t trap_count = mbox_read64(MAXION_MB_TRAP_COUNT);

    Log_Write(LOG_LEVEL_CRITICAL, "MAXION: hart stage [0..3] = %lu %lu %lu %lu (1=alive 2=banner 3=jumped)\r\n",
              mbox_read64(MAXION_MB_STAGE), mbox_read64(MAXION_MB_STAGE + 8),
              mbox_read64(MAXION_MB_STAGE + 16), mbox_read64(MAXION_MB_STAGE + 24));
    Log_Write(LOG_LEVEL_CRITICAL, "MAXION: mhartid [0..3] = 0x%lx 0x%lx 0x%lx 0x%lx\r\n",
              mbox_read64(MAXION_MB_HARTID), mbox_read64(MAXION_MB_HARTID + 8),
              mbox_read64(MAXION_MB_HARTID + 16), mbox_read64(MAXION_MB_HARTID + 24));
    Log_Write(LOG_LEVEL_CRITICAL,
              "MAXION: misa=0x%lx mvendorid=0x%lx marchid=0x%lx mimpid=0x%lx mtime@boot=0x%lx\r\n",
              mbox_read64(MAXION_MB_MISA), mbox_read64(MAXION_MB_MVENDORID),
              mbox_read64(MAXION_MB_MARCHID), mbox_read64(MAXION_MB_MIMPID),
              mbox_read64(MAXION_MB_MTIME));
    Log_Write(LOG_LEVEL_CRITICAL, "MAXION: probe value=0x%lx amoadd=0x%lx lr/sc=0x%lx\r\n",
              mbox_read64(MAXION_MB_PROBE), mbox_read64(MAXION_MB_AMO), mbox_read64(MAXION_MB_LRSC));
    if (ioread32(R_PU_MBOX_MX_SP_BASEADDR + MAXION_MB_NEXT_MARK) != 0) /* OpenSBI built with the progress-marker patch */
    Log_Write(LOG_LEVEL_CRITICAL, "MAXION: next stage marker=0x%x csr=0x%x cause=0x%x epc=0x%lx tval=0x%lx\r\n",
              ioread32(R_PU_MBOX_MX_SP_BASEADDR + MAXION_MB_NEXT_MARK),
              ioread32(R_PU_MBOX_MX_SP_BASEADDR + MAXION_MB_NEXT_MARK + 4),
              ioread32(R_PU_MBOX_MX_SP_BASEADDR + MAXION_MB_NEXT_MARK + 8),
              mbox_read64(MAXION_MB_NEXT_MARK + 16), mbox_read64(MAXION_MB_NEXT_MARK + 24));
    if (trap_count != 0)
    {
        Log_Write(LOG_LEVEL_CRITICAL,
                  "MAXION: TRAP(s)=%lu hart=%lu mcause=0x%lx mepc=0x%lx mtval=0x%lx\r\n", trap_count,
                  mbox_read64(MAXION_MB_TRAP_HART), mbox_read64(MAXION_MB_TRAP_CAUSE),
                  mbox_read64(MAXION_MB_TRAP_EPC), mbox_read64(MAXION_MB_TRAP_TVAL));
    }
    /* CSR probe self-test: which CSR reads trap (as they should when unimplemented) and which hang */
    {
        static const char *const names[MAXION_MB_CSRTEST_N] = {
            "ecall", "illegal", "mvendorid", "mcounteren", "mcountinhibit", "scountovf", "mtopi",
            "stimecmp", "mstateen0", "sstateen0", "mcyclecfg", "tselect", "mseccfg", "menvcfg"};
        if (ioread32(R_PU_MBOX_MX_SP_BASEADDR + MAXION_MB_DRET) != 0xD2u || mbox_read64(MAXION_MB_CSRTEST) != 0)
        {
            Log_Write(LOG_LEVEL_CRITICAL,
                      "MAXION: mtvec readback=0x%lx trap handler entered=%s dret marker=0x%x (0xd2 = left debug mode)\r\n",
                      mbox_read64(MAXION_MB_MTVEC), mbox_read64(MAXION_MB_TRAP_SEEN) == 7 ? "yes" : "no",
                      ioread32(R_PU_MBOX_MX_SP_BASEADDR + MAXION_MB_DRET));
        }
        for (uint32_t i = 0; i < MAXION_MB_CSRTEST_N; i++)
        {
            uint64_t st = mbox_read64(MAXION_MB_CSRTEST + 16u * i);
            uint64_t v = mbox_read64(MAXION_MB_CSRTEST + 16u * i + 8u);
            if (st == 0)
            {
                continue; /* not reached (or test skipped) */
            }
            Log_Write(LOG_LEVEL_CRITICAL, "MAXION: csrtest %2u %-14s %s%s0x%lx\r\n", i, names[i],
                      st == 1 ? "HUNG" : st == 2 ? "ok value=" : "trap mcause=", st == 1 ? " " : "",
                      st == 1 ? 0 : v);
        }
    }
    /* CLINT mtime rate, needed for the "timebase-frequency" DT property */
    if (elapsed_ms != 0)
    {
        Log_Write(LOG_LEVEL_CRITICAL, "MAXION: mtime advanced by %lu ticks in %u ms (~%lu Hz)\r\n",
                  ticks, elapsed_ms, (ticks * 1000u) / elapsed_ms);
    }
}

void Maxion_Boot(uint64_t hartmask, uint64_t flags)
{
    uint64_t entry = 0;
    uint64_t mtime_before;
    const uint32_t settle_ms = 1000u;

    if (maxion_eviction_failed)
    {
        Maxion_Reset_Warm_Core_Assert();
        Log_Write(LOG_LEVEL_ERROR, "MAXION: boot refused after failed eviction\r\n");
        return;
    }

#if MAXION_PACKET_ENABLE
    if (Maxion_Packet_Runtime_Requested() && !Maxion_Packet_Initialized())
    {
        Maxion_Reset_Warm_Core_Assert();
        Log_Write(LOG_LEVEL_ERROR, "MAXION: packet init failed; refusing guest release\r\n");
        return;
    }
#endif

    /* The cores start at R_MX_ROM (0x10000): the ROM programs MAX_RESET_BOOT_VECTOR to it
       (read back on silicon), so we only write it when explicitly asked. */
    Log_Write(LOG_LEVEL_INFO, "MAXION: MAX_RESET_BOOT_VECTOR = 0x%x_%08x\r\n",
              ioread32(R_SP_MISC_BASEADDR + SPIO_MISC_ESR_MAX_RESET_BOOT_VECTOR_HI_OFFSET),
              ioread32(R_SP_MISC_BASEADDR + SPIO_MISC_ESR_MAX_RESET_BOOT_VECTOR_LO_OFFSET));
    if (flags & MAXION_BOOT_FLAG_SET_BOOT_VECTOR)
    {
        Maxion_Set_BootVector(R_MX_ROM_BASEADDR);
    }

    /* boot stub into the Maxion boot RAM, status area in the mailbox */
    Maxion_Initialize_Boot_Code();
    Maxion_Clear_Boot_Status();

    /* optional next stage (OpenSBI, ...) from the MAXION_BL1 flash region */
    (void)Maxion_Load_Next_Stage(&entry);

    /* probe = entry: the stub reads the first 8 bytes of the next stage before jumping,
       which tells us whether the Maxion sees what the SP wrote to DRAM. */
    Maxion_Set_Boot_Params(entry, 0 /* dtb: embedded */, entry ? hartmask : 0, flags & 0xFFu, entry);

    mtime_before = Maxion_Read_Mtime();

    /* let Maxion run, release core reset; wake the secondaries that may proceed */
    Maxion_Reset_Warm_Core_Release();
    if (entry)
    {
        Maxion_Wake_Harts(hartmask & ~1ull);
    }

    vTaskDelay(settle_ms); /* give time for the stub to run while Maxion is out of reset */

    Maxion_Check_If_Booted();
    Maxion_Report_Boot_Status(mtime_before, settle_ms);
}
