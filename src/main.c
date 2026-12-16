// SPDX-License-Identifier: GPL-2.0
/*
 * crab-boot M0: take over from iBoot, show the boot screen and check what
 * iBoot handed over (boot_args, CPU state, top of the ADT).
 *
 * With "-v" in the boot arguments (or a CRAB_VERBOSE build) the boot screen
 * is replaced by a text console with the full dump, like macOS verbose boot.
 */

#include "adt.h"
#include "boot_args.h"
#include "console.h"
#include "fb.h"
#include "linux.h"
#include "printf.h"
#include "sysreg.h"
#include "ui.h"
#include "wdt.h"

#ifndef CRAB_VERSION
#define CRAB_VERSION "unknown"
#endif

#ifndef CRAB_VERBOSE
#define CRAB_VERBOSE 0
#endif

/* iBoot does not tell the size of cmdline (see boot_args.h): stop here. */
#define CMDLINE_SCAN_MAX 256

#define COLOR_PANIC_BG 0x5a1016

#ifndef CRAB_LINUX_CMDLINE
#define CRAB_LINUX_CMDLINE ""
#endif

extern char _start[], __stack_top[];

/* start.S: boot progress square at x = index * 64 px (see there). */
void fb_mark(u64 index, const struct boot_args *ba);

static u64 g_load_base;

static void dump_boot_args(const struct boot_args *ba)
{
	printf("boot_args @ %p  revision %u  version %u\n", (const void *)ba,
	       ba->revision, ba->version);
	printf("  virt_base          0x%016llx\n", ba->virt_base);
	printf("  phys_base          0x%016llx\n", ba->phys_base);
	printf("  mem_size           0x%016llx (%llu MiB)\n", ba->mem_size,
	       ba->mem_size >> 20);
	printf("  top_of_kernel_data 0x%016llx\n", ba->top_of_kernel_data);
	printf("  machine_type       0x%08x\n", ba->machine_type);
	printf("  device_tree        0x%016llx (PA 0x%016llx), %u bytes\n",
	       ba->device_tree, ba_kva_to_pa(ba, ba->device_tree),
	       ba->device_tree_size);
	printf("  video base 0x%016llx display %llu\n", ba->video.base,
	       ba->video.display);
	printf("        %llux%llu stride %llu depth 0x%llx\n", ba->video.width,
	       ba->video.height, ba->video.row_bytes, ba->video.depth);
	printf("  cmdline \"%.*s\"\n", 160, ba->cmdline);
}

/* True if the boot arguments contain the space-separated word `arg`. */
static bool cmdline_has(const struct boot_args *ba, const char *arg)
{
	const char *c = ba->cmdline;
	u32 i = 0;

	while (i < CMDLINE_SCAN_MAX && c[i]) {
		while (i < CMDLINE_SCAN_MAX && c[i] == ' ')
			i++;
		u32 k = 0;
		while (arg[k] && i + k < CMDLINE_SCAN_MAX && c[i + k] == arg[k])
			k++;
		if (!arg[k] && (i + k >= CMDLINE_SCAN_MAX || c[i + k] == ' ' ||
				!c[i + k]))
			return true;
		while (i < CMDLINE_SCAN_MAX && c[i] && c[i] != ' ')
			i++;
	}
	return false;
}

static void dump_cpu_state(u64 load_base)
{
	u32 el = current_el();

	printf("cpu: EL%u  MIDR 0x%016llx  MPIDR 0x%016llx\n", el,
	       read_sysreg(MIDR_EL1), read_sysreg(MPIDR_EL1));
	if (el == 2) {
		u64 sctlr = read_sysreg(SCTLR_EL2);
		u64 hcr = read_sysreg(HCR_EL2);
		printf("     SCTLR_EL2 0x%016llx (M=%llu C=%llu I=%llu)\n", sctlr,
		       sctlr & 1, (sctlr >> 2) & 1, (sctlr >> 12) & 1);
		printf("     HCR_EL2   0x%016llx (E2H=%llu TGE=%llu)\n", hcr,
		       (hcr >> 34) & 1, (hcr >> 27) & 1);
	} else {
		printf("     SCTLR_EL1 0x%016llx\n", read_sysreg(SCTLR_EL1));
	}
	printf("     CNTFRQ_EL0 %llu Hz  CNTPCT_EL0 %llu\n",
	       read_sysreg(CNTFRQ_EL0), read_sysreg(CNTPCT_EL0));
	printf("image: loaded at 0x%016llx, stack top %p\n", load_base,
	       (void *)__stack_top);
	if (load_base & 0x7ff)
		printf("WARNING: load base not 2 KiB aligned, exception vectors "
		       "are misplaced\n");
}

