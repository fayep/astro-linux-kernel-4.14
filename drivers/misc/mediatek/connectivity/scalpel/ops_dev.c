// SPDX-License-Identifier: GPL-2.0
/* ops_dev.c — L2 Linux subsystem commands: dev_find, dma, clk, regulator */

#include <linux/kernel.h>
#include <linux/platform_device.h>
#include <linux/device.h>
#include <linux/dma-mapping.h>
#include <linux/of_reserved_mem.h>
#include <linux/clk.h>
#include <linux/regulator/consumer.h>

#include "scalpel.h"
#include "session.h"

/* -------------------------------------------------------------------------
 * dev_find <name>
 * Finds a platform device by name; stores as H_DEV handle.
 * undo: dev_release
 * ---------------------------------------------------------------------- */

int cmd_dev_find(const char **args, int nargs)
{
	struct device *dev;
	int hidx;
	struct undo_entry ue = { .type = UNDO_DEV_RELEASE };

	SCALPEL_EXEC("dev_find");

	if (nargs < 1) {
		SCALPEL_RESULT("USAGE: dev_find <device_name>");
		return -EINVAL;
	}

	dev = bus_find_device_by_name(&platform_bus_type, NULL, args[0]);
	if (!dev) {
		SCALPEL_RESULT("ERROR: device '%s' not found on platform bus", args[0]);
		return -ENODEV;
	}

	hidx = scalpel_alloc_handle(dev, 0, 0, H_DEV, NULL, 0);
	if (hidx < 0) {
		put_device(dev);
		return hidx;
	}

	ue.h.handle_idx = hidx;
	session_push_undo(&ue);

	SCALPEL_RESULT("dev_find '%s' → h%d", args[0], hidx);
	return 0;
}

/* -------------------------------------------------------------------------
 * dev_release <hN>
 * ---------------------------------------------------------------------- */

int cmd_dev_release(const char **args, int nargs)
{
	struct scalpel_handle *h;
	int idx;

	SCALPEL_EXEC("dev_release");

	if (nargs < 1 || kstrtoint(args[0], 10, &idx)) {
		SCALPEL_RESULT("USAGE: dev_release <hN>");
		return -EINVAL;
	}

	h = scalpel_get_handle(idx);
	if (!h || h->type != H_DEV) {
		SCALPEL_RESULT("ERROR: h%d is not a DEV handle", idx);
		return -EINVAL;
	}

	put_device((struct device *)h->va);
	scalpel_free_handle(idx);
	SCALPEL_RESULT("dev_release h%d OK", idx);
	return 0;
}

/* -------------------------------------------------------------------------
 * dma_alloc <hN_dev> <size>
 * ---------------------------------------------------------------------- */

int cmd_dma_alloc(const char **args, int nargs)
{
	struct scalpel_handle *dh;
	struct device *dev;
	int dev_idx, hidx;
	u64 size;
	void *va;
	dma_addr_t dma_pa;
	struct undo_entry ue = { .type = UNDO_DMA_FREE };

	SCALPEL_EXEC("dma_alloc");

	if (nargs < 2) {
		SCALPEL_RESULT("USAGE: dma_alloc <hN_dev> <size>");
		return -EINVAL;
	}

	if (kstrtoint(args[0], 10, &dev_idx) || session_parse_u64(args[1], &size)) {
		SCALPEL_RESULT("ERROR: bad args");
		return -EINVAL;
	}

	dh = scalpel_get_handle(dev_idx);
	if (!dh || dh->type != H_DEV) {
		SCALPEL_RESULT("ERROR: h%d is not a DEV handle", dev_idx);
		return -EINVAL;
	}

	dev = (struct device *)dh->va;
	va = dma_alloc_coherent(dev, (size_t)size, &dma_pa, GFP_KERNEL);
	if (!va) {
		SCALPEL_RESULT("ERROR: dma_alloc_coherent(0x%llx) failed", size);
		return -ENOMEM;
	}

	hidx = scalpel_alloc_handle(va, (phys_addr_t)dma_pa, (size_t)size,
				    H_DMA, dev, dma_pa);
	if (hidx < 0) {
		dma_free_coherent(dev, (size_t)size, va, dma_pa);
		return hidx;
	}

	ue.h.handle_idx = hidx;
	session_push_undo(&ue);

	SCALPEL_RESULT("dma_alloc 0x%llx → h%d PA=0x%llx VA=0x%llx",
		       size, hidx, (u64)dma_pa, (u64)(uintptr_t)va);
	return 0;
}

