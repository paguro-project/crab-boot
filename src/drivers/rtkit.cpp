// SPDX-License-Identifier: GPL-2.0
/*
 * RTKit client (rtkit.h). Message layouts and the boot order are those of
 * mainline drivers/soc/apple/rtkit.c (apple_rtkit_boot, the management,
 * syslog, crashlog and ioreport handlers).
 */
#include "rtkit.h"

#include "printf.h"
#include "sysreg.h"

namespace {

constexpr u8 epMgmt = 0;
constexpr u8 epCrashlog = 1;
constexpr u8 epSyslog = 2;
constexpr u8 epDebug = 3;
constexpr u8 epIoreport = 4;
constexpr u8 epOslog = 8;
constexpr u8 epFirstApp = 0x20;

constexpr u32 typeShift = 52; /* bits 59:52 */

/* Management (endpoint 0). */
constexpr u8 mgmtHello = 1;
constexpr u8 mgmtHelloAck = 2;
constexpr u8 mgmtStartEp = 5;
constexpr u8 mgmtIopPwr = 6;
constexpr u8 mgmtIopPwrAck = 7;
constexpr u8 mgmtEpmap = 8;
constexpr u8 mgmtApPwr = 0xb;
constexpr u64 epmapLast = bit(51);
constexpr u64 epmapMore = bit(0);
constexpr u64 startEpFlag = bit(1);
constexpr u32 powerInit = 0x220;

/* Versions this client speaks (rtkit.c: RTKIT_MIN/MAX_SUPPORTED_VERSION). */
constexpr u32 minVersion = 11;
constexpr u32 maxVersion = 12;

/* System endpoints. */
constexpr u8 bufferRequest = 1; /* size in 4 KiB pages 51:44, addr 41:0 */
constexpr u8 syslogLog = 5;
constexpr u8 syslogInit = 8;

constexpr u32 helloTimeoutMs = 1000;
constexpr u32 powerTimeoutMs = 2000;

u8 msgType(u64 m)
{
	return (u8)((m >> typeShift) & 0xff);
}

u64 mgmt(u8 type, u64 payload)
{
	return (u64)type << typeShift | payload;
}

bool sendMgmt(struct rtkit &r, u8 type, u64 payload)
{
	return sioSend(&r.mbox, sioMgmtMsg(epMgmt, type, payload));
}

/* One syslog line: the entry is a header, a 24-byte context and the
 * text (rtkit.c apple_rtkit_syslog_rx_log). Read byte by byte: an SRAM
 * buffer is Device memory. */
void printSyslog(const struct rtkit &r, u32 index)
{
	if (!r.syslog.addr || index >= r.syslogEntries || !r.syslogEntrySize)
		return;
	u64 stride = r.syslogEntrySize + 32;
	u64 at = r.syslog.addr + stride * index;
	if (stride * (index + 1) > r.syslog.size)
		return;
	char ctx[25], text[128];
	for (u32 i = 0; i < 24; i++)
		ctx[i] = *(const volatile char *)(uintptrT)(at + 8 + i);
	ctx[24] = 0;
	u32 n = r.syslogEntrySize < sizeof(text) - 1 ? r.syslogEntrySize
						      : sizeof(text) - 1;
	u32 i = 0;
	for (; i < n; i++) {
		char c = *(const volatile char *)(uintptrT)(at + 32 + i);
		if (!c)
			break;
		text[i] = c == '\n' ? ' ' : c;
	}
	text[i] = 0;
	printf("rtkit(%s): syslog [%s] %s\n", r.name, ctx, text);
}

/* BUFFER_REQUEST on a system endpoint (rtkit.c
 * apple_rtkit_common_rx_get_buffer). */
bool serveBuffer(struct rtkit &r, u8 ep, u64 m, struct rtkitBuffer &b)
{
	u32 pages = (u32)((m >> 44) & 0xff);
	u64 addr = m & ((1ull << 42) - 1);
	u32 size = pages << 12;

	if (r.sram || addr) {
		/* The coprocessor placed it: SRAM, or RAM iBoot gave it. */
		if (!addr) {
			printf("rtkit(%s): ep 0x%02x wants a buffer outside its "
			       "SRAM\n", r.name, ep);
			return false;
		}
		b.addr = addr;
		b.size = size;
		printf("rtkit(%s): ep 0x%02x buffer at 0x%llx, %u KiB\n",
		       r.name, ep, addr, size >> 10);
		return true;
	}
	if (!r.alloc || !r.alloc(r.allocCtx, size, &b.addr)) {
		printf("rtkit(%s): no memory for a %u KiB buffer (ep 0x%02x)\n",
		       r.name, size >> 10, ep);
		return false;
	}
	b.size = size;
	printf("rtkit(%s): ep 0x%02x buffer given at 0x%llx, %u KiB\n", r.name,
	       ep, b.addr, size >> 10);
	u64 reply = mgmt(bufferRequest, (u64)pages << 44 | b.addr);
	return sioSend(&r.mbox, { reply, ep });
}

/* A crash report: the crashlog endpoint asks for its buffer a second
 * time (rtkit.c apple_rtkit_crashlog_rx). */
void crashed(struct rtkit &r)
{
	r.crashed = true;
	printf("rtkit(%s): the coprocessor crashed\n", r.name);
}

/* Serves one message to endpoints below 0x20; false when it cannot. */
bool serveSystem(struct rtkit &r, u8 ep, u64 m)
{
	u8 type = msgType(m);

	switch (ep) {
	case epMgmt:
		if (type == mgmtIopPwrAck)
			r.iopPower = (u32)(m & 0xffff);
		else if (type == mgmtApPwr)
			r.apPower = (u32)(m & 0xffff);
		else
			printf("rtkit(%s): management message 0x%016llx\n",
			       r.name, m);
		return true;
	case epCrashlog:
		if (type != bufferRequest)
			return true;
		if (r.crashlog.addr) {
			crashed(r);
			return false;
		}
		return serveBuffer(r, ep, m, r.crashlog);
	case epSyslog:
		if (type == bufferRequest)
			return serveBuffer(r, ep, m, r.syslog);
		if (type == syslogInit) {
			r.syslogEntries = (u32)(m & 0xffff);
			r.syslogEntrySize = (u32)((m >> 24) & 0xffff);
			return true;
		}
		if (type == syslogLog) {
			printSyslog(r, (u32)(m & 0xff));
			return sioSend(&r.mbox, { m, ep }); /* ack: echo */
		}
		return true;
	case epIoreport:
		if (type == bufferRequest)
			return serveBuffer(r, ep, m, r.ioreport);
		/* Unknown, but the firmware waits for them to be echoed. */
		if (type == 0x8 || type == 0xc)
			return sioSend(&r.mbox, { m, ep });
		return true;
	default:
		printf("rtkit(%s): ep 0x%02x message 0x%016llx\n", r.name, ep,
		       m);
		return true;
	}
}

bool waitPower(struct rtkit &r, const u32 &state, u32 want)
{
	u64 start = timerMs();
	while (state != want) {
		if (timerMs() - start >= powerTimeoutMs)
			return false;
		u8 ep;
		u64 m;
		s32 got = rtkitRecv(r, &ep, &m, 20);
		if (got < 0)
			return false;
		if (got > 0)
			printf("rtkit(%s): ep 0x%02x message 0x%016llx while "
			       "changing power\n", r.name, ep, m);
	}
	return true;
}

bool switchPower(struct rtkit &r, u32 iopTarget)
{
	if (r.crashed)
		return false;
	/* The AP always goes to QUIESCED first, else rebooting the
	 * coprocessor later fails (rtkit.c apple_rtkit_quiesce). */
	if (!sendMgmt(r, mgmtApPwr, rtkitPowerQuiesced) ||
	    !waitPower(r, r.apPower, rtkitPowerQuiesced)) {
		printf("rtkit(%s): AP power did not reach QUIESCED\n", r.name);
		return false;
	}
	if (!sendMgmt(r, mgmtIopPwr, iopTarget) ||
	    !waitPower(r, r.iopPower, iopTarget)) {
		printf("rtkit(%s): IOP power did not reach 0x%x\n", r.name,
		       iopTarget);
		return false;
	}
	return true;
}

} // namespace

