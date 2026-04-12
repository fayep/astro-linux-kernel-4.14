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

#include <linux/memblock.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/of_irq.h>
#include <linux/of_address.h>
#include <linux/delay.h>

#include <connectivity_build_in_adapter.h>

#include "consys_reg_mng.h"
#include "include/mt6873_consys_reg.h"
#include "include/mt6873_consys_reg_offset.h"
#include "consys_hw.h"
#include "consys_reg_util.h"

#define LOG_TMP_BUF_SZ	256

/* MT6873: host CSR physical base and size */
#define MT6873_HOST_CSR_PHY_BASE	0x18060000
#define MT6873_HOST_CSR_SIZE		0x1000

/* MT6873: clock check constants (from mt6873.h) */
#define CONSYS_CLOCK_CHECK_VALUE	0x30000
#define CONSYS_HCLK_CHECK_BIT		(0x1 << 16)
#define CONSYS_OSCCLK_CHECK_BIT		(0x1 << 17)

/* MT6873: host CSR register for clock check */
#define CONN_HOST_CSR_CLK_CHECK_OFFSET	0x160

/* MT6873: infracfg_ao protection offsets (from mt6873.h) */
#define MT6873_AHB_RX_PROT_STA_OFFSET	0x258	/* CONSYS_AHB_RX_PROT_STA_OFFSET */
#define MT6873_AXI_RX_PROT_STA_OFFSET	0x228	/* CONSYS_AXI_RX_PROT_STA_OFFSET */
#define MT6873_AHB_RX_PROT_MASK	(0x1 << 10)
#define MT6873_AXI_RX_PROT_MASK	(0x1 << 14)

/* MT6873: host CSR offsets */
#define CONN_HOST_CSR_TOP_BUS_TIMEOUT_IRQ	0x02d4
#define CONN_HOST_CSR_TOP_CONN_SLP_PROT_CTRL	0x0184
#define TOP_BUS_MUC_STAT_HCLK_FR_CK_DETECT_BIT	(0x1 << 1)
#define TOP_BUS_MUC_STAT_OSC_CLK_DETECT_BIT	(0x1 << 2)
#define TOP_SLP_PROT_CTRL_CONN_INFRA_ON2OFF_SLP_PROT_ACK_BIT	(0x1 << 5)

/* MT6873: debug dummy register offsets */
#define CONN_HOST_CSR_DBG_DUMMY_0	0x02C0
#define CONN_HOST_CSR_DBG_DUMMY_2	0x02C8
#define CONN_HOST_CSR_DBG_DUMMY_3	0x02CC
#define CONN_HOST_CSR_DBG_DUMMY_4	0x02D0

/* MT6873: CPU PC/GPR debug register offsets */
#define CONN_HOST_CSR_WM_MCU_PC_DBG	0x0204
#define CONN_HOST_CSR_WM_MCU_GPR_DBG	0x0208
#define CONN_HOST_CSR_BGF_MCU_PC_DBG	0x022C

/* MT6873: infracfg_base (INFRACFG_BASE_INDEX) */
#define INFRA_AP2MD_GALS_CTL		0x0504
#define INFRA_CONN2AP_GLAS_RC_ST	0x0804

/* MT6873: SPM offsets */
#define SPM_PCM_REG13_DATA		0x0110
#define SPM_SRC_REQ_STA_0		0x0114
#define SPM_PCM_WDT_LATCH_SPARE_0	0x0190
#define SPM_PCM_REG7_DATA		0x0100
#define SPM_PWR_STATUS			0x016C
#define SPM_PWR_STATUS_2ND		0x0170
#define SPM_CONN_PWR_CON		0x0304
#define SPM_PLL_CON			0x044C
#define SPM_BUS_PROTECT2_RDY		0x0724
#define SPM_BUS_PROTECT_RDY		0x0228
#define SPM_RC_RC_M04_REQ_STA_0		0x0E28
#define SPM_RC_RC_M05_REQ_STA_0		0x0E2C
#define SPM_RC_RC_M06_REQ_STA_0		0x0E30
#define SPM_RC_RC_M07_REQ_STA_0		0x0E34

/* MT6873: infracfg_ao offsets for bus hang check */
#define INFRA_TOPAXI_PROTECTEN2_STA1_OFFSET	MT6873_AHB_RX_PROT_STA_OFFSET
#define INFRA_TOPAXI_PROTECTEN_STA1_OFFSET	MT6873_AXI_RX_PROT_STA_OFFSET

