// SPDX-License-Identifier: GPL-2.0
/* ops_raw.c — L0 raw hardware commands: ioremap, read/write, memdump */

#include <linux/kernel.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/slab.h>

#include "scalpel.h"
#include "session.h"

#define MEMDUMP_MAX 4096

/* -------------------------------------------------------------------------
 * Helpers: parse handle index from arg string
 * ---------------------------------------------------------------------- */

static int parse_handle_idx(const char *s)
{
	unsigned long idx;

	if (!s)
		return -EINVAL;

	/* Support "$h0" style or bare "0" */
	if (s[0] == '$' && s[1] == 'h')
		s += 2;

	if (kstrtoul(s, 10, &idx) || idx >= SCALPEL_MAX_HANDLES)
		return -EINVAL;

	return (int)idx;
}

/* -------------------------------------------------------------------------
 * ioremap <pa> <size>
 * ---------------------------------------------------------------------- */

int cmd_ioremap(const char **args, int nargs)
{
	u64 pa, size;
	void __iomem *va;
	int hidx;
	struct undo_entry ue = { .type = UNDO_IOUNMAP };

	SCALPEL_EXEC("ioremap");

	if (nargs < 2) {
		SCALPEL_RESULT("USAGE: ioremap <pa> <size>");
		return -EINVAL;
	}

	if (session_parse_u64(args[0], &pa) || session_parse_u64(args[1], &size)) {
		SCALPEL_RESULT("ERROR: bad arguments");
		return -EINVAL;
	}

	va = ioremap((phys_addr_t)pa, (size_t)size);
	if (!va) {
		SCALPEL_RESULT("ERROR: ioremap(0x%llx, 0x%llx) failed", pa, size);
		return -EIO;
	}

	hidx = scalpel_alloc_handle((void *)va, (phys_addr_t)pa, (size_t)size,
				    H_IOMEM, NULL, 0);
	if (hidx < 0) {
		iounmap(va);
		return hidx;
	}

	ue.h.handle_idx = hidx;
	session_push_undo(&ue);

	SCALPEL_RESULT("ioremap PA=0x%llx size=0x%llx → h%d VA=0x%llx",
		       pa, size, hidx, (u64)(uintptr_t)va);
	return 0;
}

/* -------------------------------------------------------------------------
 * of_iomap <compatible> <index>
 * ---------------------------------------------------------------------- */

int cmd_of_iomap(const char **args, int nargs)
{
	struct device_node *node;
	void __iomem *va;
	struct resource res;
	unsigned long idx_ul = 0;
	int hidx;
	struct undo_entry ue = { .type = UNDO_IOUNMAP };

	SCALPEL_EXEC("of_iomap");

	if (nargs < 1) {
		SCALPEL_RESULT("USAGE: of_iomap <compatible> [index]");
		return -EINVAL;
	}

	if (nargs >= 2)
		kstrtoul(args[1], 10, &idx_ul);

	node = of_find_compatible_node(NULL, NULL, args[0]);
	if (!node) {
		SCALPEL_RESULT("ERROR: no DT node with compatible=%s", args[0]);
		return -ENODEV;
	}

	if (of_address_to_resource(node, (int)idx_ul, &res))
		SCALPEL_RESULT("WARN: of_address_to_resource failed, PA unknown");

	va = of_iomap(node, (int)idx_ul);
	of_node_put(node);

	if (!va) {
		SCALPEL_RESULT("ERROR: of_iomap(%s, %lu) failed", args[0], idx_ul);
		return -EIO;
	}

	hidx = scalpel_alloc_handle((void *)va,
				    (phys_addr_t)res.start,
				    (size_t)resource_size(&res),
				    H_IOMEM, NULL, 0);
	if (hidx < 0) {
		iounmap(va);
		return hidx;
	}

	ue.h.handle_idx = hidx;
	session_push_undo(&ue);

	SCALPEL_RESULT("of_iomap(%s, %lu) → h%d PA=0x%llx VA=0x%llx",
		       args[0], idx_ul, hidx,
		       (u64)res.start, (u64)(uintptr_t)va);
	return 0;
}

/* -------------------------------------------------------------------------
 * iounmap <hN>
 * ---------------------------------------------------------------------- */

