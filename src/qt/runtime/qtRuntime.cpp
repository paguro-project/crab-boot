// SPDX-License-Identifier: GPL-2.0
/*
 * Qt run-time environment, see qtRuntime.h.
 *
 * Translation (Arm ARM D8, "The AArch64 Virtual Memory System
 * Architecture"): EL2 stage 1, 4 KiB granule, 39-bit identity map
 * (T0SZ = 25) starting at level 1: 1 GiB blocks, split into 2 MiB blocks
 * (level 2) and 4 KiB pages (level 3) where attributes change. Memory
 * types (MAIR_EL2):
 *   0 Device-nGnRnE  everything outside RAM (MMIO), never executable
 *   1 Normal NC      RAM by default: crab-boot's data, DMA buffers, the
 *                    framebuffer
 *   2 Normal WB      the image's code and read-only data, the Qt
 *                    libraries' data, the Qt arena
 * crab-boot's own data stays non-cacheable, so its DMA buffers and its
 * MMU-off code see the memory the same way. The tables themselves live in
 * crab-boot's (non-cacheable) data and are walked non-cacheable.
 *
 * With HCR_EL2.E2H set (VHE, as on Apple Silicon) TCR_EL2 has the
 * TCR_EL1 layout; both layouts are handled.
 *
 * The Qt side runs code built for ordinary memory: before the MMU goes
 * off again every cacheable range is cleaned and invalidated to the point
 * of coherency, and before it goes on they are invalidated, so the MMU-off
 * world (start.S relocations, iBoot's loader) and the cached one never
 * disagree.
 */
#include "qtRuntime.h"

#include "bootLog.h"

#include "printf.h"
#include "string.h"

/* Linker script symbols (src/core/linker-qt.ld). */
extern "C" char _base[];
extern "C" char __wb_end[];         /* end of code, rodata, library data */
extern "C" char __crab_data_start[]; /* crab-boot's .data/.bss, stack */
extern "C" char __crab_data_end[];
extern "C" char _end[];
extern "C" char __tdata_start[], __tdata_end[];
extern "C" char __tbss_size[], __tls_align[];
using initFn = void (*)(void);
extern "C" initFn __init_array_start[], __init_array_end[];

/* start.S: calls fn(arg) with sp = stackTop, returns its result. */
extern "C" s64 qtRuntimeTrampoline(s64 (*fn)(void *), void *arg, u64 stackTop);

