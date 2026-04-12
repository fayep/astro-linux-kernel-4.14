// SPDX-License-Identifier: GPL-2.0
/*
 * scalpel.c — Kernel REPL for hardware bring-up
 *
 * Provides /proc/scalpel/{cmd,result,undo}.
 * Dispatches line-based commands to built-in handlers and registered plugins.
 * See scalpel.h for the API available to helper modules.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/proc_fs.h>
#include <linux/uaccess.h>
#include <linux/kfifo.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/delay.h>
#include <linux/string.h>
#include <linux/ctype.h>

#include "scalpel.h"
#include "session.h"

/*
 * Sentinel errno for assert failures — halts script execution.
 * Not a real kernel errno; we repurpose ECANCELED since it is
 * never returned by anything scalpel calls internally.
 */
#define EASSERTFAIL ECANCELED

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Scalpel kernel REPL for hardware bring-up");
MODULE_AUTHOR("scalpel");

/* =========================================================================
 * Result kfifo
 * ======================================================================= */

#define RESULT_FIFO_SIZE 8192

static DEFINE_KFIFO(result_fifo, char, RESULT_FIFO_SIZE);
static DEFINE_MUTEX(result_mutex);

void scalpel_result_printf(const char *fmt, ...)
{
	va_list ap;
	char buf[256];
	int len;
	unsigned int written;

	va_start(ap, fmt);
	len = vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);

	if (len <= 0)
		return;
	if (len >= sizeof(buf))
		len = sizeof(buf) - 1;

	mutex_lock(&result_mutex);
	written = kfifo_in(&result_fifo, buf, (unsigned int)len);
	if (written < (unsigned int)len)
		atomic_add(len - written, &g_overflow_bytes);
	mutex_unlock(&result_mutex);
}
EXPORT_SYMBOL_GPL(scalpel_result_printf);

/* =========================================================================
 * Named script slots
 * ======================================================================= */

#define SCRIPT_MAX_SLOTS   8
#define SCRIPT_MAX_LINES   64
#define SCRIPT_LINE_LEN    128
#define SCRIPT_NAME_LEN    32

struct script_slot {
	char  name[SCRIPT_NAME_LEN];
	char  lines[SCRIPT_MAX_LINES][SCRIPT_LINE_LEN];
	int   nlines;
	bool  in_use;
};

static struct script_slot g_scripts[SCRIPT_MAX_SLOTS];
static int                g_script_accum = -1; /* index of slot being built */
static DEFINE_MUTEX(g_script_mutex);

static struct script_slot *find_script(const char *name)
{
	int i;

	for (i = 0; i < SCRIPT_MAX_SLOTS; i++) {
		if (g_scripts[i].in_use &&
		    !strcmp(g_scripts[i].name, name))
			return &g_scripts[i];
	}
	return NULL;
}

static struct script_slot *alloc_script(const char *name)
{
	int i;

	for (i = 0; i < SCRIPT_MAX_SLOTS; i++) {
		if (!g_scripts[i].in_use) {
			strncpy(g_scripts[i].name, name, SCRIPT_NAME_LEN - 1);
			g_scripts[i].nlines = 0;
			g_scripts[i].in_use = true;
			return &g_scripts[i];
		}
	}
	return NULL;
}

/* =========================================================================
 * Forward declarations for built-in commands (defined below)
 * ======================================================================= */

/* ops_raw.c */
extern int cmd_ioremap(const char **args, int nargs);
extern int cmd_of_iomap(const char **args, int nargs);
extern int cmd_iounmap(const char **args, int nargs);
extern int cmd_read8(const char **args, int nargs);
extern int cmd_read16(const char **args, int nargs);
extern int cmd_read32(const char **args, int nargs);
extern int cmd_read64(const char **args, int nargs);
extern int cmd_kread32(const char **args, int nargs);
extern int cmd_kread64(const char **args, int nargs);
extern int cmd_write8(const char **args, int nargs);
extern int cmd_write16(const char **args, int nargs);
extern int cmd_write32(const char **args, int nargs);
extern int cmd_write64(const char **args, int nargs);
extern int cmd_memdump(const char **args, int nargs);
extern int cmd_memset_h(const char **args, int nargs);

