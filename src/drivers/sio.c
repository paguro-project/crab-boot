// SPDX-License-Identifier: GPL-2.0
#include "sio.h"

#include "adt.h"
#include "mmio.h"
#include "sysreg.h"

#define SIO_CPU_CONTROL 0x44
#define SIO_CPU_START BIT(4)
#define SIO_MBOX_OFFSET 0x8000

#define SIO_A2I_CONTROL 0x110
#define SIO_A2I_FULL BIT(16)
#define SIO_A2I_SEND0 0x800
#define SIO_A2I_SEND1 0x808

#define SIO_I2A_CONTROL 0x114
#define SIO_I2A_EMPTY BIT(17)
#define SIO_I2A_RECV0 0x810
#define SIO_I2A_RECV1 0x818

/* Millis since boot; CNTFRQ is fixed on T8103. */
static u64 sio_now_ms(void)
{
	static u64 freq;

	if (!freq)
		freq = read_sysreg(CNTFRQ_EL0);
	return read_sysreg(CNTPCT_EL0) / freq;
}

static bool sio_expired(u64 start_ms, u32 timeout_ms)
{
	return sio_now_ms() - start_ms >= timeout_ms;
}

bool sio_init(struct sio_dev *s, const struct adt *adt)
{
	const struct adt_node_hdr *node = adt_find_by_name(adt, "sio");

	if (!node)
		return false;

	u64 base = adt_reg_cell(adt, node, 0);
	if (!base)
		return false;

	s->cpu_base = base;
	s->mbox = base + SIO_MBOX_OFFSET;
	return true;
}

struct sio_msg sio_msg(u8 ep, u8 tag, u8 type, u8 param, u64 data)
{
	struct sio_msg m = {
		.msg0 = data << 32 | (u64)param << 24 | (u64)type << 16 |
			(u64)tag << 8 | ep,
		.msg1 = 0,
	};

	return m;
}

bool sio_cpu_start(struct sio_dev *s)
{
	write32(s->cpu_base + SIO_CPU_CONTROL, SIO_CPU_START);
	return (read32(s->cpu_base + SIO_CPU_CONTROL) & SIO_CPU_START) != 0;
}

bool sio_send(struct sio_dev *s, struct sio_msg msg)
{
	u64 start = sio_now_ms();

	while (read32(s->mbox + SIO_A2I_CONTROL) & SIO_A2I_FULL) {
		if (sio_expired(start, 200))
			return false; /* mailbox stuck */
	}

	dma_wmb();
	write64(s->mbox + SIO_A2I_SEND0, msg.msg0);
	write64(s->mbox + SIO_A2I_SEND1, msg.msg1);
	return true;
}

bool sio_recv(struct sio_dev *s, struct sio_msg *msg, u32 timeout_ms)
{
	u64 start = sio_now_ms();

	for (;;) {
		if (!(read32(s->mbox + SIO_I2A_CONTROL) & SIO_I2A_EMPTY)) {
			msg->msg0 = read64(s->mbox + SIO_I2A_RECV0);
			msg->msg1 = (u32)read64(s->mbox + SIO_I2A_RECV1);
			dma_rmb();
			return true;
		}
		if (sio_expired(start, timeout_ms))
			return false;
	}
}