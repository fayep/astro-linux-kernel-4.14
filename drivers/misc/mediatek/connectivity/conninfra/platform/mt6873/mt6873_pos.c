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

/*
 * MT6873 (Dimensity 820) power-on sequence and platform operations.
 * Ported from mt6885_pos.c; key differences vs MT6885 noted inline.
 */

#define pr_fmt(fmt) KBUILD_MODNAME "@(%s:%d) " fmt, __func__, __LINE__

#include <linux/delay.h>
#include <linux/ratelimit.h>

#include "consys_hw.h"
#include "plat_def.h"
#include "consys_reg_util.h"
#include "consys_reg_mng.h"
#include "mt6873_consys_reg.h"
#include "mt6873_consys_reg_offset.h"
#include "mt6873_pos.h"
#include "mt6873.h"
#include "mt6873_pmic.h"

/*******************************************************************************
 *                                 M A C R O S
 ******************************************************************************/

#define CONN_INFRA_SYSRAM__A_DIE_DIG_TOP_CK_EN_MASK	0x7f

/* MT6873: CONN_HW_VER expected value (0x10070000, same as CONSYS_IP_VER_ID) */
#define CONN_HW_VER		CONSYS_IP_VER_ID

/* MT6873: CONN_CFG_ID expected value */
#define CONN_CFG_ID		0x3

/*
 * Offsets shared with MT6885 that are not yet in mt6873_consys_reg_offset.h.
 * All values confirmed from mt6885_consys_reg_offset.h.
 */

/* INFRACFG_BASE (CON_REG_INFRACFG_BASE_ADDR) */
#define INFRA_AP2MD_GALS_CTL		0x0504

/* conn_infra_rgu (CON_REG_INFRA_RGU_ADDR) */
#define CONN_INFRA_RGU_BGFSYS_ON_TOP_PWR_CTL	0x0008
#define CONN_INFRA_RGU_SYSRAM_HWCTL_PDN		0x0038
#define CONN_INFRA_RGU_SYSRAM_HWCTL_SLP		0x003c
#define CONN_INFRA_RGU_CO_EXT_MEM_HWCTL_PDN	0x0050
#define CONN_INFRA_RGU_CO_EXT_MEM_HWCTL_SLP	0x0054
#define CONN_INFRA_RGU_DEBUG_SEL			0x0090

/* conn_infra_cfg (CON_REG_INFRA_CFG_ADDR, MT6873 base 0x18002000) */
#define CONN_CFG_ID_OFFSET			0x0004
#define CONN_INFRA_CFG_LIGHT_SECURITY_CTRL	0x00f0
#define CONN_INFRA_CFG_OSC_CTL_0		0x0800
#define CONN_INFRA_CFG_OSC_CTL_1		0x0804
#define AP2CONN_EFUSE_DATA			0x0818
#define CONN_INFRA_CFG_RC_CTL_0		0x0834
#define CONN_INFRA_CFG_RC_CTL_0_GPS		0x0838
#define CONN_INFRA_CFG_RC_CTL_1_GPS		0x083C
#define CONN_INFRA_CFG_RC_CTL_0_BT		0x0840
#define CONN_INFRA_CFG_RC_CTL_1_BT		0x0844
#define CONN_INFRA_CFG_RC_CTL_0_WF		0x0848
#define CONN_INFRA_CFG_RC_CTL_1_WF		0x084c
#define CONN_INFRA_CFG_RC_CTL_0_TOP		0x0850
#define CONN_INFRA_CFG_RC_CTL_1_TOP		0x0854
#define CONN_INFRA_CFG_PWRCTRL0			0x0860
/* CONN_INFRA_CFG_ADIE_CTL = 0x0900 already in mt6873_consys_reg_offset.h */
#define CONN_INFRA_CFG_CKGEN_BUS		0x0a00
#define CONN_INFRA_CFG_DBG_MUX_SEL		0x0b00
#define CONN_INFRA_CFG_EMI_CTL_0		0x0c00

/* CONN_TOP_THERM_CTL (CONN_TOP_THERM_CTL_ADDR) */
#define CONN_TOP_THERM_CTL_THERM_AADDR		0x0018
#define CONN_TOP_THERM_CTL_THERM_CAL_EN	0x0024

/* CONN_AFE_CTL (CONN_AFE_CTL_BASE_ADDR) */
#define CONN_AFE_CTL_RG_DIG_EN_01	0x0000
#define CONN_AFE_CTL_RG_DIG_EN_02	0x0004
#define CONN_AFE_CTL_RG_DIG_EN_03	0x0008
#define CONN_AFE_CTL_RG_WBG_AFE_01	0x0010
#define CONN_AFE_CTL_RG_WBG_RCK_01	0x0018
#define CONN_AFE_CTL_RG_WBG_GL1_01	0x0040
#define CONN_AFE_CTL_RG_WBG_BT_TX_03	0x0058
#define CONN_AFE_CTL_RG_WBG_WF0_TX_03	0x0078
#define CONN_AFE_CTL_RG_WBG_WF1_TX_03	0x0094
#define CONN_AFE_CTL_RG_PLL_STB_TIME	0x00f4
#define CONN_AFE_CTL_RG_WBG_GL5_01	0x0100

/* CONN_RF_SPI_MST_REG (CONN_REG_RFSPI_ADDR) */
#define CONN_RF_SPI_MST_REG_SPI_STA		0x0000
#define CONN_RF_SPI_MST_REG_SPI_CRTL		0x0004
#define CONN_RF_SPI_MST_REG_FM_CTRL		0x000c
#define CONN_RF_SPI_MST_REG_SPI_WF_ADDR	0x0010
#define CONN_RF_SPI_MST_REG_SPI_WF_WDAT	0x0014
#define CONN_RF_SPI_MST_REG_SPI_WF_RDAT	0x0018
#define CONN_RF_SPI_MST_REG_SPI_BT_ADDR	0x0020
#define CONN_RF_SPI_MST_REG_SPI_BT_WDAT	0x0024
#define CONN_RF_SPI_MST_REG_SPI_BT_RDAT	0x0028
#define CONN_RF_SPI_MST_REG_SPI_FM_ADDR	0x0030
#define CONN_RF_SPI_MST_REG_SPI_FM_WDAT	0x0034
#define CONN_RF_SPI_MST_REG_SPI_FM_RDAT	0x0038
#define CONN_RF_SPI_MST_REG_SPI_TOP_ADDR	0x0050
#define CONN_RF_SPI_MST_REG_SPI_TOP_WDAT	0x0054
#define CONN_RF_SPI_MST_REG_SPI_TOP_RDAT	0x0058
#define CONN_RF_SPI_MST_REG_SPI_GPS_GPS_ADDR	0x0210
#define CONN_RF_SPI_MST_REG_SPI_GPS_GPS_WDAT	0x0214
#define CONN_RF_SPI_MST_REG_SPI_GPS_GPS_RDAT	0x0218

/* CONN_WT_SLP_CTL_REG (CON_REG_WT_SPL_CTL_ADDR) */
#define CONN_WTSLP_CTL_REG_WB_STA		0x0008
#define CONN_WT_SLP_CTL_REG_WB_SLP_CTL		0x0004
#define CONN_WT_SLP_CTL_REG_WB_BG_ADDR1	0x0010
#define CONN_WT_SLP_CTL_REG_WB_BG_ADDR2	0x0014
#define CONN_WT_SLP_CTL_REG_WB_BG_ADDR3	0x0018
#define CONN_WT_SLP_CTL_REG_WB_BG_ADDR4	0x001c
#define CONN_WT_SLP_CTL_REG_WB_BG_ADDR5	0x0020
#define CONN_WT_SLP_CTL_REG_WB_BG_ADDR6	0x0024
#define CONN_WT_SLP_CTL_REG_WB_BG_ADDR7	0x0028
#define CONN_WT_SLP_CTL_REG_WB_BG_ADDR8	0x002c
#define CONN_WT_SLP_CTL_REG_WB_BG_ON1		0x0030
#define CONN_WT_SLP_CTL_REG_WB_BG_ON2		0x0034
#define CONN_WT_SLP_CTL_REG_WB_BG_ON3		0x0038
#define CONN_WT_SLP_CTL_REG_WB_BG_ON4		0x003c
#define CONN_WT_SLP_CTL_REG_WB_BG_ON5		0x0040
#define CONN_WT_SLP_CTL_REG_WB_BG_ON6		0x0044
#define CONN_WT_SLP_CTL_REG_WB_BG_ON7		0x0048
#define CONN_WT_SLP_CTL_REG_WB_BG_ON8		0x004c
#define CONN_WT_SLP_CTL_REG_WB_BG_OFF1		0x0050
#define CONN_WT_SLP_CTL_REG_WB_BG_OFF2		0x0054
#define CONN_WT_SLP_CTL_REG_WB_BG_OFF3		0x0058
#define CONN_WT_SLP_CTL_REG_WB_BG_OFF4		0x005c
#define CONN_WT_SLP_CTL_REG_WB_BG_OFF5		0x0060
#define CONN_WT_SLP_CTL_REG_WB_BG_OFF6		0x0064
#define CONN_WT_SLP_CTL_REG_WB_BG_OFF7		0x0068
#define CONN_WT_SLP_CTL_REG_WB_BG_OFF8		0x006c
#define CONN_WT_SLP_CTL_REG_WB_WF_CK_ADDR	0x0070
#define CONN_WT_SLP_CTL_REG_WB_WF_WAKE_ADDR	0x0074
#define CONN_WT_SLP_CTL_REG_WB_WF_ZPS_ADDR	0x0078
#define CONN_WT_SLP_CTL_REG_WB_BT_CK_ADDR	0x007c
#define CONN_WT_SLP_CTL_REG_WB_BT_WAKE_ADDR	0x0080
#define CONN_WT_SLP_CTL_REG_WB_TOP_CK_ADDR	0x0084
#define CONN_WT_SLP_CTL_REG_WB_GPS_CK_ADDR	0x0088
#define CONN_WT_SLP_CTL_REG_WB_WF_B0_CMD_ADDR	0x008c
#define CONN_WT_SLP_CTL_REG_WB_WF_B1_CMD_ADDR	0x0090
#define CONN_WT_SLP_CTL_REG_WB_GPS_RFBUF_ADDR	0x0094
#define CONN_WT_SLP_CTL_REG_WB_GPS_L5_EN_ADDR	0x0098

