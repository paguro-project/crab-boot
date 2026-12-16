// SPDX-License-Identifier: GPL-2.0
#include "hid.h"

#include "dart.h"
#include "input.h"
#include "keymap.h"
#include "mmio.h"
#include "sio.h"
#include "spi_hid.h"
#include "string.h"
#include "sysreg.h"

/* Shared-memory rings for the SIO SPI channels (INPUT-DRIVERS.md §3.2). */
#define HID_RX_LEN 1024
#define HID_TX_LEN 64

/*
 * Ring descriptor offsets observed by the tracer
 * (hardware observation:118-127): RX pointer/size at
 * 0x48/0x50, TX pointer/size at 0xa8/0xb0. Treat as observations.
 */
#define RING_RX_PTR 0x48
#define RING_RX_SIZE 0x50
#define RING_TX_PTR 0xa8
#define RING_TX_SIZE 0xb0

/* SIO message types and SPI endpoints (trace_keyboard.py:79-131). */
#define SIO_TYPE_START 2
#define SIO_TYPE_SETUP 3
#define SIO_TYPE_SETUP_IO 6
#define SIO_TYPE_ACK 0x65
#define SIO_TYPE_COMPLETE_IO 0x68
#define SIO_EP_SPI_TX 0x1a
#define SIO_EP_SPI_RX 0x1b
#define SIO_EP_MBOX 0x20

static struct sio_dev g_sio;
static u8 g_rx[HID_RX_LEN] __attribute__((aligned(16)));
static u8 g_tx[HID_TX_LEN] __attribute__((aligned(16)));
static struct spi_hid_reasm g_reasm;
static u8 g_prev_keys[6];

static u64 hid_now_ms(void)
{
	static u64 freq;

	if (!freq)
		freq = read_sysreg(CNTFRQ_EL0);
	return read_sysreg(CNTPCT_EL0) / freq;
}

static bool hid_report_to_input(u8 dev, const u8 *data, u32 len, void *ctx)
{
	(void)ctx;

	/* Keyboard boot report: modifier, reserved byte, six key slots. */
	if (len == 8 && data[1] == 0) {
		u8 cur[6];
		for (int i = 0; i < 6; i++)
			cur[i] = data[2 + i];
		for (int i = 0; i < 6; i++) {
			if (cur[i] == g_prev_keys[i])
				continue;
			struct input_event e = {
				.type = INPUT_KEY,
				.code = cur[i] ? keymap_char(cur[i], data[0])
					       : KEYMAP_NONE,
				.state = cur[i] ? 1 : 0,
			};
			input_push(&e);
		}
		memcpy(g_prev_keys, cur, sizeof(cur));
		return true;
	}

	/*
	 * Trackpad and unknown reports: one raw event carrying the device
	 * and length; the multitouch decode lands in phase P3 once the
	 * report format is seen on hardware (INPUT-DRIVERS.md §6.5).
	 */
	struct input_event e = {
		.type = INPUT_FINGER,
		.code = dev,
		.state = 1,
		.info = (u16)len,
	};
	input_push(&e);
	return true;
}

bool hid_start(const struct adt *adt)
{
	if (!dart_bypass_by_name(adt, "dart-sio"))
		return false;
	if (!sio_init(&g_sio, adt))
		return false;
	if (!sio_cpu_start(&g_sio))
		return false;

	/* Ring descriptors: with the MMU off, PA == VA for the statics. */
	write64((u64)(uintptr_t)g_rx + RING_RX_PTR, (u64)(uintptr_t)g_rx);
	write64((u64)(uintptr_t)g_rx + RING_RX_SIZE, HID_RX_LEN);
	write64((u64)(uintptr_t)g_tx + RING_TX_PTR, (u64)(uintptr_t)g_tx);
	write64((u64)(uintptr_t)g_tx + RING_TX_SIZE, HID_TX_LEN);

	u8 tag = 0;
	sio_send(&g_sio, sio_msg(SIO_EP_MBOX, tag++, SIO_TYPE_START, 0, 0));
	sio_send(&g_sio,
		 sio_msg(SIO_EP_MBOX, tag++, SIO_TYPE_SETUP, 0x1,
			 (u64)(uintptr_t)g_rx >> 12));
	sio_send(&g_sio, sio_msg(SIO_EP_MBOX, tag++, SIO_TYPE_SETUP, 0x2,
				 HID_RX_LEN / 8));
	/* Second block ("maybe config", PARAM 0xb/0xc): the tracer never
	 * showed its descriptor offsets; reuse the TX ring as a guess. */
	sio_send(&g_sio, sio_msg(SIO_EP_MBOX, tag++, SIO_TYPE_SETUP, 0xb,
				 (u64)(uintptr_t)g_tx >> 12));
	sio_send(&g_sio, sio_msg(SIO_EP_MBOX, tag++, SIO_TYPE_SETUP, 0xc,
				 HID_TX_LEN / 8));

	struct sio_msg m;
	if (!sio_recv(&g_sio, &m, 200))
		return false; /* no ack: the SIO coprocessor is not alive */
	if (((m.msg0 >> 16) & 0xff) != SIO_TYPE_ACK)
		return false;

	sio_send(&g_sio, sio_msg(SIO_EP_SPI_TX, tag++, SIO_TYPE_SETUP_IO, 0, 0));
	sio_send(&g_sio, sio_msg(SIO_EP_SPI_RX, tag++, SIO_TYPE_SETUP_IO, 0, 0));
	return true;
}

u32 hid_pump(u32 timeout_ms, hid_report_cb cb, void *ctx, u32 max_packets)
{
	u64 start = hid_now_ms();
	u32 packets = 0;

	while (hid_now_ms() - start < timeout_ms && packets < max_packets) {
		struct sio_msg m;
		if (!sio_recv(&g_sio, &m, 20))
			continue;
		if (((m.msg0 >> 16) & 0xff) != SIO_TYPE_COMPLETE_IO)
			continue;

		/* Drain the RX ring: 256-byte packets, CRC-checked. */
		for (u32 off = 0; off + SPIHID_PKT_LEN <= HID_RX_LEN;
		     off += SPIHID_PKT_LEN) {
			const struct spi_hid_pkt *p =
				(const struct spi_hid_pkt *)(g_rx + off);
			if (!p->length || p->length > SPIHID_DATA_MAX)
				continue;
			if (spi_hid_crc16((const u8 *)p, SPIHID_PKT_LEN - 2) !=
			    p->crc16)
				continue;
			packets++;
			spi_hid_reasm_push(&g_reasm, p, cb, ctx);
		}
	}
	return packets;
}

/* Exposed for the verbose session: boot reports go to the input ring. */
bool hid_report_default(u8 dev, const u8 *data, u32 len, void *ctx)
{
	return hid_report_to_input(dev, data, len, ctx);
}