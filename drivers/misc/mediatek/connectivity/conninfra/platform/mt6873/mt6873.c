// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2021 MediaTek Inc.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See http://www.gnu.org/licenses/gpl-2.0.html for more details.
 */
/*
 * Adapted for MT6873 (Dimensity 820) from the MT6885 platform implementation.
 * MT6873-specific register offsets, PMIC sequences, EMI layout, and POS
 * calibration values determined by analysis of MT6873 firmware and hardware.
 *
 * Copyright (C) 2026 Faye Salwin <faye@zippysoft.com>
 * Adapted by Claude Sonnet 4.6 <noreply@anthropic.com>
 */

/*! \file
*    \brief  Declaration of library functions
*
*    Any definitions in this file will be shared among GLUE Layer and internal Driver Stack.
*/

#define pr_fmt(fmt) KBUILD_MODNAME "@(%s:%d) " fmt, __func__, __LINE__

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/memblock.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/of_irq.h>
#include <linux/of_address.h>
#include <linux/io.h>
#include <mtk_clkbuf_ctl.h>

#include <connectivity_build_in_adapter.h>

#include "osal.h"
#include "conninfra.h"
#include "conninfra_conf.h"
#include "consys_hw.h"
#include "consys_reg_mng.h"
#include "consys_reg_util.h"
#include "include/mt6873.h"
#include "include/mt6873_pos.h"
#include "include/mt6873_consys_reg.h"
#include "include/mt6873_consys_reg_offset.h"

/*******************************************************************************
*                         C O M P I L E R   F L A G S
********************************************************************************
*/

/*******************************************************************************
*                                 M A C R O S
********************************************************************************
*/
#define CONSYS_PWR_SPM_CTRL	1
/* MT6873: chip ID and IP version */
#define PLATFORM_SOC_CHIP	0x6873
#define CONN_HW_VER		0x10070000	/* CONSYS_IP_VER_ID from mt6873.h */

/* MT6873: AFE WBG register base (fixed hardware address, not from DTS) */
#define CONSYS_AFE_WBG_REG_BASE		0x180B3000

/* MT6873: AFE WBG register offsets */
#define CONSYS_AFE_WBG_REG_AFE_01_OFFSET	0x10
#define CONSYS_AFE_WBG_REG_RCK_01_OFFSET	0x18
#define CONSYS_AFE_WBG_REG_GL1_01_OFFSET	0x40
#define CONSYS_AFE_WBG_REG_BT_TX_03_OFFSET	0x58
#define CONSYS_AFE_WBG_REG_WF0_TX_03_OFFSET	0x78
#define CONSYS_AFE_WBG_REG_WF1_TX_03_OFFSET	0x94
#define CONSYS_AFE_WBG_REG_GL5_01_OFFSET	0x100

/* MT6873: AFE WBG register values */
#define CONSYS_AFE_WBG_REG_AFE_01_VALUE		0x00000000
#define CONSYS_AFE_WBG_REG_RCK_01_VALUE		0x144B0160
#define CONSYS_AFE_WBG_REG_GL1_01_VALUE		0x10990C13
#define CONSYS_AFE_WBG_REG_BT_TX_03_VALUE	0xCD258051
#define CONSYS_AFE_WBG_REG_WF0_TX_03_VALUE	0xC5258251
#define CONSYS_AFE_WBG_REG_WF1_TX_03_VALUE	0xC5258251
#define CONSYS_AFE_WBG_REG_GL5_01_VALUE		0x10990C13

/*******************************************************************************
*                    E X T E R N A L   R E F E R E N C E S
********************************************************************************
*/

/*******************************************************************************
*                              C O N S T A N T S
********************************************************************************
*/

/*******************************************************************************
*                             D A T A   T Y P E S
********************************************************************************
*/

/*******************************************************************************
*                  F U N C T I O N   D E C L A R A T I O N S
********************************************************************************
*/

static int consys_clk_get_from_dts(struct platform_device *pdev);
static int consys_clock_buffer_ctrl(unsigned int enable);
static unsigned int consys_soc_chipid_get(void);
static unsigned int consys_get_hw_ver(void);
static void consys_clock_fail_dump(void);
static int consys_thermal_query(void);
static int consys_power_state(void);
static int consys_bus_clock_ctrl(enum consys_drv_type drv_type,
				 unsigned int bus_clock, int status);
