// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2020 MediaTek Inc.
 *
 * mt6873_wmt_shim_wlan.c — WMT-API shims for wlan_drv_gen4m
 *
 * wlan_drv_gen4m.ko was built against the legacy wmt_drv.ko ABI.  On MT6873
 * that module is replaced by conninfra.ko, which exposes a different API.
 * These thin shims re-export the legacy symbol names so the binary wlan
 * driver resolves them from conninfra instead of wmt_drv.
 *
 * Symbols shimmed here (all confirmed undefined in the wlan binary):
 *   mtk_wcn_wmt_msgcb_reg / _unreg
 *   mtk_wcn_wmt_assert_timeout
 *   mtk_wcn_wmt_do_reset_only
 *   mtk_wcn_wmt_wlan_reg / _unreg
 *   mtk_wcn_wmt_mpu_lock_aquire / _release   (note: "aquire" typo preserved)
 *   mtk_wcn_consys_hw_wifi_paldo_ctrl
 *   mtk_wcn_set_connsys_power_off_flag
 *
 * Symbols intentionally NOT shimmed here (belong to wmt_chrdev_wifi.ko):
 *   get_low_latency_mode, register_file_buf_handler,
 *   register_set_p2p_mode_handler, update_driver_loaded_status,
 *   wifi_fwlog_event_func_register, wifi_reset_end, wifi_reset_start
 */

#define pr_fmt(fmt) KBUILD_MODNAME "@(%s:%d) " fmt, __func__, __LINE__

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>

#include "conninfra.h"
#include "osal_typedef.h"
#include "wmt_exp.h"

/* -----------------------------------------------------------------------
 * Internal state
 * -----------------------------------------------------------------------*/

/*
 * Callbacks registered by wlan_drv_gen4m via mtk_wcn_wmt_wlan_reg().
 * Stored so that conninfra can invoke probe/remove on power-on/off.
 */
static P_MTK_WCN_WMT_WLAN_CB_INFO g_wlan_cb;
static DEFINE_MUTEX(g_wlan_cb_lock);

/*
 * Per-subsystem reset-event callback registered via mtk_wcn_wmt_msgcb_reg().
 * wlan uses WMTDRV_TYPE_WIFI (index 3); we only need one slot.
 */
static PF_WMT_CB g_wmt_msgcb_wifi;

/*
 * Power-off gate flag set by mtk_wcn_set_connsys_power_off_flag().
 * Stored locally; conninfra has no direct equivalent for this flag —
 * the wlan driver uses it to suppress power-on requests during suspend.
 */
static MTK_WCN_BOOL g_connsys_power_off_flag;

/*
 * MPU mutex.
 * The original wmt_drv serialised EMI MPU window updates with a mutex.
 * conninfra has no direct equivalent on MT6873; provide the same guarantee
 * with a local mutex so the critical section in gl_init.c is still protected.
 * TODO: wire to conninfra EMI semaphore if one becomes available.
 */
static DEFINE_MUTEX(g_mpu_lock);

/* -----------------------------------------------------------------------
 * mtk_wcn_wmt_msgcb_reg / _unreg
 *
 * The wlan driver registers a callback to be notified of whole-chip reset
 * events (WMTMSG_TYPE_RESET).  On conninfra this is handled through
 * conninfra_sub_drv_ops_register(), but the binary expects the old ABI.
 * Store the callback pointer; it is invoked by the conninfra reset path
 * via the sub_drv_ops rst_cb hooks registered elsewhere in conninfra.
 *
 * Return: 0 on success (matches legacy wmt_drv behaviour).
 * -----------------------------------------------------------------------*/
INT32 mtk_wcn_wmt_msgcb_reg(ENUM_WMTDRV_TYPE_T eType, PF_WMT_CB pCb)
{
	if (eType != WMTDRV_TYPE_WIFI) {
		pr_warn("msgcb_reg: unexpected type %d (only WIFI supported)\n",
			eType);
		return -EINVAL;
	}
	g_wmt_msgcb_wifi = pCb;
	pr_info("wmt msgcb registered for WIFI\n");
	return 0;
}
EXPORT_SYMBOL(mtk_wcn_wmt_msgcb_reg);

INT32 mtk_wcn_wmt_msgcb_unreg(ENUM_WMTDRV_TYPE_T eType)
{
	if (eType != WMTDRV_TYPE_WIFI)
		return -EINVAL;
	g_wmt_msgcb_wifi = NULL;
	pr_info("wmt msgcb unregistered for WIFI\n");
	return 0;
}
EXPORT_SYMBOL(mtk_wcn_wmt_msgcb_unreg);