/*******************************************************************************
*                  F U N C T I O N   D E C L A R A T I O N S
********************************************************************************
*/

static int consys_reg_init(struct platform_device *pdev);
static int consys_reg_deinit(void);
static int consys_check_reg_readable(void);
static int consys_is_consys_reg(unsigned int addr);
static int consys_is_bus_hang(void);
static int consys_dump_bus_status(void);
static int consys_dump_conninfra_status(void);
static int consys_dump_cpupcr(enum conn_dump_cpupcr_type type, int times,
			      unsigned long interval_us);
static int consys_is_host_csr(unsigned long addr);

/*******************************************************************************
*                            P U B L I C   D A T A
********************************************************************************
*/

struct consys_reg_mng_ops g_consys_reg_mng_ops = {
	.consys_reg_mng_init = consys_reg_init,
	.consys_reg_mng_deinit = consys_reg_deinit,

	.consys_reg_mng_check_reable = consys_check_reg_readable,
	.consys_reg_mng_is_consys_reg = consys_is_consys_reg,
	.consys_reg_mng_is_bus_hang = consys_is_bus_hang,
	.consys_reg_mng_dump_bus_status = consys_dump_bus_status,
	.consys_reg_mng_dump_conninfra_status = consys_dump_conninfra_status,
	.consys_reg_mng_dump_cpupcr = consys_dump_cpupcr,
	.consys_reg_mng_is_host_csr = consys_is_host_csr,
};

/* MT6873: human-readable names for each base address slot */
const char *consys_base_addr_index_to_str[CONSYS_BASE_ADDR_MAX] = {
	"CONN_INFRA_RGU_BASE",
	"CONN_INFRA_CFG_BASE",
	"CONN_HOST_CSR_TOP_BASE",
	"INFRACFG_AO_BASE",
	"TOPRGU_BASE",
	"SPM_BASE",
	"INFRACFG_BASE",
	"CONN_WT_SLP_CTL_REG",
	"CONN_AFE_CTL_REG",
	"CONN_INFRA_SYSRAM",
	"GPIO",
	"CONN_RF_SPI_MST_REG",
	"CONN_SEMAPHORE",
	"CONN_TOP_THERM_CTL",
	"IOCFG_RT",
	"MCU_TOP_MISC_ON_BASE",	/* MT6873: extra slot vs MT6885 */
};

struct consys_base_addr conn_reg;

struct consys_reg_mng_ops *get_consys_reg_mng_ops(void)
{
	return &g_consys_reg_mng_ops;
}

struct consys_base_addr *get_conn_reg_base_addr(void)
{
	return &conn_reg;
}

/*******************************************************************************
*                       B U S   H A N G   H E L P E R S
********************************************************************************
*/

/*
 * MT6873: dump GALS RC status and SPM protection registers.
 * Modelled on MT6885 consys_bus_hang_dump_c.
 */
static void consys_bus_hang_dump_c(void)
{
	pr_info("[CONN_BUS_C] [%x][%x] [%x]",
		CONSYS_REG_READ(CON_REG_INFRACFG_BASE_ADDR +
				INFRA_CONN2AP_GLAS_RC_ST),
		CONSYS_REG_READ(CON_REG_INFRACFG_AO_ADDR +
				INFRA_TOPAXI_PROTECTEN2_STA1_OFFSET),
		CONSYS_REG_READ(CON_REG_HOST_CSR_ADDR +
				CONN_HOST_CSR_TOP_CONN_SLP_PROT_CTRL));
}

/*
 * MT6873: dump SPM and power-state registers.
 * Modelled on MT6885 consys_bus_hang_dump_a.
 */