/* -------------------------------------------------------------------------
 * dma_free <hN>
 * ---------------------------------------------------------------------- */

int cmd_dma_free(const char **args, int nargs)
{
	struct scalpel_handle *h;
	int idx;

	SCALPEL_EXEC("dma_free");

	if (nargs < 1 || kstrtoint(args[0], 10, &idx)) {
		SCALPEL_RESULT("USAGE: dma_free <hN>");
		return -EINVAL;
	}

	h = scalpel_get_handle(idx);
	if (!h || h->type != H_DMA) {
		SCALPEL_RESULT("ERROR: h%d is not a DMA handle", idx);
		return -EINVAL;
	}

	dma_free_coherent(h->dev, h->size, h->va, h->dma_pa);
	SCALPEL_RESULT("dma_free h%d (PA=0x%llx size=0x%zx)", idx,
		       (u64)h->dma_pa, h->size);
	scalpel_free_handle(idx);
	return 0;
}

/* -------------------------------------------------------------------------
 * dma_set_mask <hN_dev> <mask>
 * Wrapper for dma_set_mask_and_coherent (which is a static inline).
 * ---------------------------------------------------------------------- */

int cmd_dma_set_mask(const char **args, int nargs)
{
	struct scalpel_handle *h;
	int idx;
	u64 mask;
	int ret;

	SCALPEL_EXEC("dma_set_mask");

	if (nargs < 2 || kstrtoint(args[0], 10, &idx) ||
	    session_parse_u64(args[1], &mask)) {
		SCALPEL_RESULT("USAGE: dma_set_mask <hN_dev> <mask>");
		return -EINVAL;
	}

	h = scalpel_get_handle(idx);
	if (!h || h->type != H_DEV) {
		SCALPEL_RESULT("ERROR: h%d is not a DEV handle", idx);
		return -EINVAL;
	}

	ret = dma_set_mask_and_coherent((struct device *)h->va, mask);
	SCALPEL_RESULT("dma_set_mask h%d mask=0x%llx ret=%d", idx, mask, ret);
	return ret;
}

/* -------------------------------------------------------------------------
 * resv_mem_init <hN_dev>
 * Calls of_reserved_mem_device_init_by_idx (the real exported function;
 * of_reserved_mem_device_init is a static inline wrapper).
 * ---------------------------------------------------------------------- */

int cmd_resv_mem_init(const char **args, int nargs)
{
	struct scalpel_handle *h;
	struct device *dev;
	int idx, ret;

	SCALPEL_EXEC("resv_mem_init");

	if (nargs < 1 || kstrtoint(args[0], 10, &idx)) {
		SCALPEL_RESULT("USAGE: resv_mem_init <hN_dev>");
		return -EINVAL;
	}

	h = scalpel_get_handle(idx);
	if (!h || h->type != H_DEV) {
		SCALPEL_RESULT("ERROR: h%d is not a DEV handle", idx);
		return -EINVAL;
	}

	dev = (struct device *)h->va;
	ret = of_reserved_mem_device_init_by_idx(dev, dev->of_node, 0);
	SCALPEL_RESULT("resv_mem_init h%d (%s) ret=%d",
		       idx, dev_name(dev), ret);
	return ret;
}

/* -------------------------------------------------------------------------
 * clk_get <hN_dev> <clk_name>
 * Uses clk_get (not devm_clk_get) — lifetime managed by undo stack.
 * ---------------------------------------------------------------------- */

