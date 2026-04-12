// SPDX-License-Identifier: GPL-2.0
/* session.c — handle table, undo stack, variables, plugin table, arg parsing */

#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/mutex.h>
#include <linux/io.h>
#include <linux/dma-mapping.h>
#include <linux/clk.h>
#include <linux/regulator/consumer.h>
#include <linux/platform_device.h>
#include <linux/kallsyms.h>

#include "scalpel.h"
#include "session.h"

/* =========================================================================
 * Handle table
 * ======================================================================= */

struct scalpel_handle g_handles[SCALPEL_MAX_HANDLES];
DEFINE_MUTEX(g_handle_mutex);

void session_handles_init(void)
{
	memset(g_handles, 0, sizeof(g_handles));
}

void session_handles_reset(void)
{
	int i;

	mutex_lock(&g_handle_mutex);
	for (i = 0; i < SCALPEL_MAX_HANDLES; i++) {
		struct scalpel_handle *h = &g_handles[i];
		if (h->type == H_EMPTY)
			continue;
		/* Best-effort cleanup — commands should have unwound via undo */
		switch (h->type) {
		case H_IOMEM:
			iounmap(h->va);
			break;
		case H_MEM:
			kfree(h->va);
			break;
		case H_DMA:
			if (h->dev)
				dma_free_coherent(h->dev, h->size, h->va, h->dma_pa);
			break;
		case H_DEV:
			put_device((struct device *)h->va);
			break;
		case H_CLK:
			clk_put((struct clk *)h->va);
			break;
		case H_REG:
			regulator_put((struct regulator *)h->va);
			break;
		default:
			break;
		}
		memset(h, 0, sizeof(*h));
	}
	mutex_unlock(&g_handle_mutex);
}

int scalpel_alloc_handle(void *va, phys_addr_t pa, size_t size,
			 enum scalpel_handle_type type,
			 struct device *dev, dma_addr_t dma_pa)
{
	int i;

	mutex_lock(&g_handle_mutex);
	for (i = 0; i < SCALPEL_MAX_HANDLES; i++) {
		if (g_handles[i].type == H_EMPTY) {
			g_handles[i].va     = va;
			g_handles[i].pa     = pa;
			g_handles[i].size   = size;
			g_handles[i].type   = type;
			g_handles[i].dev    = dev;
			g_handles[i].dma_pa = dma_pa;
			mutex_unlock(&g_handle_mutex);
			scalpel_set_var("ret", (u64)i);
			scalpel_result_printf("[handle %d]\n", i);
			return i;
		}
	}
	mutex_unlock(&g_handle_mutex);
	scalpel_result_printf("[ERROR: handle table full]\n");
	return -ENOSPC;
}
EXPORT_SYMBOL_GPL(scalpel_alloc_handle);

struct scalpel_handle *scalpel_get_handle(int idx)
{
	if (idx < 0 || idx >= SCALPEL_MAX_HANDLES)
		return NULL;
	return &g_handles[idx];
}
EXPORT_SYMBOL_GPL(scalpel_get_handle);

void scalpel_free_handle(int idx)
{
	if (idx < 0 || idx >= SCALPEL_MAX_HANDLES)
		return;
	mutex_lock(&g_handle_mutex);
	memset(&g_handles[idx], 0, sizeof(g_handles[idx]));
	mutex_unlock(&g_handle_mutex);
}
EXPORT_SYMBOL_GPL(scalpel_free_handle);

int scalpel_find_dev_handle(const char *needle)
{
	int i;

	mutex_lock(&g_handle_mutex);
	for (i = 0; i < SCALPEL_MAX_HANDLES; i++) {
		struct scalpel_handle *h = &g_handles[i];
		if (h->type == H_DEV && h->va) {
			struct device *dev = (struct device *)h->va;
			if (strcmp(dev_name(dev), needle) == 0) {
				mutex_unlock(&g_handle_mutex);
				return i;
			}
		}
	}
	mutex_unlock(&g_handle_mutex);
	return -ENOENT;
}
EXPORT_SYMBOL_GPL(scalpel_find_dev_handle);

/* =========================================================================
 * Undo stack
 * ======================================================================= */

struct undo_entry g_undo_stack[SCALPEL_UNDO_MAX];
int g_undo_top;
DEFINE_MUTEX(g_undo_mutex);

void session_undo_init(void)
{
	memset(g_undo_stack, 0, sizeof(g_undo_stack));
	g_undo_top = 0;
}

