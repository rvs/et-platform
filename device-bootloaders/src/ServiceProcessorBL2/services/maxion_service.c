/***********************************************************************
*
* Copyright (c) 2025 Ainekko, Co.
* SPDX-License-Identifier: Apache-2.0
*
************************************************************************/
/*! \file maxion_service.c
    \brief DM_CMD_MAXION_CTL: stop / start / query the ET-Maxion cores from the
    host (BL2 linux variant only).  Lets a host stage an image for the Maxions
    through BAR0 and (re)boot them without reflashing:

        MAXION_CTL_OP_STOP   cores into warm reset, L2 (I/O-shire cache) written back
                             and invalidated -> the host may now write DRAM
        <host writes the image through BAR0 (device address = BAR0 offset +
         SP_DM_SCRATCH_REGION_BEGIN)>
        MAXION_CTL_OP_START  boot stub + parameter block, cores released, report

    Every operation answers with struct maxion_status_t (reset registers,
    parameter block, the boot stub's mailbox).
*/
/***********************************************************************/

#include "bl2_maxion_service.h"
#include "maxion_configuration.h"
#include "maxion_packet.h"
#include "dm.h"
#include "sp_host_iface.h"
#include "bl2_timer.h"
#include "log.h"
#include <string.h>

#define MAXION_CTL_SETTLE_MS_MAX 5000u

void maxion_service_process_request(tag_id_t tag_id, msg_id_t msg_id, void *buffer)
{
    static struct device_mgmt_maxion_ctl_rsp_t dm_rsp; /* 352 B, keep off the task stack */
    const struct device_mgmt_maxion_ctl_cmd_t *cmd = (const struct device_mgmt_maxion_ctl_cmd_t *)buffer;
    uint64_t req_start_time = timer_get_ticks_count();
    int32_t status = STATUS_SUCCESS;
    uint32_t settle_ms;

    if (msg_id != DM_CMD_MAXION_CTL)
    {
        Log_Write(LOG_LEVEL_ERROR, "maxion_service: unexpected msg id %d\r\n", msg_id);
        return;
    }

    switch (cmd->req.op)
    {
        case MAXION_CTL_OP_STATUS:
            break;
        case MAXION_CTL_OP_STOP:
            if (Maxion_Stop() != 0)
            {
                status = GENERAL_ERROR; /* cores held in reset; DDR staging is unsafe */
            }
            break;
        case MAXION_CTL_OP_START:
            settle_ms = cmd->req.settle_ms;
            if (settle_ms > MAXION_CTL_SETTLE_MS_MAX)
            {
                settle_ms = MAXION_CTL_SETTLE_MS_MAX;
            }
            if (0 != Maxion_Start(cmd->req.entry, cmd->req.dtb, cmd->req.hartmask, cmd->req.flags, cmd->req.probe,
                                  settle_ms))
            {
                status = GENERAL_ERROR; /* initialization/eviction failure, or no next-stage entry */
            }
            break;
        case MAXION_CTL_OP_WAKE:
            /* DM Wake is a lifecycle event, unlike initial boot's internal wake. */
            Maxion_Packet_Before_Wake();
            if (Maxion_Wake_Harts(cmd->req.hartmask) != 0)
            {
                status = GENERAL_ERROR;
            }
            break;
        default:
            status = GENERAL_ERROR; /* unknown op */
            break;
    }

    memset(&dm_rsp, 0, sizeof(dm_rsp));
    Maxion_Get_Status(&dm_rsp.status);
    FILL_RSP_HEADER(dm_rsp, tag_id, DM_CMD_MAXION_CTL, timer_get_ticks_count() - req_start_time, status);

    if (STATUS_SUCCESS != SP_Host_Iface_CQ_Push_Cmd((char *)&dm_rsp, sizeof(dm_rsp)))
    {
        Log_Write(LOG_LEVEL_ERROR, "maxion_service: Cqueue push error!\r\n");
    }
}
