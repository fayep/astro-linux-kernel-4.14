/* SPDX-License-Identifier: GPL-2.0 */
/*
 * scalpel.h — public API for Scalpel kernel REPL helper modules
 *
 * Helper modules (e.g. scalpel_wifi.ko) include this header, register
 * their commands at module_init, and unregister at module_exit.
 *
 * Scalpel holds a module reference (try_module_get) on every registered
 * owner until all its commands are unregistered AND no undo entries
 * point into it.  rmmod of a helper will return -EBUSY until then.
 */
#ifndef _SCALPEL_H_
#define _SCALPEL_H_

#include <linux/types.h>
#include <linux/module.h>
#include <linux/device.h>

/* ------------------------------------------------------------------ */
/* Handle table                                                        */
/* ------------------------------------------------------------------ */

#define SCALPEL_MAX_HANDLES 16

enum scalpel_handle_type {
	H_EMPTY = 0,
	H_IOMEM,   /* ioremap / of_iomap result          */
	H_MEM,     /* kmalloc result                      */
	H_DMA,     /* dma_alloc_coherent result           */
	H_DEV,     /* struct device * from dev_find       */
	H_CLK,     /* struct clk *                        */
	H_REG,     /* struct regulator *                  */
};

/* Aliases for helper modules that prefer the SCALPEL_HANDLE_ prefix */
#define SCALPEL_HANDLE_EMPTY  H_EMPTY
#define SCALPEL_HANDLE_IOMEM  H_IOMEM
#define SCALPEL_HANDLE_MEM    H_MEM
#define SCALPEL_HANDLE_DMA    H_DMA
#define SCALPEL_HANDLE_DEV    H_DEV
#define SCALPEL_HANDLE_CLK    H_CLK
#define SCALPEL_HANDLE_REG    H_REG

struct scalpel_handle {
	enum scalpel_handle_type type;
	void        *va;       /* virtual address / object pointer    */
	phys_addr_t  pa;       /* physical address (DMA/IOMEM)        */
	size_t       size;     /* allocation size                     */
	struct device *dev;    /* owning device (DMA handles)         */
	dma_addr_t   dma_pa;  /* bus address returned by dma_alloc   */
};

/* ------------------------------------------------------------------ */
/* Command descriptor                                                  */
/* ------------------------------------------------------------------ */

/**
 * struct scalpel_cmd - describes one command provided by a helper module
 * @name:      command name as typed in the REPL (e.g. "wlan_csr_ioremap")
 * @fn:        implementation; args[0..nargs-1] are whitespace-separated tokens
 *             from the command line (already variable-expanded).
 *             Returns 0 on success, negative errno on failure.
 * @undo_sym:  if non-NULL, scalpel automatically pushes a UNDO_CALL entry
 *             after a successful fn() call.  The undo calls the function
 *             named by undo_sym with undo_args[0..3].
 *             Set NULL if the command manages its own undo (or has none).
 * @undo_args: arguments for the auto-undo call (up to 4 x u64)
 */
struct scalpel_cmd {
	const char  *name;
	int        (*fn)(const char **args, int nargs);
	const char  *undo_sym;
	u64          undo_args[4];
};

/* ------------------------------------------------------------------ */
/* Registration                                                        */
/* ------------------------------------------------------------------ */

/**
 * scalpel_register_commands - register an array of commands with Scalpel
 * @cmds:  array of struct scalpel_cmd, terminated by { NULL } entry
 * @count: number of valid entries in @cmds
 * @owner: THIS_MODULE of the calling helper module
 *
 * Scalpel holds try_module_get(@owner) for the lifetime of the registration.
 * Returns 0 on success, -ENOSPC if the plugin table is full,
 * -EEXIST if a command name collides with an existing entry.
 */
int  scalpel_register_commands(struct scalpel_cmd *cmds, int count,
			       struct module *owner);

/**
 * scalpel_unregister_commands - remove a previously registered command array
 * @cmds:  same pointer passed to scalpel_register_commands
 * @count: same count
 *
 * Returns -EBUSY if undo entries still reference the owning module.
 * In that case, run "reset_session" or "undo all" first.
 */
void scalpel_unregister_commands(struct scalpel_cmd *cmds, int count);

/* ------------------------------------------------------------------ */
/* Output                                                              */
/* ------------------------------------------------------------------ */

/**
 * scalpel_result_printf - write a line to the result kfifo
 *
 * Safe to call from any process context inside a command function.
 * If the kfifo is full, the output is dropped and the overflow counter
 * is incremented.  Next read of /proc/scalpel/result will be prefixed
 * with "[OVERFLOW: N bytes dropped]\n".
 */
void scalpel_result_printf(const char *fmt, ...);

