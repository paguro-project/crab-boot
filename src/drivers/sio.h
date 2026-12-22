// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "adt.h"
#include "types.h"

/*
 * SIO mailbox, the ASC protocol that carries the internal SPI HID
 * devices (docs-untracked/INPUT-DRIVERS.md §3.1-3.2).
 *
 * Register offsets (mainline drivers/soc/apple/mailbox.c, ASC v4 map):
 * CPU control 0x44 with START 0x10; mailbox area at base + 0x8000;
 * A2I control 0x110 (FULL BIT(16)), send 0x800/0x808, loopback recv
 * 0x810/0x818; I2A control 0x114 (EMPTY BIT(17)), device recv
 * 0x830/0x838. Reading 0x810/0x818 instead of 0x830/0x838 never sees
 * a coprocessor message.
 *
 * RTKit management messages carry the endpoint in msg1 and put the
 * type in msg0 bits 59:52. The SPI HID application protocol (endpoint
 * 0x20) packs its own fields in msg0: SUB[7:0] TAG[13:8] TYPE[23:16]
 * PARAM[31:24] DATA[63:32].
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

/*
 * The same mailbox layout on any ASC coprocessor ("smc", "ans"): fills
 * `s` from reg[0] of the ADT node named `name`.
 */
bool sioInitNode(struct sioDev *s, const struct adt *adt, const char *name);

/* Builds an RTKit management message: endpoint in msg1, type in msg0
 * bits 59:52, payload in the bits below. */
struct sioMsg sioMgmtMsg(u8 ep, u8 type, u64 payload);

/* Builds an application message: endpoint in msg1, the SPI HID field
 * layout (sub/tag/type/param/data) in msg0. */
struct sioMsg sioMakeMsg(u8 ep, u8 sub, u8 tag, u8 type, u8 param, u64 data);

/* True when the coprocessor's START bit (0x44 bit 4) is set. */
bool sioCpuRunning(const struct sioDev *s);

/*
 * Sets the START bit so the coprocessor runs the firmware loaded in its
 * memory, whether or not iBoot left it running. If nothing answers, the
 * mailbox handshake in hidStart times out and says so.
 */
bool sioCpuStart(struct sioDev *s);

/* Clears the START bit: the coprocessor stops fetching instructions. */
void sioCpuStop(struct sioDev *s);

/* Prints the CPU control and both mailbox control registers. */
void sioDumpState(const struct sioDev *s);

/* Sends one message, waiting up to 200 ms for a free A2I slot. */
bool sioSend(struct sioDev *s, struct sioMsg msg);

/* Pops one message; false on timeoutMs without an I2A message. */
bool sioRecv(struct sioDev *s, struct sioMsg *msg, u32 timeoutMs);

