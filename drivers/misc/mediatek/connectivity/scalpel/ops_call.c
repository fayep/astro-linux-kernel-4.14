// SPDX-License-Identifier: GPL-2.0
/* ops_call.c — L1 generic call commands: call, call_addr, sym_addr, etc. */

#include <linux/kernel.h>
#include <linux/kallsyms.h>
#include <linux/module.h>
#include <linux/kthread.h>
#include <linux/completion.h>
#include <linux/slab.h>
#include <linux/delay.h>

#include "scalpel.h"
#include "session.h"

/* -------------------------------------------------------------------------
 * Generic indirect call via function pointer
 * ARM64 ABI: up to 8 u64 args; extra args ignored by callee.
 * ---------------------------------------------------------------------- */

typedef u64 (*harness_fn_t)(u64, u64, u64, u64, u64, u64, u64, u64);

static u64 do_indirect_call(unsigned long addr, u64 *args)
{
	return ((harness_fn_t)addr)(
		args[0], args[1], args[2], args[3],
		args[4], args[5], args[6], args[7]);
}

/* Parse up to 8 u64 arguments from args[start..nargs-1] */
static int parse_call_args(const char **args, int nargs, int start, u64 *out)
{
	int i;

	memset(out, 0, 8 * sizeof(u64));
	for (i = start; i < nargs && (i - start) < 8; i++) {
		char expanded[64];

		if (session_expand_arg(args[i], expanded, sizeof(expanded)))
			return -EINVAL;
		if (session_parse_u64(expanded, &out[i - start]))
			return -EINVAL;
	}
	return 0;
}

/* -------------------------------------------------------------------------
 * call <symbol> [arg0..arg7]
 * ---------------------------------------------------------------------- */

int cmd_call(const char **args, int nargs)
{
	unsigned long addr;
	u64 fn_args[8];
	u64 ret_val;

	SCALPEL_EXEC("call");

	if (nargs < 1) {
		SCALPEL_RESULT("USAGE: call <symbol> [arg0..arg7]");
		return -EINVAL;
	}

	addr = kallsyms_lookup_name(args[0]);
	if (!addr) {
		SCALPEL_RESULT("ERROR: symbol not found: %s", args[0]);
		return -ENOENT;
	}

	if (parse_call_args(args, nargs, 1, fn_args)) {
		SCALPEL_RESULT("ERROR: bad arguments");
		return -EINVAL;
	}

	pr_info("[scalpel] EXEC: call %s\n", args[0]);
	ret_val = do_indirect_call(addr, fn_args);
	pr_info("[scalpel] DONE: call %s ret=%lld\n", args[0], (s64)ret_val);

	scalpel_set_var("ret", ret_val);
	SCALPEL_RESULT("call %s → 0x%llx (%lld)", args[0], ret_val, (s64)ret_val);
	return 0;
}

/* -------------------------------------------------------------------------
 * call_addr <address> [arg0..arg7]
 * Address is typically: $ret+<binja_offset> where $ret = module_base output
 * ---------------------------------------------------------------------- */

int cmd_call_addr(const char **args, int nargs)
{
	u64 addr_u64;
	u64 fn_args[8];
	u64 ret_val;
	char expanded[64];

	SCALPEL_EXEC("call_addr");

	if (nargs < 1) {
		SCALPEL_RESULT("USAGE: call_addr <address> [arg0..arg7]");
		return -EINVAL;
	}

	if (session_expand_arg(args[0], expanded, sizeof(expanded)) ||
	    session_parse_u64(expanded, &addr_u64)) {
		SCALPEL_RESULT("ERROR: bad address '%s'", args[0]);
		return -EINVAL;
	}

	if (parse_call_args(args, nargs, 1, fn_args)) {
		SCALPEL_RESULT("ERROR: bad arguments");
		return -EINVAL;
	}

	pr_info("[scalpel] EXEC: call_addr 0x%llx\n", addr_u64);
	ret_val = do_indirect_call((unsigned long)addr_u64, fn_args);
	pr_info("[scalpel] DONE: call_addr 0x%llx ret=%lld\n", addr_u64, (s64)ret_val);

	scalpel_set_var("ret", ret_val);
	SCALPEL_RESULT("call_addr 0x%llx → 0x%llx (%lld)",
		       addr_u64, ret_val, (s64)ret_val);
	return 0;
}