static bool is_printable_string(const u8 *v, u32 len)
{
	/* A leading NUL is a number or a blob, not an empty string. */
	if (len < 2 || !v[0] || v[len - 1] != '\0')
		return false;
	for (u32 i = 0; i + 1 < len; i++)
		if (v[i] && (v[i] < 0x20 || v[i] > 0x7e))
			return false;
	return true;
}

/* Serial numbers end up in photos of the screen: do not show them. */
static bool is_private_prop(const char *name)
{
	static const char needle[] = "serial";

	for (u32 i = 0; i + sizeof(needle) - 1 <= ADT_PROP_NAME_LEN && name[i];
	     i++) {
		u32 k = 0;
		while (needle[k] && name[i + k] == needle[k])
			k++;
		if (!needle[k])
			return true;
	}
	return false;
}

static bool print_prop(const struct adt_prop *p, void *ctx)
{
	(void)ctx;
	printf("  %-24.*s %5u ", ADT_PROP_NAME_LEN, p->name, p->length);
	if (is_private_prop(p->name)) {
		printf("(hidden)\n");
	} else if (is_printable_string(p->value, p->length)) {
		/* Print NUL-separated string lists as "a", "b". */
		const char *v = (const char *)p->value;
		u32 off = 0, shown = 0;
		while (off + 1 < p->length && shown < 80) {
			const char *str = v + off;
			u32 len = 0;
			while (off + len < p->length && str[len])
				len++;
			if (!len)
				break; /* NUL padding after the last string */
			printf("%s\"%.*s\"", off ? ", " : "", (int)len, str);
			shown += len + 4;
			off += len + 1;
		}
		printf("\n");
	} else {
		u32 n = p->length < 16 ? p->length : 16;
		for (u32 i = 0; i < n; i++)
			printf("%02x", p->value[i]);
		printf("%s\n", p->length > n ? "..." : "");
	}
	return true;
}

struct child_ctx {
	const struct adt *adt;
	u32 count;
};

static bool print_child(const struct adt_node_hdr *node, void *ctx)
{
	struct child_ctx *c = ctx;
	const struct adt_prop *name = adt_get_prop(c->adt, node, "name");

	printf("%s%.*s", c->count ? ", " : "  ", 32,
	       name ? (const char *)name->value : "?");
	c->count++;
	return true;
}

static void dump_adt(const struct boot_args *ba)
{
	struct adt adt;
	u64 pa = ba_kva_to_pa(ba, ba->device_tree);

	if (!adt_init(&adt, (const void *)(uintptr_t)pa, ba->device_tree_size)) {
		printf("ADT: invalid pointer/size\n");
		return;
	}

	const struct adt_node_hdr *root = adt_root(&adt);
	printf("ADT root: %u properties, %u children\n", root->nprops,
	       root->nchildren);
	if (!adt_for_each_prop(&adt, root, print_prop, NULL))
		printf("ADT: malformed property list\n");

	struct child_ctx c = { &adt, 0 };
	printf("ADT children:\n");
	if (!adt_for_each_child(&adt, root, print_child, &c))
		printf("\nADT: malformed child list");
	printf("\n");
}

#ifndef CRAB_TEST_PAYLOAD_MB
#define CRAB_TEST_PAYLOAD_MB 0
#endif

#if CRAB_TEST_PAYLOAD_MB > 0
/*
 * Size test (CRAB_TEST_PAYLOAD_MB): the image ends with N MiB of a known
 * pattern (tools/mkpayload.py). Only the start symbol is referenced: the
 * end is beyond the reach of -mcmodel=tiny addressing.
 */
extern const u32 payload_test_start[];

struct payload_result {
	u64 start, end;     /* physical range of the payload */
	u64 bad_offset;     /* first mismatch, valid if !ok */
	u32 got, want;
	bool ok;
};