static void consys_afe_reg_setting(void);


/*******************************************************************************
*                            P U B L I C   D A T A
********************************************************************************
*/

/* MT6873: two clocks — conn (MTCMOS) and ccif (clk_infracfg_ao_ccif4_ap_cg) */
struct clk *clk_scp_conn_main;		/* ctrl conn_power_on/off */
struct clk *clk_infracfg_ao_ccif4_ap_cg;	/* MT6873: extra CCIF clock */

struct consys_plat_thermal_data g_consys_plat_therm_data;

struct consys_hw_ops_struct g_consys_hw_ops = {
	/* load from dts */
	/* TODO: mtcmos should move to a independent module */
	.consys_plt_clk_get_from_dts = consys_clk_get_from_dts,

	/* clock */
	.consys_plt_clock_buffer_ctrl = consys_clock_buffer_ctrl,
	.consys_plt_co_clock_type = consys_co_clock_type,

	/* POS — implemented in mt6873_pos.c */
	.consys_plt_conninfra_on_power_ctrl = consys_conninfra_on_power_ctrl,
	.consys_plt_set_if_pinmux = consys_set_if_pinmux,

	.consys_plt_polling_consys_chipid = consys_polling_chipid,
	.consys_plt_d_die_cfg = connsys_d_die_cfg,
	.consys_plt_spi_master_cfg = connsys_spi_master_cfg,
	.consys_plt_a_die_cfg = connsys_a_die_cfg,
	.consys_plt_afe_wbg_cal = connsys_afe_wbg_cal,
	.consys_plt_subsys_pll_initial = connsys_subsys_pll_initial,
	.consys_plt_low_power_setting = connsys_low_power_setting,

	.consys_plt_afe_reg_setting = consys_afe_reg_setting,

	.consys_plt_soc_chipid_get = consys_soc_chipid_get,
	.consys_plt_conninfra_wakeup = consys_conninfra_wakeup,
	.consys_plt_conninfra_sleep = consys_conninfra_sleep,
	.consys_plt_is_rc_mode_enable = consys_is_rc_mode_enable,

	/* debug */
	.consys_plt_clock_fail_dump = consys_clock_fail_dump,
	.consys_plt_get_hw_ver = consys_get_hw_ver,

	/* SPI — implemented in mt6873_pos.c */
	.consys_plt_spi_read = consys_spi_read,
	.consys_plt_spi_write = consys_spi_write,
	.consys_plt_adie_top_ck_en_on = consys_adie_top_ck_en_on,
	.consys_plt_adie_top_ck_en_off = consys_adie_top_ck_en_off,
	.consys_plt_spi_clock_switch = consys_spi_clock_switch,
	.consys_plt_subsys_status_update = consys_subsys_status_update,

	.consys_plt_thermal_query = consys_thermal_query,
	.consys_plt_power_state = consys_power_state,
	.consys_plt_config_setup = consys_config_setup,
	.consys_plt_bus_clock_ctrl = consys_bus_clock_ctrl,
};

/*******************************************************************************
*                           P R I V A T E   D A T A
********************************************************************************
*/

/*******************************************************************************
*                              F U N C T I O N S
********************************************************************************
*/

struct consys_hw_ops_struct *get_consys_platform_ops(void)
{
	return &g_consys_hw_ops;
}

/*
 * MT6873: get TWO clocks from DTS:
 *   "conn"  — MTCMOS (clk_scp_conn_main)
 *   "ccif"  — clk_infracfg_ao_ccif4_ap_cg
 * This is the !COMMON_KERNEL_CLK_SUPPORT path (kernel 4.14).
 * Ported from mt6873.c:478.
 */
static int consys_clk_get_from_dts(struct platform_device *pdev)
{
	clk_scp_conn_main = devm_clk_get(&pdev->dev, "conn");
	if (IS_ERR(clk_scp_conn_main)) {
		pr_err("[CCF]cannot get clk_scp_conn_main clock.\n");
		return PTR_ERR(clk_scp_conn_main);
	}
	pr_info("[CCF]clk_scp_conn_main=%p\n", clk_scp_conn_main);

	/* MT6873: also get the CCIF clock */
	clk_infracfg_ao_ccif4_ap_cg = devm_clk_get(&pdev->dev, "ccif");
	if (IS_ERR(clk_infracfg_ao_ccif4_ap_cg)) {
		pr_err("[CCF]cannot get clk_infracfg_ao_ccif4_ap_cg clock.\n");
		return PTR_ERR(clk_infracfg_ao_ccif4_ap_cg);
	}
	pr_info("[CCF]clk_infracfg_ao_ccif4_ap_cg=%p\n",
		clk_infracfg_ao_ccif4_ap_cg);

	return 0;
}