namespace {

constexpr u64 kib = 1024, mib = 1024 * kib, gib = 1024 * mib;
constexpr u64 arenaSize = 256 * mib;
constexpr u64 stackSize = 4 * mib;

constexpr u64 attrDevice = 0, attrNormalNc = 1, attrNormalWb = 2;
constexpr u64 mair = 0x00ull | (0x44ull << 8) | (0xffull << 16);

/* Descriptor bits (D8.3). */
constexpr u64 descValid = 1, descTable = 3, descBlock = 1, descPage = 3;
constexpr u64 descAf = bit(10);
constexpr u64 descShInner = 3ull << 8;
constexpr u64 descPxn = bit(53), descXn = bit(54);
constexpr u64 addrMask = 0x0000fffffffff000ull;

constexpr u32 poolTables = 96;
alignas(4096) u64 gL1[512];
alignas(4096) u64 gPool[poolTables][512];
u32 gPoolUsed;

struct runtimeState {
	bool ready;
	bool started; /* TLS and constructors done */
	bool vhe;
	u64 tcr;
	u64 sctlrSaved;
	u64 arenaBase, arenaEnd;
	u64 stackLo, stackHi;
	u64 tlsBase;
	u64 brk, brkEnd;
	u64 imageBase, wbEnd, crabStart, crabEnd, imageEnd;
	u64 lineSize;
	u64 uart;
};
runtimeState gRt;

u64 leafAttrs(u64 attr)
{
	u64 d = descAf | (attr << 2);
	if (attr == attrDevice)
		d |= descPxn | descXn;
	else
		d |= descShInner;
	return d;
}

u64 *newTable()
{
	if (gPoolUsed >= poolTables)
		return nullptr;
	u64 *t = gPool[gPoolUsed++];
	memset(t, 0, 4096);
	return t;
}

/*
 * Maps [pa, pa + size) with `attr` in the table for `level` (1..3), whose
 * entries cover `span` bytes each. Splits blocks into finer tables where
 * the range does not cover a whole entry, keeping the old attributes for
 * the rest. Ranges are 4 KiB aligned.
 */
bool mapLevel(u64 *table, u32 level, u64 span, u64 tableBase, u64 pa, u64 end,
	      u64 attr)
{
	while (pa < end) {
		u32 i = (u32)((pa - tableBase) / span);
		u64 entryBase = tableBase + (u64)i * span;
		u64 entryEnd = entryBase + span;
		u64 &e = table[i];
		if (pa == entryBase && end >= entryEnd && level > 0) {
			e = (entryBase & addrMask) | leafAttrs(attr) |
			    (level == 3 ? descPage : descBlock);
		} else {
			if (level == 3)
				return false; /* unaligned range */
			u64 *next;
			if ((e & 3) == descTable) {
				next = (u64 *)(uintptrT)(e & addrMask);
			} else {
				next = newTable();
				if (!next)
					return false;
				/* Inherit the block being split. */
				u64 sub = span / 512;
				for (u32 j = 0; j < 512; j++) {
					if (!(e & descValid))
						break;
					next[j] = ((entryBase + j * sub) & addrMask) |
						  (e & ~addrMask & ~3ull) |
						  (level + 1 == 3 ? descPage : descBlock);
				}
				e = ((u64)(uintptrT)next & addrMask) | descTable;
			}
			u64 subEnd = end < entryEnd ? end : entryEnd;
			if (!mapLevel(next, level + 1, span / 512, entryBase, pa,
				      subEnd, attr))
				return false;
		}
		pa = entryEnd < end ? entryEnd : end;
	}
	return true;
}

bool mapRange(u64 pa, u64 size, u64 attr)
{
	u64 lo = pa & ~(4 * kib - 1);
	u64 hi = alignUp(pa + size, 4 * kib);
	if (hi > (1ull << 39))
		return false;
	return mapLevel(gL1, 1, gib, 0, lo, hi, attr);
}

inline u64 readHcr()
{
	u64 v;
	__asm__ volatile("mrs %0, hcr_el2" : "=r"(v));
	return v;
}

/* Data cache maintenance by VA over [lo, hi): `op` is civac or ivac. */
void dcacheRange(u64 lo, u64 hi, bool clean)
{
	u64 line = gRt.lineSize;
	for (u64 a = lo & ~(line - 1); a < hi; a += line) {
		if (clean)
			__asm__ volatile("dc civac, %0" ::"r"(a) : "memory");
		else
			__asm__ volatile("dc ivac, %0" ::"r"(a) : "memory");
	}
}

/* The ranges mapped write-back: what the caches may hold. */
void cacheableRanges(bool clean)
{
	dcacheRange(gRt.imageBase, gRt.wbEnd, clean);
	dcacheRange(gRt.crabEnd, gRt.imageEnd, clean);
	dcacheRange(gRt.arenaBase, gRt.arenaEnd, clean);
	__asm__ volatile("dsb sy" ::: "memory");
}

void fpEnable()
{
	/* CPTR_EL2: with E2H it has the CPACR_EL1 layout (FPEN, bits
	 * 21:20 = 0b11); without, TFP (bit 10) must be clear. */
	u64 v;
	if (gRt.vhe) {
		__asm__ volatile("mrs %0, cptr_el2" : "=r"(v));
		v |= 3ull << 20;
		__asm__ volatile("msr cptr_el2, %0; isb" ::"r"(v));
	} else {
		__asm__ volatile("mrs %0, cptr_el2" : "=r"(v));
		v &= ~bit(10);
		__asm__ volatile("msr cptr_el2, %0; isb" ::"r"(v));
	}
}

void mmuOn()
{
	cacheableRanges(false); /* drop lines older than our MMU-off writes */
	__asm__ volatile("msr mair_el2, %0" ::"r"(mair));
	__asm__ volatile("msr tcr_el2, %0" ::"r"(gRt.tcr));
	__asm__ volatile("msr ttbr0_el2, %0" ::"r"((u64)(uintptrT)gL1));
	__asm__ volatile("dsb ish; isb; tlbi alle2; dsb ish; isb" ::: "memory");
	__asm__ volatile("ic iallu; dsb ish; isb" ::: "memory");
	u64 s = gRt.sctlrSaved;
	s |= bit(0) | bit(2) | bit(12); /* M, C, I */
	s &= ~(bit(1) | bit(19));       /* A (alignment check), WXN */
	__asm__ volatile("msr sctlr_el2, %0; isb" ::"r"(s) : "memory");
}

void mmuOff()
{
	cacheableRanges(true);
	__asm__ volatile("msr sctlr_el2, %0; isb" ::"r"(gRt.sctlrSaved) : "memory");
	__asm__ volatile("tlbi alle2; dsb ish; ic iallu; dsb ish; isb" ::: "memory");
}

/*
 * Static TLS block, AArch64 variant 1 (the layout ld.lld assumes for the
 * local-exec model): tpidr_el0 points at a 16-byte control block, the
 * initialized data follow at alignUp(16, alignment), then the zeroed rest.
 */
void tlsSetup()
{
	u64 align = (u64)(uintptrT)__tls_align;
	if (align < 16)
		align = 16;
	u64 tdata = (u64)(__tdata_end - __tdata_start);
	u64 tbss = (u64)(uintptrT)__tbss_size;
	u64 tp = alignUp(gRt.brk, align);
	u64 block = tp + alignUp(16ull, align);
	u64 end = block + tdata + tbss;
	gRt.brk = alignUp(end, 64);
	memset((void *)(uintptrT)tp, 0, end - tp);
	memcpy((void *)(uintptrT)block, __tdata_start, tdata);
	gRt.tlsBase = tp;
	__asm__ volatile("msr tpidr_el0, %0" ::"r"(tp));
}

s64 startAndCall(void *arg);

struct callArgs {
	s64 (*fn)(void *);
	void *arg;
};

s64 startAndCall(void *p)
{
	auto *c = static_cast<callArgs *>(p);
	if (!gRt.started) {
		gRt.started = true;
		tlsSetup();
		for (initFn *f = __init_array_start; f < __init_array_end; f++)
			(*f)();
	} else {
		__asm__ volatile("msr tpidr_el0, %0" ::"r"(gRt.tlsBase));
	}
	return c->fn(c->arg);
}

void uartPut(char c)
{
	/* PL011: DR at 0, FR at 0x18 (TXFF, bit 5). */
	volatile u32 *uart = (volatile u32 *)(uintptrT)gRt.uart;
	while (uart[0x18 / 4] & bit(5)) {
	}
	uart[0] = (u8)c;
}

} // namespace

