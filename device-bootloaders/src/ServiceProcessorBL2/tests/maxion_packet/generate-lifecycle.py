# Copyright (c) 2026 Ainekko, Co.
# SPDX-License-Identifier: Apache-2.0
from pathlib import Path
import sys
root=Path(sys.argv[1]).resolve()
repo=Path(__file__).resolve().parents[5]
config=(repo/'device-bootloaders/src/ServiceProcessorBL2/driver/maxion_configuration.c').read_text()
service=(repo/'device-bootloaders/src/ServiceProcessorBL2/services/maxion_service.c').read_text()
def extract(text,name):
    # Locate signature including return type, then bracket-match exact original body.
    import re
    m=re.search(r'\n(?:void|int) '+name+r'\([^;]*?\)\n\{',text,re.S)
    assert m, name
    left=text.index('{',m.start());depth=1;end=left+1
    while depth:
        depth += (text[end]=='{')-(text[end]=='}');end+=1
    return text[m.start()+1:end]
pre=r'''/* Exact production lifecycle function bodies extracted at test invocation.
 * Peripheral/reset/cache/SRAM operations are mocked; no hardware execution. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#define MAXION_PACKET_ENABLE 1
#include "maxion_configuration.h"
#include "maxion_packet.h"
#include "hwinc/hal_device.h"
#include "hwinc/sp_misc.h"
#include "hwinc/sp_cru_reset.h"
#include "management-api/device_mgmt_api_spec.h"
#include "management-api/device_mgmt_api_rpc_types.h"
#define LOG_LEVEL_INFO 0
#define LOG_LEVEL_ERROR 1
#define LOG_LEVEL_CRITICAL 2
#define Log_Write(...) ((void)0)
#define MAXION_CTL_SETTLE_MS_MAX 5000u
#define PU_UART1 1
#define STATUS_SUCCESS 0
#define GENERAL_ERROR -1
#define FILL_RSP_HEADER(rsp,tag,msg,latency,sts) do { (void)(tag); (void)(msg); (void)(latency); (rsp).rsp_hdr.rsp_hdr_ext.status=(sts); } while(0)
static unsigned resets,releases,evicts,code_writes,status_clears,loads,param_writes,serial_calls,msip_writes,failstops,reports,queues;
static int initialized,evict_error,last_status,reset_failed,requested;
int Maxion_Packet_Runtime_Requested(void) { return requested; }
static unsigned stop_checks,wake_checks;
static int maxion_eviction_failed;
void Maxion_Reset_Warm_Core_Assert(void) { ++resets; }
void Maxion_Reset_Warm_Core_Release(void) { ++releases; }
int Maxion_Shire_Cache_Evict(void) { ++evicts; return evict_error; }
int Maxion_Packet_Initialized(void) { return initialized; }
void Maxion_Packet_Failstop(void) { assert(resets>0); ++failstops; }
void Maxion_Packet_Before_Stop(void) {}
void Maxion_Packet_After_Stop(void) { assert(resets>0); ++stop_checks; }
void Maxion_Packet_Before_Wake(void) { ++wake_checks; }
void maxion_packet_order(void) {}
void Maxion_Initialize_Boot_Code(void) { ++code_writes; }
void Maxion_Clear_Boot_Status(void) { ++status_clears; }
int Maxion_Load_Next_Stage(uint64_t *entry) { ++loads; *entry=0x8000000000ULL; return 0; }
void Maxion_Set_Boot_Params(uint64_t entry,uint64_t dtb,uint64_t harts,uint64_t flags,uint64_t probe)
{ (void)entry; (void)dtb; (void)harts; (void)flags; (void)probe; ++param_writes; }
void SERIAL_init(int port) { assert(port==PU_UART1); ++serial_calls; }
uint64_t Maxion_Read_Mtime(void) { return 123; }
void vTaskDelay(uint32_t ms) { (void)ms; }
void Maxion_Report_Boot_Status(uint64_t before,uint32_t elapsed) { (void)before; (void)elapsed; ++reports; }
void Maxion_Set_BootVector(uint64_t address) { (void)address; }
void Maxion_Check_If_Booted(void) {}
void Maxion_Get_Status(struct maxion_status_t *st) { memset(st,0,sizeof(*st)); }
uint64_t timer_get_ticks_count(void) { return 456; }
uint32_t ioread32(uintptr_t address) { return address==R_SP_CRU_BASEADDR+RESET_MANAGER_RM_MAX_WARM_OFFSET && reset_failed ? 0xf0u : 0; }
void iowrite32(uintptr_t address,uint32_t value)
{
 assert(address>=R_MX_CLINT_BASEADDR && address<R_MX_CLINT_BASEADDR+16);
 assert(value==1); ++msip_writes;
}
int SP_Host_Iface_CQ_Push_Cmd(char *buffer,size_t size)
{
 assert(size==sizeof(struct device_mgmt_maxion_ctl_rsp_t));
 last_status=((struct device_mgmt_maxion_ctl_rsp_t *)buffer)->rsp_hdr.rsp_hdr_ext.status;
 ++queues; return 0;
}
'''
parts=[extract(config,name) for name in ['Maxion_Wake_Harts','Maxion_Stop','Maxion_Start','Maxion_Boot']]
parts.append(extract(service,'maxion_service_process_request'))
parts.append(extract(config,'Maxion_Get_Status').replace('void Maxion_Get_Status(', 'void Test_Maxion_Get_Status('))
import re
pre += '\n'.join(re.findall(r'^#define MAXION_BOOT_PARAM_.*$',config,re.M))+'\n'
post=r'''
static void reset_model(void)
{
 resets=releases=evicts=code_writes=status_clears=loads=param_writes=serial_calls=msip_writes=failstops=reports=queues=0;
 requested=1; initialized=1; evict_error=0; maxion_eviction_failed=0; last_status=reset_failed=0; stop_checks=wake_checks=0;
}
static unsigned cases;
#define TEST(e) do { assert(e); ++cases; } while(0)
static void command(unsigned op)
{
 struct device_mgmt_maxion_ctl_cmd_t cmd={0}; cmd.req.op=(uint32_t)op;
 cmd.req.entry=0x8000000000ULL; cmd.req.hartmask=15;
 maxion_service_process_request(1,DM_CMD_MAXION_CTL,&cmd);
}
int main(void)
{
 reset_model(); TEST(Maxion_Start(0x8000000000ULL,0,15,0,0,0)==0);
 TEST(resets==1 && evicts==1 && failstops==0 && stop_checks==2 && releases==1 && msip_writes==3);
 TEST(code_writes==1 && status_clears==1 && !loads && param_writes==1 && serial_calls==1);
 reset_model(); evict_error=-1;
 TEST(Maxion_Stop()==-1 && maxion_eviction_failed && resets==1 && evicts==1);
 TEST(Maxion_Start(0,0,15,0,0,0)==-1);
 TEST(!code_writes && !status_clears && !loads && !param_writes && !serial_calls && !releases);
 TEST(evicts==1); /* No retry can erase a failed eviction latch. */
 TEST(Maxion_Wake_Harts(15)==-1 && !msip_writes);
 Maxion_Boot(15,0); TEST(!code_writes && !loads && !releases);
 command(MAXION_CTL_OP_STOP); TEST(last_status==GENERAL_ERROR && queues==1);
 command(MAXION_CTL_OP_START); TEST(last_status==GENERAL_ERROR && queues==2 && !releases && !loads);
 command(MAXION_CTL_OP_WAKE); TEST(last_status==GENERAL_ERROR && queues==3 && !msip_writes);
 reset_model(); initialized=0;
 TEST(Maxion_Start(0,0,15,0,0,0)==-1 && !loads && !releases);
 TEST(Maxion_Wake_Harts(15)==-1 && !msip_writes);
 Maxion_Boot(15,0); TEST(!code_writes && !loads && !releases);
 reset_model(); command(MAXION_CTL_OP_STOP);
 TEST(last_status==STATUS_SUCCESS && failstops==0 && stop_checks==1 && resets==1 && !releases);
 reset_model(); command(MAXION_CTL_OP_START);
 TEST(last_status==STATUS_SUCCESS && failstops==0 && stop_checks==2 && releases==1);
 reset_model(); command(MAXION_CTL_OP_WAKE);
 TEST(last_status==STATUS_SUCCESS && failstops==0 && wake_checks==1 && msip_writes==4);
 reset_model(); reset_failed=1;
 TEST(Maxion_Stop()==-1 && !evicts && failstops==1 && maxion_eviction_failed);
 reset_model(); initialized=0;
 struct maxion_status_t st; memset(&st,0xff,sizeof(st));
 Test_Maxion_Get_Status(&st);
 TEST(!st.entry && !st.hartmask && st.mtime==123);
 for (unsigned i=0;i<sizeof(st.mailbox);i++) TEST(((unsigned char *)&st.mailbox)[i]==0);
 reset_model(); requested=0; initialized=0;
 Maxion_Boot(15,0); TEST(releases==1 && loads==1 && code_writes==1 && !resets);
 TEST(Maxion_Start(0x8000000000ULL,0,15,0,0,0)==0 && releases==2);
 TEST(Maxion_Wake_Harts(15)==0);
 reset_model(); command(MAXION_CTL_OP_STATUS);
 TEST(last_status==STATUS_SUCCESS && !failstops && !releases && !msip_writes && !resets);
 printf("PASS: %u lifecycle/control-flow assertions, exact production functions; STOP/START/WAKE DM error propagation, eviction latch blocks DDR restage/release/boot/wake, init guards\n",cases);
}
'''
(root/'lifecycle-model.c').write_text(pre+'\n\n'.join(parts)+post)