/*
 * MT6873: enable/disable both clocks.
 * Enable order:  conn first, then ccif.
 * Disable order: ccif first, then conn (reverse).
 * This is the !COMMON_KERNEL_CLK_SUPPORT path (kernel 4.14).
 */
int consys_platform_spm_conn_ctrl(unsigned int enable)
{
	int ret = 0;

	if (enable) {
		ret = clk_prepare_enable(clk_scp_conn_main);
		if (ret) {
			pr_err("Turn on conn_infra power fail. Ret=%d\n", ret);
			return -1;
		}
		/* MT6873: also enable CCIF clock */
		ret = clk_prepare_enable(clk_infracfg_ao_ccif4_ap_cg);
		if (ret) {
			pr_err("Turn on clk_infracfg_ao_ccif4_ap_cg fail. Ret=%d\n",
			       ret);
			clk_disable_unprepare(clk_scp_conn_main);
			return -1;
		}
	} else {
		/* MT6873: disable in reverse order */
		clk_disable_unprepare(clk_infracfg_ao_ccif4_ap_cg);
		clk_disable_unprepare(clk_scp_conn_main);
	}

	return ret;
}

/*
 * MT6873: calls clk_buf_ctrl(CLK_BUF_CONN, ...).
 * Ported from mt6873.c:526, !COMMON_KERNEL_CLK_SUPPORT path.
 */
static int consys_clock_buffer_ctrl(unsigned int enable)
{
	if (enable)
		clk_buf_ctrl(CLK_BUF_CONN, true);	/* open XO_WCN */
	else
		clk_buf_ctrl(CLK_BUF_CONN, false);	/* close XO_WCN */
	return 0;
}

/*
 * MT6873: use conninfra conf path — matches MT6885 pattern.
 */
int consys_co_clock_type(void)
{
	const struct conninfra_conf *conf;

	/* Default solution */
	conf = conninfra_conf_get_cfg();
	if (conf == NULL) {
		pr_err("[%s] Get conf fail", __func__);
		return -1;
	}
	/* TODO: for co-clock mode, there are two cases: 26M and 52M. */
	if (conf->tcxo_gpio != 0)
		return CONNSYS_CLOCK_SCHEMATIC_26M_EXTCXO;
	else
		return CONNSYS_CLOCK_SCHEMATIC_26M_COTMS;
}

static unsigned int consys_soc_chipid_get(void)
{
	return PLATFORM_SOC_CHIP;	/* MT6873 */
}

static unsigned int consys_get_hw_ver(void)
{
	return CONN_HW_VER;	/* 0x10070000 = CONSYS_IP_VER_ID */
}

/*
 * MT6873: full port of consys_ic_clock_fail_dump from mt6873.c:2101.
 * Reads oscillator state and gating state registers via
 * CON_REG_INFRA_CFG_ADDR and CON_REG_HOST_CSR_ADDR.
 */
