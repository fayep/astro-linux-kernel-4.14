// SPDX-License-Identifier: GPL-2.0
/*
 * scalpel_wifi.c — Scalpel helper: MT6873 gen4m AXI WiFi init commands
 *
 * Reimplements each sub-step of mtk_axi_probe() as an individually-testable
 * Scalpel command. Does NOT link axi.c — uses the same kernel APIs from
 * first principles. When all commands pass, the sequence IS the driver.
 *
 * Source of truth: gen4m/os/linux/hif/axi/axi.c
 *
 * Gap responses from coordinator:
 *   Gap 1: SCALPEL_HANDLE_IOMEM alias added to scalpel.h — OK
 *   Gap 2: undo_sym in cmd table causes auto-push; fn must NOT also call
 *           scalpel_push_undo_call — fixed by removing explicit pushes
 *   Gap 3: scalpel_find_dev_handle() available — used instead of raw lookup
 *   Gap 4: REPL is synchronous process context — wlan_pwr_on sleeps OK
 *   Gap 5: Undo stack is global LIFO — multi-step commands work correctly
 *   Gap 6: rMsduBuf (HIF_TX_PREALLOC_DATA_BUFFER) omitted intentionally
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_reserved_mem.h>
#include <linux/io.h>
#include <linux/dma-mapping.h>
#include <linux/slab.h>
#include <linux/device.h>
#include <linux/bug.h>

#include "scalpel.h"
#include "conninfra.h"
#include "wifi_pwr_on.h"

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Scalpel WiFi init commands for MT6873 AXI HIF");

/* -------------------------------------------------------------------------
 * Constants mirrored from axi.c / hif_pdma.h
 * ---------------------------------------------------------------------- */

#define WLAN_COMPAT_STR          "mediatek,wifi"
#define WLAN_DEVICE_NAME         "18000000.wifi"

/* Ring / buffer sizes — non-CONNAC2X 512-entry path (hif_pdma.h) */
#define SW_NUM_OF_TX_RING        4
#define SW_NUM_OF_RX_RING        2
#define SW_TX_RING_SIZE          512
#define SW_RX_RING0_SIZE         512
#define SW_RX_RING1_SIZE         16
#define SW_TXD_SIZE              16   /* sizeof(HIF_TX_DESC_T) */
#define SW_RXD_SIZE              16   /* sizeof(HIF_RX_DESC_T) */
#define SW_CFG_RX_MAX_PKT_SIZE   2352 /* 28 + 2312 + 12 */
#define SW_RX_BUFFER_AGGRESIZE   3840
#define SW_AXI_TX_CMD_BUFF_SIZE  4096

#define WIFI_RSRV_MEM_MAX_SLABS  32

/* -------------------------------------------------------------------------
 * Module-level state
 * ---------------------------------------------------------------------- */

static void __iomem *g_csr_base;
static phys_addr_t   g_csr_phys;
static u32           g_csr_size;
static int           g_csr_handle_idx = -1;

struct sw_hif_mem {
	phys_addr_t pa;
	void       *va;
};

struct sw_rsrv_slab {
	void       *vir_base;
	phys_addr_t phy_base;
	size_t      size;
};

static struct sw_rsrv_slab g_rsrv_slabs[WIFI_RSRV_MEM_MAX_SLABS];
static void        *g_rsrv_base_va;
static phys_addr_t  g_rsrv_base_pa;
static u64          g_rsrv_total_size;
static u32          g_rsrv_offset;

static struct sw_hif_mem g_tx_desc[SW_NUM_OF_TX_RING];
static struct sw_hif_mem g_rx_desc[SW_NUM_OF_RX_RING];
static struct sw_hif_mem g_tx_cmd_buf[SW_TX_RING_SIZE];
static struct sw_hif_mem g_rx_data_buf[SW_RX_RING0_SIZE];
static struct sw_hif_mem g_rx_event_buf[SW_RX_RING1_SIZE];

static bool g_hif_mem_allocated;
static bool g_conninfra_registered;
static bool g_wlan_registered;

/* -------------------------------------------------------------------------
 * Helpers
 * ---------------------------------------------------------------------- */

