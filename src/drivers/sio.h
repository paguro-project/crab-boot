/* SPDX-License-Identifier: GPL-2.0 */
#ifndef CRAB_SIO_H
#define CRAB_SIO_H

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

struct sio_msg {
	u64 msg0;
	u32 msg1;
};

struct sio_dev {
	u64 cpu_base; /* ADT reg[0] of the "sio" node */
	u64 mbox;     /* cpu_base + 0x8000 */
};

/* Fills `s` from the "sio" ADT node; false when absent or reg-less. */
bool sio_init(struct sio_dev *s, const struct adt *adt);

/* Builds the SIO message word from its fields. */
struct sio_msg sio_msg(u8 ep, u8 tag, u8 type, u8 param, u64 data);

/* Sets the coprocessor START bit (asc_cpu_start). */
bool sio_cpu_start(struct sio_dev *s);

/* Sends one message, waiting up to 200 ms for a free A2I slot. */
bool sio_send(struct sio_dev *s, struct sio_msg msg);

/* Pops one message; false on timeout_ms without an I2A message. */
bool sio_recv(struct sio_dev *s, struct sio_msg *msg, u32 timeout_ms);

#endif