/* conn_semaphore (CONN_REG_SEMAPHORE_ADDR) */
#define CONN_SEMA_OWN_BY_M0_STA_REP		0x0400
#define CONN_SEMA_OWN_BY_M1_STA_REP		0x1400
#define CONN_SEMAPHORE_M2_OWN_STA		0x2000
#define CONN_SEMAPHORE_M2_OWN_REL		0x2200
#define CONN_SEMA_OWN_BY_M2_STA_REP		0x2400
#define CONN_SEMA_OWN_BY_M3_STA_REP		0x3400

/* conn_host_csr_top (CON_REG_HOST_CSR_ADDR) */
#define CONN_HOST_CSR_TOP_CSR_DEADFEED_EN_CR		0x0124
#define CONN_HOST_CSR_TOP_CONN_SLP_PROT_CTRL		0x0184
#define CONN_HOST_CSR_TOP_CONN_INFRA_WAKEPU_TOP_CONN_INFRA_WAKEPU_TOP	0x01a0
#define CONN_HOST_CSR_DBG_DUMMY_3			0x02CC

/* IOCFG_RT (IOCFG_RT_ADDR, base 0x11EA_0000) */
#define IOCFG_RT_PD_CFG0_SET	0x0054
#define IOCFG_RT_PD_CFG0_CLR	0x0058
#define IOCFG_RT_PU_CFG0_SET	0x0074
#define IOCFG_RT_PU_CFG0_CLR	0x0078

/* GPIO (GPIO_BASE_ADDR, base 0x10005000) */
#define GPIO_DIR5_SET	0x0054
#define GPIO_DOUT5_SET	0x0154
#define GPIO_MODE19	0x0430

/* conn_infra_sysram (CONN_INFRA_SYSRAM_BASE_ADDR) */
#define CONN_INFRA_SYSRAM_SW_CR_A_DIE_CHIP_ID		0x2800
#define CONN_INFRA_SYSRAM_SW_CR_A_DIE_EFUSE_DATA_0	0x2804
#define CONN_INFRA_SYSRAM_SW_CR_A_DIE_EFUSE_DATA_1	0x2808
#define CONN_INFRA_SYSRAM_SW_CR_A_DIE_EFUSE_DATA_2	0x280C
#define CONN_INFRA_SYSRAM_SW_CR_A_DIE_EFUSE_DATA_3	0x2810
#define CONN_INFRA_SYSRAM_SW_CR_D_DIE_EFUSE		0x2820
#define CONN_INFRA_SYSRAM_SW_CR_OFFSET			0x2800
#define CONN_INFRA_SYSRAM_SW_CR_SIZE			(4 * 1024)

/* A-die SPI register addresses */
#define ATOP_CHIP_ID			0x02c
#define ATOP_RG_TOP_THADC_BG		0x034
#define ATOP_RG_TOP_THADC		0x038
#define ATOP_WRI_CTR2			0x064
#define ATOP_RG_ENCAL_WBTAC_IF_SW	0x070
#define ATOP_SMCTK11			0x0BC
#define ATOP_EFUSE_CTRL			0x108
#define ATOP_EFUSE_RDATA0		0x130
#define ATOP_EFUSE_RDATA1		0x134
#define ATOP_EFUSE_RDATA2		0x138
#define ATOP_EFUSE_RDATA3		0x13c
#define ATOP_RG_WF0_TOP_01		0x380
#define ATOP_RG_WF0_BG			0x384
#define ATOP_RG_WF1_BG			0x394
#define ATOP_RG_WF1_TOP_01		0x390
#define ATOP_RG_TOP_XTAL_01		0xA18
#define ATOP_RG_TOP_XTAL_02		0xA1C

/*******************************************************************************
 *                             D A T A   T Y P E S
 ******************************************************************************/

struct a_die_reg_config {
	unsigned int reg;
	unsigned int mask;
	unsigned int config;
};

/*******************************************************************************
 *                              C O N S T A N T S
 ******************************************************************************/

static const char * const gAdieCtrlType[CONNSYS_ADIE_CTL_MAX] = {
	"CONNSYS_ADIE_CTL_HOST_BT",
	"CONNSYS_ADIE_CTL_HOST_FM",
	"CONNSYS_ADIE_CTL_HOST_GPS",
	"CONNSYS_ADIE_CTL_HOST_WIFI",
	"CONNSYS_ADIE_CTL_HOST_CONNINFRA",
	"CONNSYS_ADIE_CTL_FW_BT",
	"CONNSYS_ADIE_CTL_FW_WIFI",
};

static const char * const g_spi_system_name[SYS_SPI_MAX] = {
	"SYS_SPI_WF1",
	"SYS_SPI_WF",
	"SYS_SPI_BT",
	"SYS_SPI_FM",
	"SYS_SPI_GPS",
	"SYS_SPI_TOP",
	"SYS_SPI_WF2",
	"SYS_SPI_WF3",
};

const char *g_pos_unknown_str = "unknown";

#define ADIE_CONFIG_NUM	2

/* E1 WF/GPS/FM on (default) */
static const struct a_die_reg_config adie_e1_default[ADIE_CONFIG_NUM] = {
	{ATOP_RG_TOP_XTAL_01, 0xc180, 0xc180},
	{ATOP_RG_TOP_XTAL_02, 0xf0ff0080, 0xd0550080},
};

static const struct a_die_reg_config adie_e1_bt_only[ADIE_CONFIG_NUM] = {
	{ATOP_RG_TOP_XTAL_01, 0xc180, 0x100},
	{ATOP_RG_TOP_XTAL_02, 0xf0ff0080, 0xf0ff0000},
};

static const struct a_die_reg_config adie_e2_default[ADIE_CONFIG_NUM] = {
	{ATOP_RG_TOP_XTAL_01, 0xc180, 0xc180},
	{ATOP_RG_TOP_XTAL_02, 0xf0ff0080, 0x50550080},
};

static const struct a_die_reg_config adie_e2_bt_only[ADIE_CONFIG_NUM] = {
	{ATOP_RG_TOP_XTAL_01, 0xc180, 0x100},
	{ATOP_RG_TOP_XTAL_02, 0xf0ff0080, 0x70ff0000},
};

/*******************************************************************************
 *                  F U N C T I O N   D E C L A R A T I O N S
 ******************************************************************************/

static int consys_spi_read_nolock(enum sys_spi_subsystem subsystem,
				  unsigned int addr, unsigned int *data);
static int consys_spi_write_nolock(enum sys_spi_subsystem subsystem,
				   unsigned int addr, unsigned int data);
static void consys_spi_write_offset_range_nolock(
	enum sys_spi_subsystem subsystem, unsigned int addr, unsigned int value,
	unsigned int reg_offset, unsigned int value_offset, unsigned int size);
static int connsys_a_die_thermal_cal(int efuse_valid, unsigned int efuse);
static int connsys_bt_low_power_setting(bool bt_only);
static void connsys_debug_select_config(void);
static int consys_sema_acquire(unsigned int index);
static int consys_adie_top_ck_en_ctrl(bool on);

/*******************************************************************************
 *                              H E L P E R S
 ******************************************************************************/

const char *get_adie_ctrl_type_str(enum consys_adie_ctl_type type)
{
	if (type >= CONNSYS_ADIE_CTL_HOST_BT && type < CONNSYS_ADIE_CTL_MAX)
		return gAdieCtrlType[type];
	return g_pos_unknown_str;
}

const char *get_spi_sys_name(enum sys_spi_subsystem subsystem)
{
	if (subsystem >= SYS_SPI_WF1 && subsystem < SYS_SPI_MAX)
		return g_spi_system_name[subsystem];
	return g_pos_unknown_str;
}

/*******************************************************************************
 *                P O W E R   O N / O F F   S E Q U E N C E
 ******************************************************************************/

/*
 * MT6873: power control uses kernel CCF clk API via consys_platform_spm_conn_ctrl()
 * (defined in mt6873.c). The clk framework handles MTCMOS power + bus protection
 * internally. We still enable the SPM clock and GALS CG around the clk call.
 */
int consys_conninfra_on_power_ctrl(unsigned int enable)
{
	int check;

	if (enable) {
#ifndef CONFIG_FPGA_EARLY_PORTING
		/* Turn on SPM clock */
		CONSYS_REG_WRITE_MASK(
			CON_REG_SPM_BASE_ADDR + SPM_POWERON_CONFIG_EN,
			0x0b160001, 0xffff0001);
#endif
		/* Turn on ap2conn host_ck CG (ECO) */
		CONSYS_SET_BIT(CON_REG_INFRACFG_BASE_ADDR + INFRA_AP2MD_GALS_CTL, 0x1);

		/* MT6873: MTCMOS via CCF clk API */
		check = consys_platform_spm_conn_ctrl(enable);
		if (check) {
			pr_err("Turn on conn_infra power fail\n");
			return -1;
		}

		/* Wait 6ms for CONNSYS XO clock ready */
		mdelay(6);
	} else {
		consys_plt_pmic_ctrl_dump("CONN OFF");

		/* MT6873: MTCMOS off via CCF clk API */
		check = consys_platform_spm_conn_ctrl(enable);
		if (check) {
			pr_err("Turn off conn_infra power fail, ret=%d\n", check);
			return -1;
		}

		/* Turn off ap2conn host_ck CG (ECO) */
		CONSYS_CLR_BIT(CON_REG_INFRACFG_BASE_ADDR + INFRA_AP2MD_GALS_CTL, 0x1);
	}

	return 0;
}