static struct device *sw_get_wifi_dev(void)
{
	int hidx = scalpel_find_dev_handle(WLAN_DEVICE_NAME);
	if (hidx >= 0) {
		struct scalpel_handle *h = scalpel_get_handle(hidx);
		if (h && h->type == H_DEV)
			return (struct device *)h->va;
	}
	/* Fallback: find directly — but do NOT store; let the script track it */
	return bus_find_device_by_name(&platform_bus_type, NULL, WLAN_DEVICE_NAME);
}

static bool sw_rsrv_sub_alloc(size_t size, struct sw_hif_mem *mem)
{
	/* 8-byte align */
	size = ALIGN(size, 8);
	if (g_rsrv_offset + size > g_rsrv_total_size)
		return false;
	mem->pa = g_rsrv_base_pa + g_rsrv_offset;
	mem->va = (u8 *)g_rsrv_base_va + g_rsrv_offset;
	g_rsrv_offset += (u32)size;
	return true;
}

/* -------------------------------------------------------------------------
 * No-op conninfra callbacks
 * ---------------------------------------------------------------------- */

static int noop_pre_rst(enum consys_drv_type d, char *r) { return 0; }
static int noop_post_rst(void)                            { return 0; }
static int noop_pwr_on_cb(void)                           { return 0; }
static int noop_do_cal_cb(void)                           { return 0; }
static int noop_thermal_qry(void)                         { return 0; }

static struct sub_drv_ops_cb g_conninfra_cbs = {
	.rst_cb     = { .pre_whole_chip_rst  = noop_pre_rst,
			.post_whole_chip_rst = noop_post_rst },
	.pre_cal_cb = { .pwr_on_cb = noop_pwr_on_cb,
			.do_cal_cb = noop_do_cal_cb },
	.thermal_qry = noop_thermal_qry,
};

/* -------------------------------------------------------------------------
 * No-op wlan probe/remove
 * ---------------------------------------------------------------------- */

static int noop_wlan_probe(void)
{
	pr_info("[scalpel_wifi] noop wlan_probe\n");
	return 0;
}

static int noop_wlan_remove(void)
{
	pr_info("[scalpel_wifi] noop wlan_remove\n");
	return 0;
}

/* -------------------------------------------------------------------------
 * wlan_status — read-only, always first so you can sanity-check state
 * ---------------------------------------------------------------------- */

static int cmd_wlan_status(const char **args, int nargs)
{
	SCALPEL_EXEC("wlan_status");
	SCALPEL_RESULT("conninfra_reg_readable : %d",    conninfra_reg_readable());
	SCALPEL_RESULT("conninfra_is_bus_hang  : 0x%x",  conninfra_is_bus_hang());
	SCALPEL_RESULT("g_csr_base             : %s",    g_csr_base ? "MAPPED" : "NULL");
	SCALPEL_RESULT("g_csr_phys             : 0x%llx", (u64)g_csr_phys);
	SCALPEL_RESULT("g_rsrv_total_size      : 0x%llx", g_rsrv_total_size);
	SCALPEL_RESULT("g_rsrv_base_pa         : 0x%llx", (u64)g_rsrv_base_pa);
	SCALPEL_RESULT("g_rsrv_used            : 0x%x / 0x%llx",
		       g_rsrv_offset, g_rsrv_total_size);
	SCALPEL_RESULT("g_hif_mem_allocated    : %d",    (int)g_hif_mem_allocated);
	SCALPEL_RESULT("g_conninfra_registered : %d",    (int)g_conninfra_registered);
	SCALPEL_RESULT("g_wlan_registered      : %d",    (int)g_wlan_registered);
	SCALPEL_DONE("wlan_status", 0);
	return 0;
}

/* -------------------------------------------------------------------------
 * wlan_csr_ioremap
 * Equivalent of axiCsrIoremap(): find DT node, of_iomap, store VA.
 * undo_sym = "wlan_csr_iounmap" (auto-pushed by core on success)
 * ---------------------------------------------------------------------- */