bool rtkitInit(struct rtkit &r, const struct adt *adt, const char *node,
	       const char *name, bool sram, rtkitAllocFn alloc, void *allocCtx)
{
	r = {};
	r.name = name;
	r.sram = sram;
	r.alloc = alloc;
	r.allocCtx = allocCtx;
	return sioInitNode(&r.mbox, adt, node);
}

bool rtkitSend(struct rtkit &r, u8 ep, u64 msg)
{
	if (r.crashed)
		return false;
	return sioSend(&r.mbox, { msg, ep });
}

bool rtkitStartEp(struct rtkit &r, u8 ep)
{
	return sendMgmt(r, mgmtStartEp, startEpFlag | (u64)ep << 32);
}

s32 rtkitRecv(struct rtkit &r, u8 *ep, u64 *msg, u32 timeoutMs)
{
	u64 start = timerMs();
	for (;;) {
		if (r.crashed)
			return -1;
		struct sioMsg m;
		u32 left = timeoutMs - (u32)(timerMs() - start);
		if (timerMs() - start >= timeoutMs)
			left = 0;
		if (!sioRecv(&r.mbox, &m, left))
			return 0;
		if (m.msg1 >= 0x100) {
			printf("rtkit(%s): message to endpoint 0x%x\n", r.name,
			       m.msg1);
			continue;
		}
		u8 e = (u8)m.msg1;
		if (e >= epFirstApp) {
			*ep = e;
			*msg = m.msg0;
			return 1;
		}
		if (!serveSystem(r, e, m.msg0))
			return -1;
	}
}

