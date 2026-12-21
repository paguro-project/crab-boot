// SPDX-License-Identifier: GPL-2.0
/*
 * Paguro: internal keyboard and trackpad of the Apple MacBook Air (M1,
 * 2020, j313), reached over spi3 with the direct SPI HID transport.
 *
 * Transport (as crab-boot drives it, src/drivers/spiHid.cpp):
 *  - 256-byte packets: flags, device, le16 offset, le16 remaining,
 *    le16 length, 246 data bytes, le16 CRC-16 over the first 254 bytes.
 *    A read clocks 256 + 2 bytes; the packet starts at byte 0, 1 or 2
 *    and is the one whose CRC matches.
 *  - Packets of one device are concatenated (offset/remaining) into a
 *    message of up to 1024 bytes.
 *  - The device pulls its interrupt line low while it has data; one read
 *    per assertion. Writes are a 256-byte packet and, with CS still
 *    asserted 100 us later, a 4-byte status (ac 27 68 d5 = accepted).
 *  - 100 us from CS asserted to the first clock (without it the packet
 *    arrives shifted by one byte) and 100 us between transfers.
 *  - The enable pin powers the device; it starts sending after power up,
 *    which is how the SPI mode (CPOL/CPHA) is found: power cycle, listen,
 *    keep the first mode that yields a CRC-valid packet.
 *
 * Messages follow drivers/input/keyboard/applespi.c (the Intel MacBook
 * driver): 8-byte header (le16 type, zero, counter, le16 rsp_buf_len,
 * le16 length), payload, le16 CRC. Keyboard 0x0110, touchpad 0x0210,
 * touchpad info 0x1020, multitouch mode switch 0x0252, caps-lock LED
 * 0x0151.
 */

#include <linux/completion.h>
#include <linux/crc16.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/interrupt.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/spi/spi.h>
#include <linux/unaligned.h>
#include <linux/workqueue.h>

#define PSH_PKT_LEN		256
#define PSH_PKT_DATA		246
#define PSH_SLACK		2
#define PSH_READ_LEN		(PSH_PKT_LEN + PSH_SLACK)
#define PSH_STATUS_LEN		4
#define PSH_REPORT_MAX		1024
#define PSH_RW_DELAY_US		100
#define PSH_OFF_MS		20
#define PSH_LISTEN_MS		1000
#define PSH_REPLY_MS		1000
#define PSH_POLL_MS		10
#define PSH_SPEED_HZ		1904762	/* clock divider 63 from 120 MHz */

#define PKT_TYPE_WRITE		0x40
#define PKT_DEV_KEYB		0x01
#define PKT_DEV_TPAD		0x02
#define PKT_DEV_INFO		0xd0

#define MSG_HEADER_LEN		8
#define MSG_KEYBOARD		0x0110
#define MSG_TOUCHPAD		0x0210
#define MSG_TP_INFO		0x1020
#define MSG_MT_INIT		0x0252
#define MSG_CAPSL		0x0151
#define MT_INIT_CMD		0x0102

#define KBD_PAYLOAD_LEN		10	/* unknown, modifiers, unknown, keys[6], fn */
#define KBD_ROLLOVER		6

/* struct touchpad_protocol and struct tp_finger of applespi.c */
#define TP_CLICKED		1
#define TP_FINGERS		30
#define TP_HEADER_LEN		48
#define TP_FINGER_LEN		30
#define TP_MAX_FINGERS		11
#define TP_MAX_ORIENTATION	16384
#define TP_INFO_MODEL_FLAGS	105
#define TP_INFO_MODEL_NO	106

static const u8 psh_status_ok[PSH_STATUS_LEN] = { 0xac, 0x27, 0x68, 0xd5 };

static int mode = -1;
module_param(mode, int, 0444);
MODULE_PARM_DESC(mode, "SPI mode 0-3 (bit 0 CPOL, bit 1 CPHA); -1 = find it");

static unsigned int fnmode = 1;
module_param(fnmode, uint, 0644);
MODULE_PARM_DESC(fnmode, "Fn key: 0 = off, [1] = media keys first, 2 = F-keys first");

static bool iso_layout;
module_param(iso_layout, bool, 0644);
MODULE_PARM_DESC(iso_layout, "Swap the grave and 102nd keys (ISO keyboards)");