bool qtRuntimeInit(const struct bootArgs *ba)
{
	if (gRt.ready)
		return true;

	u64 mmfr0, ctr, sctlr;
	__asm__ volatile("mrs %0, id_aa64mmfr0_el1" : "=r"(mmfr0));
	__asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
	__asm__ volatile("mrs %0, sctlr_el2" : "=r"(sctlr));
	u64 tgran4 = (mmfr0 >> 28) & 0xf;
	if (tgran4 == 0xf) {
		printf("qt: the CPU has no 4 KiB translation granule\n");
		return false;
	}
	u64 parange = mmfr0 & 0xf;
	if (parange > 5)
		parange = 5;

	gRt.vhe = (readHcr() >> 34) & 1;
	gRt.sctlrSaved = sctlr;
	gRt.lineSize = 4ull << ((ctr >> 16) & 0xf); /* DminLine, words */
	if (gRt.vhe) {
		/* TCR_EL1 layout: T0SZ, T1SZ, EPD1, TG1 = 4 KiB, IPS. */
		gRt.tcr = 25 | (25ull << 16) | bit(23) | (2ull << 30) |
			  (parange << 32);
	} else {
		/* T0SZ, RES1 bits 23 and 31, PS. */
		gRt.tcr = 25 | bit(23) | bit(31) | (parange << 16);
	}

	gRt.imageBase = (u64)(uintptrT)_base;
	gRt.wbEnd = (u64)(uintptrT)__wb_end;
	gRt.crabStart = (u64)(uintptrT)__crab_data_start;
	gRt.crabEnd = (u64)(uintptrT)__crab_data_end;
	gRt.imageEnd = (u64)(uintptrT)_end;

	/* The arena: at the top of RAM, below the framebuffer if it is
	 * there, far from where kernels are loaded (above
	 * topOfKernelData). 2 MiB aligned. */
	u64 ramLo = ba->physBase, ramHi = ba->physBase + ba->memSize;
	u64 fbLo = ba->video.base & ~3ull;
	u64 fbHi = fbLo + ba->video.rowBytes * ba->video.height;
	u64 top = ramHi & ~(2 * mib - 1);
	if (fbLo < top && fbHi > top - arenaSize)
		top = fbLo & ~(2 * mib - 1);
	u64 base = top - arenaSize;
	if (base < alignUp(ba->topOfKernelData, 2 * mib) || base < gRt.imageEnd) {
		printf("qt: no room for a %llu MiB arena below 0x%llx\n",
		       arenaSize / mib, top);
		return false;
	}
	gRt.arenaBase = base;
	gRt.arenaEnd = top;
	gRt.stackLo = base;
	gRt.stackHi = base + stackSize;
	gRt.brk = gRt.stackHi;
	gRt.brkEnd = top;

	memset(gL1, 0, sizeof(gL1));
	gPoolUsed = 0;
	bool ok = mapRange(0, 1ull << 39, attrDevice) &&
		  mapRange(ramLo, ramHi - ramLo, attrNormalNc) &&
		  mapRange(gRt.imageBase, gRt.wbEnd - gRt.imageBase, attrNormalWb) &&
		  mapRange(gRt.crabEnd, gRt.imageEnd - gRt.crabEnd, attrNormalWb) &&
		  mapRange(gRt.arenaBase, arenaSize, attrNormalWb) &&
		  mapRange(fbLo, fbHi - fbLo, attrNormalNc);
	if (!ok) {
		printf("qt: page tables: out of tables or unaligned range\n");
		return false;
	}
	printf("qt: arena 0x%llx-0x%llx, %u tables, %s\n", gRt.arenaBase,
	       gRt.arenaEnd, gPoolUsed + 1, gRt.vhe ? "VHE" : "nVHE");
	gRt.ready = true;
	return true;
}

