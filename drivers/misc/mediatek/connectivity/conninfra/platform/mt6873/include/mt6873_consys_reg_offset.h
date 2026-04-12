/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2016 MediaTek Inc.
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

#ifndef _PLATFORM_MT6873_CONSYS_REG_OFFSET_H_
#define _PLATFORM_MT6873_CONSYS_REG_OFFSET_H_


/**********************************************************************/
/* Base: infracfg_ao (INFRACFG_BASE_INDEX) */
/* MT6873: AXI/AHB bus protection offsets from mt6873.h */
/**********************************************************************/
#define INFRA_TOPAXI_PROTECTEN_STA1_OFFSET	0x0228	/* CONSYS_AXI_RX_PROT_STA_OFFSET */
#define INFRA_TOPAXI_PROTECTEN_SET_OFFSET	0x02A4	/* CONSYS_AXI_RX_PROT_EN_OFFSET (PROTECTEN_SET) */
#define INFRA_TOPAXI_PROTECTEN_CLR_OFFSET	0x02A8	/* PROTECTEN_CLR */
#define INFRA_TOPAXI_PROTECTEN2_SET_OFFSET	0x02AC	/* CONSYS_AHB_RX_PROT_EN_OFFSET (PROTECTEN2_SET) */
#define INFRA_TOPAXI_PROTECTEN2_CLR_OFFSET	0x02B0	/* PROTECTEN2_CLR */
#define INFRA_TOPAXI_PROTECTEN2_STA1_OFFSET	0x0258	/* CONSYS_AHB_RX_PROT_STA_OFFSET */

/**********************************************************************/
/* Base: GPIO (0x1000_5000) */
/* MT6873: pinmux offsets from mt6873.h */
/**********************************************************************/
#define GPIO_MODE21	0x0450	/* CONSYS_IF_PINMUX_01_OFFSET */
#define GPIO_MODE22	0x0460	/* CONSYS_IF_PINMUX_02_OFFSET */

/* MT6873 GPIO pinmux masks and values (from mt6873.h) */
#define CONSYS_IF_PINMUX_01_MASK	0x0000FFFF
#define CONSYS_IF_PINMUX_01_VALUE	0x11110000
#define CONSYS_IF_PINMUX_02_MASK	0xF0000000
#define CONSYS_IF_PINMUX_02_VALUE	0x01111111

/**********************************************************************/
/* Base: SPM (0x1000_6000) */
/**********************************************************************/
#define SPM_POWERON_CONFIG_EN		0x0000	/* CONSYS_PWRON_CONFG_EN_OFFSET */
#define SPM_CONN_PWR_CON		0x0304	/* CONSYS_TOP1_PWR_CTRL_OFFSET */
#define SPM_PWR_STATUS			0x016C	/* CONSYS_PWR_CONN_ACK_OFFSET */
#define SPM_PWR_STATUS_2ND		0x0170	/* CONSYS_PWR_CONN_ACK_S_OFFSET */
#define SPM_CON_TOP_OFF_CHECK		0x0178	/* CONSYS_SPM_CON_TOP_OFF_CHECK_OFFSET */
#define SPM_RC_CENTRAL_CFG1		0x0504	/* SPM_RC_CENTRAL_CFG1 */

/* SPM power control bit definitions (from mt6873.h) */
#define CONSYS_PWRON_CONFG_EN_VALUE	(0x0b160001)
#define CONSYS_PWRON_CONFG_DIS_VALUE	(0x0b160000)
#define CONSYS_SPM_PWR_RST_BIT		(0x1 << 0)
#define CONSYS_SPM_PWR_ISO_S_BIT	(0x1 << 1)
#define CONSYS_SPM_PWR_ON_BIT		(0x1 << 2)
#define CONSYS_SPM_PWR_ON_S_BIT		(0x1 << 3)
#define CONSYS_CLK_CTRL_BIT		(0x1 << 4)
#define CONSYS_SRAM_CONN_PD_BIT		(0x1 << 8)
#define CONSYS_SPM_PWR_ON_CLK_BIT	(0x1 << 0)
#define CONSYS_SPM_PWR_ON_CLK_CTRL_KEY	(0x0B16 << 16)
#define CONSYS_PWR_ON_ACK_BIT		(0x1 << 1)
#define CONSYS_PWR_ON_ACK_S_BIT		(0x1 << 1)
#define CONSYS_SPM_CON_TOP_OFF_CHECK_BIT	(0x1 << 1)
#define SPM_RC_CENTRAL_CFG1_BIT		(0x1)

/**********************************************************************/
/* Base: TOP RGU (0x1000_7000) */
/**********************************************************************/
#define TOP_RGU_WDT_SWSYSRST		0x0018	/* CONSYS_CPU_SW_RST_OFFSET */