int consys_conninfra_wakeup(void)
{
	int check, r1, r2;
	unsigned int retry = 10;
	unsigned int consys_hw_ver = 0;
	int polling_fail_retry = 2;
	unsigned long polling_fail_delay = 20000; /* 20ms */

	/* Wake up conn_infra */
	CONSYS_REG_WRITE(
		CON_REG_HOST_CSR_ADDR +
		CONN_HOST_CSR_TOP_CONN_INFRA_WAKEPU_TOP_CONN_INFRA_WAKEPU_TOP,
		0x1);

	/* Check ap2conn slpprot_rdy */
	while (polling_fail_retry > 0) {
		check = 0;
		CONSYS_REG_BIT_POLLING(
			CON_REG_HOST_CSR_ADDR + CONN_HOST_CSR_TOP_CONN_SLP_PROT_CTRL,
			5, 0, 10, 1000, check);

		if (check) {
			pr_err("[%s] Check ap2conn slpprot_rdy fail. value=0x%x WAKEUP_TOP=[0x%x]\n",
				__func__,
				CONSYS_REG_READ(CON_REG_HOST_CSR_ADDR +
					CONN_HOST_CSR_TOP_CONN_SLP_PROT_CTRL),
				CONSYS_REG_READ(CON_REG_HOST_CSR_ADDR +
					CONN_HOST_CSR_TOP_CONN_INFRA_WAKEPU_TOP_CONN_INFRA_WAKEPU_TOP));
		}

		if (consys_reg_mng_reg_readable() == 0) {
			check = consys_reg_mng_is_bus_hang();
			r1 = CONSYS_REG_READ(CON_REG_HOST_CSR_ADDR + CONN_HOST_CSR_DBG_DUMMY_3);
			r2 = CONSYS_REG_READ(CON_REG_HOST_CSR_ADDR +
				CONN_HOST_CSR_TOP_CONN_INFRA_WAKEPU_TOP_CONN_INFRA_WAKEPU_TOP);
			pr_info("[%s] check=[%d] r1=[0x%x] r2=[0x%x]",
				__func__, check, r1, r2);
			consys_reg_mng_dump_cpupcr(CONN_DUMP_CPUPCR_TYPE_ALL, 10, 200);
			if (check > 0)
				return -1;
			check = -1;
		}

		if (check == 0)
			break;

		usleep_range(polling_fail_delay - 200, polling_fail_delay + 200);
		polling_fail_retry--;
	}

	if (check != 0) {
		pr_err("[%s] wakeup fail retry %d", __func__, polling_fail_retry);
		return -1;
	}

	/* Check CONNSYS version ID (MT6873: 0x10070000) */
	check = 0;
	while (retry-- > 0) {
		consys_hw_ver = CONSYS_REG_READ(
			CON_REG_INFRA_CFG_ADDR + CONN_HW_VER_OFFSET);
		if (consys_hw_ver == CONN_HW_VER) {
			check = 0;
			pr_info("[%s] Polling chip id success (0x%x)\n",
				__func__, consys_hw_ver);
			break;
		}
		check = -1;
	}
	if (check != 0)
		pr_err("[%s] Polling chip id fail (0x%x)\n", __func__, consys_hw_ver);

	return check;
}

int consys_conninfra_sleep(void)
{
	/* Release conn_infra force on */
	CONSYS_REG_WRITE(
		CON_REG_HOST_CSR_ADDR +
		CONN_HOST_CSR_TOP_CONN_INFRA_WAKEPU_TOP_CONN_INFRA_WAKEPU_TOP,
		0x0);
	return 0;
}

/*******************************************************************************
 *                     P I N M U X   /   D R I V I N G
 ******************************************************************************/

void consys_set_if_pinmux(unsigned int enable)
{
#ifndef CONFIG_FPGA_EARLY_PORTING
	if (enable) {
		/* GPIO 172-175: CONN_HRST_B / CONN_TOP_CLK / CONN_TOP_DATA / CONN_WB_PTA */
		CONSYS_REG_WRITE_MASK(GPIO_BASE_ADDR + GPIO_MODE21,
				      CONSYS_IF_PINMUX_01_VALUE,
				      ~CONSYS_IF_PINMUX_01_MASK);

		/* GPIO 176-182: CONN_BT_CLK/DATA, CONN_WF_CTRL0-4 */
		CONSYS_REG_WRITE_MASK(GPIO_BASE_ADDR + GPIO_MODE22,
				      CONSYS_IF_PINMUX_02_VALUE,
				      ~CONSYS_IF_PINMUX_02_MASK);

		/* Set pinmux driving — clear to 2mA then set CLK/DATA to 4mA */
		CONSYS_REG_WRITE_MASK(IOCFG_RT_ADDR + IOCFG_RT_DRV_CFG0,
				      CONSYS_IF_PINMUX_DRIVING_VALUE_1,
				      ~CONSYS_IF_PINMUX_DRIVING_MASK_1);
		CONSYS_REG_WRITE_MASK(IOCFG_RT_ADDR + IOCFG_RT_DRV_CFG1,
				      CONSYS_IF_PINMUX_DRIVING_VALUE_2,
				      ~CONSYS_IF_PINMUX_DRIVING_MASK_2);

		/* Clear CONN_TOP_DATA/CONN_BT_DATA PD; set PU */
		CONSYS_REG_WRITE_MASK(IOCFG_RT_ADDR + IOCFG_RT_PD_CFG0_CLR,
				      0x4800, 0x4800);
		CONSYS_REG_WRITE_MASK(IOCFG_RT_ADDR + IOCFG_RT_PU_CFG0_SET,
				      0x4800, 0x4800);

		/* TCXO mode: set GPIO pinmux for TCXO (AUX4) */
		if (consys_co_clock_type() == CONNSYS_CLOCK_SCHEMATIC_26M_EXTCXO)
			CONSYS_REG_WRITE_MASK(GPIO_BASE_ADDR + GPIO_MODE19,
					      0x4000, 0x7000);
	} else {
		/* Restore GPIO to Aux0 (GPIO mode) */
		CONSYS_REG_WRITE_MASK(GPIO_BASE_ADDR + GPIO_MODE21,
				      0x0, ~CONSYS_IF_PINMUX_01_MASK);
		CONSYS_REG_WRITE_MASK(GPIO_BASE_ADDR + GPIO_MODE22,
				      0x0, ~CONSYS_IF_PINMUX_02_MASK);

		/* Clear PU; set PD */
		CONSYS_REG_WRITE_MASK(IOCFG_RT_ADDR + IOCFG_RT_PU_CFG0_CLR,
				      0x4800, 0x4800);
		CONSYS_REG_WRITE_MASK(IOCFG_RT_ADDR + IOCFG_RT_PD_CFG0_SET,
				      0x4800, 0x4800);

		if (consys_co_clock_type() == CONNSYS_CLOCK_SCHEMATIC_26M_EXTCXO)
			CONSYS_REG_WRITE_MASK(GPIO_BASE_ADDR + GPIO_MODE19,
					      0x0, 0x7000);
	}
#else
	pr_info("[%s] not for FPGA\n", __func__);
#endif
}

/*******************************************************************************
 *                         C H I P   I D   P O L L
 ******************************************************************************/

int consys_polling_chipid(void)
{
	unsigned int retry = 11;
	unsigned int consys_hw_ver = 0;
	unsigned int consys_configuration_id = 0;
	int ret = -1;
	int check;

	/* Check ap2conn slpprot_rdy */
	check = 0;
	CONSYS_REG_BIT_POLLING(
		CON_REG_HOST_CSR_ADDR + CONN_HOST_CSR_TOP_CONN_SLP_PROT_CTRL,
		5, 0, 10, 1000, check);
	if (check) {
		pr_err("[%s] Check ap2conn slpprot_rdy fail. value=0x%x WAKEUP_TOP=[0x%x]\n",
			__func__,
			CONSYS_REG_READ(CON_REG_HOST_CSR_ADDR +
				CONN_HOST_CSR_TOP_CONN_SLP_PROT_CTRL),
			CONSYS_REG_READ(CON_REG_HOST_CSR_ADDR +
				CONN_HOST_CSR_TOP_CONN_INFRA_WAKEPU_TOP_CONN_INFRA_WAKEPU_TOP));
	}

	/* Poll for MT6873 HW version (0x10070000) */
	while (--retry > 0) {
		consys_hw_ver = CONSYS_REG_READ(
			CON_REG_INFRA_CFG_ADDR + CONN_HW_VER_OFFSET);
		if (consys_hw_ver == CONN_HW_VER) {
			consys_configuration_id = CONSYS_REG_READ(
				CON_REG_INFRA_CFG_ADDR + CONN_CFG_ID_OFFSET);
			pr_info("Consys HW version id(0x%x) cfg_id=(0x%x)\n",
				consys_hw_ver, consys_configuration_id);
			ret = 0;
			break;
		}
		msleep(20);
	}

	if (retry == 0) {
		pr_err("Read CONSYS version id fail. Expect 0x%x but get 0x%x\n",
			CONN_HW_VER, consys_hw_ver);
		return -1;
	}

	/* Disable conn_infra deadfeed function (workaround) */
	CONSYS_CLR_BIT(CON_REG_HOST_CSR_ADDR + CONN_HOST_CSR_TOP_CSR_DEADFEED_EN_CR, 0x1);

#ifdef CONFIG_FPGA_EARLY_PORTING
	CONSYS_SET_BIT(CON_REG_INFRA_CFG_ADDR + 0x0c04,
		((0x1 << 1) | (0x1 << 9) | (0x1 << 17) | (0x1 << 25)));
	pr_info("Workaround for FPGA: Check %x\n", CON_REG_INFRA_CFG_ADDR + 0x0c04);
#endif

	return ret;
}