static int cmd_wlan_csr_ioremap(const char **args, int nargs)
{
	struct device_node *node;
	struct resource res;
	void __iomem *va;
	int ret = 0;

	SCALPEL_EXEC("wlan_csr_ioremap");

	if (g_csr_base) {
		SCALPEL_RESULT("SKIP: CSR already mapped at PA=0x%llx", (u64)g_csr_phys);
		SCALPEL_DONE("wlan_csr_ioremap", 0);
		return 0;
	}

	node = of_find_compatible_node(NULL, NULL, WLAN_COMPAT_STR);
	if (!node) {
		SCALPEL_RESULT("ERROR: no DT node with compatible=%s", WLAN_COMPAT_STR);
		ret = -ENODEV;
		goto done;
	}

	if (of_address_to_resource(node, 0, &res)) {
		SCALPEL_RESULT("ERROR: of_address_to_resource failed");
		of_node_put(node);
		ret = -ENXIO;
		goto done;
	}

	g_csr_phys = (phys_addr_t)res.start;
	g_csr_size = (u32)resource_size(&res);

	va = of_iomap(node, 0);
	of_node_put(node);

	if (!va) {
		SCALPEL_RESULT("ERROR: of_iomap failed for PA=0x%llx size=0x%x",
			       (u64)g_csr_phys, g_csr_size);
		g_csr_phys = 0;
		g_csr_size = 0;
		ret = -EIO;
		goto done;
	}

	g_csr_base = va;

	g_csr_handle_idx = scalpel_alloc_handle(
		(void *)va, g_csr_phys, g_csr_size, H_IOMEM, NULL, 0);

	SCALPEL_RESULT("CSR mapped: PA=0x%llx size=0x%x handle=%d",
		       (u64)g_csr_phys, g_csr_size, g_csr_handle_idx);

done:
	SCALPEL_DONE("wlan_csr_ioremap", ret);
	return ret;
	/* core auto-pushes UNDO wlan_csr_iounmap on ret==0 via undo_sym */
}

/* -------------------------------------------------------------------------
 * wlan_csr_iounmap (also used as undo target)
 * ---------------------------------------------------------------------- */

static int cmd_wlan_csr_iounmap(const char **args, int nargs)
{
	SCALPEL_EXEC("wlan_csr_iounmap");

	if (!g_csr_base) {
		SCALPEL_RESULT("SKIP: CSR not mapped");
		SCALPEL_DONE("wlan_csr_iounmap", 0);
		return 0;
	}

	iounmap(g_csr_base);
	SCALPEL_RESULT("CSR unmapped (was PA=0x%llx)", (u64)g_csr_phys);
	g_csr_base = NULL;
	g_csr_phys = 0;
	g_csr_size = 0;

	if (g_csr_handle_idx >= 0) {
		scalpel_free_handle(g_csr_handle_idx);
		g_csr_handle_idx = -1;
	}

	SCALPEL_DONE("wlan_csr_iounmap", 0);
	return 0;
}

/* -------------------------------------------------------------------------
 * wlan_csr_read32 <hex-offset>
 * ---------------------------------------------------------------------- */

static int cmd_wlan_csr_read32(const char **args, int nargs)
{
	unsigned long offset;
	u32 val;

	SCALPEL_EXEC("wlan_csr_read32");

	if (nargs < 1) {
		SCALPEL_RESULT("USAGE: wlan_csr_read32 <hex-offset>");
		SCALPEL_DONE("wlan_csr_read32", -EINVAL);
		return -EINVAL;
	}
	if (!g_csr_base) {
		SCALPEL_RESULT("ERROR: CSR not mapped");
		SCALPEL_DONE("wlan_csr_read32", -ENXIO);
		return -ENXIO;
	}
	if (kstrtoul(args[0], 16, &offset) || offset + 4 > g_csr_size) {
		SCALPEL_RESULT("ERROR: bad offset '%s'", args[0]);
		SCALPEL_DONE("wlan_csr_read32", -EINVAL);
		return -EINVAL;
	}

	val = readl(g_csr_base + offset);
	scalpel_set_var("ret", val);
	SCALPEL_RESULT("CSR[0x%lx] = 0x%08x", offset, val);
	SCALPEL_DONE("wlan_csr_read32", 0);
	return 0;
}

