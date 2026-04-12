// SPDX-License-Identifier: GPL-2.0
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

#define pr_fmt(fmt) KBUILD_MODNAME "@(%s:%d) " fmt, __func__, __LINE__

#include <linux/memblock.h>
#include <linux/platform_device.h>
#ifdef CONFIG_MTK_EMI
#include <mt_emi_api.h>
#endif
#include <linux/of_reserved_mem.h>

#include <memory/mediatek/emi.h>
#include "mt6873_emi.h"
#include "mt6873.h"
#include "mt6873_consys_reg.h"
#include "mt6873_consys_reg_offset.h"
#include "consys_hw.h"
#include "consys_reg_util.h"
#include "mt6873_pos.h"

/* For MCIF */
#include <mtk_ccci_common.h>

/*******************************************************************************
*                         C O M P I L E R   F L A G S
********************************************************************************
*/

/*******************************************************************************
*                                 M A C R O S
********************************************************************************
*/
#define	REGION_CONN	27

#define	DOMAIN_AP	0
#define	DOMAIN_CONN	2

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
/*******************************************************************************
*                            P U B L I C   D A T A
********************************************************************************
*/

extern unsigned long long gConEmiSize;
extern phys_addr_t gConEmiPhyBase;

struct consys_platform_emi_ops g_consys_platform_emi_ops = {
	.consys_ic_emi_mpu_set_region_protection = consys_emi_mpu_set_region_protection,
	.consys_ic_emi_set_remapping_reg = consys_emi_set_remapping_reg,
	.consys_ic_emi_get_md_shared_emi = consys_emi_get_md_shared_emi,
};

/*******************************************************************************
*                           P R I V A T E   D A T A
********************************************************************************
*/

/*******************************************************************************
*                              F U N C T I O N S
********************************************************************************
*/

struct consys_platform_emi_ops* get_consys_platform_emi_ops(void)
{
	return &g_consys_platform_emi_ops;
}

int consys_emi_mpu_set_region_protection(void)
{
	/* MT6873: identical to MT6885 (same region=27, domain AP=0 CONN=2) */
	struct emimpu_region_t region;
	unsigned long long start = gConEmiPhyBase;
	unsigned long long end = gConEmiPhyBase + gConEmiSize - 1;

	mtk_emimpu_init_region(&region, REGION_CONN);
	mtk_emimpu_set_addr(&region, start, end);
	mtk_emimpu_set_apc(&region, DOMAIN_AP, MTK_EMIMPU_NO_PROTECTION);
	mtk_emimpu_set_apc(&region, DOMAIN_CONN, MTK_EMIMPU_NO_PROTECTION);
	mtk_emimpu_set_protection(&region);
	mtk_emimpu_free_region(&region);

	pr_info("setting MPU for EMI share memory\n");
	return 0;
}

/* MT6873: remapping uses CON_REG_INFRACFG_AO_ADDR (topckgen/conn_on_misc 0x180C1000)
 * with offsets 0x380/0x388/0x039C, NOT CON_REG_HOST_CSR_ADDR + 0x01C4 as in MT6885.
 */
unsigned int consys_emi_set_remapping_reg(phys_addr_t con_emi_base_addr,
					  phys_addr_t md_shared_emi_base)
{
	/* For MCIF direct path */
	phys_addr_t mdPhy = 0;
	int ret = 0;

	/* EMI Registers remapping */
	/* MT6873: offset 0x0380 via INFRACFG_AO (topckgen_base) */
	CONSYS_REG_WRITE_OFFSET_RANGE(
		CON_REG_INFRACFG_AO_ADDR + CONN2AP_REMAP_MCU_EMI_BASE_ADDR_OFFSET,
		con_emi_base_addr, 0, 16, 20);
	pr_info("CONSYS_EMI_MAPPING dump in restore cb(0x%08x)\n",
		CONSYS_REG_READ(CON_REG_INFRACFG_AO_ADDR +
				CONN2AP_REMAP_MCU_EMI_BASE_ADDR_OFFSET));

	/* Perisys Configuration Registers remapping */
	/* MT6873: offset 0x0388 */
	CONSYS_REG_WRITE_OFFSET_RANGE(
		CON_REG_INFRACFG_AO_ADDR + CONN2AP_REMAP_PERI_BASE_ADDR_OFFSET,
		0x10003000, 0, 16, 20);
	pr_info("PERISYS_MAPPING dump in restore cb(0x%08x)\n",
		CONSYS_REG_READ(CON_REG_INFRACFG_AO_ADDR +
				CONN2AP_REMAP_PERI_BASE_ADDR_OFFSET));

	/* Modem Configuration Registers remapping */
	/* MT6873: offset 0x039C */
#ifdef CONFIG_MTK_ECCCI_DRIVER
	mdPhy = get_smem_phy_start_addr(MD_SYS1, SMEM_USER_RAW_MD_CONSYS, &ret);
#else
	pr_info("[%s] ECCCI Driver is not supported.\n", __func__);
#endif
	if (ret == 0)
		pr_info("MD direct path is not supported\n");
	else {
		CONSYS_REG_WRITE_OFFSET_RANGE(
			CON_REG_INFRACFG_AO_ADDR + CONN2AP_REMAP_MD_SHARE_EMI_BASE_ADDR_OFFSET,
			mdPhy, 0, 16, 20);
		pr_info("MD_MAPPING dump in restore cb(0x%08x)\n",
			CONSYS_REG_READ(CON_REG_INFRACFG_AO_ADDR +
					CONN2AP_REMAP_MD_SHARE_EMI_BASE_ADDR_OFFSET));
	}

	return 0;
}

/* MT6873: identical to MT6885 */
void consys_emi_get_md_shared_emi(phys_addr_t* base, unsigned int* size)
{
	phys_addr_t mdPhy = 0;
	int ret = 0;

#ifdef CONFIG_MTK_ECCCI_DRIVER
	mdPhy = get_smem_phy_start_addr(MD_SYS1, SMEM_USER_RAW_MD_CONSYS, &ret);
#else
	pr_info("[%s] ECCCI Driver is not supported.\n", __func__);
#endif
	if (ret && mdPhy) {
		pr_info("MCIF base=0x%llx size=0x%x", mdPhy, ret);
		if (base)
			*base = mdPhy;
		if (size)
			*size = ret;
	} else {
		pr_info("MCIF is not supported");
		if (base)
			*base = 0;
		if (size)
			*size = 0;
	}
}
