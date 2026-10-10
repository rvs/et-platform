/* Copyright (c) 2026 Ainekko, Co.
 * SPDX-License-Identifier: Apache-2.0 */
/* Actual one-boot UART interlock + actual initializer/iATU sources.
 * ALL peripheral I/O/RTOS delay mocked; forbidden Vault/DMA calls counted. No hardware. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <setjmp.h>
#define MAXION_PACKET_ENABLE 1
#define MODEL_ARM_INTEGRATION 1
static uint32_t arm_model_status(void);
static uint32_t arm_model_pop(void);
static void arm_model_candidate_read(void);
#include "../../driver/maxion_packet_arm.c"
#define main included_mmio_model_main
#include "mmio-model.c"
#undef main

static unsigned uart_mode, ms, rx_head, rx_tail, prompt_count, confirmation_count, chars_dropped;
static char rx[4096], last_reply[ARM_LINE_BYTES];
static int rx_error, hang_on_candidate;
static jmp_buf hang_env;
enum { NO_INPUT, VALID, INVALID_REQUEST, ZERO_NONCE, BAD_NONCE, WRONG_REPLY,
       REPLY_TIMEOUT, PRETYPED_REPLY, VALID_AFTER_STALE, INPUT_ERROR, LONG_REQUEST };
static const char request[]="MXPACKET REQUEST 0123456789abcdeffedcba9876543210\r\n";
static const char *request_override;
static void feed(const char *s)
{
    size_t n=strlen(s); assert(rx_tail+n<sizeof(rx)); memcpy(rx+rx_tail,s,n);rx_tail+=(unsigned)n;
}
static uint32_t arm_model_status(void)
{ return (rx_head<rx_tail ? 1u : 0u)|(rx_error ? 2u : 0u); }
static uint32_t arm_model_pop(void)
{ assert(rx_head<rx_tail); ++chars_dropped; return (unsigned char)rx[rx_head++]; }
static void arm_model_candidate_read(void)
{ if (hang_on_candidate) longjmp(hang_env,1); }
uint64_t timer_get_ticks_count(void) { return (uint64_t)ms*1000u; }
void vTaskDelay(uint32_t ticks) { assert(ticks==1); ms+=ticks; }
int SERIAL_puts(uintptr_t port,const char *const text)
{
    assert(port==SP_UART0);
    if (strstr(text,"DEFAULT SKIP")) {
        ++prompt_count;
        switch(uart_mode) {
        case VALID: case VALID_AFTER_STALE: case WRONG_REPLY: case REPLY_TIMEOUT:
            feed(request_override ? request_override : request);break;
        case INVALID_REQUEST: feed("arm something else\r");break;
        case ZERO_NONCE: feed("MXPACKET REQUEST 00000000000000000000000000000000\r");break;
        case BAD_NONCE: feed("MXPACKET REQUEST 0123456789ABCDEF0123456789ABCDEF\r");break;
        case INPUT_ERROR: rx_error=1;feed(request);break;
        case LONG_REQUEST: for(unsigned i=0;i<100;i++)feed("X"); feed("\r");break;
        case PRETYPED_REPLY: feed(request);feed("MXPACKET ARM 0123456789abcdeffedcba9876543210:0000000000000000\r");break;
        default:break;
        }
    } else if (strncmp(text,"MXPACKET ARM ",13)==0) {
        ++confirmation_count;
        assert(!runtime_requested && !(initialization_id[0]|initialization_id[1]|initialization_id[2]|initialization_id[3]));
        assert(strlen(text)<sizeof(last_reply));strcpy(last_reply,text);
        if (uart_mode==VALID || uart_mode==VALID_AFTER_STALE) {feed(text);feed("\r");}
        else if(uart_mode==WRONG_REPLY)feed("MXPACKET ARM 0123456789abcdeffedcba9876543210:0000000000000000\r");
    }
    return (int)strlen(text);
}
static void reset_arm(unsigned choice)
{
    reset_model(); arm_window_used=runtime_requested=0;memset(initialization_id,0,sizeof(initialization_id));
    uart_mode=choice; ms=rx_head=rx_tail=prompt_count=confirmation_count=chars_dropped=0;
    rx_error=hang_on_candidate=0;memset(rx,0,sizeof(rx));memset(last_reply,0,sizeof(last_reply));
    request_override=NULL;
}
static void golden_encoding_tests(void)
{
    /* Test constants ONLY: live operators must use a NEW host-CSPRNG nonce.
     * These vectors independently pin byte order, leading zeros, and bit31. */
    static const struct { const char *token; uint32_t word[4]; } golden[] = {
        {"00000000000000000000000000000001", {0,0,0,0x01000000u}},
        {"00000000000000000000000000000080", {0,0,0,0x80000000u}},
        {"80000000000000000000000000000000", {0x00000080u,0,0,0}},
        {"ffffffffffffffffffffffffffffffff", {0xffffffffu,0xffffffffu,0xffffffffu,0xffffffffu}},
        {"000102030405060708090a0b0c0d0e0f", {0x03020100u,0x07060504u,0x0b0a0908u,0x0f0e0d0cu}}
    };
    for(unsigned i=0;i<sizeof(golden)/sizeof(golden[0]);i++) {
        char line[ARM_LINE_BYTES]; uint32_t id[4];
        reset_arm(VALID);
        snprintf(line,sizeof(line),"MXPACKET REQUEST %s\r",golden[i].token);
        request_override=line;
        TEST(Maxion_Packet_Request_Arm()==1);
        TEST(Maxion_Packet_Get_Initialization_ID(id)==0 && !memcmp(id,golden[i].word,sizeof(id)));
        disabled_vault=1;config_error=rng_error=-1;
        TEST(Maxion_Packet_Init()==0 && !rng_calls && !rng_config_calls && !cache_calls);
        TEST(!memcmp(&page[MXP_M_FW_ID/4],golden[i].word,sizeof(id)));
        activate_legacy();TEST(Maxion_Packet_Configure_Host_Map(bar_base,dram_extent)==0);
        Maxion_Packet_Publish();
        TEST(!memcmp(&dir[(ET_PACKET_CAP_DIR_OLD_BYTES+ET_PACKET_CAP_FW_ID_OFF)/4],golden[i].word,sizeof(id)));
    }
}
static void prove_no_risky_access(void)
{
    uint32_t unavailable[4]={1,2,3,4};
    TEST(Maxion_Packet_Get_Initialization_ID(unavailable)==-1 && unavailable[0]==1);
    TEST(!(initialization_id[0]|initialization_id[1]|initialization_id[2]|initialization_id[3]));
    TEST(Maxion_Packet_Init()==-1);
    TEST(Maxion_Packet_Reserve()==-1 && Maxion_Packet_Map(bar_base,dram_extent)==-1);
    Maxion_Packet_Publish(); Maxion_Packet_Before_Stop(); Maxion_Packet_After_Stop(); Maxion_Packet_Before_Wake();
    TEST(!page_writes && !page_reads && !candidate_reads && !atu_writes && !dir_writes);
    TEST(!rng_calls && !rng_config_calls && !init_attempted && !reserve_attempted && !map_attempted);
}
int main(void)
{
    for(unsigned choice=NO_INPUT;choice<=LONG_REQUEST;choice++) {
        reset_arm(choice);
        int armed=Maxion_Packet_Request_Arm();
        if(choice==VALID || choice==VALID_AFTER_STALE) {
            TEST(armed==1 && runtime_requested && prompt_count==1 && confirmation_count==1);
            TEST(!page_reads && !page_writes && !candidate_reads && !rng_calls && !rng_config_calls);
            uint32_t id[4];
            const uint32_t exact[4]={0x67452301u,0xefcdab89u,0x98badcfeu,0x10325476u};
            TEST(Maxion_Packet_Get_Initialization_ID(id)==0 && !memcmp(id,exact,sizeof(id)));
            disabled_vault=1;config_error=rng_error=-1;
            TEST(Maxion_Packet_Init()==0 && candidate_reads && page_initialized);
            TEST(!rng_calls && !rng_config_calls && !cache_calls);
            TEST(!memcmp(&page[MXP_M_FW_ID/4],exact,sizeof(exact)));
            activate_legacy();TEST(Maxion_Packet_Configure_Host_Map(bar_base,dram_extent)==0);
            Maxion_Packet_Publish();
            TEST(!memcmp(&dir[(ET_PACKET_CAP_DIR_OLD_BYTES+ET_PACKET_CAP_FW_ID_OFF)/4],exact,sizeof(exact)));
        } else {
            TEST(!armed && !runtime_requested && prompt_count==1);
            prove_no_risky_access();
        }
        unsigned prompts=prompt_count;
        uart_mode=VALID;feed(request); /* no later UART input can reopen the one-shot gate */
        TEST(Maxion_Packet_Request_Arm()==armed && prompt_count==prompts);
    }
    reset_arm(NO_INPUT); feed(request);feed("MXPACKET ARM old preboot confirmation\r");
    TEST(!Maxion_Packet_Request_Arm() && chars_dropped>0);prove_no_risky_access();
    reset_arm(VALID_AFTER_STALE);feed("old stale junk\rMXPACKET ARM old\r");
    TEST(Maxion_Packet_Request_Arm()==1 && chars_dropped>0);
    reset_arm(NO_INPUT); for(unsigned i=0;i<1000;i++)feed("X");
    TEST(!Maxion_Packet_Request_Arm() && !prompt_count);prove_no_risky_access();
    reset_arm(VALID);TEST(Maxion_Packet_Request_Arm()==1);
    memset(initialization_id,0,sizeof(initialization_id)); /* invalid accessor state fails closed */
    TEST(Maxion_Packet_Init()==-1 && !candidate_reads && !page_writes && !rng_calls && !rng_config_calls);
    /* Simulate an unknown4 load stranding an ARMED boot, then fresh BSS/card reset
     * with no operator input. Default skip does not reexecute that load or TRNG. */
    reset_arm(VALID); TEST(Maxion_Packet_Request_Arm()==1);hang_on_candidate=1;
    if(setjmp(hang_env)==0) { (void)Maxion_Packet_Init(); assert(!"candidate must simulate hang"); }
    TEST(candidate_reads>0 && !page_initialized && !page_writes);
    reset_arm(NO_INPUT);feed(request);feed("MXPACKET ARM stale from previous boot\r");
    TEST(!Maxion_Packet_Request_Arm());prove_no_risky_access();
    golden_encoding_tests();
    printf("PASS: %u arm/skip assertions; actual source, exact token ID including leading-zero/high-bit golden vectors, stale/invalid/timeout drop, two-phase arm only, one-boot closure, hang/reset SKIP ZERO risky accesses\n",test_count);
}