static void consys_bus_hang_dump_a(void)
{
	unsigned int r1, r2, r3, r4, r5, r6;
	unsigned int r10, r11;
	char tmp_buf[LOG_TMP_BUF_SZ] = {'\0'};

	if (snprintf(tmp_buf, LOG_TMP_BUF_SZ, "[0x%x][0x%x]",
		     CONSYS_REG_READ(CON_REG_SPM_BASE_ADDR + SPM_PCM_REG13_DATA),
		     CONSYS_REG_READ(CON_REG_SPM_BASE_ADDR + SPM_SRC_REQ_STA_0)) < 0)
		pr_warn("[%s] sprintf error\n", __func__);

	r1 = CONSYS_REG_READ(CON_REG_SPM_BASE_ADDR + SPM_PCM_WDT_LATCH_SPARE_0);
	r2 = CONSYS_REG_READ(CON_REG_SPM_BASE_ADDR + SPM_PCM_REG7_DATA);
	r3 = CONSYS_REG_READ(CON_REG_SPM_BASE_ADDR + SPM_PWR_STATUS);
	r4 = CONSYS_REG_READ(CON_REG_SPM_BASE_ADDR + SPM_PWR_STATUS_2ND);
	r5 = CONSYS_REG_READ(CON_REG_SPM_BASE_ADDR + SPM_CONN_PWR_CON);
	r6 = CONSYS_REG_READ(CON_REG_SPM_BASE_ADDR + SPM_PLL_CON);

	/* MT6873: infracfg_ao protection status */
	r10 = CONSYS_REG_READ(CON_REG_INFRACFG_AO_ADDR +
			      INFRA_TOPAXI_PROTECTEN2_STA1_OFFSET);
	r11 = CONSYS_REG_READ(CON_REG_INFRACFG_AO_ADDR +
			      INFRA_TOPAXI_PROTECTEN_STA1_OFFSET);

	pr_info("[CONN_BUS_A] %s [%x][%x][%x][%x][%x][%x] [%x][%x]",
		tmp_buf, r1, r2, r3, r4, r5, r6, r10, r11);
}

/*
 * MT6873: dump host-CSR and conninfra power-state registers.
 * Modelled on MT6885 consys_bus_hang_dump_b.
 */
static void consys_bus_hang_dump_b(void)
{
	unsigned int r1, r2, r3, r4, r5, r6, r7;
	char tmp_buf[LOG_TMP_BUF_SZ] = {'\0'};

	if (snprintf(tmp_buf, LOG_TMP_BUF_SZ, "[%x]",
		     CONSYS_REG_READ(CON_REG_HOST_CSR_ADDR +
				     CONN_HOST_CSR_DBG_DUMMY_0)) < 0)
		pr_warn("[%s] sprintf error\n", __func__);

	r1 = CONSYS_REG_READ(CON_REG_HOST_CSR_ADDR + CONN_HOST_CSR_DBG_DUMMY_2);
	r2 = CONSYS_REG_READ(CON_REG_HOST_CSR_ADDR + CONN_HOST_CSR_DBG_DUMMY_3);
	r3 = CONSYS_REG_READ(CON_REG_INFRACFG_BASE_ADDR + INFRA_AP2MD_GALS_CTL);

	/* Check conn_infra off bus clock
	 *   write 0x1 to CON_REG_HOST_CSR_ADDR[0], reset clock detect
	 *   CON_REG_HOST_CSR_ADDR[2]  conn_infra off bus clock
	 *   CON_REG_HOST_CSR_ADDR[1]  osc clock
	 */
	CONSYS_SET_BIT(CON_REG_HOST_CSR_ADDR, 0x1);
	udelay(200);
	r4 = CONSYS_REG_READ(CON_REG_HOST_CSR_ADDR);

	r5 = CONSYS_REG_READ(CON_REG_HOST_CSR_ADDR +
			     CONN_HOST_CSR_TOP_CONN_SLP_PROT_CTRL);
	r6 = CONSYS_REG_READ(CON_REG_HOST_CSR_ADDR + CONN_HOST_CSR_DBG_DUMMY_4);
	r7 = CONSYS_REG_READ(CON_REG_HOST_CSR_ADDR +
			     CONN_HOST_CSR_TOP_BUS_TIMEOUT_IRQ);

	pr_info("[CONN_BUS_B] infra_off %s [%x][%x] [%x][%x][%x] [%x] [%x]",
		tmp_buf, r1, r2, r3, r4, r5, r6, r7);
}

/*******************************************************************************
*                       R E G I S T E R   O P E R A T I O N S
********************************************************************************
*/

/*
 * MT6873: initialize register base addresses from DTS.
 * Matches MT6885 pattern exactly — loop from 0 to CONSYS_BASE_ADDR_MAX,
 * calling of_iomap for each slot.
 */
