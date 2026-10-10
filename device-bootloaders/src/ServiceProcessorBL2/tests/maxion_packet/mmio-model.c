/* Copyright (c) 2026 Ainekko, Co.
 * SPDX-License-Identifier: Apache-2.0 */
/* Offline test includes the ACTUAL production initializer/iATU sources.
 * Only MMIO, barriers and peripheral operations are mocked; identity accessor is isolated here. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define MAXION_PACKET_ENABLE 1
#include "../../driver/maxion_packet_iatu.c"
#include "../../driver/maxion_packet.c"

static uint32_t page[1024], dir[128], atu[5][8], dbi_guard;
static bool parity[1024];
static unsigned page_writes, dir_writes, atu_writes, barriers, ctrl_reads;
static unsigned rng_calls, rng_config_calls, cache_calls, candidate_reads, page_reads;
static int mode, disabled_vault, config_error, rng_error, zero_identity, missing_identity;
static int delayed_enable, cores_active, late_claim, host_transition;
static unsigned guest_state_reads;
#ifndef MODEL_ARM_INTEGRATION
static int model_requested=1;
int Maxion_Packet_Runtime_Requested(void) { return model_requested; }
int Maxion_Packet_Get_Initialization_ID(uint32_t out[4])
{
    const uint32_t id[4]={0x67452301u,0xefcdab89u,0x98badcfeu,0x10325476u};
    if (!model_requested || missing_identity) return -1;
    memcpy(out,id,sizeof(id)); if(zero_identity) memset(out,0,sizeof(id)); return 0;
}
#endif
enum { NORMAL, ABSENT, ALIAS, DROP_TARGET, ENABLE_TIMEOUT, DELAY_ENABLE, CLOBBER_ACTIVE, CORRUPT_INIT, CORRUPT_METADATA, CORRUPT_READY, DROP_AFTER_ENABLE, DISABLE_FAILURE };

static int decode_atu(uintptr_t addr, unsigned *region, unsigned *word)
{
    for (*region=0; *region<5; ++*region)
        for (*word=0; *word<8; ++*word)
            if (addr==PACKET_PCIE_DBI_BASE+iatu_regs[*region][*word]) return 1;
    return 0;
}
uint32_t model_read32(uintptr_t addr)
{
    unsigned r,w;
    assert((addr&3)==0);
    #ifdef MODEL_ARM_INTEGRATION
    if (addr==SP_UART0+UART_LSR_ADDRESS) return arm_model_status();
    if (addr==SP_UART0+UART_RBR_ADDRESS) return arm_model_pop();
#endif
    if (addr==R_SP_CRU_BASEADDR+RESET_MANAGER_RM_MAX_WARM_OFFSET) return cores_active ? 0xf0u : 0;
    if (addr==PACKET_PCIE_DBI_BASE+PE0_DWC_EP_PCIE_CTL_DBI_SLAVE_PF0_PORT_LOGIC_MISC_CONTROL_1_OFF_ADDRESS) return dbi_guard;
    if (addr>=R_PU_MBOX_PC_MX_BASEADDR && addr<R_PU_MBOX_PC_MX_BASEADDR+4096) {
        w=(unsigned)(addr-R_PU_MBOX_PC_MX_BASEADDR)/4; ++page_reads;
        assert(parity[w]);
        /* The first read of ANY word must follow complete page parity stores. */
        assert(page_writes>=1024);
        uint32_t value=page[w];
        if (w==MXP_H_STATE/4 && host_transition) { page[w]=MXP_STATE_OFFER; host_transition=0; }
        if (w==MXP_G_STATE/4 && late_claim && ++guest_state_reads==(unsigned)late_claim) {
            page[MXP_G_BOOT_ID/4]=0x55aa66bb; late_claim=0;
        }
        return value;
    }
    if (addr>=SP_DEV_INTF_BASE_ADDR && addr<SP_DEV_INTF_BASE_ADDR+512)
        return dir[(addr-SP_DEV_INTF_BASE_ADDR)/4];
    assert(decode_atu(addr,&r,&w));
    if (r==4) { ++candidate_reads;
#ifdef MODEL_ARM_INTEGRATION
        arm_model_candidate_read();
#endif
    }
    if (r==4 && mode==ABSENT) return 0;
    if (r==4 && w==1 && delayed_enable && ++ctrl_reads==8) {
        atu[r][w]=0x80000000u;
        delayed_enable=0;
    }
    return atu[r][w];
}
void model_write32(uintptr_t addr, uint32_t value)
{
    unsigned r,w;
    assert((addr&3)==0);
    if (addr==PACKET_PCIE_DBI_BASE+PE0_DWC_EP_PCIE_CTL_DBI_SLAVE_PF0_PORT_LOGIC_MISC_CONTROL_1_OFF_ADDRESS) { dbi_guard=value; return; }
    if (addr>=R_PU_MBOX_PC_MX_BASEADDR && addr<R_PU_MBOX_PC_MX_BASEADDR+4096) {
        w=(unsigned)(addr-R_PU_MBOX_PC_MX_BASEADDR)/4;
        if ((mode==CORRUPT_INIT && w==1023 && value==0) ||
            (mode==CORRUPT_METADATA && w==MXP_M_MAGIC/4 && value==MXP_PAGE_MAGIC) ||
            (mode==CORRUPT_READY && w==MXP_M_PAGE_FLAGS/4 && value==MXP_PAGE_INITIALIZED)) {
            parity[w]=true; ++page_writes; return;
        }
        page[w]=value; parity[w]=true; ++page_writes; return;
    }
    if (addr>=SP_DEV_INTF_BASE_ADDR && addr<SP_DEV_INTF_BASE_ADDR+512) {
        dir[(addr-SP_DEV_INTF_BASE_ADDR)/4]=value; ++dir_writes; return;
    }
    assert(decode_atu(addr,&r,&w));
    assert(dbi_guard&1u);
    if (!page_initialized && w==1) assert(!(value&0x80000000u));
    assert(r==4); /* Tests fail on ANY production write to region0..3. */
    ++atu_writes;
    if (mode==DISABLE_FAILURE && w==1 && !value && atu[r][w]) return;
    if ((mode==DROP_AFTER_ENABLE || mode==DISABLE_FAILURE) && w==1 && value) atu[r][2]^=0x1000;
    if (mode==ABSENT) return;
    if (mode==ALIAS) { atu[0][w]=value; return; }
    if (mode==DROP_TARGET && w==5) return;
    if (mode==ENABLE_TIMEOUT && w==1 && value) return;
    if (mode==DELAY_ENABLE && w==1 && value) {
        delayed_enable=1; ctrl_reads=0; return;
    }
    if (mode==CLOBBER_ACTIVE && w==1 && value) atu[2][5]^=0x1000;
    atu[r][w]=value;
}
void model_order(void) { ++barriers; }
bool is_vaultip_disabled(void) { return disabled_vault!=0; }
uint32_t get_rom_identity(void) { return 0; }
int vaultip_drv_trng_configuration(uint32_t identity) { (void)identity; ++rng_config_calls; return config_error; }
int vaultip_drv_trng_get_random_number(uint32_t identity, void *dst, uint16_t size, bool raw)
{
    (void)identity; ++rng_calls; assert(size==16); assert(!raw);
    uint32_t id[4]={0x10203040,0x50607080,0x90abcdef,0xfedcba98};
    if (zero_identity) memset(id,0,sizeof(id));
    memcpy(dst,id,sizeof(id)); return rng_error;
}
void l1_data_cache_flush_region(const void *address,size_t size)
{ assert(address==firmware_id); assert(size==16); ++cache_calls; }