/* -------------------------------------------------------------------------
 * wlan_resv_mem_init
 * Equivalent of _init_resv_mem() + early part of axiDmaSetup().
 * Reads DT memory-region phandle size, then calls
 * of_reserved_mem_device_init_by_idx().
 * ---------------------------------------------------------------------- */

static int cmd_wlan_resv_mem_init(const char **args, int nargs)
{
	struct device *dev;
	struct device_node *mem_np;
	u64 rsrv_size = 0;
	int ret;

	SCALPEL_EXEC("wlan_resv_mem_init");

	dev = sw_get_wifi_dev();
	if (!dev || !dev->of_node) {
		SCALPEL_RESULT("ERROR: wifi device or OF node not found");
		ret = -ENODEV;
		goto done;
	}

	/* Read the size from the memory-region phandle — mirrors _init_resv_mem */
	mem_np = of_parse_phandle(dev->of_node, "memory-region", 0);
	if (!mem_np) {
		SCALPEL_RESULT("WARN: no memory-region phandle in DT");
	} else {
		struct resource r;
		if (!of_address_to_resource(mem_np, 0, &r))
			rsrv_size = resource_size(&r);
		of_node_put(mem_np);
		g_rsrv_total_size = rsrv_size;
		SCALPEL_RESULT("DT memory-region size: 0x%llx", rsrv_size);
	}

	ret = of_reserved_mem_device_init_by_idx(dev, dev->of_node, 0);
	if (ret) {
		SCALPEL_RESULT("ERROR: of_reserved_mem_device_init_by_idx=%d", ret);
		goto done;
	}

	SCALPEL_RESULT("reserved mem init OK for %s", dev_name(dev));

done:
	SCALPEL_DONE("wlan_resv_mem_init", ret);
	return ret;
}

/* -------------------------------------------------------------------------
 * wlan_dma_setup
 * Equivalent of remainder of axiDmaSetup(): set DMA mask.
 * undo_sym = "wlan_dma_teardown"
 * ---------------------------------------------------------------------- */

static int cmd_wlan_dma_setup(const char **args, int nargs)
{
	struct device *dev;
	int ret;

	SCALPEL_EXEC("wlan_dma_setup");

	dev = sw_get_wifi_dev();
	if (!dev) {
		SCALPEL_RESULT("ERROR: wifi device not found");
		ret = -ENODEV;
		goto done;
	}

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret) {
		SCALPEL_RESULT("ERROR: dma_set_mask_and_coherent(32)=%d", ret);
		goto done;
	}

	SCALPEL_RESULT("DMA 32-bit mask set for %s", dev_name(dev));

done:
	SCALPEL_DONE("wlan_dma_setup", ret);
	return ret;
}

static int cmd_wlan_dma_teardown(const char **args, int nargs)
{
	SCALPEL_EXEC("wlan_dma_teardown");
	SCALPEL_RESULT("no-op: no kernel API to undo DMA mask");
	SCALPEL_DONE("wlan_dma_teardown", 0);
	return 0;
}

/* -------------------------------------------------------------------------
 * wlan_alloc_hif_mem
 * Equivalent of axiAllocHifMem().
 * Iterates g_rsrv_total_size bits to allocate power-of-two DMA slabs,
 * then sub-allocates descriptor rings and data buffers.
 * undo_sym = "wlan_free_hif_mem"
 * ---------------------------------------------------------------------- */