static int consys_reg_init(struct platform_device *pdev)
{
	int ret = -1;
	struct device_node *node = NULL;
	struct consys_reg_base_addr *base_addr = NULL;
	struct resource res;
	int flag, i = 0;

	node = pdev->dev.of_node;
	pr_info("[%s] node=[%p]\n", __func__, node);
	if (node) {
		for (i = 0; i < CONSYS_BASE_ADDR_MAX; i++) {
			base_addr = &conn_reg.reg_base_addr[i];

			ret = of_address_to_resource(node, i, &res);
			if (ret) {
				pr_err("Get Reg Index(%d-%s) failed",
				       i, consys_base_addr_index_to_str[i]);
				continue;
			}

			base_addr->phy_addr = res.start;
			base_addr->vir_addr =
				(unsigned long) of_iomap(node, i);
			of_get_address(node, i, &(base_addr->size), &flag);

			pr_info("Get Index(%d-%s) phy(0x%zx) baseAddr=(0x%zx) size=(0x%zx)",
				i, consys_base_addr_index_to_str[i],
				base_addr->phy_addr,
				base_addr->vir_addr,
				base_addr->size);
		}

	} else {
		pr_err("[%s] can't find CONSYS compatible node\n", __func__);
		return ret;
	}
	return 0;
}

static int consys_reg_deinit(void)
{
	int i = 0;

	for (i = 0; i < CONSYS_BASE_ADDR_MAX; i++) {
		if (conn_reg.reg_base_addr[i].vir_addr) {
			pr_info("[%d] Unmap %s (0x%zx)",
				i, consys_base_addr_index_to_str[i],
				conn_reg.reg_base_addr[i].vir_addr);
			iounmap((void __iomem *)conn_reg.reg_base_addr[i].vir_addr);
			conn_reg.reg_base_addr[i].vir_addr = 0;
		}
	}

	return 0;
}

/*
 * MT6873: check if registers are readable.
 * Ported from mt6873.c:2079.
 * Writes CONSYS_CLOCK_CHECK_VALUE (0x30000) to CON_REG_HOST_CSR_ADDR + 0x160,
 * reads back and checks HCLK and OSCCLK bits.
 * Returns 1 if readable, 0 if not.
 *
 * Note: MT6873 uses a simpler check than MT6885 (single write/read vs retry loop).
 */
static int consys_check_reg_readable(void)
{
	int can_read = 0;
	unsigned int value = 0;

	if (CON_REG_INFRA_CFG_ADDR == 0 || CON_REG_HOST_CSR_ADDR == 0)
		return 0;

	/* MT6873: write clock check value and read back */
	CONSYS_REG_WRITE(CON_REG_HOST_CSR_ADDR + CONN_HOST_CSR_CLK_CHECK_OFFSET,
			 CONSYS_CLOCK_CHECK_VALUE);
	udelay(200);
	value = CONSYS_REG_READ(CON_REG_HOST_CSR_ADDR +
				CONN_HOST_CSR_CLK_CHECK_OFFSET);
	if ((value & CONSYS_HCLK_CHECK_BIT) &&
	    (value & CONSYS_OSCCLK_CHECK_BIT))
		can_read = 1;

	if (!can_read)
		pr_err("connsys clock check fail 0x18060160(0x%x)\n", value);

	return can_read;
}

/*
 * MT6873: check if the given physical address falls within any mapped range.
 * Returns 1 if yes, 0 otherwise.
 */
static int consys_is_consys_reg(unsigned int addr)
{
	int i;
	struct consys_reg_base_addr *base;

	for (i = 0; i < CONSYS_BASE_ADDR_MAX; i++) {
		base = &conn_reg.reg_base_addr[i];
		if (base->phy_addr == 0)
			continue;
		if (addr >= base->phy_addr &&
		    addr < base->phy_addr + base->size)
			return 1;
	}
	return 0;
}

/*
 * MT6873: check if the bus is hung.
 * Checks infracfg sleep protect status and bus timeout IRQ.
 * Uses MT6873 offsets from mt6873.h for AHB/AXI protection.
 * Ported from MT6885 consys_is_bus_hang, using MT6873 offsets.
 */