/* HID keyboard usages to key codes (applespi_scancodes). */
static const unsigned short psh_keycodes[] = {
	0, 0, 0, 0,
	KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I, KEY_J,
	KEY_K, KEY_L, KEY_M, KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R, KEY_S, KEY_T,
	KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z,
	KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9, KEY_0,
	KEY_ENTER, KEY_ESC, KEY_BACKSPACE, KEY_TAB, KEY_SPACE, KEY_MINUS,
	KEY_EQUAL, KEY_LEFTBRACE, KEY_RIGHTBRACE, KEY_BACKSLASH, 0,
	KEY_SEMICOLON, KEY_APOSTROPHE, KEY_GRAVE, KEY_COMMA, KEY_DOT, KEY_SLASH,
	KEY_CAPSLOCK,
	KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6, KEY_F7, KEY_F8, KEY_F9,
	KEY_F10, KEY_F11, KEY_F12, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	KEY_RIGHT, KEY_LEFT, KEY_DOWN, KEY_UP,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, KEY_102ND,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, KEY_RO, 0, KEY_YEN, 0, 0, 0, 0, 0,
	0, KEY_KATAKANAHIRAGANA, KEY_MUHENKAN
};

/* One per bit of the modifiers byte, HID boot report order. */
static const unsigned short psh_modifiers[8] = {
	KEY_LEFTCTRL, KEY_LEFTSHIFT, KEY_LEFTALT, KEY_LEFTMETA,
	0, KEY_RIGHTSHIFT, KEY_RIGHTALT, KEY_RIGHTMETA
};

struct psh_translation {
	unsigned short from;
	unsigned short to;
	bool fkey;
};

static const struct psh_translation psh_fn_keys[] = {
	{ KEY_BACKSPACE, KEY_DELETE },
	{ KEY_ENTER,	KEY_INSERT },
	{ KEY_F1,	KEY_BRIGHTNESSDOWN,	true },
	{ KEY_F2,	KEY_BRIGHTNESSUP,	true },
	{ KEY_F3,	KEY_SCALE,		true },
	{ KEY_F4,	KEY_DASHBOARD,		true },
	{ KEY_F5,	KEY_KBDILLUMDOWN,	true },
	{ KEY_F6,	KEY_KBDILLUMUP,		true },
	{ KEY_F7,	KEY_PREVIOUSSONG,	true },
	{ KEY_F8,	KEY_PLAYPAUSE,		true },
	{ KEY_F9,	KEY_NEXTSONG,		true },
	{ KEY_F10,	KEY_MUTE,		true },
	{ KEY_F11,	KEY_VOLUMEDOWN,		true },
	{ KEY_F12,	KEY_VOLUMEUP,		true },
	{ KEY_RIGHT,	KEY_END },
	{ KEY_LEFT,	KEY_HOME },
	{ KEY_DOWN,	KEY_PAGEDOWN },
	{ KEY_UP,	KEY_PAGEUP },
	{ }
};

static const struct psh_translation psh_iso_keys[] = {
	{ KEY_GRAVE,	KEY_102ND },
	{ KEY_102ND,	KEY_GRAVE },
	{ }
};

/* Touchpad axes by model number (applespi_tp_models). */
struct psh_tp_dims {
	u8 model;
	int x_min, y_min, x_max, y_max;
};

static const struct psh_tp_dims psh_tp_models[] = {
	{ 0x04, -5087, -182, 5579, 6089 },
	{ 0x05, -6243, -170, 6749, 7685 },
	{ 0x06, -7456, -163, 7976, 9283 },
	{ }
};

struct psh {
	struct spi_device *spi;
	struct gpio_desc *enable;
	int irq;
	bool irq_on;

	/* Transfers, buffers, reassembly and decoding. */
	struct mutex io;
	u8 *rx;
	u8 *tx;
	u8 *status;
	u8 counter;

	u8 r_dev;
	bool r_active;
	u32 r_filled;
	u32 r_expected;
	u8 report[PSH_REPORT_MAX];

	/* Link state. */
	bool up;
	bool polling;
	bool stopping;
	u32 reads, zero, valid, bad;
	struct completion first;
	struct completion info_done;
	struct completion mt_done;
	struct work_struct start_work;
	struct delayed_work poll_work;
	struct work_struct cmd_work;

	/* Caps-lock LED, set from input events (atomic context). */
	spinlock_t cmd_lock;
	bool want_capsl;
	bool have_capsl;