static void consys_clock_fail_dump(void)
{
	char *buffer = NULL, *temp = NULL;
	int size = 1024;
	void __iomem *addr = NULL;

	pr_info("[%s]", __func__);

	if (CON_REG_INFRA_CFG_ADDR == 0)
		return;

	buffer = kmalloc(size, GFP_KERNEL);
	if (!buffer)
		return;

	temp = buffer;
	temp += snprintf(temp, size - (temp - buffer),
		"CONN_HIF_TOP_MISC=0x%08x CONN_HIF_BUSY_STATUS=0x%08x\n",
		CONSYS_REG_READ(CON_REG_INFRA_CFG_ADDR + 0x2104),
		CONSYS_REG_READ(CON_REG_INFRA_CFG_ADDR + 0x2138));

	CONSYS_REG_WRITE(CON_REG_INFRA_CFG_ADDR + 0x212C, 0x3333);
	temp += snprintf(temp, size - (temp - buffer),
		"Write HIF_DBG_IDX to 0x3333\n");

	temp += snprintf(temp, size - (temp - buffer),
		"CONSYS_HIF_DBG_PROBE=0x%08x CONN_HIF_TOP_MISC=0x%08x\n",
		CONSYS_REG_READ(CON_REG_INFRA_CFG_ADDR + 0x2130),
		CONSYS_REG_READ(CON_REG_INFRA_CFG_ADDR + 0x2104));

	temp += snprintf(temp, size - (temp - buffer),
		"CONN_HIF_BUSY_STATUS=0x%08x CONN_HIF_PDMA_BUSY_STATUS=0x%08x\n",
		CONSYS_REG_READ(CON_REG_INFRA_CFG_ADDR + 0x2138),
		CONSYS_REG_READ(CON_REG_INFRA_CFG_ADDR + 0x2168));

	CONSYS_REG_WRITE(CON_REG_INFRA_CFG_ADDR + 0x212C, 0x2222);
	temp += snprintf(temp, size - (temp - buffer),
		"Write HIF_DBG_IDX to 0x2222\n");

	temp += snprintf(temp, size - (temp - buffer),
		"CONSYS_HIF_DBG_PROBE=0x%08x\n",
		CONSYS_REG_READ(CON_REG_INFRA_CFG_ADDR + 0x2130));

	CONSYS_REG_WRITE(CON_REG_INFRA_CFG_ADDR + 0x212C, 0x3333);
	temp += snprintf(temp, size - (temp - buffer),
		"Write HIF_DBG_IDX to 0x3333\n");

	temp += snprintf(temp, size - (temp - buffer),
		"CONSYS_HIF_DBG_PROBE=0x%08x\n",
		CONSYS_REG_READ(CON_REG_INFRA_CFG_ADDR + 0x2130));

	CONSYS_REG_WRITE(CON_REG_INFRA_CFG_ADDR + 0x212C, 0x4444);
	temp += snprintf(temp, size - (temp - buffer),
		"Write HIF_DBG_IDX to 0x4444\n");

	temp += snprintf(temp, size - (temp - buffer),
		"CONSYS_HIF_DBG_PROBE=0x%08x CONN_MCU_EMI_CONTROL=0x%08x\n",
		CONSYS_REG_READ(CON_REG_INFRA_CFG_ADDR + 0x2130),
		CONSYS_REG_READ(CON_REG_INFRA_CFG_ADDR + 0x0150));

	temp += snprintf(temp, size - (temp - buffer),
		"EMI_CONTROL_DBG_PROBE=0x%08x\n",
		CONSYS_REG_READ(CON_REG_INFRA_CFG_ADDR + 0x0144));

	temp += snprintf(temp, size - (temp - buffer),
		"CONN_MCU_CLOCK_CONTROL=0x%08x CONN_MCU_BUS_CONTROL=0x%08x\n",
		CONSYS_REG_READ(CON_REG_INFRA_CFG_ADDR + 0x0100),
		CONSYS_REG_READ(CON_REG_INFRA_CFG_ADDR + 0x0110));

	CONSYS_REG_WRITE(CON_REG_INFRA_CFG_ADDR + 0x0400, 0x003e3d00);
	temp += snprintf(temp, size - (temp - buffer),
		"CONN_MCU_DEBUG_STATUS=0x%08x\n",
		CONSYS_REG_READ(CON_REG_INFRA_CFG_ADDR + 0x040c));

	CONSYS_REG_WRITE(CON_REG_INFRA_CFG_ADDR + 0x0400, 0x00403f00);
	temp += snprintf(temp, size - (temp - buffer),
		"CONN_MCU_DEBUG_STATUS=0x%08x\n",
		CONSYS_REG_READ(CON_REG_INFRA_CFG_ADDR + 0x040c));

	CONSYS_REG_WRITE(CON_REG_INFRA_CFG_ADDR + 0x0400, 0x00424100);
	temp += snprintf(temp, size - (temp - buffer),
		"CONN_MCU_DEBUG_STATUS=0x%08x\n",
		CONSYS_REG_READ(CON_REG_INFRA_CFG_ADDR + 0x040c));

	CONSYS_REG_WRITE(CON_REG_INFRA_CFG_ADDR + 0x0400, 0x00444300);
	temp += snprintf(temp, size - (temp - buffer),
		"CONN_MCU_DEBUG_STATUS=0x%08x\n",
		CONSYS_REG_READ(CON_REG_INFRA_CFG_ADDR + 0x040c));

	pr_err("%s length = %zu", buffer, strlen(buffer));

	/* Extra register reads via ioremap (fixed physical addresses) */
	addr = ioremap_nocache(0x180bc000, 0x100);
	if (addr) {
		temp = buffer;
		/* conn2ap axi master sleep prot info */
		temp += snprintf(temp, size - (temp - buffer),
			"0x180bc010=0x%08x\n",
			CONSYS_REG_READ(addr + 0x10));
		/* conn_mcu2ap axi master sleep prot info */
		temp += snprintf(temp, size - (temp - buffer),
			"0x180bc014=0x%08x\n",
			CONSYS_REG_READ(addr + 0x14));
		/* conn2ap axi gals bus info */
		temp += snprintf(temp, size - (temp - buffer),
			"0x180bc018=0x%08x\n",
			CONSYS_REG_READ(addr + 0x18));
		/* conn2ap mux4to1 debug info */
		temp += snprintf(temp, size - (temp - buffer),
			"0x180bc01c=0x%08x\n",
			CONSYS_REG_READ(addr + 0x1c));
		/* conn_hif_off bus busy info */
		temp += snprintf(temp, size - (temp - buffer),
			"0x180bc020=0x%08x\n",
			CONSYS_REG_READ(addr + 0x20));
		iounmap(addr);
	}

	addr = ioremap_nocache(0x10001B20, 0x100);
	if (addr) {
		temp += snprintf(temp, size - (temp - buffer),
			"0x10001B20=0x%08x\n",
			CONSYS_REG_READ(addr));
		iounmap(addr);
	}

	addr = ioremap_nocache(0x1800713c, 0x100);
	if (addr) {
		/* conn_hif_on misc info */
		temp += snprintf(temp, size - (temp - buffer),
			"0x1800713c=0x%08x\n",
			CONSYS_REG_READ(addr));
		iounmap(addr);
	}

	addr = ioremap_nocache(0x180c1144, 0x100);
	if (addr) {
		/* conn_on_host debug flag */
		temp += snprintf(temp, size - (temp - buffer),
			"0x180c1144=0x%08x\n",
			CONSYS_REG_READ(addr));
		iounmap(addr);
	}

	addr = ioremap_nocache(0x1020E804, 0x100);
	if (addr) {
		temp += snprintf(temp, size - (temp - buffer),
			"0x1020E804=0x%08x\n",
			CONSYS_REG_READ(addr));
		iounmap(addr);
	}

	pr_err("%s length = %zu", buffer, strlen(buffer));
	kfree(buffer);
}

