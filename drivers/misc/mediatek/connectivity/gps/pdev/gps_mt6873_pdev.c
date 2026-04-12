// SPDX-License-Identifier: GPL-2.0
/*
 * GPS platform device registration for MT6873 (Dimensity 820).
 *
 * The open-source gps_drv matches against a DTS node with
 * compatible = "mediatek,mt6873-gps".  On Android the DTB does not
 * include that node, so probe() is never called.  This helper module
 * registers an equivalent platform_device at load time so that
 * gps_drv's probe() fires even on the stock Android DTB.
 *
 * Load order:  insmod gps_mt6873_pdev.ko  THEN  insmod gps_drv.ko
 * Unload order: rmmod gps_drv  THEN  rmmod gps_mt6873_pdev
 *
 * Register map (ConnAC 2.0 — same physical addresses as MT6885):
 *   conn_infra_base : 0x18000000 (1 MB)  CONN_INFRA_RGU / CONN_INFRA_CFG
 *   conn_gps_base   : 0x18C00000 (1 MB)  BGF_GPS hardware block
 *   status_dummy_cr : 0x10003304 (4 B)   INFRA_AO pericfg offset 0x304
 *   tia_gps         : 0x1001C018 (12 B)  devapc_ao_mm offset 0x18
 *
 * IRQs are omitted intentionally: gps_dl probe() handles missing IRQs
 * gracefully (logs errors, continues).  Add correct SPI virqs here
 * once confirmed from /proc/interrupts on a running kernel with a GPS
 * DTS node.
 */

#include <linux/module.h>
#include <linux/platform_device.h>

static struct resource gps_mt6873_resources[] = {
	{
		.name  = "conn_infra_base",
		.start = 0x18000000,
		.end   = 0x180FFFFF,
		.flags = IORESOURCE_MEM,
	},
	{
		.name  = "conn_gps_base",
		.start = 0x18C00000,
		.end   = 0x18CFFFFF,
		.flags = IORESOURCE_MEM,
	},
	{
		.name  = "status_dummy_cr",
		.start = 0x10003304,
		.end   = 0x10003307,
		.flags = IORESOURCE_MEM,
	},
	{
		.name  = "tia_gps",
		.start = 0x1001C018,
		.end   = 0x1001C023,
		.flags = IORESOURCE_MEM,
	},
};

static struct platform_device gps_mt6873_pdev = {
	.name          = "gps",   /* matches .driver.name = "gps" in gps_dl_dev_drv */
	.id            = -1,
	.resource      = gps_mt6873_resources,
	.num_resources = ARRAY_SIZE(gps_mt6873_resources),
};

static int __init gps_mt6873_pdev_init(void)
{
	int ret;

	ret = platform_device_register(&gps_mt6873_pdev);
	if (ret)
		pr_err("gps_mt6873_pdev: platform_device_register failed (%d)\n",
		       ret);
	else
		pr_info("gps_mt6873_pdev: registered GPS platform device\n");
	return ret;
}

static void __exit gps_mt6873_pdev_exit(void)
{
	platform_device_unregister(&gps_mt6873_pdev);
	pr_info("gps_mt6873_pdev: unregistered GPS platform device\n");
}

module_init(gps_mt6873_pdev_init);
module_exit(gps_mt6873_pdev_exit);

MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("GPS platform device stub for MT6873 (no-DTB testing)");
MODULE_AUTHOR("Astro Kernel Project");
