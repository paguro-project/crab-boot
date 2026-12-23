// SPDX-License-Identifier: GPL-2.0
/*
 * Interface between crab-boot and its Qt user interface (docs/QT.md).
 *
 * Two worlds share one image. crab-boot's own code is built freestanding
 * and starts with the MMU off; the Qt side (platform plugin, QML front
 * end, Qt itself) is ordinary C++ on picolibc and libc++ and only ever
 * runs inside qtRuntimeCall (src/qt/runtime), with the MMU and caches on.
 * In a Qt build the whole boot runs inside that call: the Qt side drives
 * the stages, the menu and the kernel loading through this table, and
 * crab-boot reports progress back. This header is the only thing both
 * include, so it uses plain C types.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned char crabU8;
typedef unsigned short crabU16;
typedef short crabS16;
typedef int crabS32;
typedef unsigned int crabU32;
typedef unsigned long long crabU64;

/* Bytes of crabQtHost.cmdline read at most (cmdlineScanMax in main.cpp). */
#define crabQtCmdlineMax 256

/* One input event, as crab-boot's input ring holds it (input.h). */
struct crabQtEvent {
	crabU8 type; /* InputType: 1 key, 2 finger, 3 motion, 4 button,
			5 pointer, 6 wheel */
	crabU8 code;
	crabU8 state;
	crabU16 info;
	crabS16 dx;
	crabS16 dy;
};

/* One boot menu entry (entries.h). */
#define crabQtEntryPicker 0x01 /* macOS: only explains Apple's picker */
struct crabQtEntry {
	crabU8 kind; /* 1 kernel, 2 macOS */
	crabU32 ref;
	const char *title;
	const char *detail;
	crabU8 flags; /* crabQtEntryPicker */
};

/* What crab-boot offers the Qt side. All calls run crab-boot code. */
struct crabQtHost {
	/* Framebuffer, already initialized by crab-boot. */
	crabU64 fbBase;
	crabU32 fbWidth, fbHeight, fbStride, fbBpp; /* bpp: 30 or 32 */

	const char *version;
	/* iBoot's boot arguments, NUL-terminated but of unknown length:
	 * read at most crabQtCmdlineMax bytes ("crab-scale=<n>"). */
	const char *cmdline;

	/* The boot stages still to run, in order (bootStep.h); none when
	 * the menu is opened from the verbose console. */
	crabU32 stepCount;
	const char *(*stepTitle)(crabU32 i);
	crabU32 (*stepPercent)(crabU32 i); /* progress once it is done */
	/* Runs stage i: null, or why the boot cannot go on. */
	const char *(*stepRun)(crabU32 i);

	/* A trackpad or mouse is present (known after the input stage). */
	bool (*pointer)(void);
	/* One non-blocking pass over the input devices into the ring. */
	void (*pump)(void);
	/* Takes the oldest event from the ring; false when empty. */
	bool (*pop)(struct crabQtEvent *e);
	/* Pointer motion in panel pixels for an event (inputPointerDelta). */
	bool (*pointerDelta)(const struct crabQtEvent *e, crabS32 *dx, crabS32 *dy);

	/* Boot entries of the last scan; scan() looks again (R). */
	void (*scan)(void);
	crabU32 (*entryCount)(void);
	bool (*entry)(crabU32 index, struct crabQtEntry *out);
	/* Why no kernel is listed, and what to do about it ("" if none). */
	const char *(*notice)(void);
	const char *(*hint)(void);

	/* Reads entry `index`'s kernel into RAM, reporting progress
	 * (crabQtProgress, crabQtNotice). False when it cannot start: the
	 * last notice says why. True: crabQtRun returns the index and
	 * crab-boot starts it. */
	bool (*load)(crabU32 index);

	/* Powers the machine off (SMC and PMU, like Linux). Returns only
	 * when it cannot: why. */
	const char *(*powerOff)(void);

	/* The boot log (bootLog.h): open it from the start ("-v"). */
	bool showLog;
	/* Copies up to `size` bytes of the log from position *from (moved to
	 * the oldest byte kept if it was dropped) and advances *from. */
	crabU32 (*logRead)(crabU64 *from, char *buf, crabU32 size);
};

/*
 * Progress from crab-boot while a stage runs or a kernel loads (Qt is
 * active, inside crabQtRun): done/total when known (else 0, 0) and a
 * line on what is happening. Shows it before returning.
 */
void crabQtProgress(crabU32 done, crabU32 total, const char *detail);

/*
 * A notice from crab-boot while a kernel loads (menuNotice): why it
 * cannot start, or that it is starting. Shows it before returning.
 */
void crabQtNotice(bool warn, const char *l1, const char *l2);

/*
 * The QML user interface: the boot stages with their progress, then the
 * menu. Returns the index of the entry whose kernel is loaded and ready
 * to start (or whose macOS is chosen: crab-boot restarts), or -1 when
 * the QML could not start (before any stage ran; the reason is in the
 * boot log). A failed stage stays on screen.
 */
crabS32 crabQtRun(const struct crabQtHost *host);

#ifdef __cplusplus
}
#endif
