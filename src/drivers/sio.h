// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "adt.h"
#include "types.h"

/*
 * SIO mailbox, the ASC protocol that carries the internal SPI HID
 * devices (docs-untracked/INPUT-DRIVERS.md §3.1-3.2).
 *
 * Register offsets: hardware observation (CPU control 0x44 with START
 * 0x10; mailbox area at base + 0x8000; A2I control 0x110 with FULL
 * BIT(16), send 0x800/0x808; I2A control 0x114 with EMPTY BIT(17),
 * recv 0x810/0x818).
 * Message word layout: hardware observation:70-77,
 * EP[7:0] TAG[12:8] TYPE[23:16] PARAM[31:24] DATA[63:32].
 */

struct sioMsg {
	u64 msg0;
	u32 msg1;
};

struct sioDev {
	u64 cpuBase; /* ADT reg[0] of the "sio" node */
	u64 mbox;     /* cpuBase + 0x8000 */
};

/* Fills `s` from the "sio" ADT node; false when absent or reg-less. */
bool sioInit(struct sioDev *s, const struct adt *adt);

/* Builds the SIO message word from its fields. */
struct sioMsg sioMakeMsg(u8 ep, u8 tag, u8 type, u8 param, u64 data);

/* Sets the coprocessor START bit (ascCpuStart). */
bool sioCpuStart(struct sioDev *s);

/* Sends one message, waiting up to 200 ms for a free A2I slot. */
bool sioSend(struct sioDev *s, struct sioMsg msg);

/* Pops one message; false on timeoutMs without an I2A message. */
bool sioRecv(struct sioDev *s, struct sioMsg *msg, u32 timeoutMs);