static void reset_model(void)
{
    memset(page,0xa5,sizeof(page)); memset(parity,0,sizeof(parity));
    memset(dir,0,sizeof(dir)); memset(atu,0,sizeof(atu));
    for (unsigned r=0;r<4;r++)
        for (unsigned w=0;w<8;w++) atu[r][w]=0x10000000u+r*0x1000+w*4;
    dir[0]=sizeof(SP_DEV_INTF_GENERIC_ATTR_s)|(SP_DEV_INTF_REG_VERSION<<16);
    dir[1]=sizeof(SP_DEV_INTF_REG_s)|(SP_DEV_INTF_MEM_REGION_TYPE_NUM<<16);
    for (unsigned i=sizeof(SP_DEV_INTF_GENERIC_ATTR_s)/4;i<sizeof(SP_DEV_INTF_REG_s)/4;i++) dir[i]=0x01010101u*i;
    page_writes=dir_writes=atu_writes=barriers=ctrl_reads=0;
    rng_calls=rng_config_calls=cache_calls=candidate_reads=page_reads=0;
    for (unsigned r=0;r<4;r++) atu[r][1]=0;
    dbi_guard=0; guest_state_reads=0; late_claim=host_transition=0;
#ifndef MODEL_ARM_INTEGRATION
    model_requested=1;
#endif
    mode=NORMAL; disabled_vault=config_error=rng_error=zero_identity=missing_identity=delayed_enable=cores_active=0;
    init_attempted=page_initialized=host_map_ready=packet_faulted=discovery_published=0;
    map_attempted=reserve_attempted=region_reserved=0;
    memset(firmware_id,0,sizeof(firmware_id));
}
static const uint64_t bar_base=0x2000000000ULL;
static const uint64_t dram_extent=0x7fbfff000ULL;
static void activate_legacy(void)
{
    assert(region_reserved && !dbi_guard);
    for (unsigned r=0;r<4;r++) { assert(atu[r][1]==0); atu[r][1]=0x80000000u; }
    dbi_guard=1; atu_writes=0;
}
static unsigned test_count;
#define TEST(cond) do { assert(cond); ++test_count; } while(0)