static int cmd_wlan_alloc_hif_mem(const char **args, int nargs)
{
	struct device *dev;
	int ret = 0;
	int i;
	u32 u4Idx;

	SCALPEL_EXEC("wlan_alloc_hif_mem");

	if (g_hif_mem_allocated) {
		SCALPEL_RESULT("SKIP: HIF mem already allocated");
		SCALPEL_DONE("wlan_alloc_hif_mem", 0);
		return 0;
	}

	dev = sw_get_wifi_dev();
	if (!dev) {
		SCALPEL_RESULT("ERROR: wifi device not found");
		ret = -ENODEV;
		goto done;
	}

	if (!g_rsrv_total_size) {
		SCALPEL_RESULT("ERROR: run wlan_resv_mem_init first");
		ret = -EINVAL;
		goto done;
	}

	/*
	 * Mirror axiAllocHifMem: iterate bits of gWifiRsvMemSize (our
	 * g_rsrv_total_size) from MSB to LSB, allocating one DMA slab per
	 * set bit.
	 */
	for (i = WIFI_RSRV_MEM_MAX_SLABS - 1; i >= 0; i--) {
		size_t slab = (size_t)1 << i;
		dma_addr_t dma_pa;
		void *vir;

		if (!(g_rsrv_total_size & slab))
			continue;

		vir = dma_alloc_coherent(dev, slab, &dma_pa, GFP_KERNEL);
		if (!vir) {
			SCALPEL_RESULT("ERROR: dma_alloc_coherent slab 2^%d (0x%zx) failed",
				       i, slab);
			ret = -ENOMEM;
			goto cleanup;
		}

		g_rsrv_slabs[i].vir_base = vir;
		g_rsrv_slabs[i].phy_base = (phys_addr_t)dma_pa;
		g_rsrv_slabs[i].size     = slab;

		/* Lowest-address slab becomes the sub-alloc base */
		if (!g_rsrv_base_pa || (phys_addr_t)dma_pa < g_rsrv_base_pa) {
			g_rsrv_base_pa = (phys_addr_t)dma_pa;
			g_rsrv_base_va = vir;
		}

		SCALPEL_RESULT("slab[%2d] PA=0x%llx size=0x%zx",
			       i, (u64)dma_pa, slab);
	}

	if (!g_rsrv_base_pa) {
		SCALPEL_RESULT("ERROR: no DMA slabs allocated");
		ret = -ENOMEM;
		goto done;
	}

	/* TX descriptor rings */
	for (u4Idx = 0; u4Idx < SW_NUM_OF_TX_RING; u4Idx++)
		sw_rsrv_sub_alloc(SW_TX_RING_SIZE * SW_TXD_SIZE, &g_tx_desc[u4Idx]);

	/* RX descriptor rings */
	sw_rsrv_sub_alloc(SW_RX_RING0_SIZE * SW_RXD_SIZE, &g_rx_desc[0]);
	sw_rsrv_sub_alloc(SW_RX_RING1_SIZE * SW_RXD_SIZE, &g_rx_desc[1]);

	/* TX command buffers */
	for (u4Idx = 0; u4Idx < SW_TX_RING_SIZE; u4Idx++)
		sw_rsrv_sub_alloc(SW_AXI_TX_CMD_BUFF_SIZE, &g_tx_cmd_buf[u4Idx]);

	/* RX data buffers */
	for (u4Idx = 0; u4Idx < SW_RX_RING0_SIZE; u4Idx++)
		sw_rsrv_sub_alloc(SW_CFG_RX_MAX_PKT_SIZE, &g_rx_data_buf[u4Idx]);

	/* RX event buffers */
	for (u4Idx = 0; u4Idx < SW_RX_RING1_SIZE; u4Idx++)
		sw_rsrv_sub_alloc(SW_RX_BUFFER_AGGRESIZE, &g_rx_event_buf[u4Idx]);

	g_hif_mem_allocated = true;
	SCALPEL_RESULT("HIF mem OK: base PA=0x%llx used=0x%x / total=0x%llx",
		       (u64)g_rsrv_base_pa, g_rsrv_offset, g_rsrv_total_size);
	goto done;

cleanup:
	for (i = 0; i < WIFI_RSRV_MEM_MAX_SLABS; i++) {
		if (!g_rsrv_slabs[i].vir_base)
			continue;
		dma_free_coherent(dev, g_rsrv_slabs[i].size,
				  g_rsrv_slabs[i].vir_base,
				  (dma_addr_t)g_rsrv_slabs[i].phy_base);
		memset(&g_rsrv_slabs[i], 0, sizeof(g_rsrv_slabs[i]));
	}
	g_rsrv_base_pa = 0;
	g_rsrv_base_va = NULL;
	g_rsrv_offset  = 0;

done:
	SCALPEL_DONE("wlan_alloc_hif_mem", ret);
	return ret;
}

