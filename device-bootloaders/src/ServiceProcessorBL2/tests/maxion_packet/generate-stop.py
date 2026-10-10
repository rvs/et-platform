# Copyright (c) 2026 Ainekko, Co.
# SPDX-License-Identifier: Apache-2.0
from pathlib import Path
import re
import sys
r=Path(sys.argv[1]).resolve()
repo=Path(__file__).resolve().parents[5]
s=(repo/'device-bootloaders/src/ServiceProcessorBL2/driver/maxion_configuration.c').read_text()
m=re.search(r'\nint Maxion_Stop\(void\)\n\{',s);start=m.start()+1;pos=s.index('{',start)+1;depth=1
while depth: depth+=(s[pos]=='{')-(s[pos]=='}');pos+=1
body=s[start:pos]
pre=r'''#define main included_mmio_model_main
#include "mmio-model.c"
#undef main
static int maxion_eviction_failed, cache_result, reset_result;
static unsigned resets, evicts, fault_before_reset;
void Maxion_Reset_Warm_Core_Assert(void) { ++resets; fault_before_reset=page[MXP_M_FW_FAULT/4]; cores_active=reset_result; }
int Maxion_Shire_Cache_Evict(void) { ++evicts; return cache_result; }
'''
post=r'''
static void fixture(void)
{ offer_fixture(); cores_active=1; maxion_eviction_failed=cache_result=reset_result=0;resets=evicts=fault_before_reset=0; }
int main(void)
{
 uint32_t saved[1024];
 fixture(); memcpy(saved,page,sizeof(page)); unsigned writes=page_writes;
 TEST(Maxion_Stop()==0 && resets==1 && evicts==1 && !fault_before_reset);
 TEST(!packet_faulted && !memcmp(saved,page,sizeof(page)) && page_writes==writes);
 TEST(Maxion_Stop()==0 && !packet_faulted && !memcmp(saved,page,sizeof(page))); /* START's repeated STOP */
 for(uint32_t off=MXP_G_STATE;off<0x100;off+=4) {
   fixture();page[off/4]=1;memcpy(saved,page,sizeof(page));
   TEST(Maxion_Stop()==0 && fault_before_reset==MXP_FAULT_FIRMWARE);
   saved[MXP_M_FW_FAULT/4]=MXP_FAULT_FIRMWARE;
   TEST(packet_faulted && !memcmp(saved,page,sizeof(page)));
 }
 fixture();page[MXP_H_STATE/4]=MXP_STATE_UP;
 TEST(Maxion_Stop()==0 && fault_before_reset==MXP_FAULT_FIRMWARE);
 fixture();late_claim=4; /* claim arrives after final BEFORE-reset snapshot */
 TEST(Maxion_Stop()==0 && !fault_before_reset && packet_faulted && page[MXP_G_BOOT_ID/4]);
 fixture();cache_result=-1;
 TEST(Maxion_Stop()==-1 && maxion_eviction_failed && packet_faulted);
 TEST(Maxion_Stop()==-1 && evicts==1);
 fixture();reset_result=1;
 TEST(Maxion_Stop()==-1 && maxion_eviction_failed && !evicts && packet_faulted);
 printf("PASS: %u actual-source STOP integration assertions; unclaimed first hello preserved, claimed revoke BEFORE reset, late partial revoke AFTER reset, no clears, cache/reset failure latched\n",test_count);
}
'''
(r/'stop-model.c').write_text(pre+body+post)