/* MT6873 WDT reset bit definitions (from mt6873.h) */
#define CONSYS_CPU_SW_RST_BIT		(0x1 << 12)
#define CONSYS_CPU_SW_RST_CTRL_KEY	(0x88 << 24)
#define CONSYS_WD_SYS_RST_CTRL_KEY	(0x88 << 24)
#define CONSYS_WD_SYS_RST_BIT		(0x1 << 9)

/**********************************************************************/
/* Base: IOCFG_RT (0x11EA_0000) */
/* MT6873: driving offsets and masks from mt6873.h */
/**********************************************************************/
#define IOCFG_RT_DRV_CFG0	0x0000	/* CONSYS_IF_PINMUX_DRIVING_OFFSET_1 */
#define IOCFG_RT_DRV_CFG1	0x0010	/* CONSYS_IF_PINMUX_DRIVING_OFFSET_2 */

/* MT6873 IOCFG_RT driving masks and values (from mt6873.h) */
#define CONSYS_IF_PINMUX_DRIVING_MASK_1		0xC0000FFF
#define CONSYS_IF_PINMUX_DRIVING_VALUE_1	0x01209000
#define CONSYS_IF_PINMUX_DRIVING_MASK_2		0xFFFF8000
#define CONSYS_IF_PINMUX_DRIVING_VALUE_2	0x0

/**********************************************************************/
/* Base: CONN_MCU_CONFIG (0x1800_2000) -- CONN_INFRA_CFG_BASE_INDEX */
/**********************************************************************/
#define CONN_INFRA_CFG_ADIE_CTL			0x0900	/* A-die top clock enable control */
#define CONN_HW_VER_OFFSET		0x0000	/* CONSYS_HW_ID_OFFSET */
#define CONN_IP_VER_OFFSET		0x0010	/* CONSYS_IP_VER_OFFSET */
#define CONN_EMI_BT_ENTRY_OFFSET	0x0504	/* CONSYS_EMI_BT_ENTRY_OFFSET */
#define CONN_EMI_WIFI_ENTRY_OFFSET	0x0508	/* CONSYS_EMI_WIFI_ENTRY_OFFSET */

/* MT6873 chip ID constants (from mt6873.h) */
#define CONSYS_IP_VER_ID		0x10070000
#define PLATFORM_SOC_CHIP		0x6873

/**********************************************************************/
/* Base: conn_hif_on (0x1800_7000) -- CONN_HOST_CSR_TOP_BASE_INDEX */
/**********************************************************************/
#define CONN_HIF_ON_CPUPCR_OFFSET	0x0104	/* CONSYS_CPUPCR_OFFSET */

/**********************************************************************/
/* Base: conn_on_misc / topckgen (0x180C_1000) -- INFRACFG_AO_BASE_INDEX */
/* MT6873 KEY DIFFERENCE: EMI remapping registers are here, not in hif_on */
/**********************************************************************/
/* MT6873: EMI remapping offset 0x0380 (NOT 0x01C4 as in MT6885) */
#define CONN2AP_REMAP_MCU_EMI_BASE_ADDR_OFFSET		0x0380	/* CONSYS_EMI_MAPPING_OFFSET */
#define CONN2AP_REMAP_PERI_BASE_ADDR_OFFSET		0x0388	/* CONSYS_EMI_PERI_MAPPING_OFFSET */
#define CONN2AP_REMAP_MD_SHARE_EMI_BASE_ADDR_OFFSET	0x039C	/* CONSYS_EMI_AP_MD_OFFSET */

/**********************************************************************/
/* AXI bus protection masks (from mt6873.h) */
/**********************************************************************/
#define CONSYS_AHB_RX_PROT_MASK		(0x1 << 10)
#define CONSYS_AXI_RX_PROT_MASK	(0x1 << 14)
#define CONSYS_AXI_TX_PROT_MASK	(0x1 << 18)
#define CONSYS_AHB_TX_PROT_MASK	(0x1 << 13)

/**********************************************************************/
/* Base: CONN_TOP_THERM_CTL (0x1800_2000, same index as CONN_INFRA_CFG) */
/**********************************************************************/
#define CONN_TOP_THERM_CTL_THERMCR1		0x0004

/**********************************************************************/
/* conn_infra_sysram offsets */
/**********************************************************************/
#define CONN_INFRA_SYSRAM_SW_CR_A_DIE_TOP_CK_EN_CTRL	0x2830
#define CONN_INFRA_SYSRAM_SW_CR_RADIO_STATUS		0x2834


#endif				/* _PLATFORM_MT6873_CONSYS_REG_OFFSET_H_ */