static void init_tests(void)
{
    reset_model();
    TEST(sizeof(SP_DEV_INTF_REG_s)==352);
    TEST(Maxion_Packet_Init()==0); activate_legacy();
    TEST(page_writes==1045);
    TEST(page[MXP_M_PAGE_FLAGS/4]==MXP_PAGE_INITIALIZED);
    TEST(page[MXP_M_HOST_MAP/4]==0 && page[MXP_M_FW_FAULT/4]==0);
    TEST(page[MXP_M_MAGIC/4]==MXP_PAGE_MAGIC && page[MXP_M_FW_ID/4]==firmware_id[0]);
    for (unsigned w=MXP_META_BYTES/4;w<1024;w++) TEST(page[w]==0);
    unsigned written=page_writes;
    TEST(Maxion_Packet_Init()==-1 && page_writes==written);
    Maxion_Packet_Publish(); TEST(dir_writes==0);
}

static void init_failure_tests(void)
{
    for (unsigned which=0;which<4;which++) {
        reset_model();
        switch(which) {
        case 0: missing_identity=1; break;
        case 1: zero_identity=1; break;
        case 2: atu[4][1]=0x80000000u; break;
        case 3: cores_active=1; break;
        }
        TEST(Maxion_Packet_Init()==(which==2 ? -2 : -1));
        TEST(!page_initialized && !page_writes);
        TEST(Maxion_Packet_Configure_Host_Map(bar_base,dram_extent)==-1);
        TEST(!atu_writes && !rng_calls && !rng_config_calls && !cache_calls);
        if(which<2) TEST(!candidate_reads && !page_reads);
        Maxion_Packet_Publish(); TEST(!dir_writes);
    }
    reset_model(); disabled_vault=1; config_error=rng_error=-1;
    TEST(Maxion_Packet_Init()==0 && page_initialized);
    TEST(!rng_calls && !rng_config_calls && !cache_calls); /* no Vault/DMA dependency */
    for (int variant=CORRUPT_INIT; variant<=CORRUPT_READY; variant++) {
        reset_model(); mode=variant;
        TEST(Maxion_Packet_Init()==-1 && !page_initialized);
        TEST(page_writes>=1024);
        unsigned writes=page_writes;
        TEST(Maxion_Packet_Init()==-1 && page_writes==writes);
        Maxion_Packet_Publish(); TEST(!dir_writes);
    }
    reset_model(); Maxion_Packet_Failstop();
    TEST(Maxion_Packet_Init()==-1 && page_writes==0);
}
static void map_tests(void)
{
    uint32_t originals[4][8];
    for (int variant=NORMAL; variant<=CLOBBER_ACTIVE; variant++) {
        reset_model();
        TEST(Maxion_Packet_Init()==0); activate_legacy();
        mode=variant; memcpy(originals,atu,sizeof(originals));
        int result=Maxion_Packet_Configure_Host_Map(bar_base,dram_extent);
        if (variant==NORMAL || variant==DELAY_ENABLE) {
            TEST(result==0 && host_map_ready && !packet_faulted);
            TEST(atu_writes==8 && atu[4][1]==0x80000000u);
            uint64_t base=((uint64_t)atu[4][3]<<32)|atu[4][2];
            uint64_t limit=((uint64_t)atu[4][7]<<32)|atu[4][4];
            TEST(base==bar_base+ET_PACKET_CAP_BAR_OFFSET && limit-base+1==4096);
            TEST(atu[4][5]==R_PU_MBOX_PC_MX_BASEADDR && atu[4][6]==0);
            TEST(!memcmp(originals,atu,sizeof(originals)));
            unsigned writes=atu_writes;
            TEST(Maxion_Packet_Map(bar_base+SP_DEV_INTF_BAR0_SIZE,dram_extent)==-1 && writes==atu_writes);
        } else {
            TEST(result==(variant==ALIAS || variant==CLOBBER_ACTIVE ? -2 : -1));
            TEST(!host_map_ready && packet_faulted && page[MXP_M_FW_FAULT/4]);
            Maxion_Packet_Publish(); TEST(!dir_writes);
            if (variant!=ALIAS && variant!=CLOBBER_ACTIVE) TEST(!memcmp(originals,atu,sizeof(originals)));
            if (variant==ALIAS) TEST(atu_writes==1);
            if (variant==ENABLE_TIMEOUT) TEST(atu[4][1]==0);
        }
    }
    for (unsigned variant=0;variant<5;variant++) {
        reset_model(); TEST(Maxion_Packet_Init()==0); activate_legacy();
        uint64_t base=bar_base,extent=dram_extent;
        if (variant==0) base=0;
        if (variant==1) base++;
        if (variant==2) base=UINT64_MAX&~(SP_DEV_INTF_BAR0_SIZE-1);
        if (variant==3) extent=0;
        if (variant==4) extent=ET_PACKET_CAP_BAR_OFFSET+4;
        TEST(Maxion_Packet_Configure_Host_Map(base,extent)==-1 && !atu_writes);
        Maxion_Packet_Publish(); TEST(!dir_writes);
    }
    for (int variant=DROP_AFTER_ENABLE; variant<=DISABLE_FAILURE; variant++) {
        reset_model(); TEST(Maxion_Packet_Init()==0); activate_legacy(); mode=variant;
        TEST(Maxion_Packet_Configure_Host_Map(bar_base,dram_extent)==(variant==DISABLE_FAILURE ? -2 : -1));
        TEST(packet_faulted && !host_map_ready);
        TEST(atu[4][1]==(variant==DISABLE_FAILURE ? 0x80000000u : 0));
        Maxion_Packet_Publish(); TEST(!dir_writes);
    }
    /* Reservation ownership must be rechecked at late PCI programming. */
    reset_model(); TEST(Maxion_Packet_Init()==0); activate_legacy(); atu[4][1]=0x80000000u;
    TEST(Maxion_Packet_Configure_Host_Map(bar_base,dram_extent)==-1 && !atu_writes);
}
static void publish_lifecycle_tests(void)
{
    reset_model(); TEST(Maxion_Packet_Init()==0); activate_legacy();
    TEST(Maxion_Packet_Configure_Host_Map(bar_base,dram_extent)==0);
    Maxion_Packet_Publish();
    TEST(discovery_published && dir[1]==(416u|(9u<<16)));
    unsigned start=352/4;
    TEST(dir[start]==(ET_PACKET_CAP_BYTES|(ET_PACKET_CAP_TYPE<<16)));
    TEST(dir[start+1]==0 && dir[start+4]==4096);
    TEST(dir[start+8]==ET_PACKET_CAP_MAGIC && dir[start+10]==ET_PACKET_CAP_READY_FLAGS);
    TEST(!memcmp(&dir[start+12],firmware_id,16));
    uint32_t crc=0;
    crc32(&dir[sizeof(SP_DEV_INTF_GENERIC_ATTR_s)/4],416-sizeof(SP_DEV_INTF_GENERIC_ATTR_s),&crc);
    TEST(dir[offsetof(SP_DEV_INTF_GENERIC_ATTR_s,crc32)/4]==crc);
    unsigned writes=dir_writes;
    Maxion_Packet_Publish(); TEST(dir_writes==writes);
    page[MXP_H_TX_HEAD/4]=100; page[MXP_G_TX_HEAD/4]=200;
    page[MXP_H_STATE/4]=page[MXP_G_STATE/4]=MXP_STATE_UP;
    page[MXP_H2G_BASE/4]=0xdeadbeef;
    uint32_t preserved[1024]; memcpy(preserved,page,sizeof(page));
    Maxion_Packet_Failstop();
    preserved[MXP_M_FW_FAULT/4]=MXP_FAULT_FIRMWARE;
    TEST(!memcmp(preserved,page,sizeof(page)));
    unsigned page_count=page_writes;
    Maxion_Packet_Failstop(); TEST(page_writes==page_count);
    TEST(Maxion_Packet_Init()==-1 && page_writes==page_count);
    Maxion_Packet_Publish(); TEST(dir_writes==writes);
    TEST(barriers>0);
    /* A fault before discovery must never publish READY despite a valid map. */
    reset_model(); TEST(Maxion_Packet_Init()==0); activate_legacy();
    TEST(Maxion_Packet_Configure_Host_Map(bar_base,dram_extent)==0);
    Maxion_Packet_Failstop(); Maxion_Packet_Publish(); TEST(!dir_writes);
}