bool rtkitBoot(struct rtkit &r, const char **why)
{
	const char *dummy;
	if (!why)
		why = &dummy;

	if (!sioCpuRunning(&r.mbox)) {
		printf("rtkit(%s): coprocessor stopped, starting it\n", r.name);
		sioCpuStart(&r.mbox);
	}
	/* Wakes a sleeping IOP, or makes a running one say HELLO again. */
	if (!sendMgmt(r, mgmtIopPwr, powerInit)) {
		*why = "mailbox stuck";
		return false;
	}

	struct sioMsg m;
	u64 start = timerMs();
	bool hello = false;
	while (!hello) {
		if (timerMs() - start >= helloTimeoutMs ||
		    !sioRecv(&r.mbox, &m, helloTimeoutMs)) {
			*why = "no HELLO";
			return false;
		}
		if (m.msg1 != epMgmt || msgType(m.msg0) != mgmtHello) {
			printf("rtkit(%s): before HELLO: ep 0x%x 0x%016llx\n",
			       r.name, m.msg1, m.msg0);
			continue;
		}
		hello = true;
	}
	u32 minV = (u32)(m.msg0 & 0xffff);
	u32 maxV = (u32)((m.msg0 >> 16) & 0xffff);
	if (minV > maxVersion || maxV < minVersion) {
		printf("rtkit(%s): versions %u..%u, need %u..%u\n", r.name,
		       minV, maxV, minVersion, maxVersion);
		*why = "unsupported RTKit version";
		return false;
	}
	u32 want = maxV < maxVersion ? maxV : maxVersion;
	printf("rtkit(%s): HELLO, versions %u..%u, using %u\n", r.name, minV,
	       maxV, want);
	if (!sendMgmt(r, mgmtHelloAck, (u64)want << 16 | want)) {
		*why = "mailbox stuck";
		return false;
	}

	/* Endpoint map: 32 endpoints per message, base in bits 34:32. */
	u32 system = 0;
	bool last = false;
	while (!last) {
		if (!sioRecv(&r.mbox, &m, helloTimeoutMs)) {
			*why = "no endpoint map";
			return false;
		}
		if (m.msg1 != epMgmt || msgType(m.msg0) != mgmtEpmap) {
			printf("rtkit(%s): during the map: ep 0x%x 0x%016llx\n",
			       r.name, m.msg1, m.msg0);
			continue;
		}
		u32 bitmap = (u32)m.msg0;
		u32 base = (u32)((m.msg0 >> 32) & 7);
		for (u32 i = 0; i < 32; i++)
			if ((bitmap >> i) & 1) {
				u32 ep = base * 32 + i;
				if (ep < epFirstApp)
					system |= 1u << ep;
				else
					printf("rtkit(%s): endpoint 0x%02x\n",
					       r.name, ep);
			}
		last = (m.msg0 & epmapLast) != 0;
		if (!sendMgmt(r, mgmtEpmap,
			      (u64)base << 32 | (last ? epmapLast : epmapMore))) {
			*why = "mailbox stuck";
			return false;
		}
	}

	/* "Without starting these RTKit refuses to boot" (rtkit.c). */
	static constexpr u8 sysEps[] = { epDebug, epCrashlog, epSyslog,
					 epIoreport, epOslog };
	for (u8 ep : sysEps)
		if (((system >> ep) & 1) && !rtkitStartEp(r, ep)) {
			*why = "mailbox stuck";
			return false;
		}

	if (!waitPower(r, r.iopPower, rtkitPowerOn)) {
		*why = r.crashed ? "the coprocessor crashed"
				 : "IOP never reached ON";
		return false;
	}
	/* The AP is on: the firmware starts its syslog. */
	if (!sendMgmt(r, mgmtApPwr, rtkitPowerOn)) {
		*why = "mailbox stuck";
		return false;
	}
	printf("rtkit(%s): running\n", r.name);
	return true;
}

bool rtkitQuiesce(struct rtkit &r)
{
	return switchPower(r, rtkitPowerQuiesced);
}

bool rtkitSleep(struct rtkit &r)
{
	bool ok = switchPower(r, rtkitPowerSleep);
	sioCpuStop(&r.mbox);
	return ok;
}