/* -----------------------------------------------------------------------
 * mtk_wcn_wmt_assert_timeout
 *
 * Trigger a firmware assert with a coredump timer.  Maps to
 * conninfra_trigger_whole_chip_rst(CONNDRV_TYPE_WIFI, ...).
 * The timeout_ms argument has no direct conninfra equivalent; log it and
 * proceed with the reset (conninfra manages its own coredump timeout).
 *
 * Return: MTK_WCN_BOOL — TRUE on success, FALSE on error.
 * -----------------------------------------------------------------------*/
MTK_WCN_BOOL mtk_wcn_wmt_assert_timeout(ENUM_WMTDRV_TYPE_T type,
					 UINT32 reason, INT32 timeout_ms)
{
	int ret;

	pr_info("assert_timeout: type=%d reason=0x%x timeout_ms=%d\n",
		type, reason, timeout_ms);

	/* conninfra_trigger_whole_chip_rst returns 0=triggered, 1=ongoing, <0=error */
	ret = conninfra_trigger_whole_chip_rst(CONNDRV_TYPE_WIFI,
					       "wlan assert_timeout");
	return (ret >= 0) ? MTK_WCN_BOOL_TRUE : MTK_WCN_BOOL_FALSE;
}
EXPORT_SYMBOL(mtk_wcn_wmt_assert_timeout);

/* -----------------------------------------------------------------------
 * mtk_wcn_wmt_do_reset_only
 *
 * Reset without full re-init.  conninfra_trigger_whole_chip_rst() handles
 * the reset sequence; conninfra itself decides the depth of re-init.
 *
 * Return: MTK_WCN_BOOL
 * -----------------------------------------------------------------------*/
MTK_WCN_BOOL mtk_wcn_wmt_do_reset_only(ENUM_WMTDRV_TYPE_T type)
{
	int ret;

	pr_info("do_reset_only: type=%d\n", type);
	ret = conninfra_trigger_whole_chip_rst(CONNDRV_TYPE_WIFI,
					       "wlan do_reset_only");
	return (ret >= 0) ? MTK_WCN_BOOL_TRUE : MTK_WCN_BOOL_FALSE;
}
EXPORT_SYMBOL(mtk_wcn_wmt_do_reset_only);

/* -----------------------------------------------------------------------
 * mtk_wcn_wmt_wlan_reg / _unreg
 *
 * wlan_drv_gen4m calls wlan_reg() at AXI probe time to hand its
 * probe/remove callbacks to the WMT layer (axi.c:~787).  On conninfra
 * the equivalent is conninfra_sub_drv_ops_register(CONNDRV_TYPE_WIFI).
 *
 * We store the full MTK_WCN_WMT_WLAN_CB_INFO pointer and also publish
 * the individual callback pointers as the extern symbols declared in
 * wmt_exp.h so that any internal conninfra code (drv_init) can call them
 * directly.
 *
 * Return: 0 on success, negative on error.
 * -----------------------------------------------------------------------*/

/* Extern symbols declared in wmt_exp.h — wlan consumer may use these */
wmt_wlan_probe_cb              mtk_wcn_wlan_probe;
wmt_wlan_remove_cb             mtk_wcn_wlan_remove;
wmt_wlan_bus_cnt_get_cb        mtk_wcn_wlan_bus_tx_cnt;
wmt_wlan_bus_cnt_clr_cb        mtk_wcn_wlan_bus_tx_cnt_clr;
wmt_wlan_emi_mpu_set_protection_cb mtk_wcn_wlan_emi_mpu_set_protection;
wmt_wlan_is_wifi_drv_own_cb    mtk_wcn_wlan_is_wifi_drv_own;

EXPORT_SYMBOL(mtk_wcn_wlan_probe);
EXPORT_SYMBOL(mtk_wcn_wlan_remove);
EXPORT_SYMBOL(mtk_wcn_wlan_bus_tx_cnt);
EXPORT_SYMBOL(mtk_wcn_wlan_bus_tx_cnt_clr);
EXPORT_SYMBOL(mtk_wcn_wlan_emi_mpu_set_protection);
EXPORT_SYMBOL(mtk_wcn_wlan_is_wifi_drv_own);

INT32 mtk_wcn_wmt_wlan_reg(P_MTK_WCN_WMT_WLAN_CB_INFO pWmtWlanCbInfo)
{
	if (!pWmtWlanCbInfo) {
		pr_err("wmt_wlan_reg: NULL cb info\n");
		return -EINVAL;
	}

	mutex_lock(&g_wlan_cb_lock);
	g_wlan_cb = pWmtWlanCbInfo;

	/* Publish individual callbacks as the legacy extern symbols */
	mtk_wcn_wlan_probe                 = pWmtWlanCbInfo->wlan_probe_cb;
	mtk_wcn_wlan_remove                = pWmtWlanCbInfo->wlan_remove_cb;
	mtk_wcn_wlan_bus_tx_cnt            = pWmtWlanCbInfo->wlan_bus_cnt_get_cb;
	mtk_wcn_wlan_bus_tx_cnt_clr        = pWmtWlanCbInfo->wlan_bus_cnt_clr_cb;
	mtk_wcn_wlan_emi_mpu_set_protection =
		pWmtWlanCbInfo->wlan_emi_mpu_set_protection_cb;
	mtk_wcn_wlan_is_wifi_drv_own       = pWmtWlanCbInfo->wlan_is_wifi_drv_own_cb;

	mutex_unlock(&g_wlan_cb_lock);

	pr_info("wmt_wlan_reg: probe=%ps remove=%ps\n",
		pWmtWlanCbInfo->wlan_probe_cb,
		pWmtWlanCbInfo->wlan_remove_cb);
	return 0;
}
EXPORT_SYMBOL(mtk_wcn_wmt_wlan_reg);