/*******************************************************************************
 *                          D - D I E   C O N F I G
 ******************************************************************************/

int connsys_d_die_cfg(void)
{
	/* Read D-die Efuse and store in sysram */
	CONSYS_REG_WRITE(
		CONN_INFRA_SYSRAM_BASE_ADDR + CONN_INFRA_SYSRAM_SW_CR_D_DIE_EFUSE,
		CONSYS_REG_READ(CON_REG_INFRA_CFG_ADDR + AP2CONN_EFUSE_DATA));

	/* conn_infra sysram hw control: disable hw power down */
	CONSYS_REG_WRITE(CON_REG_INFRA_RGU_ADDR + CONN_INFRA_RGU_SYSRAM_HWCTL_PDN, 0x0);

	/* conn_infra sysram hw control: enable hw sleep */
	CONSYS_REG_WRITE(CON_REG_INFRA_RGU_ADDR + CONN_INFRA_RGU_SYSRAM_HWCTL_SLP,
			 0x000000ff);

	/* co-ext memory hw control: disable hw power down */
	CONSYS_REG_WRITE(CON_REG_INFRA_RGU_ADDR + CONN_INFRA_RGU_CO_EXT_MEM_HWCTL_PDN,
			 0x0);

	/* co-ext memory hw control: enable hw sleep */
	CONSYS_REG_WRITE(CON_REG_INFRA_RGU_ADDR + CONN_INFRA_RGU_CO_EXT_MEM_HWCTL_SLP,
			 0x1);

	return 0;
}

/*******************************************************************************
 *                    S P I   M A S T E R   C O N F I G
 ******************************************************************************/

int connsys_spi_master_cfg(unsigned int next_status)
{
	unsigned int bt_only = 0;

	if ((next_status & (~(0x1 << CONNDRV_TYPE_BT))) == 0)
		bt_only = 1;

	CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_WF_CK_ADDR,
			 0x0AF40A04);
	CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_WF_WAKE_ADDR,
			 0x00A00090);
	CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_WF_ZPS_ADDR,
			 0x009C008C);
	CONSYS_REG_WRITE_MASK(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BT_CK_ADDR,
			      0xa08, 0xfff);
	CONSYS_REG_WRITE_MASK(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BT_WAKE_ADDR,
			      0x094, 0xfff);
	CONSYS_REG_WRITE_MASK(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_TOP_CK_ADDR,
			      0x02c, 0xfff);
	CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_GPS_CK_ADDR,
			 0x0AFC0A0C);
	CONSYS_REG_WRITE_MASK(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_WF_B0_CMD_ADDR,
			      0x0f0, 0xfff);
	CONSYS_REG_WRITE_MASK(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_WF_B1_CMD_ADDR,
			      0x0f4, 0xfff);
	CONSYS_REG_WRITE_MASK(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_GPS_RFBUF_ADDR,
			      0x0FC, 0xfff);
	CONSYS_REG_WRITE_MASK(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_GPS_L5_EN_ADDR,
			      0x0F8, 0xfff);

	CONSYS_REG_WRITE_MASK(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_SLP_CTL,
			      0x8, 0x1f);

	CONSYS_REG_WRITE_MASK(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_ADDR1,
			      0xa03c, 0xffff);
	CONSYS_REG_WRITE_MASK(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_ADDR2,
			      0xa03c, 0xffff);
	CONSYS_REG_WRITE_MASK(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_ADDR3,
			      0xaa18, 0xffff);
	CONSYS_REG_WRITE_MASK(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_ADDR4,
			      0xaa18, 0xffff);
	CONSYS_REG_WRITE_MASK(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_ADDR5,
			      0xa0c8, 0xffff);
	CONSYS_REG_WRITE_MASK(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_ADDR6,
			      0xaa00, 0xffff);
	CONSYS_REG_WRITE_MASK(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_ADDR7,
			      0xa0b4, 0xffff);
	CONSYS_REG_WRITE_MASK(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_ADDR8,
			      0xa34c, 0xffff);

	CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_ON1, 0x0);
	CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_ON2, 0x0);
	if (bt_only) {
		CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_ON3,
				 0x74E03F75);
		CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_ON4,
				 0x76E83F75);
	} else {
		CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_ON3,
				 0x74E0fff5);
		CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_ON4,
				 0x76E8FFF5);
	}
	CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_ON5, 0x0);
	CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_ON6,
			 0xFFFFFFFF);
	CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_ON7,
			 0x00000019);
	CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_ON8,
			 0x00010400);

	CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_OFF1,
			 0x57400000);
	CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_OFF2,
			 0x57400000);
	if (bt_only) {
		CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_OFF3,
				 0x44E03F75);
		CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_OFF4,
				 0x44E03F75);
	} else {
		CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_OFF3,
				 0x44e0fff5);
		CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_OFF4,
				 0x44e0fff5);
	}
	CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_OFF5,
			 0x00000001);
	CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_OFF6, 0x0);
	CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_OFF7,
			 0x00040019);
	CONSYS_REG_WRITE(CON_REG_WT_SPL_CTL_ADDR + CONN_WT_SLP_CTL_REG_WB_BG_OFF8,
			 0x00410440);

	return 0;
}

/*******************************************************************************
 *                      A - D I E   C O N F I G
 ******************************************************************************/

static int connsys_a_die_efuse_read(unsigned int efuse_addr)
{
	int ret = 0;
	int retry = 0;
	unsigned int efuse0 = 0, efuse1 = 0, efuse2 = 0, efuse3 = 0;
	int ret0, ret1, ret2, ret3;

	if (consys_sema_acquire_timeout(CONN_SEMA_RFSPI_INDEX, CONN_SEMA_TIMEOUT)
			== CONN_SEMA_GET_FAIL) {
		pr_err("[EFUSE READ] Require semaphore fail\n");
		return 0;
	}

	/* Efuse control clear */
	consys_spi_read_nolock(SYS_SPI_TOP, ATOP_EFUSE_CTRL, &ret);
	ret &= ~(0x1 << 30);
	consys_spi_write_nolock(SYS_SPI_TOP, ATOP_EFUSE_CTRL, ret);

	/* Efuse read trigger */
	consys_spi_read_nolock(SYS_SPI_TOP, ATOP_EFUSE_CTRL, &ret);
	ret &= ~(0x43ff00c0);
	ret |= (0x1 << 30);
	ret |= ((efuse_addr << 16) & 0x3ff0000);
	consys_spi_write_nolock(SYS_SPI_TOP, ATOP_EFUSE_CTRL, ret);

	/* Poll EFUSE busy = low */
	consys_spi_read_nolock(SYS_SPI_TOP, ATOP_EFUSE_CTRL, &ret);
	while ((ret & (0x1 << 30)) != 0 && retry < 70) {
		retry++;
		udelay(30);
		consys_spi_read_nolock(SYS_SPI_TOP, ATOP_EFUSE_CTRL, &ret);
	}
	if ((ret & (0x1 << 30)) != 0)
		pr_info("[%s] EFUSE busy, retry failed(%d)\n", __func__, retry);

	/* Check efuse_valid */
	consys_spi_read_nolock(SYS_SPI_TOP, ATOP_EFUSE_CTRL, &ret);
	if (((ret & (0x1 << 29)) >> 29) == 1) {
		ret0 = consys_spi_read_nolock(SYS_SPI_TOP, ATOP_EFUSE_RDATA0, &efuse0);
		CONSYS_REG_WRITE(
			CONN_INFRA_SYSRAM_BASE_ADDR + CONN_INFRA_SYSRAM_SW_CR_A_DIE_EFUSE_DATA_0,
			efuse0);

		ret1 = consys_spi_read_nolock(SYS_SPI_TOP, ATOP_EFUSE_RDATA1, &efuse1);
		CONSYS_REG_WRITE(
			CONN_INFRA_SYSRAM_BASE_ADDR + CONN_INFRA_SYSRAM_SW_CR_A_DIE_EFUSE_DATA_1,
			efuse1);
		connsys_a_die_thermal_cal(1, efuse1);

		ret2 = consys_spi_read_nolock(SYS_SPI_TOP, ATOP_EFUSE_RDATA2, &efuse2);
		CONSYS_REG_WRITE(
			CONN_INFRA_SYSRAM_BASE_ADDR + CONN_INFRA_SYSRAM_SW_CR_A_DIE_EFUSE_DATA_2,
			efuse2);

		ret3 = consys_spi_read_nolock(SYS_SPI_TOP, ATOP_EFUSE_RDATA3, &efuse3);
		CONSYS_REG_WRITE(
			CONN_INFRA_SYSRAM_BASE_ADDR + CONN_INFRA_SYSRAM_SW_CR_A_DIE_EFUSE_DATA_3,
			efuse3);

		pr_info("efuse = [0x%08x, 0x%08x, 0x%08x, 0x%08x]",
			efuse0, efuse1, efuse2, efuse3);
		if (ret0 || ret1 || ret2 || ret3)
			pr_err("efuse read error: [%d, %d, %d, %d]",
				ret0, ret1, ret2, ret3);
		ret = 1;
	} else {
		connsys_a_die_thermal_cal(0, 0);
		pr_err("EFUSE is invalid\n");
		ret = 0;
	}

	consys_sema_release(CONN_SEMA_RFSPI_INDEX);
	return ret;
}

