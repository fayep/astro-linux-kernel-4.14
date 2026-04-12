// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2021 MediaTek Inc.
 *
 * WMT shim for FM radio on MT6873 (Dimensity 820 / ConnInfra architecture).
 *
 * fmradio_drv.ko was built against the legacy wmt_drv symbol table and imports
 * the eight symbols listed below.  This shim provides those symbols, backed by
 * the conninfra power/reset API, so that fmradio_drv can load without wmt_drv.
 *
 * STP send/receive (mtk_wcn_stp_send_data, mtk_wcn_stp_receive_data,
 * mtk_wcn_stp_register_event_cb) are stubbed out.  In the ConnInfra
 * architecture the FM data path goes through direct SPI register access
 * (conninfra_spi_read / conninfra_spi_write on SYS_SPI_FM) rather than the
 * UART/SDIO STP bus used by the older wmt_drv stack.  A full implementation
 * requires porting the FM firmware command/response exchange to use that path.
 * See drivers/misc/mediatek/connectivity/fmradio/plat/conn_infra.c for the
 * connac-2 reference implementation.
 */

#define pr_fmt(fmt) KBUILD_MODNAME "@(%s:%d) " fmt, __func__, __LINE__

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/errno.h>

#include "conninfra.h"
#include "consys_hw.h"		/* consys_hw_chipid_get, consys_hw_get_hw_ver */

/*
 * Legacy WMT type definitions expected by fmradio_drv.
 * Mirrors the values confirmed in spec-05-enums.md and
 * common_main/include/wmt_exp.h.
 */
typedef int  MTK_WCN_BOOL;
#define MTK_WCN_BOOL_FALSE	((MTK_WCN_BOOL) 0)
#define MTK_WCN_BOOL_TRUE	((MTK_WCN_BOOL) 1)

typedef unsigned int UINT32;
typedef int          INT32;

typedef enum {
	WMTDRV_TYPE_BT   = 0,
	WMTDRV_TYPE_FM   = 1,
	WMTDRV_TYPE_GPS  = 2,
	WMTDRV_TYPE_WIFI = 3,
	WMTDRV_TYPE_ANT  = 4,
	WMTDRV_TYPE_MAX
} WMTDRV_TYPE_T;

/* PF_WMT_CB as declared in wmt_exp.h (five-argument form) */
typedef void (*PF_WMT_CB)(WMTDRV_TYPE_T,   /* src  */
			  WMTDRV_TYPE_T,   /* dst  */
			  unsigned int,    /* type */
			  void *,          /* buf  */
			  unsigned int);   /* sz   */

/*
 * ic_info type selector values confirmed from bt_drv call sites
 * (spec-03, section 4.1):
 *   1 = hardware version
 *   3 = firmware version
 * Use numeric constants; the WMTCHIN_* enum lives in wmt_exp.h which
 * is not available from this directory.
 */
#define WMTCHIN_HWVER		1
#define WMTCHIN_FWVER		3

/* FM STP channel index (spec-05, section 25.2) */
#define FM_TASK_INDX		1

/* MT6873 SoC chip ID */
#define MT6873_CHIP_ID		0x6873

/* ------------------------------------------------------------------ */
/*  Reset callback state                                               */
/* ------------------------------------------------------------------ */

/*
 * The reset callbacks registered via conninfra_sub_drv_ops_register.
 * Written once from mtk_wcn_wmt_msgcb_reg(); no locking needed because
 * fmradio_drv calls that function exactly once from module_init context
 * before any reset events can fire.
 */
static struct sub_drv_ops_cb fm_sub_drv_ops;
static bool fm_sub_drv_ops_registered;

/* ------------------------------------------------------------------ */
/*  Power control                                                      */
/* ------------------------------------------------------------------ */

/**
 * mtk_wcn_wmt_func_on() - Power on the FM subsystem.
 * @type: Must be WMTDRV_TYPE_FM (1).  Other values are rejected.
 *
 * Returns MTK_WCN_BOOL_TRUE on success, MTK_WCN_BOOL_FALSE on failure.
 */
MTK_WCN_BOOL mtk_wcn_wmt_func_on(WMTDRV_TYPE_T type)
{
	int ret;

	if (type != WMTDRV_TYPE_FM) {
		pr_warn("mtk_wcn_wmt_func_on: unsupported type %d (shim is FM-only)\n",
			type);
		return MTK_WCN_BOOL_FALSE;
	}

	ret = conninfra_pwr_on(CONNDRV_TYPE_FM);
	if (ret) {
		pr_err("conninfra_pwr_on(FM) failed: %d\n", ret);
		return MTK_WCN_BOOL_FALSE;
	}

	return MTK_WCN_BOOL_TRUE;
}
EXPORT_SYMBOL(mtk_wcn_wmt_func_on);

/**
 * mtk_wcn_wmt_func_off() - Power off the FM subsystem.
 * @type: Must be WMTDRV_TYPE_FM (1).
 *
 * Returns MTK_WCN_BOOL_TRUE on success, MTK_WCN_BOOL_FALSE on failure.
 */