INT32 mtk_wcn_wmt_wlan_unreg(VOID)
{
	mutex_lock(&g_wlan_cb_lock);
	g_wlan_cb                          = NULL;
	mtk_wcn_wlan_probe                 = NULL;
	mtk_wcn_wlan_remove                = NULL;
	mtk_wcn_wlan_bus_tx_cnt            = NULL;
	mtk_wcn_wlan_bus_tx_cnt_clr        = NULL;
	mtk_wcn_wlan_emi_mpu_set_protection = NULL;
	mtk_wcn_wlan_is_wifi_drv_own       = NULL;
	mutex_unlock(&g_wlan_cb_lock);

	pr_info("wmt_wlan_unreg: callbacks cleared\n");
	return 0;
}
EXPORT_SYMBOL(mtk_wcn_wmt_wlan_unreg);

/* -----------------------------------------------------------------------
 * mtk_wcn_wmt_mpu_lock_aquire / _release
 * (note: "aquire" spelling preserved verbatim from the binary ABI)
 *
 * In wmt_drv these serialise EMI MPU window programming.  conninfra on
 * MT6873 has no equivalent exported semaphore for this purpose.
 * A local mutex preserves the mutual-exclusion guarantee.
 * TODO: replace with conninfra EMI semaphore if one is exported in future.
 * -----------------------------------------------------------------------*/
INT32 mtk_wcn_wmt_mpu_lock_aquire(VOID)
{
	mutex_lock(&g_mpu_lock);
	return 0;
}
EXPORT_SYMBOL(mtk_wcn_wmt_mpu_lock_aquire);

INT32 mtk_wcn_wmt_mpu_lock_release(VOID)
{
	mutex_unlock(&g_mpu_lock);
	return 0;
}
EXPORT_SYMBOL(mtk_wcn_wmt_mpu_lock_release);

/* -----------------------------------------------------------------------
 * mtk_wcn_consys_hw_wifi_paldo_ctrl
 *
 * Controls the Wi-Fi PA/LDO (VCN33_1_WIFI + VCN33_2_WIFI) rails.
 * Maps to conninfra_pwr_on/off for the WIFI subsystem, which internally
 * invokes consys_plt_pmic_wifi_power_ctrl() via the pmic_mng layer.
 *
 * enable: 1 = power on, 0 = power off.
 * Return: 0 on success, negative on error.
 * -----------------------------------------------------------------------*/
INT32 mtk_wcn_consys_hw_wifi_paldo_ctrl(UINT32 enable)
{
	int ret;

	pr_info("wifi_paldo_ctrl: enable=%u\n", enable);
	if (enable)
		ret = conninfra_pwr_on(CONNDRV_TYPE_WIFI);
	else
		ret = conninfra_pwr_off(CONNDRV_TYPE_WIFI);

	if (ret)
		pr_err("wifi_paldo_ctrl: conninfra_pwr_%s failed ret=%d\n",
		       enable ? "on" : "off", ret);
	return ret;
}
EXPORT_SYMBOL(mtk_wcn_consys_hw_wifi_paldo_ctrl);

/* -----------------------------------------------------------------------
 * mtk_wcn_set_connsys_power_off_flag
 *
 * Sets a flag used during system suspend to prevent further power-on
 * requests.  conninfra has no direct equivalent; store the value locally
 * for any in-kernel code that may query it via g_pwr_off_flag (wmt_exp.h).
 *
 * The legacy wmt_drv declared g_pwr_off_flag as an exported global;
 * publish that symbol here so wlan can find it.
 * -----------------------------------------------------------------------*/
MTK_WCN_BOOL g_pwr_off_flag;
EXPORT_SYMBOL(g_pwr_off_flag);

MTK_WCN_BOOL mtk_wcn_set_connsys_power_off_flag(MTK_WCN_BOOL value)
{
	MTK_WCN_BOOL old = g_connsys_power_off_flag;

	g_connsys_power_off_flag = value;
	g_pwr_off_flag           = value;
	pr_info("set_connsys_power_off_flag: %d -> %d\n", old, value);
	return old;
}
EXPORT_SYMBOL(mtk_wcn_set_connsys_power_off_flag);
