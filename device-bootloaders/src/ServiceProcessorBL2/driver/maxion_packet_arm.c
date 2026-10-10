/* Copyright (c) 2026 Ainekko, Co.
 * SPDX-License-Identifier: Apache-2.0 */
/*
 * One-boot physical arm, DEFAULT SKIP. Never read candidate iATU/mailbox or
 * configure Vault/DMA here. After a bad armed experiment, reset WITHOUT sending this
 * handshake: ordinary firmware can reach management/OTA again. No persistent
 * flag, self-modifying flash, PMIC policy or automatic retry is used.
 *
 * This is an operator interlock, NOT authentication or a firmware initialization
 * identity. The operator supplies a fresh random nonce; the reply must also echo
 * a CURRENT boot-time challenge. Drain queued RX before BOTH prompts, including
 * a bounded quiet interval, so pretyped/stale transcripts do not auto-arm.
 */
#include "maxion_packet.h"
#include "maxion_packet_io.h"
#include "etsoc/drivers/serial/serial.h"
#include "etsoc_hal/inc/DW_apb_uart.h"
#include "bl2_timer.h"
#include "FreeRTOS.h"
#include "task.h"
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define ARM_WINDOW_POLLS 5000u
#define ARM_QUIET_POLLS 20u
#define ARM_DRAIN_POLLS 100u
#define ARM_RX_LIMIT 256u
#define ARM_LINE_BYTES 80u

static int arm_window_used;
static volatile int runtime_requested;
static uint32_t initialization_id[4];

int Maxion_Packet_Runtime_Requested(void)
{
    return runtime_requested;
}

int Maxion_Packet_Get_Initialization_ID(uint32_t out[4])
{
    if (!runtime_requested || !out ||
        !(initialization_id[0] | initialization_id[1] |
          initialization_id[2] | initialization_id[3]))
    {
        return -1;
    }
    for (uint32_t word = 0; word < 4; word++)
    {
        out[word] = initialization_id[word];
    }
    return 0;
}

static uint32_t arm_uart_status(void)
{
    return ioread32(SP_UART0 + UART_LSR_ADDRESS);
}

static int arm_uart_bad(uint32_t status)
{
    return UART_LSR_OE_GET(status) || UART_LSR_PE_GET(status) ||
           UART_LSR_FE_GET(status) || UART_LSR_BI_GET(status) || UART_LSR_RFE_GET(status);
}

static int arm_drain_stale(void)
{
    uint32_t quiet = 0;
    uint32_t drained = 0;
    for (uint32_t poll = 0; poll < ARM_DRAIN_POLLS; poll++)
    {
        uint32_t status = arm_uart_status();
        int received = 0;
        while (UART_LSR_DR_GET(status))
        {
            if (++drained > ARM_RX_LIMIT)
            {
                return 0;
            }
            (void)ioread32(SP_UART0 + UART_RBR_ADDRESS);
            received = 1;
            status = arm_uart_status();
        }
        quiet = received ? 0u : quiet + 1u;
        if (quiet >= ARM_QUIET_POLLS)
        {
            return 1;
        }
        vTaskDelay(1u);
    }
    return 0; /* continuous input cannot extend the arming window indefinitely */
}

static int arm_read_line(char *line)
{
    uint32_t length = 0;
    for (uint32_t poll = 0; poll < ARM_WINDOW_POLLS; poll++)
    {
        uint32_t status = arm_uart_status();
        while (UART_LSR_DR_GET(status))
        {
            if (arm_uart_bad(status))
            {
                return 0;
            }
            uint32_t value = UART_RBR_RBR_RBR_GET(ioread32(SP_UART0 + UART_RBR_ADDRESS));
            if (value == '\r' || value == '\n')
            {
                line[length] = '\0';
                return length != 0;
            }
            if (value < 0x20u || value > 0x7eu || length + 1u >= ARM_LINE_BYTES)
            {
                return 0;
            }
            line[length++] = (char)value;
            status = arm_uart_status();
        }
        if (arm_uart_bad(status))
        {
            return 0;
        }
        vTaskDelay(1u);
    }
    return 0;
}

