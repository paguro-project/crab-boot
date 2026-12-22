// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "adt.h"
#include "types.h"

/*
 * SPI HID link layer: the 256-byte packet format and its CRC-16/USB,
 * plus the spimc controller in polled mode.
 *
 * Packet layout: docs-untracked/INPUT-DRIVERS.md §3.3, observed on
 * hardware; CRC-16/USB over the first 254 bytes, initial value 0.
 * spimc register map: linux drivers/spi/spi-apple.c (polled mode is
 * CFG.MODE = 0, no interrupt controller involved).
 */

constexpr u32 spihidPktLen = 256;
constexpr u32 spihidDataMax = 246;
constexpr u32 spihidReportMax = 1024; /* the traced 849-byte report needs >256 */

struct [[gnu::packed]] spiHidPkt {
	u8 flags;
	u8 dev; /* distinguishes keyboard vs trackpad */
	u16 offset;
	u16 remain;
	u16 length; /* payload bytes in data[] */
	u8 data[spihidDataMax];
	u16 crc16; /* over bytes[0..254) */
};

using spiHidReportCb = bool (*)(u8 dev, const u8 *data, u32 len, void *ctx);

/* Reassembles fragments into whole reports before HID decoding. */
class SpiHidReasm {
  public:
	/* Feeds one packet; fires cb on each whole report. */
	bool push(const struct spiHidPkt &pkt, spiHidReportCb cb, void *ctx);

  private:
	bool copy(const u8 *data, u32 n, u16 offset);
	u8 dev = 0;
	u8 active = 0;
	u16 filled = 0;
	u16 expected = 0;
	u8 buf[spihidReportMax] = {};
};

/* A spimc controller: the parent of the "hid-transport" node, or spi1
 * (the NOR flash, spiNor.h). */
struct spimc {
	u64 base;
	u32 csDelayUs; /* CS asserted to first clock, see spimcXfer */
	bool csLow;    /* CS left asserted by a keepCs transfer */
	u32 clkdiv;    /* CLKDIV: freq = input clock / (clkdiv + 1) */
};

/*
 * Fills `spi` from the ADT and puts the controller in the idle state
 * (FIFOs reset, CS high, no interrupts, polled mode); false when the
 * node is absent.
 */
bool spimcInit(struct spimc *spi, const struct adt *adt);

/* The same idle state for the controller at `base`. */
void spimcInitBase(struct spimc *spi, u64 base, u32 clkdiv);

/*
 * One full-duplex transfer of `len` bytes (tx may be nullptr for a dummy
 * read, rx nullptr for a write); `modeBits` selects CPOL/CPHA. Polled,
 * bounded by a 200 ms timeout; false on timeout or unfinished transfer.
 * keepCs leaves CS asserted so the next transfer continues the same
 * message (no new CS-to-clock delay); a failed transfer always releases
 * CS.
 */
bool spimcXfer(struct spimc *spi, const u8 *tx, u8 *rx, u32 len,
	       u32 modeBits, bool keepCs = false);

/*
 * Direct transport for the internal keyboard/trackpad (INPUT-DRIVERS.md
 * P1'): the hid-transport device sits on a CPU-side spimc controller,
 * which the mainline drivers/spi/spi-apple.c drives by PIO, so no SIO
 * coprocessor is involved. The device only answers once it is powered
 * through its enable pin and signals pending data on an IRQ pin; both
 * pins come from the node's ADT "function-*" properties.
 *
 * spiHidStart powers the controller's PMGR domains, resolves the pins,
 * power-cycles the device and sweeps the four CPOL/CPHA modes until a
 * CRC-valid packet arrives, printing what it sees. False when no mode
 * yields a packet; `why` (optional) then names the failed step.
 */
bool spiHidStart(const struct adt *adt, const char **why = nullptr);

/* True once spiHidStart found a working mode. */
bool spiHidUp();

/*
 * Reads packets while the IRQ pin is asserted (or every 10 ms when the
 * pin is unknown) for up to timeoutMs, reassembles them and fires cb per
 * whole report. timeoutMs = 0 does one non-blocking pass. Returns the
 * number of CRC-valid packets.
 */
u32 spiHidPoll(u32 timeoutMs, spiHidReportCb cb, void *ctx, u32 maxPackets);

u16 spiHidCrc16(const u8 *p, u32 len);

/*
 * Write to the device (linux drivers/input/keyboard/applespi.c,
 * applespi_setup_write_txfrs): 100 us pause, CS low, CS-to-clock delay,
 * the 256-byte packet, 100 us pause, then a 4-byte status read in the
 * same CS assertion; ac 27 68 d5 means accepted. The reply, if any,
 * arrives later as an ordinary read (flags 0x40) through spiHidPoll.
 */
constexpr u32 spihidStatusLen = 4;
constexpr u8 spihidStatusOk[spihidStatusLen] = { 0xac, 0x27, 0x68, 0xd5 };

/*
 * Sends `pkt` (CRC already filled in) and reads the status into
 * `status` (spihidStatusLen + 2 bytes: the slack covers the junk bytes
 * reads can start with). Returns true when the transfers completed and
 * the OK status appears at byte 0..2; false otherwise, `status` still
 * holding what was read.
 */
bool spiHidWrite(const struct spiHidPkt &pkt, u8 status[spihidStatusLen + 2]);