int session_push_undo(struct undo_entry *e)
{
	mutex_lock(&g_undo_mutex);
	if (g_undo_top >= SCALPEL_UNDO_MAX) {
		mutex_unlock(&g_undo_mutex);
		pr_warn("[scalpel] undo stack full — entry dropped\n");
		return -ENOSPC;
	}
	g_undo_stack[g_undo_top++] = *e;
	mutex_unlock(&g_undo_mutex);
	return 0;
}

/* Execute the undo action described by an entry */
static void execute_undo_entry(struct undo_entry *e)
{
	typedef u64 (*fn8_t)(u64, u64, u64, u64, u64, u64, u64, u64);
	struct scalpel_handle *h;

	switch (e->type) {
	case UNDO_IOUNMAP:
		h = scalpel_get_handle(e->h.handle_idx);
		if (h && h->type == H_IOMEM) {
			iounmap(h->va);
			scalpel_free_handle(e->h.handle_idx);
			pr_info("[scalpel] undo: iounmap h%d\n", e->h.handle_idx);
		}
		break;

	case UNDO_FREE_MEM:
		h = scalpel_get_handle(e->h.handle_idx);
		if (h && h->type == H_MEM) {
			kfree(h->va);
			scalpel_free_handle(e->h.handle_idx);
			pr_info("[scalpel] undo: kfree h%d\n", e->h.handle_idx);
		}
		break;

	case UNDO_DMA_FREE:
		h = scalpel_get_handle(e->h.handle_idx);
		if (h && h->type == H_DMA && h->dev) {
			dma_free_coherent(h->dev, h->size, h->va, h->dma_pa);
			scalpel_free_handle(e->h.handle_idx);
			pr_info("[scalpel] undo: dma_free h%d\n", e->h.handle_idx);
		}
		break;

	case UNDO_CLK_DISABLE:
		h = scalpel_get_handle(e->h.handle_idx);
		if (h && h->type == H_CLK)
			clk_disable_unprepare((struct clk *)h->va);
		break;

	case UNDO_CLK_PUT:
		h = scalpel_get_handle(e->h.handle_idx);
		if (h && h->type == H_CLK) {
			clk_put((struct clk *)h->va);
			scalpel_free_handle(e->h.handle_idx);
		}
		break;

	case UNDO_REG_DISABLE:
		h = scalpel_get_handle(e->h.handle_idx);
		if (h && h->type == H_REG)
			regulator_disable((struct regulator *)h->va);
		break;

	case UNDO_REG_PUT:
		h = scalpel_get_handle(e->h.handle_idx);
		if (h && h->type == H_REG) {
			regulator_put((struct regulator *)h->va);
			scalpel_free_handle(e->h.handle_idx);
		}
		break;

	case UNDO_DEV_RELEASE:
		h = scalpel_get_handle(e->h.handle_idx);
		if (h && h->type == H_DEV) {
			put_device((struct device *)h->va);
			scalpel_free_handle(e->h.handle_idx);
		}
		break;

	case UNDO_PLATFORM_DRV_UNREG:
		if (e->pdrv.drv) {
			platform_driver_unregister(e->pdrv.drv);
			pr_info("[scalpel] undo: platform_driver_unregister\n");
		}
		break;

	case UNDO_CALL:
		if (e->call.fn_addr) {
			pr_info("[scalpel] undo: call 0x%lx\n", e->call.fn_addr);
			((fn8_t)e->call.fn_addr)(
				e->call.args[0], e->call.args[1],
				e->call.args[2], e->call.args[3],
				e->call.args[4], e->call.args[5],
				e->call.args[6], e->call.args[7]);
			if (e->call.mod)
				module_put(e->call.mod);
		}
		break;
	}
}

int session_pop_undo(void)
{
	struct undo_entry e;

	mutex_lock(&g_undo_mutex);
	if (g_undo_top == 0) {
		mutex_unlock(&g_undo_mutex);
		scalpel_result_printf("[undo: stack empty]\n");
		return -ENOENT;
	}
	e = g_undo_stack[--g_undo_top];
	mutex_unlock(&g_undo_mutex);

	execute_undo_entry(&e);
	return 0;
}

void session_unwind(void)
{
	int count = 0;

	while (1) {
		struct undo_entry e;

		mutex_lock(&g_undo_mutex);
		if (g_undo_top == 0) {
			mutex_unlock(&g_undo_mutex);
			break;
		}
		e = g_undo_stack[--g_undo_top];
		mutex_unlock(&g_undo_mutex);

		execute_undo_entry(&e);
		count++;
	}
	pr_info("[scalpel] session_unwind: %d entries executed\n", count);
}

