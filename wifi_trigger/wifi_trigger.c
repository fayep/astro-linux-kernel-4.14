// SPDX-License-Identifier: GPL-2.0
/*
 * wifi_trigger.c - Calls MTK WiFi init functions that are exported but have no module_init
 * due to MTK_WCN_BUILT_IN_DRIVER / CFG_BUILT_IN_DRIVER=1 flags.
 *
 * Load order:
 *   insmod conninfra.ko
 *   insmod wmt_chrdev_wifi.ko
 *   insmod wlan_drv_gen4m.ko
 *   insmod wifi_trigger.ko   <- this calls the two init functions
 */
#include <linux/module.h>
#include <linux/kernel.h>

extern int mtk_wcn_wmt_wifi_init(void);
extern int mtk_wcn_wlan_gen4_init(void);

static int __init wifi_trigger_init(void)
{
	int ret;

	pr_info("[wifi_trigger] calling mtk_wcn_wmt_wifi_init\n");
	ret = mtk_wcn_wmt_wifi_init();
	pr_info("[wifi_trigger] mtk_wcn_wmt_wifi_init ret=%d\n", ret);

	pr_info("[wifi_trigger] calling mtk_wcn_wlan_gen4_init\n");
	ret = mtk_wcn_wlan_gen4_init();
	pr_info("[wifi_trigger] mtk_wcn_wlan_gen4_init ret=%d\n", ret);

	return 0;
}

static void __exit wifi_trigger_exit(void)
{
	pr_info("[wifi_trigger] unloaded\n");
}

module_init(wifi_trigger_init);
module_exit(wifi_trigger_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Trigger MTK WiFi init for CONNAC2X2_SOC3_0 built-in-driver mode");