static int consys_is_bus_hang(void)
{
	int r;

	/* Dump SPM register state first */
	consys_bus_hang_dump_a();

	/* 1. Check ap2conn gals sleep protect status
	 *   MT6873: AHB RX protection — CON_REG_INFRACFG_AO_ADDR + 0x258 [10]
	 *   MT6873: AXI RX protection — CON_REG_INFRACFG_AO_ADDR + 0x228 [14]
	 */
	r = CONSYS_REG_READ_BIT(CON_REG_INFRACFG_AO_ADDR +
				INFRA_TOPAXI_PROTECTEN2_STA1_OFFSET,
				MT6873_AHB_RX_PROT_MASK);
	if (r != 0)
		return CONNINFRA_AP2CONN_RX_SLP_PROT_ERR;

	r = CONSYS_REG_READ_BIT(CON_REG_INFRACFG_AO_ADDR +
				INFRA_TOPAXI_PROTECTEN_STA1_OFFSET,
				MT6873_AXI_RX_PROT_MASK);
	if (r != 0)
		return CONNINFRA_AP2CONN_TX_SLP_PROT_ERR;

	/* 2. Check conn_infra_on clock (GALS CTL bit 0) */
	r = CONSYS_REG_READ_BIT(CON_REG_INFRACFG_BASE_ADDR +
				INFRA_AP2MD_GALS_CTL, 0x1);
	if (r != 1)
		return CONNINFRA_AP2CONN_CLK_ERR;

	consys_bus_hang_dump_b();

	/* 4. Check conn_infra off domain bus hang irq status
	 *   0x1806_02d4[0] should be 1'b1; if not, bus may be hung
	 */
	r = CONSYS_REG_READ(CON_REG_HOST_CSR_ADDR +
			    CONN_HOST_CSR_TOP_BUS_TIMEOUT_IRQ);

	if ((r & 0x1) != 0x1) {
		pr_err("conninfra off bus might hang cirq=[0x%08x]", r);
		consys_bus_hang_dump_c();
		return CONNINFRA_INFRA_BUS_HANG_IRQ;
	}
	consys_bus_hang_dump_c();

	return 0;
}

/*
 * MT6873: dump key bus status registers.
 * Modelled on MT6885 consys_dump_bus_status.
 */
static int consys_dump_bus_status(void)
{
	consys_bus_hang_dump_c();
	return 0;
}

/*
 * MT6873: dump conninfra internal status.
 * Ports relevant register dumps from mt6873.c:2302 region.
 * Modelled on MT6885 consys_dump_conninfra_status.
 */
static int consys_dump_conninfra_status(void)
{
	consys_bus_hang_dump_a();
	consys_bus_hang_dump_b();
	return 0;
}

/*
 * MT6873: dump CPU PC/GPR debug registers.
 * Loops `times` iterations, sleeping `interval_us` between reads.
 * Ported from MT6885 consys_dump_cpupcr.
 */
static int consys_dump_cpupcr(enum conn_dump_cpupcr_type type, int times,
			      unsigned long interval_us)
{
	int i;

	for (i = 0; i < times; i++) {
		pr_info("%s: wm pc=0x%x, wm lp=0x%x, bt pc=0x%x",
			__func__,
			CONSYS_REG_READ(CON_REG_HOST_CSR_ADDR +
					CONN_HOST_CSR_WM_MCU_PC_DBG),
			CONSYS_REG_READ(CON_REG_HOST_CSR_ADDR +
					CONN_HOST_CSR_WM_MCU_GPR_DBG),
			CONSYS_REG_READ(CON_REG_HOST_CSR_ADDR +
					CONN_HOST_CSR_BGF_MCU_PC_DBG));
		if (interval_us > 1000)
			usleep_range(interval_us - 100, interval_us + 100);
		else
			udelay(interval_us);
	}

	return 0;
}

/*
 * MT6873: checks whether addr is in host CSR range.
 * MT6873 host CSR base: 0x18060000, size: 0x1000.
 * Returns 1 if in range, 0 otherwise.
 */
static int consys_is_host_csr(unsigned long addr)
{
	if (addr >= MT6873_HOST_CSR_PHY_BASE &&
	    addr < MT6873_HOST_CSR_PHY_BASE + MT6873_HOST_CSR_SIZE)
		return 1;

	/* Also check the mapped virtual address range if available */
	if (conn_reg.reg_base_addr[CONN_HOST_CSR_TOP_BASE_INDEX].phy_addr != 0) {
		struct consys_reg_base_addr *host_csr_addr =
			&conn_reg.reg_base_addr[CONN_HOST_CSR_TOP_BASE_INDEX];

		if (addr >= host_csr_addr->phy_addr &&
		    addr < host_csr_addr->phy_addr + host_csr_addr->size)
			return 1;
	}

	return 0;
}