/* ops_call.c */
extern int cmd_call(const char **args, int nargs);
extern int cmd_call_addr(const char **args, int nargs);
extern int cmd_call_timeout(const char **args, int nargs);
extern int cmd_module_base(const char **args, int nargs);
extern int cmd_sym_addr(const char **args, int nargs);
extern int cmd_alloc_mem(const char **args, int nargs);
extern int cmd_free_mem(const char **args, int nargs);
extern int cmd_push_undo(const char **args, int nargs);

/* ops_dev.c */
extern int cmd_dev_find(const char **args, int nargs);
extern int cmd_dev_release(const char **args, int nargs);
extern int cmd_dma_alloc(const char **args, int nargs);
extern int cmd_dma_free(const char **args, int nargs);
extern int cmd_dma_set_mask(const char **args, int nargs);
extern int cmd_resv_mem_init(const char **args, int nargs);
extern int cmd_clk_get(const char **args, int nargs);
extern int cmd_clk_enable(const char **args, int nargs);
extern int cmd_clk_disable(const char **args, int nargs);
extern int cmd_clk_rate(const char **args, int nargs);
extern int cmd_reg_get(const char **args, int nargs);
extern int cmd_reg_enable(const char **args, int nargs);
extern int cmd_reg_disable(const char **args, int nargs);
extern int cmd_reg_voltage(const char **args, int nargs);

/* =========================================================================
 * Built-in L3 command handlers
 * ======================================================================= */

static int cmd_set(const char **args, int nargs)
{
	const char *varname;
	u64 val;
	char expanded[64];

	if (nargs < 2) {
		SCALPEL_RESULT("USAGE: set $<name> <val>");
		return -EINVAL;
	}

	varname = args[0];
	if (varname[0] == '$')
		varname++;

	if (session_expand_arg(args[1], expanded, sizeof(expanded)) ||
	    session_parse_u64(expanded, &val)) {
		SCALPEL_RESULT("ERROR: bad value '%s'", args[1]);
		return -EINVAL;
	}

	scalpel_set_var(varname, val);
	SCALPEL_RESULT("set $%s = 0x%llx", varname, val);
	return 0;
}

static int cmd_print(const char **args, int nargs)
{
	int i;
	char line[256] = {0};
	int pos = 0;

	for (i = 0; i < nargs && pos < (int)sizeof(line) - 2; i++) {
		char expanded[64];

		session_expand_arg(args[i], expanded, sizeof(expanded));
		pos += snprintf(line + pos, sizeof(line) - pos - 1,
				"%s%s", i ? " " : "", expanded);
	}
	SCALPEL_RESULT("%s", line);
	return 0;
}

static int cmd_assert_eq(const char **args, int nargs)
{
	u64 v1, v2;
	char e1[64], e2[64];
	const char *msg = nargs >= 3 ? args[2] : "assert_eq";

	if (nargs < 2) {
		SCALPEL_RESULT("USAGE: assert_eq <v1> <v2> [msg]");
		return -EINVAL;
	}

	session_expand_arg(args[0], e1, sizeof(e1));
	session_expand_arg(args[1], e2, sizeof(e2));

	if (session_parse_u64(e1, &v1) || session_parse_u64(e2, &v2)) {
		SCALPEL_RESULT("ASSERT ERROR: could not parse args");
		return -EINVAL;
	}

	if (v1 == v2) {
		SCALPEL_RESULT("PASS: %s (0x%llx == 0x%llx)", msg, v1, v2);
		return 0;
	}

	SCALPEL_RESULT("FAIL: %s — got 0x%llx, expected 0x%llx", msg, v1, v2);
	return -EASSERTFAIL; /* causes script execution to halt */
}