	/* Keyboard. */
	struct input_dev *kbd;
	u8 last_keys[KBD_ROLLOVER];
	u8 last_keys_fn[KBD_ROLLOVER];
	u8 last_fn;
	bool kbd_shown;

	/* Trackpad, registered once the info reply sized its axes. */
	struct input_dev *tp;
	u8 tp_model, tp_flags;
	bool tp_info_seen;
	struct psh_tp_dims dims;
	struct input_mt_pos pos[TP_MAX_FINGERS];
	int slots[TP_MAX_FINGERS];
	bool tp_shown;
	bool unknown_shown;
};

static int s16_at(const u8 *p)
{
	return (s16)get_unaligned_le16(p);
}

/* ---- transport ------------------------------------------------------ */

static bool psh_pkt_valid(const u8 *b)
{
	u16 len = get_unaligned_le16(b + 6);

	return len && len <= PSH_PKT_DATA &&
	       crc16(0, b, PSH_PKT_LEN - 2) ==
		       get_unaligned_le16(b + PSH_PKT_LEN - 2);
}

static void psh_dispatch(struct psh *p, u8 dev, const u8 *msg, u32 len);

/* Feeds one packet into the message being reassembled. */
static void psh_reassemble(struct psh *p, const u8 *pkt)
{
	u8 dev = pkt[1];
	u32 offset = get_unaligned_le16(pkt + 2);
	u32 remain = get_unaligned_le16(pkt + 4);
	u32 n = get_unaligned_le16(pkt + 6);

	if (!p->r_active || p->r_dev != dev || offset == 0) {
		p->r_dev = dev;
		p->r_active = true;
		p->r_filled = 0;
		p->r_expected = offset + n + remain;
	}
	if (offset + n > PSH_REPORT_MAX) {
		p->r_active = false;
		return;
	}
	memcpy(p->report + offset, pkt + 8, n);
	p->r_filled = offset + n;
	if (p->r_filled < p->r_expected)
		return;
	p->r_active = false;
	psh_dispatch(p, dev, p->report, p->r_filled);
}

/* One read of a packet the device has ready. Called with p->io held. */
static void psh_read_locked(struct psh *p)
{
	struct spi_transfer t = {
		.rx_buf = p->rx,
		.len = PSH_READ_LEN,
	};
	int at, ret, i;

	memset(p->rx, 0, PSH_READ_LEN);
	ret = spi_sync_transfer(p->spi, &t, 1);
	if (ret) {
		dev_warn_ratelimited(&p->spi->dev, "read failed: %d\n", ret);
		return;
	}
	p->reads++;

	if (!memchr_inv(p->rx, 0, PSH_PKT_LEN)) {
		p->zero++;
		return;
	}
	for (at = 0; at <= PSH_SLACK; at++)
		if (psh_pkt_valid(p->rx + at))
			break;
	if (at > PSH_SLACK) {
		p->bad++;
		return;
	}
	if (!p->valid++) {
		dev_info(&p->spi->dev, "first packet at byte %d:", at);
		for (i = 0; i < 16; i++)
			pr_cont(" %02x", p->rx[at + i]);
		pr_cont("\n");
	}
	complete(&p->first);
	psh_reassemble(p, p->rx + at);
}

static void psh_read(struct psh *p)
{
	mutex_lock(&p->io);
	psh_read_locked(p);
	mutex_unlock(&p->io);
}

static irqreturn_t psh_irq(int irq, void *data)
{
	psh_read(data);
	return IRQ_HANDLED;
}

static void psh_poll_work(struct work_struct *work)
{
	struct psh *p = container_of(to_delayed_work(work), struct psh,
				     poll_work);

	psh_read(p);
	if (p->polling && !p->stopping)
		schedule_delayed_work(&p->poll_work,
				      msecs_to_jiffies(PSH_POLL_MS));
}

/*
 * Sends one message (applespi_send_cmd_msg): `payload` without its CRC.
 * rsp_buf_len 0 means "same as the payload length".
 */
