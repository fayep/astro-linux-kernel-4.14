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

#ifndef _PLATFORM_MT6873_CONSYS_REG_H_
#define _PLATFORM_MT6873_CONSYS_REG_H_

#include "consys_reg_base.h"
/*******************************************************************************
*                         C O M P I L E R   F L A G S
********************************************************************************
*/

/*******************************************************************************
*                                 M A C R O S
********************************************************************************
*/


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

/* MT6873 register block indices */
enum consys_base_addr_index {
	CONN_INFRA_RGU_BASE_INDEX = 0,   /* ap_rgu_base / TOP_RGU 0x10007000 */
	CONN_INFRA_CFG_BASE_INDEX = 1,   /* mcu_base / CONN_MCU_CONFIG 0x18002000 */
	CONN_HOST_CSR_TOP_BASE_INDEX = 2, /* mcu_conn_hif_on_base 0x18007000 */
	INFRACFG_AO_BASE_INDEX = 3,      /* topckgen_base / conn_on_misc 0x180C1000 */
	TOPRGU_BASE_INDEX = 4,           /* same as ap_rgu_base 0x10007000 */
	SPM_BASE_INDEX = 5,              /* spm_base 0x10006000 */
	INFRACFG_BASE_INDEX = 6,         /* infra_ao_pericfg_base */
	CONN_WT_SLP_CTL_REG_INDEX = 7,
	CONN_AFE_CTL_INDEX = 8,
	CONN_INFRA_SYSRAM_INDEX = 9,
	GPIO_INDEX = 10,                 /* 0x10005000 */
	CONN_RF_SPI_MST_REG_INDEX = 11,
	CONN_SEMAPHORE_INDEX = 12,
	CONN_TOP_THERM_CTL_INDEX = 13,
	IOCFG_RT_INDEX = 14,            /* Base: 0x11EA_0000 */
	MCU_TOP_MISC_ON_BASE_INDEX = 15, /* 0x180C_1000 */

	CONSYS_BASE_ADDR_MAX
};


struct consys_base_addr {
	struct consys_reg_base_addr reg_base_addr[CONSYS_BASE_ADDR_MAX];
};

extern struct consys_base_addr conn_reg;

#define CON_REG_INFRA_RGU_ADDR		conn_reg.reg_base_addr[CONN_INFRA_RGU_BASE_INDEX].vir_addr
#define CON_REG_INFRA_CFG_ADDR		conn_reg.reg_base_addr[CONN_INFRA_CFG_BASE_INDEX].vir_addr
#define CON_REG_HOST_CSR_ADDR		conn_reg.reg_base_addr[CONN_HOST_CSR_TOP_BASE_INDEX].vir_addr
#define CON_REG_INFRACFG_AO_ADDR	conn_reg.reg_base_addr[INFRACFG_AO_BASE_INDEX].vir_addr

#define CON_REG_TOP_RGU_ADDR		conn_reg.reg_base_addr[TOPRGU_BASE_INDEX].vir_addr
#define CON_REG_SPM_BASE_ADDR		conn_reg.reg_base_addr[SPM_BASE_INDEX].vir_addr
#define CON_REG_INFRACFG_BASE_ADDR	conn_reg.reg_base_addr[INFRACFG_BASE_INDEX].vir_addr
#define CON_REG_WT_SPL_CTL_ADDR		conn_reg.reg_base_addr[CONN_WT_SLP_CTL_REG_INDEX].vir_addr

#define CONN_AFE_CTL_BASE_ADDR		conn_reg.reg_base_addr[CONN_AFE_CTL_INDEX].vir_addr
#define CONN_INFRA_SYSRAM_BASE_ADDR	conn_reg.reg_base_addr[CONN_INFRA_SYSRAM_INDEX].vir_addr
#define GPIO_BASE_ADDR			conn_reg.reg_base_addr[GPIO_INDEX].vir_addr
#define CONN_REG_RFSPI_ADDR		conn_reg.reg_base_addr[CONN_RF_SPI_MST_REG_INDEX].vir_addr

#define CONN_REG_SEMAPHORE_ADDR		conn_reg.reg_base_addr[CONN_SEMAPHORE_INDEX].vir_addr
#define CONN_TOP_THERM_CTL_ADDR		conn_reg.reg_base_addr[CONN_TOP_THERM_CTL_INDEX].vir_addr
#define IOCFG_RT_ADDR			conn_reg.reg_base_addr[IOCFG_RT_INDEX].vir_addr
#define MCU_TOP_MISC_ON_BASE_ADDR	conn_reg.reg_base_addr[MCU_TOP_MISC_ON_BASE_INDEX].vir_addr

/*******************************************************************************
*                            P U B L I C   D A T A
********************************************************************************
*/

/*******************************************************************************
*                           P R I V A T E   D A T A
********************************************************************************
*/

/*******************************************************************************
*                  F U N C T I O N   D E C L A R A T I O N S
********************************************************************************
*/


/*******************************************************************************
*                              F U N C T I O N S
********************************************************************************
*/

struct consys_base_addr* get_conn_reg_base_addr(void);

#endif				/* _PLATFORM_MT6873_CONSYS_REG_H_ */