static int cmd_assert_ne(const char **args, int nargs)
{
	u64 v1, v2;
	char e1[64], e2[64];
	const char *msg = nargs >= 3 ? args[2] : "assert_ne";

	if (nargs < 2)
		return -EINVAL;

	session_expand_arg(args[0], e1, sizeof(e1));
	session_expand_arg(args[1], e2, sizeof(e2));

	if (session_parse_u64(e1, &v1) || session_parse_u64(e2, &v2))
		return -EINVAL;

	if (v1 != v2) {
		SCALPEL_RESULT("PASS: %s (0x%llx != 0x%llx)", msg, v1, v2);
		return 0;
	}

	SCALPEL_RESULT("FAIL: %s — both 0x%llx", msg, v1);
	return -EASSERTFAIL;
}

static int cmd_sleep_ms(const char **args, int nargs)
{
	u64 ms;

	if (nargs < 1 || session_parse_u64(args[0], &ms)) {
		SCALPEL_RESULT("USAGE: sleep_ms <n>");
		return -EINVAL;
	}
	if (ms > 5000)
		ms = 5000;
	msleep((unsigned int)ms);
	SCALPEL_RESULT("sleep_ms %llu OK", ms);
	return 0;
}

static int cmd_undo(const char **args, int nargs)
{
	return session_pop_undo();
}

static int cmd_reset_session(const char **args, int nargs)
{
	pr_info("[scalpel] reset_session\n");

	/* Wait for any pending kthread */
	if (atomic_read(&g_kthread_pending)) {
		long r = wait_for_completion_timeout(&g_kthread_done, 5 * HZ);
		if (!r)
			pr_warn("[scalpel] reset_session: kthread still running after 5s\n");
		atomic_set(&g_kthread_pending, 0);
	}

	session_unwind();
	session_handles_reset();
	session_vars_reset();

	SCALPEL_RESULT("reset_session: undo stack drained, handles cleared, vars reset");
	return 0;
}

static int cmd_script_begin(const char **args, int nargs)
{
	struct script_slot *slot;

	if (nargs < 1) {
		SCALPEL_RESULT("USAGE: script_begin <name>");
		return -EINVAL;
	}

	mutex_lock(&g_script_mutex);

	/* Replace existing slot with same name */
	slot = find_script(args[0]);
	if (slot) {
		slot->nlines = 0;
	} else {
		slot = alloc_script(args[0]);
		if (!slot) {
			mutex_unlock(&g_script_mutex);
			SCALPEL_RESULT("ERROR: no free script slots");
			return -ENOSPC;
		}
	}

	g_script_accum = (int)(slot - g_scripts);
	mutex_unlock(&g_script_mutex);

	SCALPEL_RESULT("script_begin '%s'", args[0]);
	return 0;
}

static int cmd_script_end(const char **args, int nargs)
{
	mutex_lock(&g_script_mutex);
	if (g_script_accum < 0) {
		mutex_unlock(&g_script_mutex);
		SCALPEL_RESULT("ERROR: no script_begin active");
		return -EINVAL;
	}
	SCALPEL_RESULT("script_end '%s' (%d lines)",
		       g_scripts[g_script_accum].name,
		       g_scripts[g_script_accum].nlines);
	g_script_accum = -1;
	mutex_unlock(&g_script_mutex);
	return 0;
}

/* Forward declaration — execute_line is defined below */
static int execute_line(const char *line);

static int cmd_script_run(const char **args, int nargs)
{
	struct script_slot *slot;
	int i, ret = 0;

	if (nargs < 1) {
		SCALPEL_RESULT("USAGE: script_run <name>");
		return -EINVAL;
	}

	mutex_lock(&g_script_mutex);
	slot = find_script(args[0]);
	mutex_unlock(&g_script_mutex);

	if (!slot) {
		SCALPEL_RESULT("ERROR: script '%s' not found", args[0]);
		return -ENOENT;
	}

	SCALPEL_RESULT("--- script_run '%s' ---", args[0]);
	for (i = 0; i < slot->nlines; i++) {
		ret = execute_line(slot->lines[i]);
		if (ret == -EASSERTFAIL) {
			SCALPEL_RESULT("--- script '%s' halted at line %d ---",
				       args[0], i + 1);
			break;
		}
	}
	SCALPEL_RESULT("--- script_run '%s' done ret=%d ---", args[0], ret);
	return ret;
}