int cmd_iounmap(const char **args, int nargs)
{
	struct scalpel_handle *h;
	int idx;

	SCALPEL_EXEC("iounmap");

	if (nargs < 1) {
		SCALPEL_RESULT("USAGE: iounmap <hN>");
		return -EINVAL;
	}

	idx = parse_handle_idx(args[0]);
	if (idx < 0) {
		SCALPEL_RESULT("ERROR: bad handle '%s'", args[0]);
		return -EINVAL;
	}

	h = scalpel_get_handle(idx);
	if (!h || h->type != H_IOMEM) {
		SCALPEL_RESULT("ERROR: h%d is not an IOMEM handle", idx);
		return -EINVAL;
	}

	iounmap(h->va);
	SCALPEL_RESULT("iounmap h%d (PA=0x%llx)", idx, (u64)h->pa);
	scalpel_free_handle(idx);
	return 0;
}

/* -------------------------------------------------------------------------
 * read8/read16/read32/read64 <hN> <offset>
 * ---------------------------------------------------------------------- */

#define DEFINE_READ_CMD(bits, readfn)					\
int cmd_read##bits(const char **args, int nargs)			\
{									\
	struct scalpel_handle *h;					\
	int idx;							\
	u64 offset, val;						\
									\
	SCALPEL_EXEC("read" #bits);					\
									\
	if (nargs < 2) {						\
		SCALPEL_RESULT("USAGE: read" #bits " <hN> <offset>");	\
		return -EINVAL;						\
	}								\
	idx = parse_handle_idx(args[0]);				\
	if (idx < 0 || session_parse_u64(args[1], &offset)) {		\
		SCALPEL_RESULT("ERROR: bad args");			\
		return -EINVAL;						\
	}								\
	h = scalpel_get_handle(idx);					\
	if (!h || h->type != H_IOMEM) {				\
		SCALPEL_RESULT("ERROR: h%d not IOMEM", idx);		\
		return -EINVAL;						\
	}								\
	if (offset + (bits)/8 > h->size) {				\
		SCALPEL_RESULT("ERROR: offset 0x%llx out of range", offset);\
		return -ERANGE;						\
	}								\
	val = (u64)readfn((void __iomem *)(h->va + offset));		\
	scalpel_set_var("ret", val);					\
	SCALPEL_RESULT("h%d[0x%llx] = 0x%0*llx",			\
		       idx, offset, (bits)/4, val);			\
	return 0;							\
}

DEFINE_READ_CMD(8,  readb)
DEFINE_READ_CMD(16, readw)
DEFINE_READ_CMD(32, readl)
DEFINE_READ_CMD(64, readq)

/* -------------------------------------------------------------------------
 * write8/write16/write32/write64 <hN> <offset> <val>
 * ---------------------------------------------------------------------- */

#define DEFINE_WRITE_CMD(bits, writefn)					\
int cmd_write##bits(const char **args, int nargs)			\
{									\
	struct scalpel_handle *h;					\
	int idx;							\
	u64 offset, val;						\
									\
	SCALPEL_EXEC("write" #bits);					\
									\
	if (nargs < 3) {						\
		SCALPEL_RESULT("USAGE: write" #bits " <hN> <off> <val>"); \
		return -EINVAL;						\
	}								\
	idx = parse_handle_idx(args[0]);				\
	if (idx < 0 ||							\
	    session_parse_u64(args[1], &offset) ||			\
	    session_parse_u64(args[2], &val)) {				\
		SCALPEL_RESULT("ERROR: bad args");			\
		return -EINVAL;						\
	}								\
	h = scalpel_get_handle(idx);					\
	if (!h || h->type != H_IOMEM) {				\
		SCALPEL_RESULT("ERROR: h%d not IOMEM", idx);		\
		return -EINVAL;						\
	}								\
	if (offset + (bits)/8 > h->size) {				\
		SCALPEL_RESULT("ERROR: offset 0x%llx out of range", offset);\
		return -ERANGE;						\
	}								\
	writefn((u##bits)val, (void __iomem *)(h->va + offset));	\
	SCALPEL_RESULT("h%d[0x%llx] <- 0x%0*llx",			\
		       idx, offset, (bits)/4, val);			\
	return 0;							\
}

DEFINE_WRITE_CMD(8,  writeb)
DEFINE_WRITE_CMD(16, writew)
DEFINE_WRITE_CMD(32, writel)
DEFINE_WRITE_CMD(64, writeq)

/* -------------------------------------------------------------------------
 * memdump <hN> <offset> <size>  — hex dump, max 4096 bytes
 * ---------------------------------------------------------------------- */

int cmd_memdump(const char **args, int nargs)
{
	struct scalpel_handle *h;
	int idx;
	u64 offset, dumpsize;
	u8 *ptr;
	u64 i;

	SCALPEL_EXEC("memdump");

	if (nargs < 3) {
		SCALPEL_RESULT("USAGE: memdump <hN> <offset> <size>");
		return -EINVAL;
	}

	idx = parse_handle_idx(args[0]);
	if (idx < 0 ||
	    session_parse_u64(args[1], &offset) ||
	    session_parse_u64(args[2], &dumpsize)) {
		SCALPEL_RESULT("ERROR: bad args");
		return -EINVAL;
	}

	h = scalpel_get_handle(idx);
	if (!h || h->type != H_IOMEM) {
		SCALPEL_RESULT("ERROR: h%d not IOMEM", idx);
		return -EINVAL;
	}

	if (dumpsize > MEMDUMP_MAX)
		dumpsize = MEMDUMP_MAX;
	if (offset + dumpsize > h->size)
		dumpsize = h->size - offset;

	ptr = (u8 *)h->va + offset;
	SCALPEL_RESULT("dump h%d offset=0x%llx size=0x%llx:", idx, offset, dumpsize);

	for (i = 0; i < dumpsize; i += 16) {
		char line[80];
		int pos = 0;
		u64 j;

		pos += snprintf(line + pos, sizeof(line) - pos,
				"%04llx: ", offset + i);
		for (j = 0; j < 16 && i + j < dumpsize; j++)
			pos += snprintf(line + pos, sizeof(line) - pos,
					"%02x ", ptr[i + j]);
		scalpel_result_printf("%s\n", line);
	}

	return 0;
}

/* -------------------------------------------------------------------------
 * kread32 <addr>  /  kread64 <addr>
 * Read from an arbitrary kernel virtual address (module data, globals, etc.)
 * addr supports $ret+<offset> arithmetic for use after module_base.
 * ---------------------------------------------------------------------- */

int cmd_kread32(const char **args, int nargs)
{
	u64 addr;
	u32 val;

	SCALPEL_EXEC("kread32");

	if (nargs < 1) {
		SCALPEL_RESULT("USAGE: kread32 <kva>");
		return -EINVAL;
	}
	if (session_parse_u64(args[0], &addr)) {
		SCALPEL_RESULT("ERROR: bad address");
		return -EINVAL;
	}
	val = *(volatile u32 *)(uintptr_t)addr;
	scalpel_set_var("ret", (u64)val);
	SCALPEL_RESULT("kread32 0x%llx = 0x%08x (%u)", addr, val, val);
	return 0;
}

int cmd_kread64(const char **args, int nargs)
{
	u64 addr, val;

	SCALPEL_EXEC("kread64");

	if (nargs < 1) {
		SCALPEL_RESULT("USAGE: kread64 <kva>");
		return -EINVAL;
	}
	if (session_parse_u64(args[0], &addr)) {
		SCALPEL_RESULT("ERROR: bad address");
		return -EINVAL;
	}
	val = *(volatile u64 *)(uintptr_t)addr;
	scalpel_set_var("ret", val);
	SCALPEL_RESULT("kread64 0x%llx = 0x%016llx", addr, val);
	return 0;
}

/* -------------------------------------------------------------------------
 * memset <hN> <offset> <size> <val>
 * ---------------------------------------------------------------------- */

int cmd_memset_h(const char **args, int nargs)
{
	struct scalpel_handle *h;
	int idx;
	u64 offset, sz, val;

	SCALPEL_EXEC("memset");

	if (nargs < 4) {
		SCALPEL_RESULT("USAGE: memset <hN> <offset> <size> <val>");
		return -EINVAL;
	}

	idx = parse_handle_idx(args[0]);
	if (idx < 0 ||
	    session_parse_u64(args[1], &offset) ||
	    session_parse_u64(args[2], &sz) ||
	    session_parse_u64(args[3], &val)) {
		SCALPEL_RESULT("ERROR: bad args");
		return -EINVAL;
	}

	h = scalpel_get_handle(idx);
	if (!h || (h->type != H_IOMEM && h->type != H_MEM && h->type != H_DMA)) {
		SCALPEL_RESULT("ERROR: h%d not a memory handle", idx);
		return -EINVAL;
	}

	if (offset + sz > h->size) {
		SCALPEL_RESULT("ERROR: range out of bounds");
		return -ERANGE;
	}

	memset((u8 *)h->va + offset, (int)(val & 0xff), (size_t)sz);
	SCALPEL_RESULT("memset h%d[0x%llx..+0x%llx] = 0x%02llx", idx, offset, sz, val & 0xff);
	return 0;
}