static int connsys_a_die_thermal_cal(int efuse_valid, unsigned int efuse)
{
	struct consys_plat_thermal_data input;

	memset(&input, 0, sizeof(struct consys_plat_thermal_data));

	if (efuse_valid) {
		if (efuse & (0x1 << 7)) {
			consys_spi_write_offset_range_nolock(
				SYS_SPI_TOP, ATOP_RG_TOP_THADC_BG, efuse, 12, 3, 4);
			consys_spi_write_offset_range_nolock(
				SYS_SPI_TOP, ATOP_RG_TOP_THADC, efuse, 23, 0, 3);
		}
		if (efuse & (0x1 << 15)) {
			consys_spi_write_offset_range_nolock(
				SYS_SPI_TOP, ATOP_RG_TOP_THADC, efuse, 26, 13, 2);
			input.slop_molecule = (efuse & 0x1f00) >> 8;
			pr_info("slop_molecule=[%d]", input.slop_molecule);
		}
		if (efuse & (0x1 << 23)) {
			input.thermal_b = (efuse & 0x7f0000) >> 16;
			pr_info("thermal_b=[%d]", input.thermal_b);
		}
		if (efuse & (0x1 << 31)) {
			input.offset = (efuse & 0x7f000000) >> 24;
			pr_info("offset=[%d]", input.offset);
		}
	}
	update_thermal_data(&input);
	return 0;
}

int connsys_a_die_cfg(void)
{
	int efuse_valid;
	bool adie_26m = true;
	unsigned int adie_id = 0;

	if (consys_co_clock_type() == CONNSYS_CLOCK_SCHEMATIC_52M_COTMS) {
		pr_info("A-die clock 52M\n");
		adie_26m = false;
	}

	/* Clean sysram SW_CR area on first power on */
	memset_io(
		(volatile void *)(CONN_INFRA_SYSRAM_BASE_ADDR +
				  CONN_INFRA_SYSRAM_SW_CR_OFFSET),
		0x0,
		CONN_INFRA_SYSRAM_SW_CR_SIZE);

	/* If 26MHz A-die: temporarily switch CONN_WF_CTRL2 to GPIO output for strap */
	if (adie_26m) {
		CONSYS_REG_WRITE(GPIO_BASE_ADDR + GPIO_DIR5_SET, 0x00100000);
		CONSYS_REG_WRITE(GPIO_BASE_ADDR + GPIO_DOUT5_SET, 0x00100000);
		CONSYS_REG_WRITE_MASK(GPIO_BASE_ADDR + GPIO_MODE22, 0x0, 0x70000);
	}

	/* De-assert A-die reset: CONN_INFRA_CFG_ADIE_CTL[0] = 1 */
	CONSYS_SET_BIT(CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_ADIE_CTL, 0x1);

	/* Read MT6635 A-die chip ID */
	consys_spi_read(SYS_SPI_TOP, ATOP_CHIP_ID, &adie_id);
	conn_hw_env.adie_hw_version = adie_id;
	conn_hw_env.is_rc_mode = consys_is_rc_mode_enable();
	pr_info("A-die CHIP_ID=0x%08x rc=%d\n", adie_id, conn_hw_env.is_rc_mode);

	CONSYS_REG_WRITE(
		CONN_INFRA_SYSRAM_BASE_ADDR + CONN_INFRA_SYSRAM_SW_CR_A_DIE_CHIP_ID,
		adie_id);

	/* Patch from 7761 */
	consys_spi_write(SYS_SPI_TOP, ATOP_WRI_CTR2, 0x00007700);

	/* Set WF low power cmd as DBDC mode */
	consys_spi_write(SYS_SPI_TOP, ATOP_SMCTK11, 0x00000021);

	/* Update SPI FM read extra bit setting */
	CONSYS_REG_WRITE_MASK(CONN_REG_RFSPI_ADDR + CONN_RF_SPI_MST_REG_FM_CTRL,
			      0x0, 0x80ff);

	/* Update Thermal addr for MT6635 */
	CONSYS_REG_WRITE(CONN_TOP_THERM_CTL_ADDR + CONN_TOP_THERM_CTL_THERM_AADDR,
			 0x50305A00);

	/* Read A-die eFuse */
	efuse_valid = connsys_a_die_efuse_read(0);

	/* Set WF_PAD to HighZ */
	consys_spi_write(SYS_SPI_TOP, ATOP_RG_ENCAL_WBTAC_IF_SW, 0x80000000);

	/* Disable CAL LDO (AC mode) */
	consys_spi_write(SYS_SPI_TOP, ATOP_RG_WF0_TOP_01, 0x000e8002);
	consys_spi_write(SYS_SPI_TOP, ATOP_RG_WF1_TOP_01, 0x000e8002);

	/* Increase XOBUF supply-V */
	consys_spi_write(SYS_SPI_TOP, ATOP_RG_TOP_XTAL_01, 0xF6E8FFF5);

	/* Increase XOBUF supply-R (E1 vs E2) */
	if (adie_id == 0x66358a00)
		consys_spi_write(SYS_SPI_TOP, ATOP_RG_TOP_XTAL_02, 0xD5555FFF);
	else
		consys_spi_write(SYS_SPI_TOP, ATOP_RG_TOP_XTAL_02, 0x55555FFF);

	/* Initial IR value for WF0/WF1 THADC */
	consys_spi_write(SYS_SPI_TOP, ATOP_RG_WF0_BG, 0x2008);
	consys_spi_write(SYS_SPI_TOP, ATOP_RG_WF1_BG, 0x2008);

	/* Restore CONN_WF_CTRL2 to CONN mode if 26M A-die */
	if (adie_26m)
		CONSYS_REG_WRITE_MASK(GPIO_BASE_ADDR + GPIO_MODE22, 0x10000, 0x70000);

	return 0;
}

/*******************************************************************************
 *                     A F E   W B G   C A L I B R A T I O N
 ******************************************************************************/

int connsys_afe_wbg_cal(void)
{
	/* Default value update: AFE WBG CRs */
	CONSYS_REG_WRITE(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_WBG_AFE_01, 0x0);
	CONSYS_REG_WRITE(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_WBG_RCK_01, 0x144B0160);
	CONSYS_REG_WRITE(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_WBG_GL1_01, 0x10990C13);
	CONSYS_REG_WRITE(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_WBG_GL5_01, 0x10990C13);
	CONSYS_REG_WRITE(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_WBG_BT_TX_03, 0xCD258051);
	CONSYS_REG_WRITE(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_WBG_WF0_TX_03, 0xC5258251);
	CONSYS_REG_WRITE(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_WBG_WF1_TX_03, 0xC5258251);

	/* RC calibration */
	CONSYS_SET_BIT(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_DIG_EN_01, 0x1);
	udelay(60);
	CONSYS_CLR_BIT(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_DIG_EN_01, 0x1);

	/* TX calibration: enable BPLL + WPLL */
	CONSYS_SET_BIT(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_DIG_EN_03, (0x1 << 21));
	udelay(30);
	CONSYS_SET_BIT(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_DIG_EN_03, (0x1 << 20));
	udelay(60);

	/* Enable TX cal for BT, WF0, WF1, WF2, WF3 */
	CONSYS_SET_BIT(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_DIG_EN_01, (0x1 << 21));
	CONSYS_SET_BIT(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_DIG_EN_01, (0x1 << 20));
	CONSYS_SET_BIT(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_DIG_EN_01, (0x1 << 19));
	CONSYS_SET_BIT(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_DIG_EN_01, (0x1 << 18));
	CONSYS_SET_BIT(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_DIG_EN_01, (0x1 << 17));
	udelay(800);

	/* Disable TX cal */
	CONSYS_CLR_BIT(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_DIG_EN_01, (0x1 << 21));
	CONSYS_CLR_BIT(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_DIG_EN_01, (0x1 << 20));
	CONSYS_CLR_BIT(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_DIG_EN_01, (0x1 << 19));
	CONSYS_CLR_BIT(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_DIG_EN_01, (0x1 << 18));
	CONSYS_CLR_BIT(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_DIG_EN_01, (0x1 << 17));
	CONSYS_CLR_BIT(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_DIG_EN_03, (0x1 << 21));
	CONSYS_CLR_BIT(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_DIG_EN_03, (0x1 << 20));

	/* Initial BT path after WBG cal */
	consys_spi_write(SYS_SPI_TOP, ATOP_RG_ENCAL_WBTAC_IF_SW, 0x5);

	return 0;
}

/*******************************************************************************
 *                         P L L   I N I T I A L
 ******************************************************************************/

int connsys_subsys_pll_initial(void)
{
	/* Set BPLL stable time = 30us, WPLL stable time = 50us */
	CONSYS_REG_WRITE_MASK(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_PLL_STB_TIME,
			      0x03140521, 0x7fff7fff);

	/* BT pll_en → BPLL only; WF pll_en → BPLL+WPLL; MCU pll_en → BPLL+WPLL */
	CONSYS_REG_WRITE_MASK(CONN_AFE_CTL_BASE_ADDR + CONN_AFE_CTL_RG_DIG_EN_02,
			      0x4f, 0xcf);

	return 0;
}

/*******************************************************************************
 *              B T   L O W   P O W E R   /   D E B U G   S E L E C T
 ******************************************************************************/

static int connsys_bt_low_power_setting(bool bt_only)
{
	int hw_version;
	const struct a_die_reg_config *config = NULL;
	unsigned int ret, i;

	hw_version = CONSYS_REG_READ(
		CONN_INFRA_SYSRAM_BASE_ADDR + CONN_INFRA_SYSRAM_SW_CR_A_DIE_CHIP_ID);

	if (bt_only) {
		if (hw_version == 0x66358A00)
			config = adie_e1_bt_only;
		else if (hw_version == 0x66358A10 || hw_version == 0x66358A11)
			config = adie_e2_bt_only;
		else
			pr_err("[%s] wrong adie version (0x%08x)\n", __func__, hw_version);
	} else {
		if (hw_version == 0x66358A00)
			config = adie_e1_default;
		else if (hw_version == 0x66358A10 || hw_version == 0x66358A11)
			config = adie_e2_default;
		else
			pr_err("[%s] wrong adie version (0x%08x)\n", __func__, hw_version);
	}

	if (config == NULL)
		return -1;

	consys_adie_top_ck_en_on(CONNSYS_ADIE_CTL_HOST_CONNINFRA);

	if (consys_sema_acquire_timeout(CONN_SEMA_RFSPI_INDEX, CONN_SEMA_TIMEOUT)
			== CONN_SEMA_GET_FAIL) {
		pr_err("[BT LP] Require semaphore fail\n");
		consys_adie_top_ck_en_off(CONNSYS_ADIE_CTL_HOST_CONNINFRA);
		return -1;
	}

	for (i = 0; i < ADIE_CONFIG_NUM; i++) {
		consys_spi_read_nolock(SYS_SPI_TOP, config[i].reg, &ret);
		ret &= (~config[i].mask);
		ret |= config[i].config;
		consys_spi_write_nolock(SYS_SPI_TOP, config[i].reg, ret);
	}

	consys_sema_release(CONN_SEMA_RFSPI_INDEX);
	consys_adie_top_ck_en_off(CONNSYS_ADIE_CTL_HOST_CONNINFRA);

	return 0;
}