/*
 * MT6873: combines consys_dump_osc_state (mt6873.c:2246) and
 * consys_dump_gating_state (mt6873.c:2302).
 * Returns 0.
 */
static int consys_power_state(void)
{
#define MCU_OSC_EN_BIT		6
#define BT_OSC_EN_BIT		8
#define GPS_OSC_EN_BIT		9
#define WIFI_OSC_EN_BIT		12
#define FM_OSC_EN_BIT		7
#define AP2CONN_OSC_EN_BIT	5
#define CONN_CFG_ON_MON_CTL_OFFSET	0x320
#define CONN_CFG_ON_MON_SEL0_OFFSET	0x328
#define CONN_CFG_ON_MON_SEL1_OFFSET	0x32C
#define CONN_CFG_ON_MON_SEL2_OFFSET	0x330
#define CONN_CFG_ON_MON_SEL3_OFFSET	0x334
#define CONN_CFG_ON_DBGSEL_OFFSET	0x310
#define CONN_CFG_ON_MON_FLAG_RECORD_OFFSET	0x340
/* MT6873: conn_hif_on base register for gating state */
#define CONN_MCU_MAILBOX_DBG_OFFSET	0x0120

	/* --- Oscillator state (mt6873.c:2246) --- */
	if (MCU_TOP_MISC_ON_BASE_ADDR != 0) {
		unsigned int osc_value = 0;
		unsigned int mcu_osc_en, bt_osc_en, gps_osc_en;
		unsigned int wifi_osc_en, fm_osc_en, ap2conn_osc_en;
		char osc_buf[256] = {'\0'};

		CONSYS_REG_WRITE(MCU_TOP_MISC_ON_BASE_ADDR + CONN_CFG_ON_MON_CTL_OFFSET,
				 0x80000001);
		CONSYS_REG_WRITE(MCU_TOP_MISC_ON_BASE_ADDR + CONN_CFG_ON_MON_SEL0_OFFSET,
				 0x03020100);
		CONSYS_REG_WRITE(MCU_TOP_MISC_ON_BASE_ADDR + CONN_CFG_ON_MON_SEL1_OFFSET,
				 0x07060504);
		CONSYS_REG_WRITE(MCU_TOP_MISC_ON_BASE_ADDR + CONN_CFG_ON_MON_SEL2_OFFSET,
				 0x0b0a0908);
		CONSYS_REG_WRITE(MCU_TOP_MISC_ON_BASE_ADDR + CONN_CFG_ON_MON_SEL3_OFFSET,
				 0x0f0e0d0c);
		CONSYS_REG_WRITE(MCU_TOP_MISC_ON_BASE_ADDR + CONN_CFG_ON_DBGSEL_OFFSET,
				 0x3);
		osc_value = CONSYS_REG_READ(MCU_TOP_MISC_ON_BASE_ADDR +
					    CONN_CFG_ON_MON_FLAG_RECORD_OFFSET);

		mcu_osc_en = 0;
		bt_osc_en = 0;
		gps_osc_en = 0;
		wifi_osc_en = 0;
		fm_osc_en = 0;
		ap2conn_osc_en = 0;

		if (osc_value != 0 && osc_value != 0xdeadfeed) {
			mcu_osc_en = (osc_value >> MCU_OSC_EN_BIT) & 0x1;
			bt_osc_en = (osc_value >> BT_OSC_EN_BIT) & 0x1;
			gps_osc_en = (osc_value >> GPS_OSC_EN_BIT) & 0x1;
			wifi_osc_en = (osc_value >> WIFI_OSC_EN_BIT) & 0x1;
			fm_osc_en = (osc_value >> FM_OSC_EN_BIT) & 0x1;
			ap2conn_osc_en = (osc_value >> AP2CONN_OSC_EN_BIT) & 0x1;
		}

		snprintf(osc_buf, sizeof(osc_buf),
			 "0x180c1340: 0x%08x (%s%s%s%s%s%s)",
			 osc_value,
			 mcu_osc_en ? "MCU," : "",
			 bt_osc_en ? "BT," : "",
			 gps_osc_en ? "GPS," : "",
			 wifi_osc_en ? "WIFI," : "",
			 fm_osc_en ? "FM," : "",
			 ap2conn_osc_en ? "AP2CONN," : "");
		pr_info("[%s] osc: %s", __func__, osc_buf);
	}

	/* --- Gating state (mt6873.c:2302) --- */
	if (CON_REG_HOST_CSR_ADDR != 0) {
		unsigned int gating_value;
		unsigned int magic_number, clock_hif_ctrl, clock_umac_ctrl;
		unsigned int sleep_disable_mode, subsys_clk_req, clk_rate;
		char gating_buf[256] = {'\0'};

		gating_value = CONSYS_REG_READ(CON_REG_HOST_CSR_ADDR +
					       CONN_MCU_MAILBOX_DBG_OFFSET);

		magic_number = (gating_value >> 0) & 0xF;
		clock_hif_ctrl = 0;
		clock_umac_ctrl = 0;
		sleep_disable_mode = 0;
		subsys_clk_req = 0;
		clk_rate = 0;

		if (magic_number == 0x7) {
			clock_hif_ctrl = (gating_value >> 4) & 0x1;
			clock_umac_ctrl = (gating_value >> 5) & 0x1;
			sleep_disable_mode = (gating_value >> 8) & 0xFF;
			subsys_clk_req = (gating_value >> 16) & 0xFF;
			clk_rate = (gating_value >> 24) & 0xFF;
		}

		if (magic_number == 0x7) {
			if (clock_hif_ctrl == 0x0 && clock_umac_ctrl == 0x0 &&
			    sleep_disable_mode == 0x0 &&
			    subsys_clk_req == 0x0 && clk_rate <= 0x1a) {
				snprintf(gating_buf, sizeof(gating_buf),
					 "0x18007120: 0x%08x (sleep)",
					 gating_value);
			} else {
				snprintf(gating_buf, sizeof(gating_buf),
					 "0x18007120: 0x%08x (gating, hif_clk:0x%01x, umac_clk:0x%01x, slp_dis:0x%02x, subsys_clk:0x%02x, clk_rate:0x%02x)",
					 gating_value, clock_hif_ctrl,
					 clock_umac_ctrl, sleep_disable_mode,
					 subsys_clk_req, clk_rate);
			}
		} else {
			snprintf(gating_buf, sizeof(gating_buf),
				 "0x18007120: 0x%08x (no gating info found)",
				 gating_value);
		}
		pr_info("[%s] gating: %s", __func__, gating_buf);
	}

	return 0;
}

