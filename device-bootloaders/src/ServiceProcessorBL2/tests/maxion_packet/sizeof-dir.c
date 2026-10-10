/* Copyright (c) 2026 Ainekko, Co.
 * SPDX-License-Identifier: Apache-2.0 */
#include <stdio.h>
#include "config/mgmt_dir_regs.h"
int main(void) {
 printf("generic=%zu VQ=%zu region=%zu regions=%u DIR=%zu reserved=%u free=%zu append64=%zu\n", sizeof(SP_DEV_INTF_GENERIC_ATTR_s), sizeof(SP_DEV_INTF_VQ_ATTR_s), sizeof(SP_DEV_INTF_MEM_REGION_ATTR_s), SP_DEV_INTF_MEM_REGION_TYPE_NUM, sizeof(SP_DEV_INTF_REG_s), SP_DEV_INTF_SIZE, SP_DEV_INTF_SIZE-sizeof(SP_DEV_INTF_REG_s), sizeof(SP_DEV_INTF_REG_s)+64u);
}