s64 qtRuntimeCall(s64 (*fn)(void *), void *arg)
{
	if (!gRt.ready)
		return -1;
	callArgs c = { fn, arg };
	fpEnable();
	mmuOn();
	s64 r = qtRuntimeTrampoline(startAndCall, &c, gRt.stackHi);
	mmuOff();
	return r;
}

u64 qtRuntimeArenaBase(void)
{
	return gRt.ready ? gRt.arenaBase : 0;
}

void qtRuntimeSetUart(u64 base)
{
	gRt.uart = base;
}

/* ---- hooks for libpaguro-posix and picolibc (qt/posix) ---------------- */

extern "C" void paguro_console_write(const char *s, unsigned long n)
{
	bootLogWrite(s, (u32)n);
	for (unsigned long i = 0; i < n; i++) {
		if (gRt.uart) {
			if (s[i] == '\n')
				uartPut('\r');
			uartPut(s[i]);
		}
	}
}

extern "C" void paguro_stack_bounds(void **lo, unsigned long *size)
{
	*lo = (void *)(uintptrT)gRt.stackLo;
	*size = gRt.stackHi - gRt.stackLo;
}

extern "C" [[noreturn]] void paguro_exit(int status)
{
	static const char msg[] = "qt: exit() called, halting\n";
	paguro_console_write(msg, sizeof(msg) - 1);
	for (;;)
		__asm__ volatile("wfe");
}

/* picolibc's malloc grows the heap through sbrk(). */
extern "C" void *sbrk(long incr)
{
	u64 old = gRt.brk;
	u64 next = old + (u64)incr;
	if (incr > 0 && (next > gRt.brkEnd || next < old))
		return (void *)-1;
	gRt.brk = next;
	return (void *)(uintptrT)old;
}

/* Handle for __cxa_atexit registrations (crtbegin's job elsewhere). */
extern "C" void *__dso_handle;
void *__dso_handle = &__dso_handle;