static void cold_tests(void)
{
    uint32_t original[5][8];
    reset_model(); memcpy(original,atu,sizeof(atu));
    TEST(Maxion_Packet_Init()==0 && atu_writes==24 && !dbi_guard);
    TEST(!memcmp(original,atu,sizeof(atu))); /* exact disabled-register restoration */
    for (unsigned r=0;r<4;r++) {
        reset_model(); atu[r][1]=0x80000000u; memcpy(original,atu,sizeof(atu));
        TEST(Maxion_Packet_Init()==-2 && !page_writes && !atu_writes);
        TEST(!memcmp(original,atu,sizeof(atu)) && !dbi_guard);
    }
    for (int variant=ABSENT;variant<=DROP_TARGET;variant++) {
        reset_model(); mode=variant; memcpy(original,atu,sizeof(atu));
        TEST(Maxion_Packet_Init()==(variant==ALIAS ? -2 : -1));
        TEST(!page_writes && !page_initialized && !dbi_guard);
        if (variant==ALIAS) {
            TEST(atu_writes==1 && atu[0][1]==0); /* alias detected while legacy DISABLED */
        } else TEST(!memcmp(original,atu,sizeof(atu)));
        Maxion_Packet_Publish(); TEST(!dir_writes);
    }
    reset_model(); mode=DISABLE_FAILURE;
    TEST(Maxion_Packet_Init()==-2 && !page_writes && !dbi_guard); /* failed C2 restore */
}