static void payload_test(struct payload_result *r, bool show_progress)
{
	const volatile u32 *p = payload_test_start;
	u64 words = (u64)CRAB_TEST_PAYLOAD_MB << 18;

	r->start = (u64)(uintptr_t)p;
	r->end = r->start + words * 4;
	r->ok = true;
	for (u64 i = 0; i < words; i++) {
		u32 want = (u32)(i * 0x9E3779B1ull + 0x5A5A5A5Au);
		u32 got = p[i];
		if (got != want) {
			r->ok = false;
			r->bad_offset = i * 4;
			r->got = got;
			r->want = want;
			return;
		}
		if (show_progress && !(i & ((4ull << 18) - 1)))
			ui_status(85 + (u32)(i * 15 / words),
				  "Payload test: checking %llu of %u MiB",
				  i >> 18, CRAB_TEST_PAYLOAD_MB);
	}
}
#endif

static void print_layout(const struct linux_layout *l)
{
	printf("linux: RAM      0x%llx-0x%llx\n", l->ram_base, l->ram_end);
	printf("       reserved 0x%llx-0x%llx\n", l->rsv_base,
	       l->rsv_base + l->rsv_size);
	printf("       kernel   0x%llx (%llu KiB)\n", l->kernel,
	       l->kernel_size >> 10);
	printf("       dtb      0x%llx\n", l->dtb);
	printf("       initrd   0x%llx (%llu KiB)\n", l->initrd,
	       l->initrd_size >> 10);
	printf("       cmdline  \"%s\"\n", CRAB_LINUX_CMDLINE);
}

static void verbose_boot(const struct boot_args *ba, u64 load_base,
			 const struct wdt_state *wdt)
{
	console_init();
	console_clear();

	printf("crab-boot %s - M0 (verbose)\n", CRAB_VERSION);
	printf("============================\n\n");
	dump_cpu_state(load_base);
	printf("\n");
	wdt_print(wdt);
	printf("\n");
	dump_boot_args(ba);
	printf("\n");
	dump_adt(ba);
#if CRAB_TEST_PAYLOAD_MB > 0
	struct payload_result r;
	printf("\npayload test: %u MiB ... ", CRAB_TEST_PAYLOAD_MB);
	payload_test(&r, false);
	if (r.ok)
		printf("OK, PA 0x%llx-0x%llx, top_of_kernel_data 0x%llx\n",
		       r.start, r.end, ba->top_of_kernel_data);
	else
		printf("FAILED at offset 0x%llx: got 0x%08x, want 0x%08x\n",
		       r.bad_offset, r.got, r.want);
#endif
	if (linux_present()) {
		struct linux_layout l;
		const char *err;
		printf("\nloading stage 1 Linux...\n");
		if (!linux_prepare(ba, CRAB_LINUX_CMDLINE, &l, &err)) {
			printf("linux: FAILED: %s\n", err);
			return;
		}
		print_layout(&l);
		printf("starting Linux\n");
		linux_start(&l);
	}
	printf("\nM0 done. Hold the power button to shut down.\n");
}

static void graphical_boot(const struct boot_args *ba)
{
	ui_init(CRAB_VERSION);
	ui_status(20, "Watchdogs stopped");

	struct adt adt;
	u64 pa = ba_kva_to_pa(ba, ba->device_tree);
	if (!adt_init(&adt, (const void *)(uintptr_t)pa, ba->device_tree_size)) {
		ui_fail("Invalid device tree from iBoot");
		return;
	}

	const struct adt_node_hdr *root = adt_root(&adt);
	const struct adt_prop *model = adt_get_prop(&adt, root, "model");
	ui_status(50, "Device tree: %.*s, %u nodes at the root",
		  model ? (int)model->length : 1,
		  model ? (const char *)model->value : "?", root->nchildren);

	ui_status(80, "Memory: %llu MiB", ba->mem_size >> 20);

#if CRAB_TEST_PAYLOAD_MB > 0
	struct payload_result r;
	payload_test(&r, true);
	if (!r.ok) {
		ui_fail("Payload test FAILED at offset 0x%llx of %u MiB",
			r.bad_offset, CRAB_TEST_PAYLOAD_MB);
		ui_footer("got 0x%08x, want 0x%08x", r.got, r.want);
		return;
	}
	ui_status(100, "Payload test OK: %u MiB loaded", CRAB_TEST_PAYLOAD_MB);
	ui_footer("Image 0x%llx-0x%llx, top_of_kernel_data 0x%llx",
		  g_load_base, r.end, ba->top_of_kernel_data);
	return;
#endif

	if (linux_present()) {
		struct linux_layout l;
		const char *err;
		ui_status(90, "Loading Linux");
		if (!linux_prepare(ba, CRAB_LINUX_CMDLINE, &l, &err)) {
			ui_fail("Linux: %s", err);
			return;
		}
		ui_status(100, "Starting Linux");
		ui_footer("kernel 0x%llx, dtb 0x%llx, initrd 0x%llx", l.kernel,
			  l.dtb, l.initrd);
		linux_start(&l);
	}

	ui_status(100, "Ready. Nothing to boot yet (M0)");
	ui_footer("Hold the power button to shut down. Add -v to boot-args for details.");
}