static int psh_send(struct psh *p, u8 dev, u16 type, u8 zero,
		    u16 rsp_buf_len, const void *payload, u32 plen)
{
	struct spi_transfer t[2] = {
		{
			.tx_buf = p->tx,
			.len = PSH_PKT_LEN,
			.delay = {
				.value = PSH_RW_DELAY_US,
				.unit = SPI_DELAY_UNIT_USECS,
			},
		},
		{
			.rx_buf = p->status,
			.len = PSH_STATUS_LEN + PSH_SLACK,
		},
	};
	u32 msg_len = MSG_HEADER_LEN + plen + 2;
	u8 *m = p->tx + 8;
	int ret, off;

	mutex_lock(&p->io);
	memset(p->tx, 0, PSH_PKT_LEN);
	put_unaligned_le16(type, m);
	m[2] = zero;
	m[3] = p->counter++;
	put_unaligned_le16(rsp_buf_len ? rsp_buf_len : plen, m + 4);
	put_unaligned_le16(plen, m + 6);
	if (plen)
		memcpy(m + MSG_HEADER_LEN, payload, plen);
	put_unaligned_le16(crc16(0, m, msg_len - 2), m + msg_len - 2);

	p->tx[0] = PKT_TYPE_WRITE;
	p->tx[1] = dev;
	put_unaligned_le16(msg_len, p->tx + 6);
	put_unaligned_le16(crc16(0, p->tx, PSH_PKT_LEN - 2),
			   p->tx + PSH_PKT_LEN - 2);

	memset(p->status, 0, PSH_STATUS_LEN + PSH_SLACK);
	ret = spi_sync_transfer(p->spi, t, ARRAY_SIZE(t));
	if (!ret) {
		ret = -EIO;
		for (off = 0; off <= PSH_SLACK; off++)
			if (!memcmp(p->status + off, psh_status_ok,
				    PSH_STATUS_LEN))
				ret = 0;
	}
	if (ret)
		dev_warn(&p->spi->dev,
			 "command %04x to %02x: status %*ph (%d)\n", type, dev,
			 PSH_STATUS_LEN + PSH_SLACK, p->status, ret);
	mutex_unlock(&p->io);
	return ret;
}

/* ---- keyboard ------------------------------------------------------- */

static const struct psh_translation *
psh_find(const struct psh_translation *table, unsigned short key)
{
	for (; table->from; table++)
		if (table->from == key)
			return table;
	return NULL;
}

static unsigned short psh_code_to_key(u8 code, bool fn)
{
	const struct psh_translation *t;
	unsigned short key = code < ARRAY_SIZE(psh_keycodes) ?
				     psh_keycodes[code] : 0;

	if (fnmode) {
		t = psh_find(psh_fn_keys, key);
		if (t && (t->fkey ? (fnmode == 2) == fn : fn))
			key = t->to;
	}
	if (iso_layout) {
		t = psh_find(psh_iso_keys, key);
		if (t)
			key = t->to;
	}
	return key;
}

static void psh_keyboard(struct psh *p, const u8 *k)
{
	const u8 *keys = k + 3;
	u8 modifiers = k[1];
	u8 fn = k[9] ? 1 : 0;
	int i;

	if (!p->kbd_shown) {
		p->kbd_shown = true;
		dev_info(&p->spi->dev, "keyboard: first report %*ph\n",
			 KBD_PAYLOAD_LEN, k);
	}

	/* All keys 1: rollover overflow. */
	if (!memchr_inv(keys, 1, KBD_ROLLOVER))
		return;

	for (i = 0; i < KBD_ROLLOVER; i++) {
		if (!p->last_keys[i] ||
		    memchr(keys, p->last_keys[i], KBD_ROLLOVER))
			continue;
		input_report_key(p->kbd,
				 psh_code_to_key(p->last_keys[i],
						 p->last_keys_fn[i]), 0);
		p->last_keys_fn[i] = 0;
	}
	for (i = 0; i < KBD_ROLLOVER; i++) {
		if (keys[i] > 3 && keys[i] < ARRAY_SIZE(psh_keycodes)) {
			input_report_key(p->kbd, psh_code_to_key(keys[i], fn),
					 1);
			p->last_keys_fn[i] = fn;
		}
	}
	for (i = 0; i < ARRAY_SIZE(psh_modifiers); i++)
		if (psh_modifiers[i])
			input_report_key(p->kbd, psh_modifiers[i],
					 !!(modifiers & BIT(i)));
	if (fn != p->last_fn)
		input_report_key(p->kbd, KEY_FN, fn);
	p->last_fn = fn;
	input_sync(p->kbd);
	memcpy(p->last_keys, keys, KBD_ROLLOVER);
}