static void connsys_debug_select_config(void)
{
	/* select conn_infra_cfg debug_sel to low power related */
	CONSYS_REG_WRITE_MASK(CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_DBG_MUX_SEL,
			      0x0, 0x7);
}

/*******************************************************************************
 *                      L O W   P O W E R   S E T T I N G
 ******************************************************************************/

int connsys_low_power_setting(unsigned int curr_status, unsigned int next_status)
{
	bool bt_only = false;

	if ((next_status & (~(0x1 << CONNDRV_TYPE_BT))) == 0)
		bt_only = true;

	pr_info("[%s] current_status=%d bt_only=%d\n", __func__, curr_status, bt_only);

	if (curr_status == 0) {
		/* First subsys on */
		CONSYS_REG_WRITE_MASK(
			CON_REG_HOST_CSR_ADDR + CONN_HOST_CSR_TOP_CONN_SLP_PROT_CTRL,
			0xe00, 0xe00);

		CONSYS_REG_WRITE_MASK(
			CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_PWRCTRL0,
			0x1000, 0xf000);

		if (!consys_is_rc_mode_enable()) {
			/* Legacy OSC mode */
			CONSYS_CLR_BIT(CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_RC_CTL_0,
				       (0x1 << 7));
			CONSYS_REG_WRITE_MASK(
				CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_OSC_CTL_0,
				0x080706, 0xffffff);
			CONSYS_CLR_BIT(CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_OSC_CTL_1,
				       (0x1 << 16));
		} else {
			/* RC mode */
			CONSYS_REG_WRITE(
				CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_RC_CTL_1_GPS,
				0x02080706);
			CONSYS_CLR_BIT(CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_RC_CTL_0_GPS,
				       (0x1 << 15));

			CONSYS_REG_WRITE(
				CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_RC_CTL_1_BT,
				0x02080706);
			CONSYS_CLR_BIT(CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_RC_CTL_0_BT,
				       (0x1 << 15));

			CONSYS_REG_WRITE(
				CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_RC_CTL_1_WF,
				0x02080706);
			CONSYS_CLR_BIT(CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_RC_CTL_0_WF,
				       (0x1 << 15));

			CONSYS_REG_WRITE(
				CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_RC_CTL_1_TOP,
				0x02080706);
			CONSYS_CLR_BIT(
				CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_RC_CTL_0_TOP,
				(0x1 << 15));

			CONSYS_SET_BIT(CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_RC_CTL_0,
				       (0x1 << 4));
			CONSYS_SET_BIT(CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_RC_CTL_0,
				       (0x1 << 5));
			CONSYS_SET_BIT(CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_RC_CTL_0,
				       (0x1 << 6));
			CONSYS_SET_BIT(CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_EMI_CTL_0,
				       0x1);
			CONSYS_CLR_BIT(CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_RC_CTL_0,
				       0x1);
		}

		/* conn2ap sleep protect bypass ddr_en_ack */
		CONSYS_SET_BIT(CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_EMI_CTL_0, 0x40000);

		/* Enable ddr_en timeout, value = 1023 T */
		CONSYS_REG_WRITE_MASK(
			CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_EMI_CTL_0,
			0x3ff0, 0x7ff0);

		connsys_bt_low_power_setting(bt_only);

		/* Enable conn_infra_clkgen BPLL source (hw workaround) */
		CONSYS_SET_BIT(CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_CKGEN_BUS,
			       (0x1 << 28));

		/* Bus light security */
		CONSYS_REG_WRITE_MASK(
			CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_LIGHT_SECURITY_CTRL,
			((0x1 << 4) | (0x1 << 3) | (0x1 << 1) | 0x1),
			((0x1 << 4) | (0x1 << 3) | (0x1 << 1) | 0x1));

		/* Conn_infra power on bgfsys on (workaround for BT/GPS) */
		if ((next_status & ((0x1 << CONNDRV_TYPE_BT) |
				    (0x1 << CONNDRV_TYPE_GPS))) != 0) {
			CONSYS_REG_WRITE_MASK(
				CON_REG_INFRA_RGU_ADDR +
				CONN_INFRA_RGU_BGFSYS_ON_TOP_PWR_CTL,
				((0x42540000) | (0x1 << 7)), 0xffff0080);
		}

		consys_config_setup();
		connsys_debug_select_config();
		CONSYS_REG_WRITE(CON_REG_INFRA_RGU_ADDR + CONN_INFRA_RGU_DEBUG_SEL, 0x6);

		CONSYS_SET_BIT(CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_PWRCTRL0, 0x200);

		/* Disable conn_infra bus clock sw control → hw control */
		CONSYS_CLR_BIT(CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_CKGEN_BUS,
			       (0x1 << 23));

		/* Enable conn_infra HW_CONTROL → enter dsleep */
		CONSYS_SET_BIT(CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_PWRCTRL0, 0x1);
	} else {
		/* Subsys on/off: only update BT low power setting */
		connsys_bt_low_power_setting(bt_only);

		if ((next_status & ((0x1 << CONNDRV_TYPE_BT) |
				    (0x1 << CONNDRV_TYPE_GPS))) != 0) {
			CONSYS_REG_WRITE_MASK(
				CON_REG_INFRA_RGU_ADDR +
				CONN_INFRA_RGU_BGFSYS_ON_TOP_PWR_CTL,
				((0x42540000) | (0x1 << 7)), 0xffff0080);
		} else {
			CONSYS_REG_WRITE_MASK(
				CON_REG_INFRA_RGU_ADDR +
				CONN_INFRA_RGU_BGFSYS_ON_TOP_PWR_CTL,
				0x42540000, 0xffff0080);
		}

		consys_config_setup();
		connsys_debug_select_config();
	}

	return 0;
}

/*******************************************************************************
 *                           S E M A P H O R E S
 ******************************************************************************/

static int consys_sema_acquire(unsigned int index)
{
	if (CONSYS_REG_READ_BIT(
		CONN_REG_SEMAPHORE_ADDR + CONN_SEMAPHORE_M2_OWN_STA + index * 4,
		0x1) == 0x1) {
		return CONN_SEMA_GET_SUCCESS;
	}
	return CONN_SEMA_GET_FAIL;
}

int consys_sema_acquire_timeout(unsigned int index, unsigned int usec)
{
	int i, check, r1, r2;

	if (index >= CONN_SEMA_NUM_MAX) {
		pr_err("[%s] wrong parameter: %d", __func__, index);
		return CONN_SEMA_GET_FAIL;
	}

	if (consys_reg_mng_reg_readable() == 0) {
		check = consys_reg_mng_is_bus_hang();
		if (check > 0) {
			r1 = CONSYS_REG_READ(CON_REG_HOST_CSR_ADDR +
					     CONN_HOST_CSR_DBG_DUMMY_3);
			r2 = CONSYS_REG_READ(CON_REG_HOST_CSR_ADDR +
				CONN_HOST_CSR_TOP_CONN_INFRA_WAKEPU_TOP_CONN_INFRA_WAKEPU_TOP);
			pr_info("[%s] check=[%d] r1=[0x%x] r2=[0x%x]",
				__func__, check, r1, r2);
			consys_reg_mng_dump_bus_status();
			consys_reg_mng_dump_cpupcr(CONN_DUMP_CPUPCR_TYPE_ALL,
						   10, 200);
			return CONN_SEMA_GET_FAIL;
		}
	}

	for (i = 0; i < usec; i++) {
		if (consys_sema_acquire(index) == CONN_SEMA_GET_SUCCESS)
			return CONN_SEMA_GET_SUCCESS;
		udelay(1);
	}

	pr_err("Get semaphore 0x%x timeout, dump status:\n", index);
	pr_err("M0:[0x%x] M1:[0x%x] M2:[0x%x] M3:[0x%x]\n",
		CONSYS_REG_READ(CONN_REG_SEMAPHORE_ADDR + CONN_SEMA_OWN_BY_M0_STA_REP),
		CONSYS_REG_READ(CONN_REG_SEMAPHORE_ADDR + CONN_SEMA_OWN_BY_M1_STA_REP),
		CONSYS_REG_READ(CONN_REG_SEMAPHORE_ADDR + CONN_SEMA_OWN_BY_M2_STA_REP),
		CONSYS_REG_READ(CONN_REG_SEMAPHORE_ADDR + CONN_SEMA_OWN_BY_M3_STA_REP));
	consys_reg_mng_dump_cpupcr(CONN_DUMP_CPUPCR_TYPE_ALL, 10, 200);

	return CONN_SEMA_GET_FAIL;
}

void consys_sema_release(unsigned int index)
{
	if (index >= CONN_SEMA_NUM_MAX)
		return;
	CONSYS_REG_WRITE(
		CONN_REG_SEMAPHORE_ADDR + CONN_SEMAPHORE_M2_OWN_REL + index * 4,
		0x1);
}

/*******************************************************************************
 *                     S P I   R E A D / W R I T E
 ******************************************************************************/