static int cmd_wlan_free_hif_mem(const char **args, int nargs)
{
	struct device *dev;
	int i;

	SCALPEL_EXEC("wlan_free_hif_mem");

	if (!g_hif_mem_allocated) {
		SCALPEL_RESULT("SKIP: not allocated");
		SCALPEL_DONE("wlan_free_hif_mem", 0);
		return 0;
	}

	dev = sw_get_wifi_dev();
	if (!dev) {
		SCALPEL_RESULT("ERROR: wifi device not found");
		SCALPEL_DONE("wlan_free_hif_mem", -ENODEV);
		return -ENODEV;
	}

	for (i = 0; i < WIFI_RSRV_MEM_MAX_SLABS; i++) {
		if (!g_rsrv_slabs[i].vir_base)
			continue;
		SCALPEL_RESULT("free slab[%d] PA=0x%llx sz=0x%zx",
			       i, (u64)g_rsrv_slabs[i].phy_base,
			       g_rsrv_slabs[i].size);
		dma_free_coherent(dev, g_rsrv_slabs[i].size,
				  g_rsrv_slabs[i].vir_base,
				  (dma_addr_t)g_rsrv_slabs[i].phy_base);
		memset(&g_rsrv_slabs[i], 0, sizeof(g_rsrv_slabs[i]));
	}
	memset(g_tx_desc,     0, sizeof(g_tx_desc));
	memset(g_rx_desc,     0, sizeof(g_rx_desc));
	memset(g_tx_cmd_buf,  0, sizeof(g_tx_cmd_buf));
	memset(g_rx_data_buf, 0, sizeof(g_rx_data_buf));
	memset(g_rx_event_buf,0, sizeof(g_rx_event_buf));
	g_rsrv_base_pa    = 0;
	g_rsrv_base_va    = NULL;
	g_rsrv_offset     = 0;
	g_hif_mem_allocated = false;

	SCALPEL_RESULT("HIF mem freed");
	SCALPEL_DONE("wlan_free_hif_mem", 0);
	return 0;
}

/* -------------------------------------------------------------------------
 * wlan_conninfra_reg / wlan_conninfra_unreg
 * ---------------------------------------------------------------------- */

static int cmd_wlan_conninfra_reg(const char **args, int nargs)
{
	int ret;

	SCALPEL_EXEC("wlan_conninfra_reg");

	if (g_conninfra_registered) {
		SCALPEL_RESULT("SKIP: already registered");
		SCALPEL_DONE("wlan_conninfra_reg", 0);
		return 0;
	}

	ret = conninfra_sub_drv_ops_register(CONNDRV_TYPE_WIFI, &g_conninfra_cbs);
	if (ret) {
		SCALPEL_RESULT("ERROR: conninfra_sub_drv_ops_register=%d", ret);
		SCALPEL_DONE("wlan_conninfra_reg", ret);
		return ret;
	}

	g_conninfra_registered = true;
	SCALPEL_RESULT("conninfra WiFi ops registered");
	SCALPEL_DONE("wlan_conninfra_reg", 0);
	return 0;
	/* core auto-pushes undo via undo_sym */
}

static int cmd_wlan_conninfra_unreg(const char **args, int nargs)
{
	int ret;

	SCALPEL_EXEC("wlan_conninfra_unreg");

	if (!g_conninfra_registered) {
		SCALPEL_RESULT("SKIP: not registered");
		SCALPEL_DONE("wlan_conninfra_unreg", 0);
		return 0;
	}

	ret = conninfra_sub_drv_ops_unregister(CONNDRV_TYPE_WIFI);
	g_conninfra_registered = false;
	SCALPEL_RESULT("conninfra unreg ret=%d", ret);
	SCALPEL_DONE("wlan_conninfra_unreg", ret);
	return ret;
}

/* -------------------------------------------------------------------------
 * wlan_reg / wlan_unreg
 * ---------------------------------------------------------------------- */

