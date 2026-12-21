// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "adt.h"
#include "types.h"

/*
 * Apple I2C controller, a PASemi SMBus block (linux
 * drivers/i2c/busses/i2c-pasemi-core.c): TX FIFO 0x00 (START bit 8, STOP
 * bit 9, READ bit 10, data/length in 7:0), RX FIFO 0x04 (EMPTY bit 8),
 * status SMSTA 0x14 (XIP bit 28, XEN bit 27), control CTL 0x1c (EN bit
 * 11, clear RX bit 10 / TX bit 9, clock divider 7:0), revision 0x28.
 * Polled; no interrupts.
 */
struct i2cBus {
	u64 base = 0;
};

/*
 * Fills `bus` from the ADT node `name` (e.g. "i2c0"), powers its PMGR
 * domains and, if iBoot left no clock divider, programs one for 100 kHz
 * from the 24 MHz reference (t8103.dtsi clkref). False when the node or
 * its reg is missing.
 */
bool i2cInit(struct i2cBus *bus, const struct adt *adt, const char *name);

/*
 * SMBus block read of register `reg` at 7-bit address `addr`: the
 * device answers with a count byte first, then the data. Returns the
 * bytes stored in `buf` (at most `len`), or -1 on a bus timeout.
 */
int i2cBlockRead(struct i2cBus *bus, u8 addr, u8 reg, u8 *buf, u32 len);

/* SMBus block write: register, count byte, then `len` data bytes.
 * Returns `len`, or -1 on a bus timeout. */
int i2cBlockWrite(struct i2cBus *bus, u8 addr, u8 reg, const u8 *buf,
		  u32 len);