/* =========================================================================
 * Built-in command table
 * ======================================================================= */

struct builtin_cmd {
	const char *name;
	int (*fn)(const char **args, int nargs);
};

static struct builtin_cmd g_builtins[] = {
	/* L0 */
	{ "ioremap",      cmd_ioremap      },
	{ "of_iomap",     cmd_of_iomap     },
	{ "iounmap",      cmd_iounmap      },
	{ "read8",        cmd_read8        },
	{ "read16",       cmd_read16       },
	{ "read32",       cmd_read32       },
	{ "read64",       cmd_read64       },
	{ "kread32",      cmd_kread32      },
	{ "kread64",      cmd_kread64      },
	{ "write8",       cmd_write8       },
	{ "write16",      cmd_write16      },
	{ "write32",      cmd_write32      },
	{ "write64",      cmd_write64      },
	{ "memdump",      cmd_memdump      },
	{ "memset",       cmd_memset_h     },
	/* L1 */
	{ "call",         cmd_call         },
	{ "call_addr",    cmd_call_addr    },
	{ "call_timeout", cmd_call_timeout },
	{ "module_base",  cmd_module_base  },
	{ "sym_addr",     cmd_sym_addr     },
	{ "alloc_mem",    cmd_alloc_mem    },
	{ "free_mem",     cmd_free_mem     },
	{ "push_undo",    cmd_push_undo    },
	/* L2 */
	{ "dev_find",     cmd_dev_find     },
	{ "dev_release",  cmd_dev_release  },
	{ "dma_alloc",    cmd_dma_alloc    },
	{ "dma_free",     cmd_dma_free     },
	{ "dma_set_mask", cmd_dma_set_mask },
	{ "resv_mem_init",cmd_resv_mem_init},
	{ "clk_get",      cmd_clk_get      },
	{ "clk_enable",   cmd_clk_enable   },
	{ "clk_disable",  cmd_clk_disable  },
	{ "clk_rate",     cmd_clk_rate     },
	{ "reg_get",      cmd_reg_get      },
	{ "reg_enable",   cmd_reg_enable   },
	{ "reg_disable",  cmd_reg_disable  },
	{ "reg_voltage",  cmd_reg_voltage  },
	/* L3 */
	{ "set",           cmd_set          },
	{ "print",         cmd_print        },
	{ "assert_eq",     cmd_assert_eq    },
	{ "assert_ne",     cmd_assert_ne    },
	{ "sleep_ms",      cmd_sleep_ms     },
	{ "undo",          cmd_undo         },
	{ "reset_session", cmd_reset_session},
	{ "script_begin",  cmd_script_begin },
	{ "script_end",    cmd_script_end   },
	{ "script_run",    cmd_script_run   },
};

/* =========================================================================
 * Command dispatch and line execution
 * ======================================================================= */

/* Tokenise line into args array.  Returns token count. */
static int tokenise(char *line, const char **args, int maxargs)
{
	int n = 0;
	char *p = line;

	while (*p && n < maxargs) {
		while (*p && isspace((unsigned char)*p))
			p++;
		if (!*p)
			break;
		args[n++] = p;
		while (*p && !isspace((unsigned char)*p))
			p++;
		if (*p)
			*p++ = '\0';
	}
	return n;
}

/* Expand variables in all args in-place.
 * We expand into static per-arg buffers — 16 args × 64 bytes. */
#define MAX_ARGS 16
static char arg_bufs[MAX_ARGS][64];