static int psh_kbd_event(struct input_dev *dev, unsigned int type,
			 unsigned int code, int value)
{
	struct psh *p = input_get_drvdata(dev);
	unsigned long flags;

	if (type != EV_LED || code != LED_CAPSL)
		return -EINVAL;
	spin_lock_irqsave(&p->cmd_lock, flags);
	p->want_capsl = !!value;
	spin_unlock_irqrestore(&p->cmd_lock, flags);
	schedule_work(&p->cmd_work);
	return 0;
}

static void psh_cmd_work(struct work_struct *work)
{
	struct psh *p = container_of(work, struct psh, cmd_work);
	unsigned long flags;
	bool on;
	u8 cmd[2];

	if (!p->up || p->stopping)
		return;
	spin_lock_irqsave(&p->cmd_lock, flags);
	on = p->want_capsl;
	spin_unlock_irqrestore(&p->cmd_lock, flags);
	if (on == p->have_capsl)
		return;
	cmd[0] = 0x01;
	cmd[1] = on ? 2 : 0;
	if (!psh_send(p, PKT_DEV_KEYB, MSG_CAPSL, 0, 0, cmd, sizeof(cmd)))
		p->have_capsl = on;
}

static int psh_register_keyboard(struct psh *p)
{
	struct input_dev *in;
	int i;

	in = devm_input_allocate_device(&p->spi->dev);
	if (!in)
		return -ENOMEM;
	in->name = "Paguro SPI Keyboard";
	in->phys = "paguro-spi-hid/input0";
	in->id.bustype = BUS_SPI;
	in->id.vendor = 0x05ac;
	in->event = psh_kbd_event;
	input_set_drvdata(in, p);

	__set_bit(EV_REP, in->evbit);
	input_set_capability(in, EV_LED, LED_CAPSL);
	input_set_capability(in, EV_KEY, KEY_FN);
	for (i = 0; i < ARRAY_SIZE(psh_keycodes); i++)
		if (psh_keycodes[i])
			input_set_capability(in, EV_KEY, psh_keycodes[i]);
	for (i = 0; i < ARRAY_SIZE(psh_modifiers); i++)
		if (psh_modifiers[i])
			input_set_capability(in, EV_KEY, psh_modifiers[i]);
	for (i = 0; psh_fn_keys[i].from; i++)
		input_set_capability(in, EV_KEY, psh_fn_keys[i].to);

	p->kbd = in;
	return input_register_device(in);
}

/* ---- trackpad ------------------------------------------------------- */

static void psh_touchpad(struct psh *p, const u8 *t, u32 n)
{
	struct input_dev *in = smp_load_acquire(&p->tp);
	const u8 *f;
	u32 i, k = 0;
	const u8 *used[TP_MAX_FINGERS];

	if (!in)
		return;
	for (i = 0; i < n; i++) {
		f = t + TP_HEADER_LEN + i * TP_FINGER_LEN;
		if (!s16_at(f + 16))	/* touch_major */
			continue;
		p->pos[k].x = s16_at(f + 2);
		p->pos[k].y = p->dims.y_min + p->dims.y_max - s16_at(f + 4);
		used[k++] = f;
	}
	if (!p->tp_shown && (k || t[TP_CLICKED])) {
		p->tp_shown = true;
		dev_info(&p->spi->dev, "trackpad: first touch, %u contact(s)\n",
			 k);
	}

	input_mt_assign_slots(in, p->slots, p->pos, k, 0);
	for (i = 0; i < k; i++) {
		f = used[i];
		input_mt_slot(in, p->slots[i]);
		input_mt_report_slot_state(in, MT_TOOL_FINGER, true);
		input_report_abs(in, ABS_MT_TOUCH_MAJOR, s16_at(f + 16) << 1);
		input_report_abs(in, ABS_MT_TOUCH_MINOR, s16_at(f + 18) << 1);
		input_report_abs(in, ABS_MT_WIDTH_MAJOR, s16_at(f + 10) << 1);
		input_report_abs(in, ABS_MT_WIDTH_MINOR, s16_at(f + 12) << 1);
		input_report_abs(in, ABS_MT_ORIENTATION,
				 TP_MAX_ORIENTATION - s16_at(f + 14));
		input_report_abs(in, ABS_MT_POSITION_X, p->pos[i].x);
		input_report_abs(in, ABS_MT_POSITION_Y, p->pos[i].y);
	}
	input_mt_sync_frame(in);
	input_report_key(in, BTN_LEFT, t[TP_CLICKED]);
	input_sync(in);
}