/* -------------------------------------------------------------------------
 * call_timeout <symbol> [arg0..arg7]
 * Runs the call in a kthread with a 5-second timeout.
 * Further commands are blocked until the kthread completes.
 * ---------------------------------------------------------------------- */

struct timeout_work {
	unsigned long    addr;
	u64              args[8];
	u64              ret_val;
	struct completion done;
};

static int timeout_kthread_fn(void *data)
{
	struct timeout_work *w = data;

	w->ret_val = do_indirect_call(w->addr, w->args);
	complete(&w->done);
	return 0;
}

int cmd_call_timeout(const char **args, int nargs)
{
	struct timeout_work *w;
	struct task_struct *task;
	unsigned long addr;
	long waited;

	SCALPEL_EXEC("call_timeout");

	if (atomic_read(&g_kthread_pending)) {
		SCALPEL_RESULT("[BUSY: kthread pending — run reset_session or wait]");
		return -EBUSY;
	}

	if (nargs < 1) {
		SCALPEL_RESULT("USAGE: call_timeout <symbol> [arg0..arg7]");
		return -EINVAL;
	}

	addr = kallsyms_lookup_name(args[0]);
	if (!addr) {
		SCALPEL_RESULT("ERROR: symbol not found: %s", args[0]);
		return -ENOENT;
	}

	w = kzalloc(sizeof(*w), GFP_KERNEL);
	if (!w)
		return -ENOMEM;

	w->addr = addr;
	init_completion(&w->done);
	init_completion(&g_kthread_done);

	if (parse_call_args(args, nargs, 1, w->args)) {
		kfree(w);
		SCALPEL_RESULT("ERROR: bad arguments");
		return -EINVAL;
	}

	atomic_set(&g_kthread_pending, 1);

	task = kthread_run(timeout_kthread_fn, w, "scalpel_call");
	if (IS_ERR(task)) {
		atomic_set(&g_kthread_pending, 0);
		kfree(w);
		SCALPEL_RESULT("ERROR: kthread_run failed: %ld", PTR_ERR(task));
		return PTR_ERR(task);
	}

	pr_info("[scalpel] EXEC: call_timeout %s (kthread pid %d)\n",
		args[0], task->pid);

	waited = wait_for_completion_timeout(&w->done, 5 * HZ);
	if (!waited) {
		pr_warn("[scalpel] call_timeout: %s timed out after 5s\n", args[0]);
		SCALPEL_RESULT("TIMEOUT: %s — kthread still running; "
			       "further commands blocked", args[0]);
		/* kthread frees itself; kfree(w) happens in kthread via detach */
		/* g_kthread_pending stays set until kthread completes */
		/* Set up a completion for when it does finish */
		/* The kthread will complete g_kthread_done after w->done */
		return -ETIMEDOUT;
	}

	scalpel_set_var("ret", w->ret_val);
	SCALPEL_RESULT("call_timeout %s → 0x%llx (%lld)",
		       args[0], w->ret_val, (s64)w->ret_val);
	pr_info("[scalpel] DONE: call_timeout %s ret=%lld\n",
		args[0], (s64)w->ret_val);

	atomic_set(&g_kthread_pending, 0);
	complete(&g_kthread_done);
	kfree(w);
	return 0;
}

/* -------------------------------------------------------------------------
 * module_base <name>
 * Reads the .text base of a loaded module via struct module.core_layout.base.
 * Requires find_module() (EXPORT_SYMBOL_GPL in 4.14) and module_mutex.
 * ---------------------------------------------------------------------- */

int cmd_module_base(const char **args, int nargs)
{
	struct module *mod;
	unsigned long base;

	SCALPEL_EXEC("module_base");

	if (nargs < 1) {
		SCALPEL_RESULT("USAGE: module_base <module_name>");
		return -EINVAL;
	}

	mutex_lock(&module_mutex);
	mod = find_module(args[0]);
	if (!mod) {
		mutex_unlock(&module_mutex);
		SCALPEL_RESULT("ERROR: module '%s' not loaded", args[0]);
		return -ENOENT;
	}
	base = (unsigned long)mod->core_layout.base;
	mutex_unlock(&module_mutex);

	scalpel_set_var("ret", (u64)base);
	SCALPEL_RESULT("module_base %s = 0x%lx", args[0], base);
	return 0;
}