static int cmd_wlan_reg(const char **args, int nargs)
{
	struct MTK_WCN_WLAN_CB_INFO cb = {
		.wlan_probe_cb  = noop_wlan_probe,
		.wlan_remove_cb = noop_wlan_remove,
	};
	int ret;

	SCALPEL_EXEC("wlan_reg");

	if (g_wlan_registered) {
		SCALPEL_RESULT("SKIP: already registered");
		SCALPEL_DONE("wlan_reg", 0);
		return 0;
	}

	ret = mtk_wcn_wlan_reg(&cb);
	if (ret) {
		SCALPEL_RESULT("ERROR: mtk_wcn_wlan_reg=%d", ret);
		SCALPEL_DONE("wlan_reg", ret);
		return ret;
	}

	g_wlan_registered = true;
	SCALPEL_RESULT("mtk_wcn_wlan_reg OK (noop probe/remove)");
	SCALPEL_DONE("wlan_reg", 0);
	return 0;
}

static int cmd_wlan_unreg(const char **args, int nargs)
{
	int ret;

	SCALPEL_EXEC("wlan_unreg");

	if (!g_wlan_registered) {
		SCALPEL_RESULT("SKIP: not registered");
		SCALPEL_DONE("wlan_unreg", 0);
		return 0;
	}

	ret = mtk_wcn_wlan_unreg();
	g_wlan_registered = false;
	SCALPEL_RESULT("mtk_wcn_wlan_unreg ret=%d", ret);
	SCALPEL_DONE("wlan_unreg", ret);
	return ret;
}

/* -------------------------------------------------------------------------
 * wlan_pwr_on / wlan_pwr_off
 * Note: conninfra_pwr_on() can sleep O(100ms) — runs in process context,
 * that is fine for the Scalpel REPL which is synchronous.
 * ---------------------------------------------------------------------- */

static int cmd_wlan_pwr_on(const char **args, int nargs)
{
	int ret;

	SCALPEL_EXEC("wlan_pwr_on");
	ret = conninfra_pwr_on(CONNDRV_TYPE_WIFI);
	if (ret)
		SCALPEL_RESULT("ERROR: conninfra_pwr_on=%d", ret);
	else
		SCALPEL_RESULT("conninfra_pwr_on(WIFI) OK");
	SCALPEL_DONE("wlan_pwr_on", ret);
	return ret;
}

static int cmd_wlan_pwr_off(const char **args, int nargs)
{
	int ret;

	SCALPEL_EXEC("wlan_pwr_off");
	ret = conninfra_pwr_off(CONNDRV_TYPE_WIFI);
	SCALPEL_RESULT("conninfra_pwr_off(WIFI) ret=%d", ret);
	SCALPEL_DONE("wlan_pwr_off", ret);
	return ret;
}

/* -------------------------------------------------------------------------
 * wlan_platform_probe / wlan_platform_unprobe
 * Runs the full AXI init sequence step by step.
 * Each sub-command that succeeds pushes its own undo via undo_sym,
 * so "undo all" (or reset_session) unwinds in LIFO order automatically.
 * ---------------------------------------------------------------------- */

static int cmd_wlan_platform_probe(const char **args, int nargs)
{
	int ret;

	SCALPEL_EXEC("wlan_platform_probe");

#define STEP(fn) do {					\
	ret = cmd_##fn(NULL, 0);			\
	if (ret) { goto fail; }				\
} while (0)

	STEP(wlan_csr_ioremap);
	STEP(wlan_resv_mem_init);
	STEP(wlan_dma_setup);
	STEP(wlan_alloc_hif_mem);
	STEP(wlan_conninfra_reg);
	STEP(wlan_reg);

#undef STEP

	SCALPEL_RESULT("wlan_platform_probe COMPLETE");
	SCALPEL_DONE("wlan_platform_probe", 0);
	return 0;

fail:
	SCALPEL_RESULT("wlan_platform_probe FAILED at step ret=%d", ret);
	SCALPEL_DONE("wlan_platform_probe", ret);
	return ret;
}

static int cmd_wlan_platform_unprobe(const char **args, int nargs)
{
	SCALPEL_EXEC("wlan_platform_unprobe");
	/* Run in reverse order; each is idempotent if not active */
	cmd_wlan_unreg(NULL, 0);
	cmd_wlan_conninfra_unreg(NULL, 0);
	cmd_wlan_free_hif_mem(NULL, 0);
	cmd_wlan_dma_teardown(NULL, 0);
	/* of_reserved_mem has no device_release in 4.14 */
	cmd_wlan_csr_iounmap(NULL, 0);
	SCALPEL_RESULT("wlan_platform_unprobe COMPLETE");
	SCALPEL_DONE("wlan_platform_unprobe", 0);
	return 0;
}