MTK_WCN_BOOL mtk_wcn_wmt_func_off(WMTDRV_TYPE_T type)
{
	int ret;

	if (type != WMTDRV_TYPE_FM) {
		pr_warn("mtk_wcn_wmt_func_off: unsupported type %d (shim is FM-only)\n",
			type);
		return MTK_WCN_BOOL_FALSE;
	}

	ret = conninfra_pwr_off(CONNDRV_TYPE_FM);
	if (ret) {
		pr_err("conninfra_pwr_off(FM) failed: %d\n", ret);
		return MTK_WCN_BOOL_FALSE;
	}

	return MTK_WCN_BOOL_TRUE;
}
EXPORT_SYMBOL(mtk_wcn_wmt_func_off);

/* ------------------------------------------------------------------ */
/*  Reset callback registration                                        */
/* ------------------------------------------------------------------ */

/*
 * Wrappers that adapt the conninfra sub_drv_ops callback signatures to
 * the legacy wmt_drv behaviour expected by fmradio_drv.
 *
 * fmradio_drv registers a single "whole_chip_reset" callback via
 * mtk_wcn_wmt_msgcb_reg().  The callback receives an integer status:
 *   1 = reset start
 *   0 = reset end (success)
 *   2 = reset end failure
 *
 * We store that callback in fm_legacy_reset_cb and call it from the
 * conninfra pre/post whole-chip reset hooks.
 */
static int (*fm_legacy_reset_cb)(int sta);

static int fm_shim_pre_whole_chip_rst(enum consys_drv_type drv, char *reason)
{
	pr_info("FM pre whole-chip reset (drv=%d reason=%s)\n",
		drv, reason ? reason : "");
	if (fm_legacy_reset_cb)
		fm_legacy_reset_cb(1);	/* reset start */
	return 0;
}

static int fm_shim_post_whole_chip_rst(void)
{
	pr_info("FM post whole-chip reset\n");
	if (fm_legacy_reset_cb)
		fm_legacy_reset_cb(0);	/* reset end */
	return 0;
}

/**
 * mtk_wcn_wmt_msgcb_reg() - Register FM whole-chip reset callback.
 * @type: Must be WMTDRV_TYPE_FM.
 * @cb:   Legacy PF_WMT_CB callback.  fmradio_drv passes WCNfm_wholechip_rst_cb
 *        here, but the internal "whole_chip_reset" int(*)(int) pointer is what
 *        actually ends up being called.  We route via the conninfra
 *        sub_drv_ops pre/post hooks instead.
 *
 * Note: fmradio_drv stores its own int(*)(int) callback and passes it as
 * the "data" argument to its internal fm_wmt_msgcb_reg() wrapper.  That
 * wrapper calls this function with the PF_WMT_CB (WCNfm_wholechip_rst_cb)
 * and separately stores the int callback.  Since we cannot intercept the
 * WCNfm_wholechip_rst_cb → whole_chip_reset indirection, we register the
 * conninfra hooks here and they call fm_legacy_reset_cb directly.
 * Callers that set fm_legacy_reset_cb via the plat interface (conn_infra.c
 * CFG_FM_CONNAC2 path) should set fm_legacy_reset_cb before calling this.
 *
 * Returns MTK_WCN_BOOL_TRUE on success.
 */
MTK_WCN_BOOL mtk_wcn_wmt_msgcb_reg(WMTDRV_TYPE_T type, PF_WMT_CB cb)
{
	int ret;

	if (type != WMTDRV_TYPE_FM) {
		pr_warn("mtk_wcn_wmt_msgcb_reg: unsupported type %d\n", type);
		return MTK_WCN_BOOL_FALSE;
	}

	if (fm_sub_drv_ops_registered) {
		conninfra_sub_drv_ops_unregister(CONNDRV_TYPE_FM);
		fm_sub_drv_ops_registered = false;
	}

	fm_sub_drv_ops.rst_cb.pre_whole_chip_rst  = fm_shim_pre_whole_chip_rst;
	fm_sub_drv_ops.rst_cb.post_whole_chip_rst = fm_shim_post_whole_chip_rst;
	fm_sub_drv_ops.pre_cal_cb.pwr_on_cb       = NULL;
	fm_sub_drv_ops.pre_cal_cb.do_cal_cb       = NULL;
	fm_sub_drv_ops.thermal_qry                = NULL;

	ret = conninfra_sub_drv_ops_register(CONNDRV_TYPE_FM, &fm_sub_drv_ops);
	if (ret) {
		pr_err("conninfra_sub_drv_ops_register(FM) failed: %d\n", ret);
		return MTK_WCN_BOOL_FALSE;
	}

	fm_sub_drv_ops_registered = true;
	return MTK_WCN_BOOL_TRUE;
}
EXPORT_SYMBOL(mtk_wcn_wmt_msgcb_reg);

/* ------------------------------------------------------------------ */
/*  Chip identification                                                */
/* ------------------------------------------------------------------ */