static int psh_register_touchpad(struct psh *p)
{
	const struct psh_tp_dims *d;
	struct input_dev *in;
	int ret;

	for (d = psh_tp_models; d->model; d++)
		if (d->model == p->tp_model)
			break;
	if (!d->model) {
		dev_info(&p->spi->dev,
			 "trackpad: model 0x%02x not in the table, using 0x04 axes\n",
			 p->tp_model);
		d = &psh_tp_models[0];
	}
	p->dims = *d;

	in = devm_input_allocate_device(&p->spi->dev);
	if (!in)
		return -ENOMEM;
	in->name = "Paguro SPI Trackpad";
	in->phys = "paguro-spi-hid/input1";
	in->id.bustype = BUS_SPI;
	in->id.vendor = 0x05ac;
	in->id.product = p->tp_model << 8 | p->tp_flags;

	input_set_capability(in, EV_REL, REL_X);
	input_set_capability(in, EV_REL, REL_Y);
	__set_bit(INPUT_PROP_POINTER, in->propbit);
	__set_bit(INPUT_PROP_BUTTONPAD, in->propbit);
	input_set_abs_params(in, ABS_MT_TOUCH_MAJOR, 0, 5000, 0, 0);
	input_set_abs_params(in, ABS_MT_TOUCH_MINOR, 0, 5000, 0, 0);
	input_set_abs_params(in, ABS_MT_WIDTH_MAJOR, 0, 5000, 0, 0);
	input_set_abs_params(in, ABS_MT_WIDTH_MINOR, 0, 5000, 0, 0);
	input_set_abs_params(in, ABS_MT_ORIENTATION, -TP_MAX_ORIENTATION,
			     TP_MAX_ORIENTATION, 0, 0);
	input_set_abs_params(in, ABS_MT_POSITION_X, p->dims.x_min,
			     p->dims.x_max, 0, 0);
	input_set_abs_params(in, ABS_MT_POSITION_Y, p->dims.y_min,
			     p->dims.y_max, 0, 0);
	input_set_capability(in, EV_KEY, BTN_LEFT);

	ret = input_mt_init_slots(in, TP_MAX_FINGERS,
				  INPUT_MT_POINTER | INPUT_MT_DROP_UNUSED |
					  INPUT_MT_TRACK);
	if (ret)
		return ret;
	ret = input_register_device(in);
	if (ret)
		return ret;
	smp_store_release(&p->tp, in);
	return 0;
}

/* ---- messages ------------------------------------------------------- */

static void psh_dispatch(struct psh *p, u8 dev, const u8 *msg, u32 len)
{
	u16 type, plen;
	u32 msg_len, n;

	if (len < MSG_HEADER_LEN + 2)
		return;
	type = get_unaligned_le16(msg);
	plen = get_unaligned_le16(msg + 6);
	msg_len = MSG_HEADER_LEN + plen + 2;

	if (type == MSG_KEYBOARD && plen == KBD_PAYLOAD_LEN &&
	    len >= msg_len) {
		psh_keyboard(p, msg + MSG_HEADER_LEN);
		return;
	}

	if (dev == PKT_DEV_INFO && type == MSG_TP_INFO) {
		if (len >= msg_len && plen > TP_INFO_MODEL_NO) {
			p->tp_flags = msg[MSG_HEADER_LEN + TP_INFO_MODEL_FLAGS];
			p->tp_model = msg[MSG_HEADER_LEN + TP_INFO_MODEL_NO];
			p->tp_info_seen = true;
		}
		complete(&p->info_done);
		return;
	}

	if (dev == PKT_DEV_TPAD && type == MSG_MT_INIT) {
		complete(&p->mt_done);
		return;
	}

	if (dev == PKT_DEV_TPAD && type == MSG_TOUCHPAD &&
	    len >= msg_len && plen >= TP_HEADER_LEN - 2) {
		n = msg[MSG_HEADER_LEN + TP_FINGERS];
		if (plen + 2 == TP_HEADER_LEN + n * TP_FINGER_LEN) {
			psh_touchpad(p, msg + MSG_HEADER_LEN,
				     min_t(u32, n, TP_MAX_FINGERS));
			return;
		}
	}

	if (!p->unknown_shown) {
		p->unknown_shown = true;
		dev_info(&p->spi->dev,
			 "message from %02x, type %04x, %u bytes: %*ph\n", dev,
			 type, len, (int)min_t(u32, len, 32), msg);
	}
}