#include "transports/mxpacket/core.h"
static mxp_u32 guest_read(void *cookie,mxp_u32 off) { (void)cookie; return model_read32(R_PU_MBOX_PC_MX_BASEADDR+off); }
static void guest_write(void *cookie,mxp_u32 off,mxp_u32 value) { (void)cookie; model_write32(R_PU_MBOX_PC_MX_BASEADDR+off,value); }
static void guest_order(void *cookie) { (void)cookie; model_order(); }
static void guest_drain(void *cookie) { (void)cookie; model_order(); (void)guest_read(NULL,MXP_M_MAGIC); model_order(); }
static const struct mxp_ops guest_ops={guest_read,guest_write,guest_order,guest_drain};
static void offer_fixture(void)
{
    reset_model(); TEST(Maxion_Packet_Init()==0); activate_legacy();
    TEST(Maxion_Packet_Configure_Host_Map(bar_base,dram_extent)==0);
    Maxion_Packet_Publish();
    page[MXP_M_HOST_MAP/4]=1; page[MXP_H_STATE/4]=MXP_STATE_OFFER;
    for (unsigned w=0;w<4;w++) page[MXP_H_NONCE/4+w]=0x12345000+w;
}
static void unclaimed_tests(void)
{
    const struct mxp_id id={{1,2,3,4}};
    struct mxp guest;
    uint32_t snapshot[1024];
    for (unsigned state=MXP_STATE_DOWN;state<=MXP_STATE_OFFER;state++) {
        offer_fixture(); page[MXP_H_STATE/4]=state;
        memcpy(snapshot,page,sizeof(page)); unsigned writes=page_writes;
        Maxion_Packet_After_Stop(); Maxion_Packet_After_Stop(); Maxion_Packet_Before_Wake();
        TEST(!packet_faulted && !memcmp(snapshot,page,sizeof(page)) && writes==page_writes);
        TEST(mxp_attach(&guest,&guest_ops,NULL,MXP_GUEST,&id)==MXP_OK);
        TEST(page_writes==writes); /* guest attach itself is read-only */
    }
    /* Any partial guest word, published state or ring data is a terminal claim. */
    for (uint32_t off=MXP_G_STATE;off<0x100;off+=4) {
        offer_fixture(); page[off/4]=1; memcpy(snapshot,page,sizeof(page));
        Maxion_Packet_After_Stop(); snapshot[MXP_M_FW_FAULT/4]=MXP_FAULT_FIRMWARE;
        TEST(packet_faulted && !memcmp(snapshot,page,sizeof(page)));
        TEST(mxp_attach(&guest,&guest_ops,NULL,MXP_GUEST,&id)==MXP_FAULTED);
    }
    offer_fixture(); page[MXP_G2H_BASE/4]=1; Maxion_Packet_After_Stop(); TEST(packet_faulted);
    offer_fixture(); page[MXP_H_STATE/4]=MXP_STATE_UP; Maxion_Packet_After_Stop(); TEST(packet_faulted);
    offer_fixture(); page[MXP_H_GUEST_ACK/4]=9; Maxion_Packet_After_Stop(); TEST(packet_faulted);
    offer_fixture(); page[MXP_G_STATE/4]=MXP_STATE_ACCEPT; Maxion_Packet_Before_Wake(); TEST(packet_faulted);
    offer_fixture(); cores_active=1; Maxion_Packet_After_Stop(); TEST(packet_faulted);
    offer_fixture(); page[MXP_H_STATE/4]=MXP_STATE_DOWN; host_transition=1;
    Maxion_Packet_After_Stop(); TEST(!packet_faulted); /* nonce/OFFER alone may race */
    offer_fixture(); late_claim=2; Maxion_Packet_After_Stop(); TEST(packet_faulted);
    offer_fixture(); late_claim=4; Maxion_Packet_After_Stop();
    TEST(!packet_faulted && page[MXP_G_BOOT_ID/4]!=0); /* after final snapshot */
    unsigned writes=page_writes;
    TEST(mxp_attach(&guest,&guest_ops,NULL,MXP_GUEST,&id)==MXP_FAULTED && page_writes==writes);
    Maxion_Packet_After_Stop(); TEST(packet_faulted); /* START's pre-release recheck */
}


static void runtime_skip_tests(void)
{
#ifndef MODEL_ARM_INTEGRATION
    reset_model(); model_requested=0;
    TEST(Maxion_Packet_Init()==-1);
    TEST(Maxion_Packet_Reserve()==-1 && Maxion_Packet_Map(bar_base,dram_extent)==-1);
    TEST(!init_attempted && !reserve_attempted && !map_attempted);
    TEST(!page_writes && !page_reads && !atu_writes && !candidate_reads && !rng_calls && !rng_config_calls);
    Maxion_Packet_Publish(); TEST(!dir_writes);
    Maxion_Packet_Before_Stop(); Maxion_Packet_After_Stop(); Maxion_Packet_Before_Wake();
    TEST(!page_writes && !page_reads && !atu_writes && !candidate_reads && !rng_calls && !rng_config_calls);
#endif
}

int main(void)
{
    init_tests(); init_failure_tests(); cold_tests(); map_tests(); publish_lifecycle_tests(); unclaimed_tests(); runtime_skip_tests();
    printf("PASS: %u assertions, actual firmware sources; parity/readiness, reservation, iATU preservation/alias/busy/absent/readback/bounds, CRC discovery, lifecycle no-clear\n",test_count);
    return 0;
}