/*
 * MT6873: AFE WBG register setting.
 * Full port from mt6873.c:1099.
 * Uses ioremap/iounmap on fixed physical address CONSYS_AFE_WBG_REG_BASE
 * (0x180B_3000) — this is a fixed hardware address, not from DTS.
 * 7 register writes:
 *   0x180B_3010  0x00000000
 *   0x180B_3018  0x144B0160
 *   0x180B_3040  0x10990C13
 *   0x180B_3058  0xCD258051
 *   0x180B_3078  0xC5258251
 *   0x180B_3094  0xC5258251
 *   0x180B_3100  0x10990C13
 */
static void consys_afe_reg_setting(void)
{
	void __iomem *consys_afe_wbg_reg_base = NULL;

	consys_afe_wbg_reg_base = ioremap_nocache(CONSYS_AFE_WBG_REG_BASE, 0x200);
	if (consys_afe_wbg_reg_base) {
		CONSYS_REG_WRITE(consys_afe_wbg_reg_base +
				 CONSYS_AFE_WBG_REG_AFE_01_OFFSET,
				 CONSYS_AFE_WBG_REG_AFE_01_VALUE);
		CONSYS_REG_WRITE(consys_afe_wbg_reg_base +
				 CONSYS_AFE_WBG_REG_RCK_01_OFFSET,
				 CONSYS_AFE_WBG_REG_RCK_01_VALUE);
		CONSYS_REG_WRITE(consys_afe_wbg_reg_base +
				 CONSYS_AFE_WBG_REG_GL1_01_OFFSET,
				 CONSYS_AFE_WBG_REG_GL1_01_VALUE);
		CONSYS_REG_WRITE(consys_afe_wbg_reg_base +
				 CONSYS_AFE_WBG_REG_BT_TX_03_OFFSET,
				 CONSYS_AFE_WBG_REG_BT_TX_03_VALUE);
		CONSYS_REG_WRITE(consys_afe_wbg_reg_base +
				 CONSYS_AFE_WBG_REG_WF0_TX_03_OFFSET,
				 CONSYS_AFE_WBG_REG_WF0_TX_03_VALUE);
		CONSYS_REG_WRITE(consys_afe_wbg_reg_base +
				 CONSYS_AFE_WBG_REG_WF1_TX_03_OFFSET,
				 CONSYS_AFE_WBG_REG_WF1_TX_03_VALUE);
		CONSYS_REG_WRITE(consys_afe_wbg_reg_base +
				 CONSYS_AFE_WBG_REG_GL5_01_OFFSET,
				 CONSYS_AFE_WBG_REG_GL5_01_VALUE);
		iounmap(consys_afe_wbg_reg_base);
	} else {
		pr_err("CONSYS_AFE_WBG_REG_BASE(0x%x) ioremap fail!\n",
		       CONSYS_AFE_WBG_REG_BASE);
	}
}

void update_thermal_data(struct consys_plat_thermal_data *input)
{
	memcpy(&g_consys_plat_therm_data, input, sizeof(struct consys_plat_thermal_data));
	/* Set THERMCR1[17:16] = 0x3 (special factor, not in POS) */
	CONSYS_REG_WRITE(CONN_TOP_THERM_CTL_ADDR + CONN_TOP_THERM_CTL_THERMCR1,
			(CONSYS_REG_READ(CONN_TOP_THERM_CTL_ADDR + CONN_TOP_THERM_CTL_THERMCR1) |
				(0x3 << 16)));
}

static int consys_thermal_query(void)
{
	/* TODO: requires A-die init from mt6873_pos.c */
	return 0;
}

static int consys_bus_clock_ctrl(enum consys_drv_type drv_type,
				 unsigned int bus_clock, int status)
{
	/* TODO: mt6873_pos.c */
	return 0;
}

