// SPDX-License-Identifier: GPL-2.0
/*
 * SPMI (spmi.h). Command word, mainline
 * drivers/spmi/spmi-apple-controller.c (apple_spmi_pack_cmd): opcode in
 * bits 7:0 (with the byte count - 1 in its low bits), slave id 14:8,
 * "active" bit 15, register address 31:16; write data follows as
 * little-endian 32-bit words. Each command answers with one status
 * word (opcode and slave id echoed, a parity/ack field in 31:16 and the
 * ack in bit 15), then the read data. Opcodes from the SPMI
 * specification: extended register write long 0x30, read long 0x38.
 *
 * Registers: status 0x0, command 0x4, reply 0x8, RX empty bit 24, TX
 * empty bit 8 (the t8103 layout). Controllers whose ADT node has "gen"
 * >= 4 move them to 0x200/0x210/0x220 with RX empty bit 30 and TX empty
 * bit 14 (newer SoCs, not the j313).
 */
#include "spmi.h"

#include "mmio.h"
#include "printf.h"
#include "sysreg.h"

namespace {

constexpr u8 opExtWriteLong = 0x30;
constexpr u8 opExtReadLong = 0x38;
constexpr u32 activeBit = bit(15);
constexpr u32 replyTimeoutMs = 50; /* REG_POLL_TIMEOUT_US */

u32 status(const struct spmiDev &s)
{
	return read32(s.base + s.statusOff);
}

bool waitReply(const struct spmiDev &s)
{
	u64 start = timerMs();
	while (status(s) & s.rxEmpty)
		if (timerMs() - start >= replyTimeoutMs)
			return false;
	return true;
}

/* Drops replies a failed command left behind. */
void drain(const struct spmiDev &s)
{
	for (u32 i = 0; i < 64 && !(status(s) & s.rxEmpty); i++)
		printf("spmi: stale reply 0x%08x\n", read32(s.base + s.replyOff));
}

/*
 * Like Linux's spmi_read_cmd/spmi_write_cmd: command, data, wait for a
 * reply, then the data words. Only a missing reply fails; the checks
 * Linux does not make (FIFO state, the echo, parity, ack) are logged.
 */
bool command(struct spmiDev &s, u8 op, u8 sid, u16 reg, const u8 *in,
	     u32 inLen, u8 *out, u32 outLen)
{
	if (sid > 0xf)
		return false;
	if (!(status(s) & s.txEmpty))
		printf("spmi: command FIFO not empty (status 0x%08x)\n",
		       status(s));
	drain(s);

	write32(s.base + s.cmdOff,
		(u32)reg << 16 | activeBit | (u32)sid << 8 | op);
	for (u32 i = 0; i < inLen;) {
		u32 w = 0;
		for (u32 j = 0; j < 4 && i < inLen; j++)
			w |= (u32)in[i++] << (8 * j);
		write32(s.base + s.cmdOff, w);
	}

	if (!waitReply(s)) {
		printf("spmi: no reply (op 0x%02x sid %u reg 0x%04x)\n", op, sid,
		       reg);
		return false;
	}
	u32 reply = read32(s.base + s.replyOff);
	if ((reply & 0xff) != op || ((reply >> 8) & 0x7f) != sid)
		printf("spmi: reply 0x%08x for op 0x%02x sid %u\n", reply, op,
		       sid);
	for (u32 i = 0; i < outLen;) {
		if (!waitReply(s)) {
			printf("spmi: short reply\n");
			return false;
		}
		u32 w = read32(s.base + s.replyOff);
		for (u32 j = 0; j < 4 && i < outLen; j++)
			out[i++] = (u8)(w >> (8 * j));
	}
	/* One parity bit per byte read; a write is acknowledged instead. */
	if (outLen && (reply >> 16) != (1u << outLen) - 1)
		printf("spmi: reply 0x%08x: parity bits unexpected\n", reply);
	if (!outLen && !(reply & activeBit))
		printf("spmi: write reply 0x%08x without ack\n", reply);
	return true;
}

} // namespace

bool spmiOpen(struct spmiDev &s, const struct adt *adt,
	      const struct adtNodeHdr *node)
{
	if (!node)
		return false;
	u64 base = adtRegPa(adt, node, adtParent(adt, node), 0);
	if (!base)
		return false;
	s.base = base;
	if (adtGetU32(adt, node, "gen", 0) >= 4) {
		s.statusOff = 0x200;
		s.cmdOff = 0x210;
		s.replyOff = 0x220;
		s.rxEmpty = bit(30);
		s.txEmpty = bit(14);
	} else {
		s.statusOff = 0x0;
		s.cmdOff = 0x4;
		s.replyOff = 0x8;
		s.rxEmpty = bit(24);
		s.txEmpty = bit(8);
	}
	return true;
}

void spmiOpenBase(struct spmiDev &s, u64 base)
{
	s.base = base;
	s.statusOff = 0x0;
	s.cmdOff = 0x4;
	s.replyOff = 0x8;
	s.rxEmpty = bit(24);
	s.txEmpty = bit(8);
}

bool spmiReadLong(struct spmiDev &s, u8 sid, u16 reg, u8 *buf, u32 len)
{
	if (len < 1 || len > 8)
		return false;
	return command(s, (u8)(opExtReadLong | (len - 1)), sid, reg, nullptr, 0,
		       buf, len);
}

bool spmiWriteLong(struct spmiDev &s, u8 sid, u16 reg, const u8 *buf, u32 len)
{
	if (len < 1 || len > 8)
		return false;
	return command(s, (u8)(opExtWriteLong | (len - 1)), sid, reg, buf, len,
		       nullptr, 0);
}