int scalpel_push_undo_call(const char *sym, u64 *args, int nargs)
{
	struct undo_entry e;
	unsigned long addr;
	int i;

	addr = kallsyms_lookup_name(sym);
	if (!addr) {
		pr_warn("[scalpel] push_undo_call: symbol not found: %s\n", sym);
		return -ENOENT;
	}

	memset(&e, 0, sizeof(e));
	e.type          = UNDO_CALL;
	e.call.fn_addr  = addr;
	e.call.nargs    = nargs;
	e.call.mod      = NULL; /* no module ref for generic push_undo_call;
				 * caller must ensure module stays loaded */

	for (i = 0; i < nargs && i < 8; i++)
		e.call.args[i] = args[i];

	return session_push_undo(&e);
}
EXPORT_SYMBOL_GPL(scalpel_push_undo_call);

/* =========================================================================
 * Variable store
 * ======================================================================= */

struct scalpel_var g_vars[SCALPEL_VAR_MAX];
u64 g_var_ret;

void session_vars_init(void)
{
	memset(g_vars, 0, sizeof(g_vars));
	g_var_ret = 0;
}

void session_vars_reset(void)
{
	session_vars_init();
}

void scalpel_set_var(const char *name, u64 val)
{
	int i;

	if (!strcmp(name, "ret")) {
		g_var_ret = val;
		return;
	}

	for (i = 0; i < SCALPEL_VAR_MAX; i++) {
		if (!g_vars[i].set || !strcmp(g_vars[i].name, name)) {
			strncpy(g_vars[i].name, name, SCALPEL_VAR_NAMELEN - 1);
			g_vars[i].val = val;
			g_vars[i].set = true;
			return;
		}
	}
	pr_warn("[scalpel] variable store full, cannot set $%s\n", name);
}
EXPORT_SYMBOL_GPL(scalpel_set_var);

u64 scalpel_get_var(const char *name)
{
	int i;

	if (!strcmp(name, "ret"))
		return g_var_ret;

	for (i = 0; i < SCALPEL_VAR_MAX; i++) {
		if (g_vars[i].set && !strcmp(g_vars[i].name, name))
			return g_vars[i].val;
	}
	return 0;
}
EXPORT_SYMBOL_GPL(scalpel_get_var);

/* =========================================================================
 * Plugin command table
 * ======================================================================= */

struct plugin_entry  g_plugins[SCALPEL_MAX_PLUGIN_CMDS];
int                  g_plugin_count;
DEFINE_MUTEX(g_plugin_mutex);

int scalpel_register_commands(struct scalpel_cmd *cmds, int count,
			      struct module *owner)
{
	int i;

	if (!cmds || count <= 0)
		return -EINVAL;

	mutex_lock(&g_plugin_mutex);

	/* Check for collisions and space */
	for (i = 0; i < count; i++) {
		int j;

		if (!cmds[i].name || !cmds[i].fn) {
			mutex_unlock(&g_plugin_mutex);
			return -EINVAL;
		}
		for (j = 0; j < g_plugin_count; j++) {
			if (!strcmp(g_plugins[j].cmd->name, cmds[i].name)) {
				pr_err("[scalpel] command collision: '%s'\n",
				       cmds[i].name);
				mutex_unlock(&g_plugin_mutex);
				return -EEXIST;
			}
		}
	}

	if (g_plugin_count + count > SCALPEL_MAX_PLUGIN_CMDS) {
		mutex_unlock(&g_plugin_mutex);
		return -ENOSPC;
	}

	if (owner && !try_module_get(owner)) {
		mutex_unlock(&g_plugin_mutex);
		return -ENODEV;
	}

	for (i = 0; i < count; i++) {
		g_plugins[g_plugin_count].cmd   = &cmds[i];
		g_plugins[g_plugin_count].owner = owner;
		g_plugin_count++;
	}

	mutex_unlock(&g_plugin_mutex);
	pr_info("[scalpel] registered %d commands from %s\n",
		count, owner ? module_name(owner) : "core");
	return 0;
}
EXPORT_SYMBOL_GPL(scalpel_register_commands);