struct spi_op {
	unsigned int busy_cr;
	unsigned int polling_bit;
	unsigned int addr_cr;
	unsigned int read_addr_format;
	unsigned int write_addr_format;
	unsigned int write_data_cr;
	unsigned int read_data_cr;
	unsigned int read_data_mask;
};

/* MT6873: identical spi_op_array to MT6885 (CONNAC2 architecture) */
static const struct spi_op spi_op_array[SYS_SPI_MAX] = {
	/* SYS_SPI_WF1 */
	{
		CONN_RF_SPI_MST_REG_SPI_STA, 1,
		CONN_RF_SPI_MST_REG_SPI_WF_ADDR, 0x00001000, 0x00000000,
		CONN_RF_SPI_MST_REG_SPI_WF_WDAT,
		CONN_RF_SPI_MST_REG_SPI_WF_RDAT, 0xffffffff
	},
	/* SYS_SPI_WF */
	{
		CONN_RF_SPI_MST_REG_SPI_STA, 1,
		CONN_RF_SPI_MST_REG_SPI_WF_ADDR, 0x00003000, 0x00002000,
		CONN_RF_SPI_MST_REG_SPI_WF_WDAT,
		CONN_RF_SPI_MST_REG_SPI_WF_RDAT, 0xffffffff
	},
	/* SYS_SPI_BT */
	{
		CONN_RF_SPI_MST_REG_SPI_STA, 2,
		CONN_RF_SPI_MST_REG_SPI_BT_ADDR, 0x00005000, 0x00004000,
		CONN_RF_SPI_MST_REG_SPI_BT_WDAT,
		CONN_RF_SPI_MST_REG_SPI_BT_RDAT, 0x000000ff
	},
	/* SYS_SPI_FM */
	{
		CONN_RF_SPI_MST_REG_SPI_STA, 3,
		CONN_RF_SPI_MST_REG_SPI_FM_ADDR, 0x00007000, 0x00006000,
		CONN_RF_SPI_MST_REG_SPI_FM_WDAT,
		CONN_RF_SPI_MST_REG_SPI_FM_RDAT, 0x0000ffff
	},
	/* SYS_SPI_GPS */
	{
		CONN_RF_SPI_MST_REG_SPI_STA, 4,
		CONN_RF_SPI_MST_REG_SPI_GPS_GPS_ADDR, 0x00009000, 0x00008000,
		CONN_RF_SPI_MST_REG_SPI_GPS_GPS_WDAT,
		CONN_RF_SPI_MST_REG_SPI_GPS_GPS_RDAT, 0x0000ffff
	},
	/* SYS_SPI_TOP */
	{
		CONN_RF_SPI_MST_REG_SPI_STA, 5,
		CONN_RF_SPI_MST_REG_SPI_TOP_ADDR, 0x0000b000, 0x0000a000,
		CONN_RF_SPI_MST_REG_SPI_TOP_WDAT,
		CONN_RF_SPI_MST_REG_SPI_TOP_RDAT, 0xffffffff
	},
	/* SYS_SPI_WF2 */
	{
		CONN_RF_SPI_MST_REG_SPI_STA, 1,
		CONN_RF_SPI_MST_REG_SPI_WF_ADDR, 0x0000d000, 0x0000c000,
		CONN_RF_SPI_MST_REG_SPI_WF_WDAT,
		CONN_RF_SPI_MST_REG_SPI_WF_RDAT, 0xffffffff
	},
	/* SYS_SPI_WF3 */
	{
		CONN_RF_SPI_MST_REG_SPI_STA, 1,
		CONN_RF_SPI_MST_REG_SPI_WF_ADDR, 0x0000f000, 0x0000e000,
		CONN_RF_SPI_MST_REG_SPI_WF_WDAT,
		CONN_RF_SPI_MST_REG_SPI_WF_RDAT, 0xffffffff
	},
};

static int consys_spi_read_nolock(enum sys_spi_subsystem subsystem,
				  unsigned int addr, unsigned int *data)
{
	int check = 0;
	const struct spi_op *op = &spi_op_array[subsystem];

	if (!data) {
		pr_err("[%s] invalid data ptr\n", __func__);
		return CONNINFRA_SPI_OP_FAIL;
	}

	CONSYS_REG_BIT_POLLING(
		CONN_REG_RFSPI_ADDR + op->busy_cr,
		op->polling_bit, 0, 100, 50, check);
	if (check != 0) {
		pr_err("[%s][%d][STEP1] polling 0x%08lx bit %d fail. Value=0x%08x\n",
			__func__, subsystem,
			CONN_REG_RFSPI_ADDR + op->busy_cr,
			op->polling_bit,
			CONSYS_REG_READ(CONN_REG_RFSPI_ADDR + op->busy_cr));
		return CONNINFRA_SPI_OP_FAIL;
	}

	CONSYS_REG_WRITE(CONN_REG_RFSPI_ADDR + op->addr_cr,
			 (op->read_addr_format | addr));
	CONSYS_REG_WRITE(CONN_REG_RFSPI_ADDR + op->write_data_cr, 0);

	check = 0;
	CONSYS_REG_BIT_POLLING(
		CONN_REG_RFSPI_ADDR + op->busy_cr,
		op->polling_bit, 0, 100, 50, check);
	if (check != 0) {
		pr_err("[%s][%d][STEP4] polling 0x%08lx bit %d fail. Value=0x%08x\n",
			__func__, subsystem,
			CONN_REG_RFSPI_ADDR + op->busy_cr,
			op->polling_bit,
			CONSYS_REG_READ(CONN_REG_RFSPI_ADDR + op->busy_cr));
		return CONNINFRA_SPI_OP_FAIL;
	}

	check = CONSYS_REG_READ_BIT(CONN_REG_RFSPI_ADDR + op->read_data_cr,
				    op->read_data_mask);
	*data = check;
	return 0;
}

int consys_spi_read(enum sys_spi_subsystem subsystem, unsigned int addr,
		    unsigned int *data)
{
	int ret;

	if (consys_sema_acquire_timeout(CONN_SEMA_RFSPI_INDEX, CONN_SEMA_TIMEOUT)
			== CONN_SEMA_GET_FAIL) {
		pr_err("[SPI READ] Require semaphore fail\n");
		return CONNINFRA_SPI_OP_FAIL;
	}

	ret = consys_spi_read_nolock(subsystem, addr, data);

	consys_sema_release(CONN_SEMA_RFSPI_INDEX);
	return ret;
}

static int consys_spi_write_nolock(enum sys_spi_subsystem subsystem,
				   unsigned int addr, unsigned int data)
{
	int check = 0;
	const struct spi_op *op = &spi_op_array[subsystem];

	CONSYS_REG_BIT_POLLING(
		CONN_REG_RFSPI_ADDR + op->busy_cr,
		op->polling_bit, 0, 100, 50, check);
	if (check != 0) {
		pr_err("[%s][%d][STEP1] polling 0x%08lx bit %d fail. Value=0x%08x\n",
			__func__, subsystem,
			CONN_REG_RFSPI_ADDR + op->busy_cr,
			op->polling_bit,
			CONSYS_REG_READ(CONN_REG_RFSPI_ADDR + op->busy_cr));
		return CONNINFRA_SPI_OP_FAIL;
	}

	CONSYS_REG_WRITE(CONN_REG_RFSPI_ADDR + op->addr_cr,
			 (op->write_addr_format | addr));
	CONSYS_REG_WRITE(CONN_REG_RFSPI_ADDR + op->write_data_cr, data);

	check = 0;
	CONSYS_REG_BIT_POLLING(
		CONN_REG_RFSPI_ADDR + op->busy_cr,
		op->polling_bit, 0, 100, 50, check);
	if (check != 0) {
		pr_err("[%s][%d][STEP4] polling 0x%08lx bit %d fail. Value=0x%08x\n",
			__func__, subsystem,
			CONN_REG_RFSPI_ADDR + op->busy_cr,
			op->polling_bit,
			CONSYS_REG_READ(CONN_REG_RFSPI_ADDR + op->busy_cr));
		return CONNINFRA_SPI_OP_FAIL;
	}

	return 0;
}

int consys_spi_write(enum sys_spi_subsystem subsystem, unsigned int addr,
		     unsigned int data)
{
	int ret;

	if (consys_sema_acquire_timeout(CONN_SEMA_RFSPI_INDEX, CONN_SEMA_TIMEOUT)
			== CONN_SEMA_GET_FAIL) {
		pr_err("[SPI WRITE] Require semaphore fail\n");
		return CONNINFRA_SPI_OP_FAIL;
	}

	ret = consys_spi_write_nolock(subsystem, addr, data);

	consys_sema_release(CONN_SEMA_RFSPI_INDEX);
	return ret;
}

int consys_spi_write_offset_range(
	enum sys_spi_subsystem subsystem, unsigned int addr, unsigned int value,
	unsigned int reg_offset, unsigned int value_offset, unsigned int size)
{
	if (consys_sema_acquire_timeout(CONN_SEMA_RFSPI_INDEX, CONN_SEMA_TIMEOUT)
			== CONN_SEMA_GET_FAIL) {
		pr_err("[SPI WRITE RANGE] Require semaphore fail\n");
		return CONNINFRA_SPI_OP_FAIL;
	}

	consys_spi_write_offset_range_nolock(subsystem, addr, value,
					     reg_offset, value_offset, size);

	consys_sema_release(CONN_SEMA_RFSPI_INDEX);
	return 0;
}