int cmd_clk_get(const char **args, int nargs)
{
	struct scalpel_handle *dh;
	struct clk *clk;
	int dev_idx, hidx;
	struct undo_entry ue = { .type = UNDO_CLK_PUT };

	SCALPEL_EXEC("clk_get");

	if (nargs < 2 || kstrtoint(args[0], 10, &dev_idx)) {
		SCALPEL_RESULT("USAGE: clk_get <hN_dev> <clk_name>");
		return -EINVAL;
	}

	dh = scalpel_get_handle(dev_idx);
	if (!dh || dh->type != H_DEV) {
		SCALPEL_RESULT("ERROR: h%d is not a DEV handle", dev_idx);
		return -EINVAL;
	}

	clk = clk_get((struct device *)dh->va, args[1]);
	if (IS_ERR(clk)) {
		SCALPEL_RESULT("ERROR: clk_get('%s') = %ld", args[1], PTR_ERR(clk));
		return PTR_ERR(clk);
	}

	hidx = scalpel_alloc_handle(clk, 0, 0, H_CLK, NULL, 0);
	if (hidx < 0) {
		clk_put(clk);
		return hidx;
	}

	ue.h.handle_idx = hidx;
	session_push_undo(&ue);

	SCALPEL_RESULT("clk_get '%s' → h%d", args[1], hidx);
	return 0;
}

/* -------------------------------------------------------------------------
 * clk_enable <hN_clk>
 * ---------------------------------------------------------------------- */

int cmd_clk_enable(const char **args, int nargs)
{
	struct scalpel_handle *h;
	int idx, ret;
	struct undo_entry ue = { .type = UNDO_CLK_DISABLE };

	SCALPEL_EXEC("clk_enable");

	if (nargs < 1 || kstrtoint(args[0], 10, &idx)) {
		SCALPEL_RESULT("USAGE: clk_enable <hN_clk>");
		return -EINVAL;
	}

	h = scalpel_get_handle(idx);
	if (!h || h->type != H_CLK) {
		SCALPEL_RESULT("ERROR: h%d not a CLK handle", idx);
		return -EINVAL;
	}

	ret = clk_prepare_enable((struct clk *)h->va);
	if (ret) {
		SCALPEL_RESULT("ERROR: clk_prepare_enable h%d ret=%d", idx, ret);
		return ret;
	}

	ue.h.handle_idx = idx;
	session_push_undo(&ue);

	SCALPEL_RESULT("clk_enable h%d OK", idx);
	return 0;
}

/* -------------------------------------------------------------------------
 * clk_disable <hN_clk>
 * ---------------------------------------------------------------------- */

int cmd_clk_disable(const char **args, int nargs)
{
	struct scalpel_handle *h;
	int idx;

	SCALPEL_EXEC("clk_disable");

	if (nargs < 1 || kstrtoint(args[0], 10, &idx)) {
		SCALPEL_RESULT("USAGE: clk_disable <hN_clk>");
		return -EINVAL;
	}

	h = scalpel_get_handle(idx);
	if (!h || h->type != H_CLK) {
		SCALPEL_RESULT("ERROR: h%d not a CLK handle", idx);
		return -EINVAL;
	}

	clk_disable_unprepare((struct clk *)h->va);
	SCALPEL_RESULT("clk_disable h%d OK", idx);
	return 0;
}

/* -------------------------------------------------------------------------
 * clk_rate <hN_clk>
 * ---------------------------------------------------------------------- */

int cmd_clk_rate(const char **args, int nargs)
{
	struct scalpel_handle *h;
	int idx;
	unsigned long rate;

	SCALPEL_EXEC("clk_rate");

	if (nargs < 1 || kstrtoint(args[0], 10, &idx)) {
		SCALPEL_RESULT("USAGE: clk_rate <hN_clk>");
		return -EINVAL;
	}

	h = scalpel_get_handle(idx);
	if (!h || h->type != H_CLK) {
		SCALPEL_RESULT("ERROR: h%d not a CLK handle", idx);
		return -EINVAL;
	}

	rate = clk_get_rate((struct clk *)h->va);
	scalpel_set_var("ret", rate);
	SCALPEL_RESULT("clk_rate h%d = %lu Hz", idx, rate);
	return 0;
}

/* -------------------------------------------------------------------------
 * reg_get <hN_dev> <supply_name>
 * ---------------------------------------------------------------------- */