/* ---- bring-up ------------------------------------------------------- */

static void psh_irq_set(struct psh *p, bool on)
{
	if (p->irq <= 0 || p->irq_on == on)
		return;
	p->irq_on = on;
	if (on)
		enable_irq(p->irq);
	else
		disable_irq(p->irq);
}

static void psh_stop_reading(struct psh *p)
{
	psh_irq_set(p, false);
	p->polling = false;
	cancel_delayed_work_sync(&p->poll_work);
}

/* Power cycles the device in SPI mode `m` and listens for a packet. */
static bool psh_try_mode(struct psh *p, unsigned int m, bool poll)
{
	u32 bits = (m & 1 ? SPI_CPOL : 0) | (m & 2 ? SPI_CPHA : 0);
	int ret;

	psh_stop_reading(p);
	gpiod_set_value_cansleep(p->enable, 0);
	msleep(PSH_OFF_MS);

	mutex_lock(&p->io);
	p->spi->mode = (p->spi->mode & ~SPI_MODE_X_MASK) | bits;
	ret = spi_setup(p->spi);
	p->r_active = false;
	p->reads = p->zero = p->valid = p->bad = 0;
	mutex_unlock(&p->io);
	if (ret) {
		dev_err(&p->spi->dev, "spi_setup mode %u: %d\n", m, ret);
		return false;
	}

	reinit_completion(&p->first);
	gpiod_set_value_cansleep(p->enable, 1);
	if (poll) {
		p->polling = true;
		schedule_delayed_work(&p->poll_work, 0);
	} else {
		psh_irq_set(p, true);
	}

	if (wait_for_completion_timeout(&p->first,
					msecs_to_jiffies(PSH_LISTEN_MS)))
		return true;
	dev_info(&p->spi->dev,
		 "mode %u (cpol %u cpha %u, %s): %u reads, %u zero, %u bad crc\n",
		 m, m & 1, (m >> 1) & 1, poll ? "polled" : "irq", p->reads,
		 p->zero, p->bad);
	return false;
}

static void psh_start_work(struct work_struct *work)
{
	struct psh *p = container_of(work, struct psh, start_work);
	unsigned int first = mode >= 0 ? mode : 0;
	unsigned int last = mode >= 0 ? mode : 3;
	unsigned int m;
	int pass;
	u8 cmd[2];

	for (pass = p->irq > 0 ? 0 : 1; pass < 2 && !p->up; pass++) {
		for (m = first; m <= last && !p->stopping; m++) {
			if (psh_try_mode(p, m, pass)) {
				p->up = true;
				break;
			}
		}
		if (!p->up && !pass)
			dev_warn(&p->spi->dev,
				 "no packet with the interrupt, trying polled reads\n");
	}
	if (!p->up) {
		psh_stop_reading(p);
		dev_err(&p->spi->dev, "no CRC-valid packet in any SPI mode\n");
		return;
	}
	dev_info(&p->spi->dev, "up in SPI mode %u (cpol %u cpha %u), %s\n", m,
		 m & 1, (m >> 1) & 1,
		 p->polling ? "polled every 10 ms" : "interrupt driven");

	/* applespi_init: touchpad info sizes the axes, then multitouch. */
	reinit_completion(&p->info_done);
	if (!psh_send(p, PKT_DEV_INFO, MSG_TP_INFO, 0x02, 0x0200, NULL, 0) &&
	    !wait_for_completion_timeout(&p->info_done,
					 msecs_to_jiffies(PSH_REPLY_MS)))
		dev_warn(&p->spi->dev, "trackpad: no info reply\n");
	if (p->tp_info_seen)
		dev_info(&p->spi->dev, "trackpad: model 0x%02x flags 0x%02x\n",
			 p->tp_model, p->tp_flags);
	if (psh_register_touchpad(p))
		dev_err(&p->spi->dev, "trackpad: input device failed\n");

	reinit_completion(&p->mt_done);
	put_unaligned_le16(MT_INIT_CMD, cmd);
	if (!psh_send(p, PKT_DEV_TPAD, MSG_MT_INIT, 0, 0, cmd, sizeof(cmd)) &&
	    wait_for_completion_timeout(&p->mt_done,
					msecs_to_jiffies(PSH_REPLY_MS)))
		dev_info(&p->spi->dev, "trackpad: multitouch mode on\n");
	else
		dev_warn(&p->spi->dev, "trackpad: multitouch mode not acknowledged\n");

	schedule_work(&p->cmd_work);	/* a caps-lock state set meanwhile */
}