static void consys_spi_write_offset_range_nolock(
	enum sys_spi_subsystem subsystem, unsigned int addr, unsigned int value,
	unsigned int reg_offset, unsigned int value_offset, unsigned int size)
{
	unsigned int data = 0, data2;
	unsigned int reg_mask;
	int ret;

	pr_info("[%s][%s] addr=0x%04x value=0x%08x reg_offset=%d value_offset=%d size=%d",
		__func__, get_spi_sys_name(subsystem),
		addr, value, reg_offset, value_offset, size);

	value = (value >> value_offset);
	value = GET_BIT_RANGE(value, size, 0);
	value = (value << reg_offset);

	ret = consys_spi_read_nolock(subsystem, addr, &data);
	if (ret) {
		pr_err("[%s][%s] Get 0x%08x error, ret=%d",
			__func__, get_spi_sys_name(subsystem), addr, ret);
		return;
	}

	reg_mask = GENMASK(reg_offset + size - 1, reg_offset);
	data2 = data & (~reg_mask);
	data2 = (data2 | value);
	consys_spi_write_nolock(subsystem, addr, data2);

	pr_info("[%s][%s] Write CR:0x%08x from 0x%08x to 0x%08x",
		__func__, get_spi_sys_name(subsystem), addr, data, data2);
}

/*******************************************************************************
 *                   A - D I E   T O P   C L O C K   E N A B L E
 ******************************************************************************/

static int consys_adie_top_ck_en_ctrl(bool on)
{
	int check = 0;

	if (on)
		CONSYS_SET_BIT(CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_ADIE_CTL,
			       (0x1 << 1));
	else
		CONSYS_CLR_BIT(CON_REG_INFRA_CFG_ADDR + CONN_INFRA_CFG_ADIE_CTL,
			       (0x1 << 1));

	CONSYS_REG_BIT_POLLING(
		CON_REG_WT_SPL_CTL_ADDR + CONN_WTSLP_CTL_REG_WB_STA,
		26, 0, 100, 5, check);
	if (check == -1)
		pr_err("[%s] op=%d fail\n", __func__, on);

	return check;
}

int consys_adie_top_ck_en_on(enum consys_adie_ctl_type type)
{
	unsigned int status;
	int ret;

	if (type >= CONNSYS_ADIE_CTL_MAX) {
		pr_err("[%s] invalid parameter(%d)\n", __func__, type);
		return -1;
	}

	if (consys_sema_acquire_timeout(CONN_SEMA_CONN_INFRA_COMMON_SYSRAM_INDEX,
					CONN_SEMA_TIMEOUT) == CONN_SEMA_GET_FAIL) {
		pr_err("[%s][%s] acquire semaphore (%d) timeout\n",
			__func__, get_adie_ctrl_type_str(type),
			CONN_SEMA_CONN_INFRA_COMMON_SYSRAM_INDEX);
		return -1;
	}

	status = CONSYS_REG_READ(
		CONN_INFRA_SYSRAM_BASE_ADDR + CONN_INFRA_SYSRAM_SW_CR_A_DIE_TOP_CK_EN_CTRL);
	if ((status & CONN_INFRA_SYSRAM__A_DIE_DIG_TOP_CK_EN_MASK) == 0)
		ret = consys_adie_top_ck_en_ctrl(true);

	CONSYS_SET_BIT(
		CONN_INFRA_SYSRAM_BASE_ADDR + CONN_INFRA_SYSRAM_SW_CR_A_DIE_TOP_CK_EN_CTRL,
		(0x1 << type));

	consys_sema_release(CONN_SEMA_CONN_INFRA_COMMON_SYSRAM_INDEX);
	return 0;
}

int consys_adie_top_ck_en_off(enum consys_adie_ctl_type type)
{
	unsigned int status;
	int ret = 0;

	if (type >= CONNSYS_ADIE_CTL_MAX) {
		pr_err("[%s] invalid parameter(%d)\n", __func__, type);
		return -1;
	}

	if (consys_sema_acquire_timeout(CONN_SEMA_CONN_INFRA_COMMON_SYSRAM_INDEX,
					CONN_SEMA_TIMEOUT) == CONN_SEMA_GET_FAIL) {
		pr_err("[%s][%s] acquire semaphore (%d) timeout\n",
			__func__, get_adie_ctrl_type_str(type),
			CONN_SEMA_CONN_INFRA_COMMON_SYSRAM_INDEX);
		return -1;
	}

	status = CONSYS_REG_READ(
		CONN_INFRA_SYSRAM_BASE_ADDR + CONN_INFRA_SYSRAM_SW_CR_A_DIE_TOP_CK_EN_CTRL);
	if ((status & (0x1 << type)) == 0) {
		pr_warn("[%s][%s] already off\n",
			__func__, get_adie_ctrl_type_str(type));
	} else {
		CONSYS_CLR_BIT(
			CONN_INFRA_SYSRAM_BASE_ADDR +
			CONN_INFRA_SYSRAM_SW_CR_A_DIE_TOP_CK_EN_CTRL,
			(0x1 << type));

		status = CONSYS_REG_READ(
			CONN_INFRA_SYSRAM_BASE_ADDR +
			CONN_INFRA_SYSRAM_SW_CR_A_DIE_TOP_CK_EN_CTRL);
		if (0 == (status & CONN_INFRA_SYSRAM__A_DIE_DIG_TOP_CK_EN_MASK))
			ret = consys_adie_top_ck_en_ctrl(false);
	}

	consys_sema_release(CONN_SEMA_CONN_INFRA_COMMON_SYSRAM_INDEX);
	return ret;
}

/*******************************************************************************
 *                      S P I   C L O C K   S W I T C H
 ******************************************************************************/

int consys_spi_clock_switch(enum connsys_spi_speed_type type)
{
#define MAX_SPI_CLOCK_SWITCH_COUNT	100
	unsigned int status;
	unsigned int counter = 0;
	int ret = 0;

	if (consys_sema_acquire_timeout(CONN_SEMA_RFSPI_INDEX, CONN_SEMA_TIMEOUT)
			== CONN_SEMA_GET_FAIL) {
		pr_err("[SPI CLOCK SWITCH] Require semaphore fail\n");
		return -1;
	}

	if (type == CONNSYS_SPI_SPEED_26M) {
		CONSYS_REG_WRITE_MASK(CONN_REG_RFSPI_ADDR + CONN_RF_SPI_MST_REG_SPI_CRTL,
				      0x0, 0x5);
		status = CONSYS_REG_READ(CONN_REG_RFSPI_ADDR +
					 CONN_RF_SPI_MST_REG_SPI_CRTL) & 0x18;
		while (status != 0x8 && counter < MAX_SPI_CLOCK_SWITCH_COUNT) {
			udelay(10);
			status = CONSYS_REG_READ(CONN_REG_RFSPI_ADDR +
						 CONN_RF_SPI_MST_REG_SPI_CRTL) & 0x18;
			counter++;
		}
		if (counter == MAX_SPI_CLOCK_SWITCH_COUNT) {
			pr_err("[%s] switch to 26M fail\n", __func__);
			ret = -1;
		}
	} else if (type == CONNSYS_SPI_SPEED_64M) {
		CONSYS_REG_WRITE_MASK(CONN_REG_RFSPI_ADDR + CONN_RF_SPI_MST_REG_SPI_CRTL,
				      0x5, 0x5);
		status = CONSYS_REG_READ(CONN_REG_RFSPI_ADDR +
					 CONN_RF_SPI_MST_REG_SPI_CRTL) & 0x18;
		while (status != 0x10 && counter < MAX_SPI_CLOCK_SWITCH_COUNT) {
			udelay(10);
			status = CONSYS_REG_READ(CONN_REG_RFSPI_ADDR +
						 CONN_RF_SPI_MST_REG_SPI_CRTL) & 0x18;
			counter++;
		}
		if (counter == MAX_SPI_CLOCK_SWITCH_COUNT) {
			pr_err("[%s] switch to 64M fail\n", __func__);
			ret = -1;
		}
	} else {
		ret = -1;
		pr_err("[%s] wrong parameter %d\n", __func__, type);
	}

	consys_sema_release(CONN_SEMA_RFSPI_INDEX);
	return ret;
}

/*******************************************************************************
 *                     S U B S Y S   S T A T U S   U P D A T E
 ******************************************************************************/

int consys_subsys_status_update(bool on, int radio)
{
	if (radio < CONNDRV_TYPE_BT || radio > CONNDRV_TYPE_WIFI) {
		pr_err("[%s] wrong parameter: %d\n", __func__, radio);
		return -1;
	}

	if (consys_sema_acquire_timeout(CONN_SEMA_CONN_INFRA_COMMON_SYSRAM_INDEX,
					CONN_SEMA_TIMEOUT) == CONN_SEMA_GET_FAIL) {
		pr_err("[%s] acquire semaphore (%d) timeout\n",
			__func__, CONN_SEMA_CONN_INFRA_COMMON_SYSRAM_INDEX);
		return -1;
	}

	if (on) {
		CONSYS_SET_BIT(
			CONN_INFRA_SYSRAM_BASE_ADDR + CONN_INFRA_SYSRAM_SW_CR_RADIO_STATUS,
			(0x1 << radio));
	} else {
		CONSYS_CLR_BIT(
			CONN_INFRA_SYSRAM_BASE_ADDR + CONN_INFRA_SYSRAM_SW_CR_RADIO_STATUS,
			(0x1 << radio));
	}

	consys_sema_release(CONN_SEMA_CONN_INFRA_COMMON_SYSRAM_INDEX);
	return 0;
}

/*******************************************************************************
 *                  R C   M O D E   /   C O N F I G   S E T U P
 ******************************************************************************/

bool consys_is_rc_mode_enable(void)
{
	int ret;

	ret = CONSYS_REG_READ_BIT(CON_REG_SPM_BASE_ADDR + SPM_RC_CENTRAL_CFG1, 0x1);
	return ret;
}

/*
 * MT6873: bus-hang detect config is at MCU_TOP_MISC_ON_BASE_ADDR + 0x0000.
 * MT6885 uses CONN_DEBUG_CTRL_ADDR + CONN_DEBUG_CTRL_REG_OFFSET.
 */
void consys_config_setup(void)
{
	CONSYS_REG_WRITE(MCU_TOP_MISC_ON_BASE_ADDR + 0x0000, 0x32c8001c);
}