int cmd_reg_get(const char **args, int nargs)
{
	struct scalpel_handle *dh;
	struct regulator *reg;
	int dev_idx, hidx;
	struct undo_entry ue = { .type = UNDO_REG_PUT };

	SCALPEL_EXEC("reg_get");

	if (nargs < 2 || kstrtoint(args[0], 10, &dev_idx)) {
		SCALPEL_RESULT("USAGE: reg_get <hN_dev> <supply_name>");
		return -EINVAL;
	}

	dh = scalpel_get_handle(dev_idx);
	if (!dh || dh->type != H_DEV) {
		SCALPEL_RESULT("ERROR: h%d is not a DEV handle", dev_idx);
		return -EINVAL;
	}

	reg = regulator_get((struct device *)dh->va, args[1]);
	if (IS_ERR(reg)) {
		SCALPEL_RESULT("ERROR: regulator_get('%s') = %ld",
			       args[1], PTR_ERR(reg));
		return PTR_ERR(reg);
	}

	hidx = scalpel_alloc_handle(reg, 0, 0, H_REG, NULL, 0);
	if (hidx < 0) {
		regulator_put(reg);
		return hidx;
	}

	ue.h.handle_idx = hidx;
	session_push_undo(&ue);

	SCALPEL_RESULT("reg_get '%s' → h%d", args[1], hidx);
	return 0;
}

/* -------------------------------------------------------------------------
 * reg_enable <hN_reg>
 * ---------------------------------------------------------------------- */

int cmd_reg_enable(const char **args, int nargs)
{
	struct scalpel_handle *h;
	int idx, ret;
	struct undo_entry ue = { .type = UNDO_REG_DISABLE };

	SCALPEL_EXEC("reg_enable");

	if (nargs < 1 || kstrtoint(args[0], 10, &idx)) {
		SCALPEL_RESULT("USAGE: reg_enable <hN_reg>");
		return -EINVAL;
	}

	h = scalpel_get_handle(idx);
	if (!h || h->type != H_REG) {
		SCALPEL_RESULT("ERROR: h%d not a REG handle", idx);
		return -EINVAL;
	}

	ret = regulator_enable((struct regulator *)h->va);
	if (ret) {
		SCALPEL_RESULT("ERROR: regulator_enable h%d ret=%d", idx, ret);
		return ret;
	}

	ue.h.handle_idx = idx;
	session_push_undo(&ue);

	SCALPEL_RESULT("reg_enable h%d OK", idx);
	return 0;
}

/* -------------------------------------------------------------------------
 * reg_disable <hN_reg>
 * ---------------------------------------------------------------------- */

int cmd_reg_disable(const char **args, int nargs)
{
	struct scalpel_handle *h;
	int idx;

	SCALPEL_EXEC("reg_disable");

	if (nargs < 1 || kstrtoint(args[0], 10, &idx)) {
		SCALPEL_RESULT("USAGE: reg_disable <hN_reg>");
		return -EINVAL;
	}

	h = scalpel_get_handle(idx);
	if (!h || h->type != H_REG) {
		SCALPEL_RESULT("ERROR: h%d not a REG handle", idx);
		return -EINVAL;
	}

	regulator_disable((struct regulator *)h->va);
	SCALPEL_RESULT("reg_disable h%d OK", idx);
	return 0;
}

/* -------------------------------------------------------------------------
 * reg_voltage <hN_reg>
 * ---------------------------------------------------------------------- */

int cmd_reg_voltage(const char **args, int nargs)
{
	struct scalpel_handle *h;
	int idx, uv;

	SCALPEL_EXEC("reg_voltage");

	if (nargs < 1 || kstrtoint(args[0], 10, &idx)) {
		SCALPEL_RESULT("USAGE: reg_voltage <hN_reg>");
		return -EINVAL;
	}

	h = scalpel_get_handle(idx);
	if (!h || h->type != H_REG) {
		SCALPEL_RESULT("ERROR: h%d not a REG handle", idx);
		return -EINVAL;
	}

	uv = regulator_get_voltage((struct regulator *)h->va);
	scalpel_set_var("ret", (u64)(s64)uv);
	SCALPEL_RESULT("reg_voltage h%d = %d uV", idx, uv);
	return 0;
}