static int expand_args(const char **args, int nargs)
{
	int i;

	for (i = 0; i < nargs && i < MAX_ARGS; i++) {
		if (session_expand_arg(args[i], arg_bufs[i], sizeof(arg_bufs[i])))
			return -EINVAL;
		args[i] = arg_bufs[i];
	}
	return 0;
}

static int execute_line(const char *line)
{
	char buf[SCRIPT_LINE_LEN];
	const char *args[MAX_ARGS];
	int nargs, i;
	struct builtin_cmd *bc;

	/* Strip leading whitespace and skip comments/empty */
	while (*line && isspace((unsigned char)*line))
		line++;
	if (!*line || *line == '#')
		return 0;

	strncpy(buf, line, sizeof(buf) - 1);
	buf[sizeof(buf) - 1] = '\0';

	nargs = tokenise(buf, args, MAX_ARGS);
	if (nargs == 0)
		return 0;

	/* If accumulating a script, add to slot (except script_end) */
	if (g_script_accum >= 0 && strcmp(args[0], "script_end")) {
		struct script_slot *slot = &g_scripts[g_script_accum];

		if (slot->nlines < SCRIPT_MAX_LINES) {
			strncpy(slot->lines[slot->nlines], line,
				SCRIPT_LINE_LEN - 1);
			slot->nlines++;
		} else {
			SCALPEL_RESULT("WARN: script '%s' full (%d lines max)",
				       slot->name, SCRIPT_MAX_LINES);
		}
		/* script_begin/end commands still execute even while accumulating */
		if (strcmp(args[0], "script_begin") &&
		    strcmp(args[0], "script_run"))
			return 0;
	}

	/* Expand variables in args (for most commands; some like 'set' handle
	 * their own expansion for the value arg) */
	if (strcmp(args[0], "set") && strcmp(args[0], "push_undo"))
		expand_args(args + 1, nargs - 1);

	/* EXEC log — logged before dispatch so pstore captures it */
	pr_info("[scalpel] EXEC: %s\n", line);

	/* Search built-in table */
	for (i = 0; i < ARRAY_SIZE(g_builtins); i++) {
		if (!strcmp(g_builtins[i].name, args[0]))
			return g_builtins[i].fn(args + 1, nargs - 1);
	}

	/* Search plugin table */
	{
		int ret = scalpel_dispatch(args[0], args + 1, nargs - 1);

		if (ret != -ENOENT)
			return ret;
	}

	SCALPEL_RESULT("ERROR: unknown command '%s'", args[0]);
	return -ENOENT;
}

/* =========================================================================
 * procfs — /proc/scalpel/cmd write handler
 * ======================================================================= */

/* Line accumulation buffer — shared, single-user (procfs serialises writes) */
static char g_line_buf[SCRIPT_LINE_LEN];
static int  g_line_pos;

static ssize_t cmd_write(struct file *f, const char __user *ubuf,
			 size_t len, loff_t *off)
{
	char kbuf[256];
	size_t chunk, i;
	ssize_t written = 0;

	if (atomic_read(&g_kthread_pending)) {
		scalpel_result_printf("[BUSY: kthread pending]\n");
		return -EBUSY;
	}

	while (len > 0) {
		chunk = min(len, sizeof(kbuf) - 1);
		if (copy_from_user(kbuf, ubuf + written, chunk))
			return -EFAULT;
		kbuf[chunk] = '\0';

		for (i = 0; i < chunk; i++) {
			char c = kbuf[i];

			if (c == '\n' || c == '\r') {
				if (g_line_pos > 0) {
					g_line_buf[g_line_pos] = '\0';
					execute_line(g_line_buf);
					g_line_pos = 0;
				}
			} else if (g_line_pos < SCRIPT_LINE_LEN - 1) {
				g_line_buf[g_line_pos++] = c;
			}
		}

		written += chunk;
		len     -= chunk;
	}

	/* Flush partial line (happens when user does echo without newline) */
	if (g_line_pos > 0) {
		g_line_buf[g_line_pos] = '\0';
		execute_line(g_line_buf);
		g_line_pos = 0;
	}

	return (ssize_t)(written + len); /* report all bytes consumed */
}