/* -------------------------------------------------------------------------
 * Command table
 * undo_sym is set ONLY for commands that do NOT call scalpel_push_undo_call
 * internally — the core auto-pushes on fn() returning 0.
 * Commands that call sub-commands (platform_probe) rely on the sub-commands'
 * own undo_sym entries; platform_probe itself has no undo_sym.
 * ---------------------------------------------------------------------- */

static struct scalpel_cmd g_wifi_cmds[] = {
	/* name                    fn                         undo_sym               undo_args */
	{ "wlan_status",           cmd_wlan_status,           NULL,                  {0} },
	{ "wlan_csr_ioremap",      cmd_wlan_csr_ioremap,      "wlan_csr_iounmap",    {0} },
	{ "wlan_csr_iounmap",      cmd_wlan_csr_iounmap,      NULL,                  {0} },
	{ "wlan_csr_read32",       cmd_wlan_csr_read32,       NULL,                  {0} },
	{ "wlan_resv_mem_init",    cmd_wlan_resv_mem_init,    NULL,                  {0} },
	{ "wlan_dma_setup",        cmd_wlan_dma_setup,        "wlan_dma_teardown",   {0} },
	{ "wlan_dma_teardown",     cmd_wlan_dma_teardown,     NULL,                  {0} },
	{ "wlan_alloc_hif_mem",    cmd_wlan_alloc_hif_mem,    "wlan_free_hif_mem",   {0} },
	{ "wlan_free_hif_mem",     cmd_wlan_free_hif_mem,     NULL,                  {0} },
	{ "wlan_conninfra_reg",    cmd_wlan_conninfra_reg,    "wlan_conninfra_unreg",{0} },
	{ "wlan_conninfra_unreg",  cmd_wlan_conninfra_unreg,  NULL,                  {0} },
	{ "wlan_reg",              cmd_wlan_reg,              "wlan_unreg",          {0} },
	{ "wlan_unreg",            cmd_wlan_unreg,            NULL,                  {0} },
	{ "wlan_pwr_on",           cmd_wlan_pwr_on,           "wlan_pwr_off",        {0} },
	{ "wlan_pwr_off",          cmd_wlan_pwr_off,          NULL,                  {0} },
	{ "wlan_platform_probe",   cmd_wlan_platform_probe,   NULL,                  {0} },
	{ "wlan_platform_unprobe", cmd_wlan_platform_unprobe, NULL,                  {0} },
};

/* -------------------------------------------------------------------------
 * Module init / exit
 * ---------------------------------------------------------------------- */

static int __init scalpel_wifi_init(void)
{
	int ret;

	pr_info("[scalpel_wifi] registering %zu commands\n",
		ARRAY_SIZE(g_wifi_cmds));

	ret = scalpel_register_commands(g_wifi_cmds, ARRAY_SIZE(g_wifi_cmds),
					THIS_MODULE);
	if (ret) {
		pr_err("[scalpel_wifi] register_commands failed: %d\n", ret);
		return ret;
	}

	pr_info("[scalpel_wifi] ready\n");
	return 0;
}

static void __exit scalpel_wifi_exit(void)
{
	scalpel_unregister_commands(g_wifi_cmds, ARRAY_SIZE(g_wifi_cmds));

	/* Safety cleanup in case session was not reset before rmmod */
	if (g_wlan_registered)
		mtk_wcn_wlan_unreg();
	if (g_conninfra_registered)
		conninfra_sub_drv_ops_unregister(CONNDRV_TYPE_WIFI);
	if (g_hif_mem_allocated)
		cmd_wlan_free_hif_mem(NULL, 0);
	if (g_csr_base)
		cmd_wlan_csr_iounmap(NULL, 0);

	pr_info("[scalpel_wifi] unloaded\n");
}

module_init(scalpel_wifi_init);
module_exit(scalpel_wifi_exit);
