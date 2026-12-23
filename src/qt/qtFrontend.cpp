// SPDX-License-Identifier: GPL-2.0
/*
 * crab-boot's side of the QML front end (qtFrontend.h): the crabQtHost
 * table the Qt side drives the boot with (bridge.h), and the way back to
 * crab-boot to start the kernel. See docs/QT.md.
 */
#include "qtFrontend.h"

#include "bootLog.h"
#include "bridge.h"
#include "input.h"
#include "notice.h"
#include "printf.h"
#include "progress.h"
#include "qtRuntime.h"

namespace {

const struct bootArgs *gBa;
const struct qtFrontendHooks *gHooks;
const struct bootStep *gSteps;
struct bootScan *gScan;

const char *hostStepTitle(crabU32 i)
{
	return gSteps[i].title;
}

crabU32 hostStepPercent(crabU32 i)
{
	return gSteps[i].percent;
}

const char *hostStepRun(crabU32 i)
{
	return gSteps[i].run(gBa);
}

bool hostPointer()
{
	return gHooks->pointer();
}

void hostPump()
{
	gHooks->pump();
}

bool hostPop(struct crabQtEvent *out)
{
	struct inputEvent e;
	if (!InputQueue::pop(e))
		return false;
	*out = { (crabU8)e.type, e.code, e.state, e.info, e.dx, e.dy };
	return true;
}

bool hostPointerDelta(const struct crabQtEvent *q, crabS32 *dx, crabS32 *dy)
{
	struct inputEvent e = { (InputType)q->type, q->code, q->state,
				q->info, q->dx, q->dy };
	return inputPointerDelta(e, dx, dy);
}

void hostScan()
{
	gHooks->scan(*gScan);
}

crabU32 hostEntryCount()
{
	return gScan->count;
}

bool hostEntry(crabU32 i, struct crabQtEntry *out)
{
	if (i >= gScan->count)
		return false;
	const struct bootEntry &e = gScan->entries[i];
	*out = { (crabU8)e.kind, e.ref, e.title, e.detail,
		 (crabU8)(e.kind == EntryKind::macos && e.ref == macosPicker
				  ? crabQtEntryPicker
				  : 0) };
	return true;
}

const char *hostNotice()
{
	return gScan->notice;
}

const char *hostHint()
{
	return gScan->hint;
}

bool hostLoad(crabU32 i)
{
	if (i >= gScan->count)
		return false;
	const struct bootEntry &e = gScan->entries[i];
	if (e.kind == EntryKind::kernel)
		return gHooks->load(e.ref);
	if (e.kind == EntryKind::macos && e.ref != macosPicker)
		return gHooks->macos(e.ref);
	return false;
}

const char *hostPowerOff()
{
	return gHooks->powerOff();
}

crabU32 hostLogRead(crabU64 *from, char *buf, crabU32 size)
{
	u64 at = *from;
	u32 n = bootLogRead(&at, buf, size);
	*from = at;
	return n;
}

void progressToQt(u32 done, u32 total, const char *detail)
{
	crabQtProgress(done, total, detail);
}

s64 runUi(void *host)
{
	return crabQtRun(static_cast<const struct crabQtHost *>(host));
}

} // namespace

void qtFrontendRun(const struct bootArgs *ba, const char *version,
		   const struct bootStep *steps, u32 count,
		   struct bootScan &scan, const struct qtFrontendHooks &hooks,
		   bool showLog)
{
	if (!qtRuntimeInit(ba)) {
		printf("qt: the runtime cannot start here\n");
		return;
	}
	gHooks = &hooks;
	gSteps = steps;
	gScan = &scan;
	gBa = ba;

	static struct crabQtHost host;
	host.fbBase = ba->video.base & ~3ull;
	host.fbWidth = (crabU32)ba->video.width;
	host.fbHeight = (crabU32)ba->video.height;
	host.fbStride = (crabU32)ba->video.rowBytes;
	host.fbBpp = (crabU32)(ba->video.depth & 0xff);
	host.version = version;
	host.cmdline = ba->cmdline;
	host.stepCount = count;
	host.stepTitle = hostStepTitle;
	host.stepPercent = hostStepPercent;
	host.stepRun = hostStepRun;
	host.pointer = hostPointer;
	host.pump = hostPump;
	host.pop = hostPop;
	host.pointerDelta = hostPointerDelta;
	host.scan = hostScan;
	host.entryCount = hostEntryCount;
	host.entry = hostEntry;
	host.notice = hostNotice;
	host.hint = hostHint;
	host.load = hostLoad;
	host.powerOff = hostPowerOff;
	host.showLog = showLog;
	host.logRead = hostLogRead;

	/* Everything below reports to Qt, which only runs inside the call:
	 * the sinks are only set for its duration. */
	menuSetNoticeSink(crabQtNotice);
	progressSetSink(progressToQt);
	s64 i = qtRuntimeCall(runUi, &host);
	menuSetNoticeSink(nullptr);
	progressSetSink(nullptr);
	if (i < 0) {
		printf("qt: the user interface did not start (%lld)\n", i);
		return;
	}
	hooks.start();
}