static const struct file_operations cmd_fops = {
	.owner = THIS_MODULE,
	.write = cmd_write,
};

/* =========================================================================
 * procfs — /proc/scalpel/result read handler
 * ======================================================================= */

static ssize_t result_read(struct file *f, char __user *ubuf,
			   size_t len, loff_t *off)
{
	char tmp[256];
	int overflow, out = 0;
	unsigned int copied;

	/* Prepend overflow notice if any */
	overflow = atomic_xchg(&g_overflow_bytes, 0);
	if (overflow > 0) {
		int n = snprintf(tmp, sizeof(tmp),
				 "[OVERFLOW: %d bytes dropped]\n", overflow);
		if ((size_t)n > len)
			n = (int)len;
		if (copy_to_user(ubuf, tmp, n))
			return -EFAULT;
		out += n;
		len -= n;
	}

	if (len == 0)
		return out;

	mutex_lock(&result_mutex);
	if (kfifo_to_user(&result_fifo, ubuf + out, (unsigned int)len, &copied)) {
		mutex_unlock(&result_mutex);
		return -EFAULT;
	}
	mutex_unlock(&result_mutex);

	return out + (ssize_t)copied;
}

static const struct file_operations result_fops = {
	.owner = THIS_MODULE,
	.read  = result_read,
};

/* =========================================================================
 * procfs — /proc/scalpel/undo write handler
 * ======================================================================= */

static ssize_t undo_write(struct file *f, const char __user *ubuf,
			  size_t len, loff_t *off)
{
	char kbuf[16];
	size_t n = min(len, sizeof(kbuf) - 1);

	if (copy_from_user(kbuf, ubuf, n))
		return -EFAULT;
	kbuf[n] = '\0';

	/* Strip trailing newline */
	while (n > 0 && (kbuf[n-1] == '\n' || kbuf[n-1] == '\r'))
		kbuf[--n] = '\0';

	if (!strcmp(kbuf, "1")) {
		session_pop_undo();
	} else if (!strcmp(kbuf, "all")) {
		session_unwind();
	} else {
		scalpel_result_printf("ERROR: write '1' (pop one) or 'all' (unwind)\n");
		return -EINVAL;
	}

	return (ssize_t)len;
}

static const struct file_operations undo_fops = {
	.owner = THIS_MODULE,
	.write = undo_write,
};

/* =========================================================================
 * Module init / exit
 * ======================================================================= */

static struct proc_dir_entry *g_proc_dir;

static int __init scalpel_init(void)
{
	pr_info("[scalpel] loading\n");

	session_handles_init();
	session_undo_init();
	session_vars_init();
	init_completion(&g_kthread_done);

	g_proc_dir = proc_mkdir("scalpel", NULL);
	if (!g_proc_dir) {
		pr_err("[scalpel] failed to create /proc/scalpel\n");
		return -ENOMEM;
	}

	if (!proc_create("cmd",    0220, g_proc_dir, &cmd_fops)    ||
	    !proc_create("result", 0440, g_proc_dir, &result_fops) ||
	    !proc_create("undo",   0220, g_proc_dir, &undo_fops)) {
		proc_remove(g_proc_dir);
		pr_err("[scalpel] failed to create procfs entries\n");
		return -ENOMEM;
	}

	pr_info("[scalpel] ready: /proc/scalpel/{cmd,result,undo}\n");
	return 0;
}

static void __exit scalpel_exit(void)
{
	pr_info("[scalpel] unloading\n");
	proc_remove(g_proc_dir);
	session_unwind();
	session_handles_reset();
	pr_info("[scalpel] done\n");
}

module_init(scalpel_init);
module_exit(scalpel_exit);