void crab_main(const struct boot_args *ba, u64 load_base)
{
	g_load_base = load_base;
	fb_mark(3, ba); /* checkpoint 3: in C */

	/* Stop the watchdogs first: anything slow below would get us reset. */
	struct wdt_state wdt;
	wdt_disable(&wdt);
	fb_mark(4, ba); /* checkpoint 4: watchdogs disabled */

	struct fb_info fb = {
		.base = ba->video.base & ~3ull,
		.width = (u32)ba->video.width,
		.height = (u32)ba->video.height,
		.stride = (u32)ba->video.row_bytes,
		.bpp = (u32)(ba->video.depth & 0xff),
	};

	if (!fb_init(&fb)) {
		/* No framebuffer: a long row of squares means "unsupported". */
		for (u64 i = 5; i < 30; i++)
			fb_mark(i, ba);
		halt();
	}

	if (CRAB_VERBOSE || cmdline_has(ba, "-v"))
		verbose_boot(ba, load_base, &wdt);
	else
		graphical_boot(ba);
}

/* Called from the exception vectors in start.S. */
struct exc_frame {
	u64 x[31];
};

static const char *const exc_names[] = {
	"sync (EL, SP0)",      "IRQ (EL, SP0)",      "FIQ (EL, SP0)",
	"SError (EL, SP0)",    "sync (EL, SPx)",     "IRQ (EL, SPx)",
	"FIQ (EL, SPx)",       "SError (EL, SPx)",   "sync (lower A64)",
	"IRQ (lower A64)",     "FIQ (lower A64)",    "SError (lower A64)",
	"sync (lower A32)",    "IRQ (lower A32)",    "FIQ (lower A32)",
	"SError (lower A32)",
};

void crab_exception(u64 type, struct exc_frame *f)
{
	u64 esr, elr, far, spsr;

	if (current_el() == 2) {
		esr = read_sysreg(ESR_EL2);
		elr = read_sysreg(ELR_EL2);
		far = read_sysreg(FAR_EL2);
		spsr = read_sysreg(SPSR_EL2);
	} else {
		esr = read_sysreg(ESR_EL1);
		elr = read_sysreg(ELR_EL1);
		far = read_sysreg(FAR_EL1);
		spsr = read_sysreg(SPSR_EL1);
	}

	/* From the boot screen, switch to a full-screen text report. */
	if (!console_ready() && fb_ready()) {
		console_set_colors(0xffffff, COLOR_PANIC_BG);
		console_init();
		console_clear();
		printf("crab-boot %s\n", CRAB_VERSION);
	}

	printf("\n*** EXCEPTION: %s ***\n",
	       type < ARRAY_SIZE(exc_names) ? exc_names[type] : "?");
	printf("ESR 0x%016llx (EC 0x%02llx)  ELR 0x%016llx\n", esr,
	       (esr >> 26) & 0x3f, elr);
	printf("FAR 0x%016llx  SPSR 0x%016llx\n", far, spsr);
	printf("ELR - load base = 0x%llx (llvm-addr2line -e build/crab-boot.elf)\n",
	       elr - g_load_base);
	for (int i = 0; i < 31; i += 3) {
		for (int j = i; j < i + 3 && j < 31; j++)
			printf("x%-2d 0x%016llx  ", j, f->x[j]);
		printf("\n");
	}
	halt();
}
