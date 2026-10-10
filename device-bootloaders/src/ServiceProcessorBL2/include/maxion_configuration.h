/***********************************************************************
*
* Copyright (c) 2025 Ainekko, Co.
* SPDX-License-Identifier: Apache-2.0
*
************************************************************************/
/*! \file maxion_configuration.h
    \brief A C header that defines the maxion configuration service's
    public interfaces.
*/
/***********************************************************************/
#ifndef __MAXION_CONFIGURATION_H__
#define __MAXION_CONFIGURATION_H__

#define MAXION_PLL_MHZ_1500 3
#define MAXION_PLL_MHZ_933  28

void Maxion_Shire_Channel_Enable(void);
void Maxion_Shire_Cache_Partition(void);
void Maxion_Set_BootVector(uint64_t address);
void Maxion_Fill_Bootram_With_Nops(void);
int Maxion_Configure_PLL_Core(uint8_t mode);
int Maxion_Configure_PLL_Uncore(uint8_t mode);
int Maxion_Init(uint8_t pllModeUncore, uint8_t pllModeCore);
void Maxion_Initialize_Boot_Code(void);
void Maxion_Check_If_Booted(void);
void Maxion_SetVoltage(uint8_t voltage);

/* Boot stub parameter block flags (bootrom.S P_FLAGS, low byte is passed to the stub) */
#define MAXION_BOOT_FLAG_QUIET    0x1u /* no banner on PU UART1 */
#define MAXION_BOOT_FLAG_CSR_TEST 0x2u /* run the CSR/trap self-test, results printed by Maxion_Report_Boot_Status() */
#define MAXION_BOOT_FLAG_NO_DRET  0x4u /* stay in debug mode (diagnostics only: every exception then hangs the core) */
/* Maxion_Boot() only: program MAX_RESET_BOOT_VECTOR = R_MX_ROM before the release (SP side, not passed to the stub) */
#define MAXION_BOOT_FLAG_SET_BOOT_VECTOR 0x100u

/*! \fn int Maxion_Wake_Harts(uint64_t hartmask)
    \brief Ends the wfi of secondary harts parked in the boot stub (CLINT msip write).
    Returns -1 if cold recovery is required after failed initialization/eviction.
*/
int Maxion_Wake_Harts(uint64_t hartmask);

/*! \fn void Maxion_Set_Boot_Params(uint64_t entry, uint64_t dtb, uint64_t hartmask,
                                   uint64_t flags, uint64_t probe)
    \brief Writes the boot stub parameter block into the Maxion boot RAM.
    \param entry    next-stage entry physical address (0 = park after the banner)
    \param dtb      value passed to the next stage in a1
    \param hartmask bit i set: hart with (mhartid & 3) == i may jump to entry
    \param flags    MAXION_BOOT_FLAG_*
    \param probe    if != 0, hart 0 reads 8 bytes from this address and reports them
*/
void Maxion_Set_Boot_Params(uint64_t entry, uint64_t dtb, uint64_t hartmask, uint64_t flags,
                            uint64_t probe);
void Maxion_Clear_Boot_Status(void);
uint64_t Maxion_Read_Mtime(void);
int Maxion_Load_Next_Stage(uint64_t *entry);
void Maxion_Report_Boot_Status(uint64_t mtime_before, uint32_t elapsed_ms);

/*! \fn int Maxion_Shire_Cache_Evict(void)
    \brief Write back + invalidate the I/O-shire cache (the Maxions' L2), all banks.
    Call with the cores in reset.  Returns 0 or -1 (a bank did not go idle).
*/
int Maxion_Shire_Cache_Evict(void);

/*! \fn int Maxion_Stop(void)
    \brief Hold the cores in warm reset and clean their L2 (prerequisite for staging a new image).
    Returns -1 on eviction failure; cores remain in reset and DDR must NOT be restaged.
*/
int Maxion_Stop(void);

/*! \fn int Maxion_Start(...)
    \brief Stop, install the boot stub + parameter block, release the cores, wake the harts in
    hartmask, wait settle_ms and log the status.  entry == 0: (re)load the MAXION_BL1 flash region;
    probe == 0: probe = entry.  Returns 0 when there was something to start.
*/
int Maxion_Start(uint64_t entry, uint64_t dtb, uint64_t hartmask, uint64_t flags, uint64_t probe,
                 uint32_t settle_ms);

struct maxion_status_t;
/*! \fn void Maxion_Get_Status(struct maxion_status_t *st)
    \brief Fill the DM_CMD_MAXION_CTL status block (reset registers, parameter block, mailbox image).
*/
void Maxion_Get_Status(struct maxion_status_t *st);

/*! \fn void Maxion_Boot(uint64_t hartmask, uint64_t flags)
    \brief Complete Maxion boot sequence after Maxion_Init(): installs the boot stub,
    loads the optional MAXION_BL1 next stage from flash, releases the cores and
    reports what happened (requires the RTOS scheduler to be running).
*/
void Maxion_Boot(uint64_t hartmask, uint64_t flags);

#endif // __MAXION_CONFIGURATION_H__