/* ------------------------------------------------------------------ */
/* Undo stack                                                          */
/* ------------------------------------------------------------------ */

/**
 * scalpel_push_undo_call - push a generic function-call undo entry
 * @sym:   symbol name to call on undo (looked up via kallsyms_lookup_name)
 * @args:  up to 8 u64 arguments
 * @nargs: number of valid args (0-8)
 *
 * If @sym is found, increments the refcount of the module that owns it.
 * Returns 0 on success, -ENOENT if symbol not found, -ENOSPC if undo
 * stack is full (entry dropped; command still ran).
 */
int scalpel_push_undo_call(const char *sym, u64 *args, int nargs);

/* ------------------------------------------------------------------ */
/* Handle table access (for use inside command functions)              */
/* ------------------------------------------------------------------ */

/**
 * scalpel_alloc_handle - allocate a free slot in the handle table
 * @va:     virtual address / object pointer
 * @pa:     physical address (0 if not applicable)
 * @size:   allocation size (0 if not applicable)
 * @type:   handle type
 * @dev:    associated struct device (NULL if not applicable)
 * @dma_pa: DMA bus address (0 if not applicable)
 *
 * Returns handle index (0-15) on success, -ENOSPC if all slots are used.
 * Also stores the index in the session $ret variable and writes
 * "[handle N]" to the result buffer.
 */
int scalpel_alloc_handle(void *va, phys_addr_t pa, size_t size,
			 enum scalpel_handle_type type,
			 struct device *dev, dma_addr_t dma_pa);

/**
 * scalpel_get_handle - look up a handle by index
 * Returns pointer to the slot (check slot->type != H_EMPTY), or NULL
 * if idx is out of range.  The returned pointer is valid until the next
 * scalpel_free_handle() call on the same index.
 */
struct scalpel_handle *scalpel_get_handle(int idx);

/**
 * scalpel_free_handle - clear a handle slot
 * Does NOT perform any cleanup (iounmap, dma_free, etc.) — the caller
 * must do that before calling this.
 */
void scalpel_free_handle(int idx);

/**
 * scalpel_find_dev_handle - find a H_DEV handle by device name
 * Searches the handle table for a H_DEV slot whose dev->kobj.name
 * matches @dev_name.  Returns the handle index, or -ENOENT.
 * Convenience for helper modules that need the wifi pdev without
 * requiring the script to track the handle index.
 */
int scalpel_find_dev_handle(const char *dev_name);

/* ------------------------------------------------------------------ */
/* Variable store                                                       */
/* ------------------------------------------------------------------ */

/**
 * scalpel_set_var - set a named session variable
 * @name: variable name (without '$')
 * @val:  u64 value
 */
void scalpel_set_var(const char *name, u64 val);

/**
 * scalpel_get_var - read a named session variable
 * Returns 0 if the variable has not been set.
 */
u64  scalpel_get_var(const char *name);

/* ------------------------------------------------------------------ */
/* Logging macros (use inside command fn implementations)             */
/* ------------------------------------------------------------------ */

#define SCALPEL_EXEC(cmd) \
	pr_info("[scalpel] EXEC: " cmd "\n")

#define SCALPEL_EXECF(fmt, ...) \
	pr_info("[scalpel] EXEC: " fmt "\n", ##__VA_ARGS__)

#define SCALPEL_DONE(cmd, ret) \
	pr_info("[scalpel] DONE: " cmd " ret=%d\n", (int)(ret))

#define SCALPEL_DONEF(fmt, ret, ...) \
	pr_info("[scalpel] DONE: " fmt " ret=%d\n", ##__VA_ARGS__, (int)(ret))

#define SCALPEL_RESULT(fmt, ...) \
	scalpel_result_printf(fmt "\n", ##__VA_ARGS__)

/* ------------------------------------------------------------------ */
/* Module registration helper macro                                    */
/* ------------------------------------------------------------------ */

/**
 * SCALPEL_MODULE_REGISTER - boilerplate module_init/exit for a helper
 *
 * Usage:
 *   static struct scalpel_cmd my_cmds[] = { ... };
 *   SCALPEL_MODULE_REGISTER(my_cmds, ARRAY_SIZE(my_cmds));
 */
#define SCALPEL_MODULE_REGISTER(cmds_array, count)			\
static int __init scalpel_helper_init(void)				\
{									\
	return scalpel_register_commands(cmds_array, count, THIS_MODULE);\
}									\
static void __exit scalpel_helper_exit(void)				\
{									\
	scalpel_unregister_commands(cmds_array, count);			\
}									\
module_init(scalpel_helper_init);					\
module_exit(scalpel_helper_exit)

#endif /* _SCALPEL_H_ */