void scalpel_unregister_commands(struct scalpel_cmd *cmds, int count)
{
	int i, j;
	struct module *owner = NULL;

	mutex_lock(&g_plugin_mutex);

	for (i = 0; i < count; i++) {
		for (j = 0; j < g_plugin_count; j++) {
			if (g_plugins[j].cmd == &cmds[i]) {
				owner = g_plugins[j].owner;
				/* Shift remaining entries down */
				memmove(&g_plugins[j], &g_plugins[j + 1],
					(g_plugin_count - j - 1) *
					sizeof(g_plugins[0]));
				g_plugin_count--;
				break;
			}
		}
	}

	mutex_unlock(&g_plugin_mutex);

	if (owner)
		module_put(owner);

	pr_info("[scalpel] unregistered %d commands\n", count);
}
EXPORT_SYMBOL_GPL(scalpel_unregister_commands);

/* Look up a command by name: built-in table first, then plugins.
 * Returns function pointer or NULL.  If undo_sym is set, pushes undo after
 * successful call.  Caller holds no locks. */
int scalpel_dispatch(const char *name, const char **args, int nargs)
{
	int i, ret;
	struct scalpel_cmd *cmd = NULL;

	/* Search plugin table */
	mutex_lock(&g_plugin_mutex);
	for (i = 0; i < g_plugin_count; i++) {
		if (!strcmp(g_plugins[i].cmd->name, name)) {
			cmd = g_plugins[i].cmd;
			break;
		}
	}
	mutex_unlock(&g_plugin_mutex);

	if (!cmd)
		return -ENOENT;

	ret = cmd->fn(args, nargs);

	/* Auto-push undo if configured and command succeeded */
	if (ret == 0 && cmd->undo_sym) {
		scalpel_push_undo_call(cmd->undo_sym, cmd->undo_args, 4);
	}

	return ret;
}

/* =========================================================================
 * Argument expansion and parsing
 * ======================================================================= */

int session_expand_arg(const char *token, char *out, size_t outsz)
{
	if (!token || !out || !outsz)
		return -EINVAL;

	if (token[0] != '$') {
		strncpy(out, token, outsz - 1);
		out[outsz - 1] = '\0';
		return 0;
	}

	token++; /* skip '$' */

	/* $hN_va, $hN_pa, $hN_size where N is 0-15 */
	if ((token[0] == 'h') && (token[1] >= '0' && token[1] <= '9')) {
		int idx = token[1] - '0';
		const char *field;

		if (token[2] >= '0' && token[2] <= '9') {
			idx = idx * 10 + (token[2] - '0');
			field = token + 3;
		} else {
			field = token + 2;
		}

		if (idx >= SCALPEL_MAX_HANDLES)
			return -EINVAL;

		if (!strcmp(field, "_va")) {
			snprintf(out, outsz, "0x%llx",
				 (u64)(uintptr_t)g_handles[idx].va);
		} else if (!strcmp(field, "_pa")) {
			snprintf(out, outsz, "0x%llx",
				 (u64)g_handles[idx].pa);
		} else if (!strcmp(field, "_size")) {
			snprintf(out, outsz, "0x%zx", g_handles[idx].size);
		} else {
			/* $hN alone → the index itself */
			snprintf(out, outsz, "%d", idx);
		}
		return 0;
	}

	/* $ret or named variable */
	{
		u64 val = scalpel_get_var(token);
		snprintf(out, outsz, "0x%llx", val);
		return 0;
	}
}

int session_parse_u64(const char *s, u64 *out)
{
	const char *plus;
	u64 a, b;
	char buf[32];
	size_t len;

	if (!s || !out)
		return -EINVAL;

	/* Simple arithmetic: "A+B" */
	plus = strchr(s, '+');
	if (plus) {
		len = min((size_t)(plus - s), sizeof(buf) - 1);
		strncpy(buf, s, len);
		buf[len] = '\0';

		if (kstrtoull(buf, 0, &a))
			return -EINVAL;
		if (kstrtoull(plus + 1, 0, &b))
			return -EINVAL;
		*out = a + b;
		return 0;
	}

	return kstrtoull(s, 0, out) ? -EINVAL : 0;
}

/* =========================================================================
 * Kthread tracking
 * ======================================================================= */

atomic_t g_kthread_pending = ATOMIC_INIT(0);
struct completion g_kthread_done;

/* =========================================================================
 * Overflow counter (defined here, used by scalpel.c result_printf)
 * ======================================================================= */

atomic_t g_overflow_bytes = ATOMIC_INIT(0);
