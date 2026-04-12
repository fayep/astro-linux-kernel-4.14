/* SPDX-License-Identifier: GPL-2.0 */
/* session.h — internal session state for scalpel core (not exported) */
#ifndef _SCALPEL_SESSION_H_
#define _SCALPEL_SESSION_H_

#include <linux/types.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/completion.h>
#include "scalpel.h"

/* ------------------------------------------------------------------ */
/* Handle table                                                        */
/* ------------------------------------------------------------------ */

extern struct scalpel_handle g_handles[SCALPEL_MAX_HANDLES];
extern struct mutex g_handle_mutex;

/* ------------------------------------------------------------------ */
/* Undo stack                                                          */
/* ------------------------------------------------------------------ */

#define SCALPEL_UNDO_MAX 64

enum undo_type {
	UNDO_IOUNMAP,
	UNDO_FREE_MEM,
	UNDO_DMA_FREE,
	UNDO_CLK_DISABLE,
	UNDO_CLK_PUT,
	UNDO_REG_DISABLE,
	UNDO_REG_PUT,
	UNDO_DEV_RELEASE,
	UNDO_PLATFORM_DRV_UNREG,
	UNDO_CALL,        /* generic: fn pointer + args + module ref */
};

struct undo_entry {
	enum undo_type type;
	union {
		struct { int handle_idx; }                    h;   /* IOUNMAP/FREE_MEM/DMA_FREE/CLK_*/
		struct { struct platform_driver *drv; }       pdrv;
		struct {
			unsigned long fn_addr;
			u64 args[8];
			int nargs;
			struct module *mod; /* held via try_module_get */
		} call;
	};
};

extern struct undo_entry g_undo_stack[SCALPEL_UNDO_MAX];
extern int g_undo_top; /* index of next free slot (0 = empty) */
extern struct mutex g_undo_mutex;

/* ------------------------------------------------------------------ */
/* Variables                                                           */
/* ------------------------------------------------------------------ */

#define SCALPEL_VAR_MAX   16
#define SCALPEL_VAR_NAMELEN 32

struct scalpel_var {
	char name[SCALPEL_VAR_NAMELEN];
	u64  val;
	bool set;
};

extern struct scalpel_var g_vars[SCALPEL_VAR_MAX];
extern u64 g_var_ret; /* $ret — updated by every value-producing command */

/* ------------------------------------------------------------------ */
/* Plugin command table                                                */
/* ------------------------------------------------------------------ */

#define SCALPEL_MAX_PLUGIN_CMDS 256

struct plugin_entry {
	struct scalpel_cmd *cmd;   /* points into caller's array */
	struct module      *owner;
};

extern struct plugin_entry  g_plugins[SCALPEL_MAX_PLUGIN_CMDS];
extern int                  g_plugin_count;
extern struct mutex         g_plugin_mutex;

/* ------------------------------------------------------------------ */
/* kthread tracking                                                    */
/* ------------------------------------------------------------------ */

extern atomic_t          g_kthread_pending;
extern struct completion g_kthread_done;

/* ------------------------------------------------------------------ */
/* Result kfifo — declared in scalpel.c, used everywhere              */
/* ------------------------------------------------------------------ */

/* overflow counter; checked on next result read */
extern atomic_t g_overflow_bytes;

/* ------------------------------------------------------------------ */
/* Function declarations                                               */
/* ------------------------------------------------------------------ */

/* Handle table */
void session_handles_init(void);
void session_handles_reset(void);

/* Undo stack */
void session_undo_init(void);
int  session_push_undo(struct undo_entry *e);
int  session_pop_undo(void);   /* execute + pop top entry */
void session_unwind(void);     /* pop all entries */

/* Variables */
void session_vars_init(void);
void session_vars_reset(void);

/* Argument expansion: resolve $vars, $hN_va etc. in a token.
 * Writes result into @out (at most @outsz bytes).
 * Returns 0 on success, -EINVAL if variable not found. */
int session_expand_arg(const char *token, char *out, size_t outsz);

/* Parse an expanded token as a u64 (decimal or 0x hex).
 * Also handles simple "A+B" arithmetic where A and B are
 * already-expanded numeric strings. */
int session_parse_u64(const char *s, u64 *out);

#endif /* _SCALPEL_SESSION_H_ */