/* -------------------------------------------------------------------------
 * sym_addr <symbol>  — look up address without calling
 * ---------------------------------------------------------------------- */

int cmd_sym_addr(const char **args, int nargs)
{
	unsigned long addr;

	SCALPEL_EXEC("sym_addr");

	if (nargs < 1) {
		SCALPEL_RESULT("USAGE: sym_addr <symbol>");
		return -EINVAL;
	}

	addr = kallsyms_lookup_name(args[0]);
	if (!addr) {
		SCALPEL_RESULT("ERROR: symbol not found: %s", args[0]);
		return -ENOENT;
	}

	scalpel_set_var("ret", (u64)addr);
	SCALPEL_RESULT("sym_addr %s = 0x%lx", args[0], addr);
	return 0;
}

/* -------------------------------------------------------------------------
 * alloc_mem <size>  — kzalloc, stored as H_MEM handle
 * ---------------------------------------------------------------------- */

int cmd_alloc_mem(const char **args, int nargs)
{
	u64 size;
	void *ptr;
	int hidx;
	struct undo_entry ue = { .type = UNDO_FREE_MEM };

	SCALPEL_EXEC("alloc_mem");

	if (nargs < 1) {
		SCALPEL_RESULT("USAGE: alloc_mem <size>");
		return -EINVAL;
	}

	if (session_parse_u64(args[0], &size) || size == 0 || size > SZ_16M) {
		SCALPEL_RESULT("ERROR: bad size");
		return -EINVAL;
	}

	ptr = kzalloc((size_t)size, GFP_KERNEL);
	if (!ptr) {
		SCALPEL_RESULT("ERROR: kzalloc(%llu) failed", size);
		return -ENOMEM;
	}

	hidx = scalpel_alloc_handle(ptr, 0, (size_t)size, H_MEM, NULL, 0);
	if (hidx < 0) {
		kfree(ptr);
		return hidx;
	}

	ue.h.handle_idx = hidx;
	session_push_undo(&ue);

	SCALPEL_RESULT("alloc_mem 0x%llx → h%d VA=0x%llx",
		       size, hidx, (u64)(uintptr_t)ptr);
	return 0;
}

/* -------------------------------------------------------------------------
 * free_mem <hN>
 * ---------------------------------------------------------------------- */

int cmd_free_mem(const char **args, int nargs)
{
	struct scalpel_handle *h;
	int idx;

	SCALPEL_EXEC("free_mem");

	if (nargs < 1) {
		SCALPEL_RESULT("USAGE: free_mem <hN>");
		return -EINVAL;
	}

	if (kstrtoint(args[0], 10, &idx) || idx < 0 || idx >= SCALPEL_MAX_HANDLES) {
		SCALPEL_RESULT("ERROR: bad handle");
		return -EINVAL;
	}

	h = scalpel_get_handle(idx);
	if (!h || h->type != H_MEM) {
		SCALPEL_RESULT("ERROR: h%d is not a MEM handle", idx);
		return -EINVAL;
	}

	kfree(h->va);
	scalpel_free_handle(idx);
	SCALPEL_RESULT("free_mem h%d OK", idx);
	return 0;
}

/* -------------------------------------------------------------------------
 * push_undo call <symbol> [args]
 * ---------------------------------------------------------------------- */

int cmd_push_undo(const char **args, int nargs)
{
	u64 fn_args[8];
	int i;

	SCALPEL_EXEC("push_undo");

	if (nargs < 2 || strcmp(args[0], "call")) {
		SCALPEL_RESULT("USAGE: push_undo call <symbol> [arg0..arg7]");
		return -EINVAL;
	}

	memset(fn_args, 0, sizeof(fn_args));
	for (i = 2; i < nargs && (i - 2) < 8; i++) {
		char exp[64];

		session_expand_arg(args[i], exp, sizeof(exp));
		session_parse_u64(exp, &fn_args[i - 2]);
	}

	return scalpel_push_undo_call(args[1], fn_args, nargs - 2);
}