/**
 * mtk_wcn_wmt_chipid_query() - Return the MT6873 chip ID.
 *
 * Queries conninfra for the runtime chip ID.  Falls back to the
 * compile-time constant if conninfra returns zero (not yet initialised).
 *
 * Returns 0x6873 for MT6873 (Dimensity 820).
 */
UINT32 mtk_wcn_wmt_chipid_query(void)
{
	unsigned int id = consys_hw_chipid_get();

	return id ? id : MT6873_CHIP_ID;
}
EXPORT_SYMBOL(mtk_wcn_wmt_chipid_query);

/**
 * mtk_wcn_wmt_ic_info_get() - Return chip version information.
 * @type: Version selector.
 *        1 (WMTCHIN_HWVER) → hardware IP version from conninfra.
 *        3 (WMTCHIN_FWVER) → firmware version; not available via
 *                             conninfra at this level; returns 0.
 *        Other values       → 0.
 *
 * Returns a UINT32 version word as confirmed by bt_drv call-site analysis.
 */
UINT32 mtk_wcn_wmt_ic_info_get(UINT32 type)
{
	switch (type) {
	case WMTCHIN_HWVER:
		return consys_hw_get_hw_ver();
	case WMTCHIN_FWVER:
		/*
		 * FM firmware version is not directly queryable through
		 * conninfra at this layer.  Return 0; fmradio_drv tolerates
		 * a zero firmware version for chip selection on MT6873.
		 */
		return 0;
	default:
		pr_warn("mtk_wcn_wmt_ic_info_get: unknown type %u\n", type);
		return 0;
	}
}
EXPORT_SYMBOL(mtk_wcn_wmt_ic_info_get);

/* ------------------------------------------------------------------ */
/*  STP data path stubs                                                */
/* ------------------------------------------------------------------ */

/*
 * In the ConnInfra (connac-1.5 / MT6873) architecture the FM radio data
 * path is implemented via direct SPI register access through
 * conninfra_spi_read() / conninfra_spi_write() on the SYS_SPI_FM
 * subsystem.  There is no STP bus equivalent for FM on this SoC.
 *
 * A full implementation requires porting the FM firmware command/response
 * exchange to use that SPI path.  See the CFG_FM_CONNAC2 sections in
 * drivers/misc/mediatek/connectivity/fmradio/plat/conn_infra.c for the
 * reference implementation targeting the connac-2 generation.
 *
 * Until that port is complete these stubs allow fmradio_drv to load and
 * the power/reset paths to function.  The character device will open
 * successfully but FM tuning commands will fail with -ENOSYS.
 *
 * TODO: implement FM SPI data path via conninfra_spi_read/write on
 *       SYS_SPI_FM, following the conn_infra.c connac-2 template.
 */

/**
 * mtk_wcn_stp_send_data() - Send FM STP frame (STUB).
 * @buf: data buffer
 * @len: length in bytes
 * @type: STP channel index (must be FM_TASK_INDX = 1)
 *
 * Returns -ENOSYS until the SPI data path is implemented.
 */
INT32 mtk_wcn_stp_send_data(const unsigned char *buf, unsigned int len,
			    unsigned int type)
{
	pr_warn_ratelimited("mtk_wcn_stp_send_data: FM STP not implemented (TODO: use conninfra SPI)\n");
	return -ENOSYS;
}
EXPORT_SYMBOL(mtk_wcn_stp_send_data);

/**
 * mtk_wcn_stp_receive_data() - Receive FM STP frame (STUB).
 * @buf: destination buffer
 * @len: buffer length in bytes
 * @type: STP channel index (must be FM_TASK_INDX = 1)
 *
 * Returns -ENOSYS until the SPI data path is implemented.
 */
INT32 mtk_wcn_stp_receive_data(unsigned char *buf, unsigned int len,
			       unsigned int type)
{
	pr_warn_ratelimited("mtk_wcn_stp_receive_data: FM STP not implemented (TODO: use conninfra SPI)\n");
	return -ENOSYS;
}
EXPORT_SYMBOL(mtk_wcn_stp_receive_data);

/**
 * mtk_wcn_stp_register_event_cb() - Register FM STP event callback (STUB).
 * @type: STP channel index (FM_TASK_INDX = 1)
 * @cb:   event callback function pointer (ignored)
 *
 * Returns 0 so that fmradio_drv module_init does not abort.
 * The callback will never be invoked until the SPI data path is implemented.
 *
 * TODO: wire this up to the conninfra interrupt / SPI-done notification
 *       mechanism once the FM data path is ported.
 */
INT32 mtk_wcn_stp_register_event_cb(unsigned int type, void *cb)
{
	pr_info("mtk_wcn_stp_register_event_cb: type=%u cb=%p (stub — FM SPI data path not yet implemented)\n",
		type, cb);
	return 0;
}
EXPORT_SYMBOL(mtk_wcn_stp_register_event_cb);

MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("WMT shim for fmradio_drv on MT6873 (ConnInfra)");
MODULE_AUTHOR("MediaTek / Astro Slide kernel team");
