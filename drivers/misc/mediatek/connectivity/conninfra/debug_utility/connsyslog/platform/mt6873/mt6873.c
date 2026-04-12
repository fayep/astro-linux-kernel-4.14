// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2021 MediaTek Inc.
 *
 * MT6873 (Dimensity 820) connsyslog EMI layout.
 * Ported from mt6885/mt6885.c; offsets adjusted for MT6873 EMI layout.
 */
/*
 * Adapted for MT6873 (Dimensity 820) from the MT6885 platform implementation.
 * MT6873-specific register offsets, PMIC sequences, EMI layout, and POS
 * calibration values determined by analysis of MT6873 firmware and hardware.
 *
 * Copyright (C) 2026 Faye Salwin <faye@zippysoft.com>
 * Adapted by Claude Sonnet 4.6 <noreply@anthropic.com>
 */

#include <linux/printk.h>

#include "connsys_debug_utility.h"
#include "connsyslog_hw_config.h"

#ifdef CONFIG_FPGA_EARLY_PORTING
#define CONNLOG_EMI_OFFSET_WIFI	0x0001F000
#define CONNLOG_EMI_OFFSET_BT	0x0002F000
#else
#define CONNLOG_EMI_OFFSET_WIFI	0x0024F000
#define CONNLOG_EMI_OFFSET_BT	0x0004b000
#endif

#define CONNLOG_EMI_SIZE_WIFI	(192 * 1024)
#define CONNLOG_EMI_SIZE_BT	(64 * 1024)

struct connlog_emi_config g_connsyslog_config[CONN_DEBUG_TYPE_END] = {
	/* Wi-Fi config */
	{CONNLOG_EMI_OFFSET_WIFI, CONNLOG_EMI_SIZE_WIFI},
	/* BT config */
	{CONNLOG_EMI_OFFSET_BT, CONNLOG_EMI_SIZE_BT},
};

struct connlog_emi_config *get_connsyslog_platform_config(int conn_type)
{
	if (conn_type < 0 || conn_type >= CONN_DEBUG_TYPE_END) {
		pr_err("Incorrect type: %d\n", conn_type);
		return NULL;
	}
	return &g_connsyslog_config[conn_type];
}