int Maxion_Packet_Request_Arm(void)
{
    static const char request_prefix[] = "MXPACKET REQUEST ";
    static const char hex[] = "0123456789abcdef";
    char line[ARM_LINE_BYTES];
    char reply[ARM_LINE_BYTES];
    char challenge[17];
    uint32_t nonzero = 0;
    uint32_t proposed_id[4] = {0};

    if (arm_window_used)
    {
        return runtime_requested;
    }
    arm_window_used = 1;
    if (!arm_drain_stale())
    {
        return 0;
    }
    SERIAL_puts(SP_UART0,
        "\r\nMXPK ONE-BOOT ARM (DEFAULT SKIP): within 5000 RTOS ticks (nominal 5s; uncalibrated) send "
        "MXPACKET REQUEST <fresh 32 lowercase hex operator nonce> then wait for challenge.\r\n");
    if (!arm_read_line(line) || strlen(line) != sizeof(request_prefix) - 1u + 32u ||
        memcmp(line, request_prefix, sizeof(request_prefix) - 1u) != 0)
    {
        goto skip;
    }
    for (uint32_t i = 0; i < 32; i++)
    {
        char ch = line[sizeof(request_prefix) - 1u + i];
        if ((ch < '0' || ch > '9') && (ch < 'a' || ch > 'f'))
        {
            goto skip;
        }
        nonzero |= (uint32_t)(ch != '0');
        /* Hex pairs are bytes in token order. Example 0123456789abcdef...
         * gives wire bytes 01 23 45 67 89 ab cd ef..., numeric LE words
         * 0x67452301, 0xefcdab89, ... . Never use timer challenge as ID. */
        uint32_t nibble = ch <= '9' ? (uint32_t)(ch - '0') : (uint32_t)(ch - 'a') + 10u;
        uint32_t byte = i / 2u;
        uint32_t shift = 8u * (byte % 4u) + ((i & 1u) ? 0u : 4u);
        proposed_id[byte / 4u] |= nibble << shift;
    }
    if (!nonzero || !arm_drain_stale())
    {
        goto skip;
    }
    /* No entropy/uniqueness claim about this timer. The operator nonce MUST be
     * freshly generated by host CSPRNG for every boot, never cached/reused or a
     * manually chosen constant. It supplies FW_ID; timer is ONLY an interlock. */
    uint64_t ticks = timer_get_ticks_count();
    for (uint32_t i = 0; i < 16; i++)
    {
        challenge[i] = hex[(ticks >> (4u * (15u - i))) & 0xfu];
    }
    challenge[16] = '\0';
    int n = snprintf(reply, sizeof(reply), "MXPACKET ARM %s:%s",
                     line + sizeof(request_prefix) - 1u, challenge);
    if (n <= 0 || (size_t)n >= sizeof(reply))
    {
        goto skip;
    }
    SERIAL_puts(SP_UART0,
        "MXPK CURRENT challenge; echo this exact line within 5000 RTOS ticks "
        "(nominal 5s; uncalibrated):\r\n");
    SERIAL_puts(SP_UART0, reply);
    SERIAL_puts(SP_UART0, "\r\n");
    if (!arm_read_line(line) || strcmp(line, reply) != 0)
    {
        goto skip;
    }
    for (uint32_t word = 0; word < 4; word++)
    {
        initialization_id[word] = proposed_id[word];
    }
    runtime_requested = 1; /* ID visible ONLY after second exact response; next boot SKIP */
    SERIAL_puts(SP_UART0,
        "MXPK ARMED ONE BOOT ONLY; unknown MMIO may strand SP. Next reset: do NOT arm.\r\n");
    return 1;

skip:
    SERIAL_puts(SP_UART0, "MXPK SKIPPED; ordinary legacy boot, no candidate/PC-MX/TRNG access.\r\n");
    return 0;
}