static int psh_probe(struct spi_device *spi)
{
	struct device *dev = &spi->dev;
	struct psh *p;
	int ret;

	p = devm_kzalloc(dev, sizeof(*p), GFP_KERNEL);
	if (!p)
		return -ENOMEM;
	p->spi = spi;
	p->rx = devm_kzalloc(dev, PSH_READ_LEN, GFP_KERNEL);
	p->tx = devm_kzalloc(dev, PSH_PKT_LEN, GFP_KERNEL);
	p->status = devm_kzalloc(dev, PSH_STATUS_LEN + PSH_SLACK, GFP_KERNEL);
	if (!p->rx || !p->tx || !p->status)
		return -ENOMEM;
	mutex_init(&p->io);
	spin_lock_init(&p->cmd_lock);
	init_completion(&p->first);
	init_completion(&p->info_done);
	init_completion(&p->mt_done);
	INIT_WORK(&p->start_work, psh_start_work);
	INIT_WORK(&p->cmd_work, psh_cmd_work);
	INIT_DELAYED_WORK(&p->poll_work, psh_poll_work);
	spi_set_drvdata(spi, p);

	/* Held off until the mode search power cycles it. */
	p->enable = devm_gpiod_get(dev, "spien", GPIOD_OUT_LOW);
	if (IS_ERR(p->enable))
		return dev_err_probe(dev, PTR_ERR(p->enable),
				     "no spien-gpios\n");

	/* 100 us CS to clock and between transfers, unless the DT says. */
	if (!spi->cs_setup.value) {
		spi->cs_setup.value = PSH_RW_DELAY_US;
		spi->cs_setup.unit = SPI_DELAY_UNIT_USECS;
	}
	if (!spi->cs_inactive.value) {
		spi->cs_inactive.value = PSH_RW_DELAY_US;
		spi->cs_inactive.unit = SPI_DELAY_UNIT_USECS;
	}
	if (!spi->max_speed_hz)
		spi->max_speed_hz = PSH_SPEED_HZ;
	spi->bits_per_word = 8;

	ret = psh_register_keyboard(p);
	if (ret)
		return dev_err_probe(dev, ret, "keyboard input device\n");

	p->irq = spi->irq;
	if (p->irq > 0) {
		ret = devm_request_threaded_irq(dev, p->irq, NULL, psh_irq,
						IRQF_ONESHOT | IRQF_NO_AUTOEN,
						dev_name(dev), p);
		if (ret) {
			dev_warn(dev, "irq %d: %d, using polled reads\n",
				 p->irq, ret);
			p->irq = 0;
		}
	}

	dev_info(dev, "Paguro SPI HID, %u Hz, irq %d\n", spi->max_speed_hz,
		 p->irq);
	schedule_work(&p->start_work);
	return 0;
}

static void psh_remove(struct spi_device *spi)
{
	struct psh *p = spi_get_drvdata(spi);

	p->stopping = true;
	cancel_work_sync(&p->start_work);
	cancel_work_sync(&p->cmd_work);
	psh_stop_reading(p);
	gpiod_set_value_cansleep(p->enable, 0);
}

static const struct of_device_id psh_of_match[] = {
	{ .compatible = "paguro,apple-spi-hid" },
	{ }
};
MODULE_DEVICE_TABLE(of, psh_of_match);

static const struct spi_device_id psh_spi_ids[] = {
	{ "apple-spi-hid" },
	{ }
};
MODULE_DEVICE_TABLE(spi, psh_spi_ids);

static struct spi_driver psh_driver = {
	.driver = {
		.name = "paguro-spi-hid",
		.of_match_table = psh_of_match,
	},
	.id_table = psh_spi_ids,
	.probe = psh_probe,
	.remove = psh_remove,
};
module_spi_driver(psh_driver);

MODULE_DESCRIPTION("Paguro: Apple M1 internal SPI keyboard and trackpad");
MODULE_LICENSE("GPL");
