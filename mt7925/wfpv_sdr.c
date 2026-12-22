// SPDX-License-Identifier: GPL-2.0
/* Receive mode for the PCIe MT7925: /dev/mt7921_sdr with a continuous 40 MS/s stream, as the MT7922 driver has it.
 *
 * How to start the card, tune it and route its samples comes from the driver patch in WLAN Commander Sensor 2.1.51
 * (tools/mt7925-sdr, https://github.com/WiFivomFranMan/wlan-commander-sensor), which reads bursts of up to 0.1 s.
 * New here: the stream without an end, the character device, and that it needs only small hooks in the stock driver (hook.py).
 *
 * (c) 2026 Kevin Franzen (WLAN Commander Sensor) for those parts.
 *
 * EXPERIMENTAL: compiled and tested in parts, never run on a card.
 */
#include <linux/delay.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/pci.h>
#include <linux/random.h>
#include <linux/uaccess.h>
#include "mt7925.h"
#include "mcu.h"
#include "wfpv_sdr.h"
#include "mt7921_sdr_ioctl.h"
#include "resident.h"
#include "pump.h"
#include "unpack.h"

bool wfpv_sdr;
module_param_named(sdr, wfpv_sdr, bool, 0444);
MODULE_PARM_DESC(sdr, "receive raw samples instead of being a Wi-Fi card (experimental)");

#define ENTRY		0x0090d000	/* resident program */
#define PUMP		0x0090d500	/* streaming loop */
#define MAILBOX		0x02212800	/* 0 number, 4 command, 8 address, 12 number done, 16 value, 36 "running" */
#define RUNNING		0xd04e25a5
#define RF		0x7c098000

#define FRAME		4096U
#define RING		1024U		/* frames, 17 ms */
#define BLOCK		16U		/* frames per piece of memory */

struct ring_desc {
	__le32 buf0, ctrl, buf1, info;
};

static struct {
	struct mt792x_dev *dev;
	struct miscdevice misc;
	struct mutex lock;
	unsigned long open;
	bool up, streaming, dead, ready;	/* ready: ring and streaming loop are set up */
	u32 seq, freq;
	struct ring_desc *desc;
	dma_addr_t desc_dma;
	void *mem[RING / BLOCK];
	dma_addr_t mem_dma[RING / BLOCK];
	u32 tail, phase, last, slips;
	u64 frames, bytes;
	u32 out[WFPV_MAX + 1];
} sdr;

/* --- mailbox --- */

static u32 mbox(u32 off, bool write, u32 val)
{
	struct mt76_dev *mdev = &sdr.dev->mt76;
	const struct mt76_bus_ops *ops = sdr.dev->bus_ops;
	u32 l1 = ops->rr(mdev, MT_HIF_REMAP_L1), l2 = ops->rr(mdev, MT_HIF_REMAP_L2);
	u32 a = MT_HIF_REMAP_BASE_L1 + (MAILBOX & 0xfff) + off;

	ops->rmw(mdev, MT_HIF_REMAP_L1, MT_HIF_REMAP_L1_MASK, MT_HIF_REMAP_BASE_L2);
	ops->wr(mdev, MT_HIF_REMAP_L2, MAILBOX & ~0xfff);
	ops->rr(mdev, MT_HIF_REMAP_L1);
	if (write)
		ops->wr(mdev, a, val);
	else
		val = ops->rr(mdev, a);
	ops->wr(mdev, MT_HIF_REMAP_L2, l2);
	ops->wr(mdev, MT_HIF_REMAP_L1, l1);
	ops->rr(mdev, MT_HIF_REMAP_L1);
	return val;
}

/* One command: 1 read, 2 write, 3 stream. A new command also ends the stream. */
static void send(u32 cmd, u32 addr, u32 val)
{
	if (!++sdr.seq)
		++sdr.seq;
	mbox(8, true, addr);
	mbox(16, true, val);
	mbox(4, true, cmd);
	wmb();
	mbox(0, true, sdr.seq);
}

static u32 run(u32 cmd, u32 addr, u32 val)
{
	int i;

	if (sdr.dead)
		return 0;
	send(cmd, addr, val);
	for (i = 0; i < 500; i++) {
		if (mbox(12, false, 0) == sdr.seq)
			return cmd == 1 ? mbox(16, false, 0) : 0;
		if (i < 50)
			udelay(5);
		else
			usleep_range(50, 100);
	}
	sdr.dead = true;
	dev_err(sdr.dev->mt76.dev, "wfpv: the card stopped answering (command %u, %08x)\n", cmd, addr);
	return 0;
}

static u32 rd(u32 addr) { return run(1, addr, 0); }
static void wr(u32 addr, u32 val) { run(2, addr, val); }

/* --- radio chip --- */

static void rf_wait(void)
{
	int i;

	for (i = 0; i < 50 && (rd(RF) & BIT(1)); i++)
		udelay(5);
}

static u32 rf(u32 port, u32 reg, u32 val, bool read)
{
	rf_wait();
	wr(RF + 0x10, (rd(RF + 0x10) & 0xffff0000) | port << 13 | (reg & 0xfff) | (read ? 0x1000 : 0));
	wr(RF + 0x14, read ? 0 : val);
	rf_wait();
	return read ? rd(RF + 0x18) : 0;
}

static u32 rf_rd(u32 port, u32 reg) { return rf(port, reg, 0, true); }
static void rf_wr(u32 port, u32 reg, u32 val) { rf(port, reg, val, false); }

static int tune(u32 mhz)
{
	bool high = mhz >= 5925;
	u32 ref = high ? 60 : 50, cal = high ? (mhz * 8 + 1) / 3 : (mhz * 16 + 2) / 5, frac, a, b, c;

	if (mhz < 5150 || mhz > 7125)
		return -EINVAL;
	rf_wr(0, 0x451, high ? 0x11445002 : 0x11444002);
	rf_wr(1, 0x451, high ? 0x11445002 : 0x11444002);
	rf_wr(1, 0xa40, high ? 0x00100010 : 0x00000011);
	rf_wr(1, 0xa44, high ? 0x0004c300 : 0x0004e300);

	frac = div_u64(((u64)(mhz % ref) << 24) + ref / 2, ref);
	rf_wr(1, 0xa4b, (mhz / ref) << 20 | (cal & 0xffff));
	rf_wr(1, 0xa4a, 0x80000000 | (frac & 0xffffff));

	a = rf_rd(1, 0xb80);
	b = rf_rd(1, 0xb81);
	c = rf_rd(1, 0xb85);
	rf_wr(1, 0xb81, 1);
	rf_wr(1, 0xb80, a | 0x60000000);
	rf_wr(1, 0xb85, c | 1);
	usleep_range(800, 1200);
	rf_wr(1, 0xb80, a);
	rf_wr(1, 0xb85, c);
	rf_wr(1, 0xb81, b);
	if (sdr.dead)
		return -EIO;
	if (mhz != sdr.freq)
		dev_info(sdr.dev->mt76.dev, "wfpv: %u MHz, oscillator %08x\n", mhz, rf_rd(1, 0xca4));
	sdr.freq = mhz;
	return 0;
}

/* --- stream --- */

static void ring_free(void)
{
	struct device *d = sdr.dev->mt76.dev;
	int i;

	for (i = 0; i < RING / BLOCK; i++)
		if (sdr.mem[i])
			dma_free_coherent(d, BLOCK * FRAME, sdr.mem[i], sdr.mem_dma[i]);
	memset(sdr.mem, 0, sizeof(sdr.mem));
	if (sdr.desc)
		dma_free_coherent(d, RING * sizeof(*sdr.desc), sdr.desc, sdr.desc_dma);
	sdr.desc = NULL;
}

static int ring_alloc(void)
{
	struct device *d = sdr.dev->mt76.dev;
	int i;

	sdr.desc = dma_alloc_coherent(d, RING * sizeof(*sdr.desc), &sdr.desc_dma, GFP_KERNEL);
	if (!sdr.desc)
		return -ENOMEM;
	for (i = 0; i < RING; i++) {
		dma_addr_t a;

		if (i % BLOCK == 0) {
			sdr.mem[i / BLOCK] = dma_alloc_coherent(d, BLOCK * FRAME, &sdr.mem_dma[i / BLOCK], GFP_KERNEL);
			if (!sdr.mem[i / BLOCK]) {
				ring_free();
				return -ENOMEM;
			}
		}
		a = sdr.mem_dma[i / BLOCK] + i % BLOCK * FRAME;
		sdr.desc[i].buf0 = cpu_to_le32(lower_32_bits(a));
		sdr.desc[i].buf1 = cpu_to_le32(upper_32_bits(a) & 0xf);
		sdr.desc[i].info = 0;
		sdr.desc[i].ctrl = cpu_to_le32(FRAME << 16);
	}
	sdr.tail = 0;
	return 0;
}

static bool frame_ready(void)
{
	return le32_to_cpu(READ_ONCE(sdr.desc[sdr.tail].ctrl)) & BIT(31);
}

static void frame_done(void)
{
	sdr.desc[sdr.tail].info = 0;
	dma_wmb();
	WRITE_ONCE(sdr.desc[sdr.tail].ctrl, cpu_to_le32(FRAME << 16));
	sdr.tail = (sdr.tail + 1) % RING;
}

/* Hands the frames before the tail back to the card */
static void ring_kick(void)
{
	wmb();
	sdr.dev->bus_ops->wr(&sdr.dev->mt76, 0x0d4508, (sdr.tail + RING - 1) % RING);
}

static int stream_prepare(void)
{
	struct mt76_dev *mdev = &sdr.dev->mt76;
	const struct mt76_bus_ops *ops = sdr.dev->bus_ops;
	u32 c, i;
	int ret;

	ret = ring_alloc();
	if (ret)
		return ret;
	/* receive queue 0 of the PCIe side */
	ops->wr(mdev, 0x0d4680, 16);
	ops->wr(mdev, 0x0d4500, lower_32_bits(sdr.desc_dma));
	ops->wr(mdev, 0x0d4504, RING | (upper_32_bits(sdr.desc_dma) & 0xf) << 16);
	ops->wr(mdev, 0x0d4280, BIT(0));
	ring_kick();

	/* the card's frame memory: 256 KiB as 64 pages of 4 KiB */
	c = ops->rr(mdev, 0x00c000);
	ops->wr(mdev, 0x00c000, c | 3);
	udelay(20);
	ops->wr(mdev, 0x00c004, 2048);
	ops->wr(mdev, 0x00c000, c & ~3U);
	for (i = 0; i < 1000 && !(ops->rr(mdev, 0x00c000) & 4); i++)
		udelay(5);
	if (i == 1000)
		dev_warn(mdev->dev, "wfpv: frame memory not ready\n");
	ops->wr(mdev, 0x00c108, 2047 << 16 | 64);
	ops->wr(mdev, 0x00c110, 2047 << 16 | 64);
	ops->wr(mdev, 0x00c114, 2047 << 16 | 64);
	ops->wr(mdev, 0x00c118, 2047 << 16 | 64);

	for (i = 0; i < ARRAY_SIZE(wfpv_pump); i++)
		wr(PUMP + i * 4, wfpv_pump[i]);
	for (i = 0; i < ARRAY_SIZE(wfpv_pump); i++)
		if (rd(PUMP + i * 4) != wfpv_pump[i]) {
			dev_err(mdev->dev, "wfpv: the streaming loop did not arrive\n");
			sdr.dead = true;
			return -EIO;
		}
	wr(ENTRY + 0x2e0, 0x22639063);	/* bne t2, t1, PUMP: hand unknown commands to it */
	if (sdr.dead)
		return -EIO;
	sdr.ready = true;
	return 0;
}

static void stream_stop(void)
{
	if (!sdr.streaming)
		return;
	wr(0x82023090, 0x400);		/* any command ends the loop; this one stops the capture */
	wr(0x88009004, 0);
	wr(0x88009028, 0x400);
	sdr.streaming = false;
	dev_info(sdr.dev->mt76.dev, "wfpv: stopped, %llu frames, %u gaps\n", sdr.frames, sdr.slips);
}

static int stream_start(u32 mhz)
{
	static const u32 regs[][2] = {
		{ 0x830ad448, 0x00230014 }, { 0x83081000, 0x81000000 },		/* 40 MS/s */
		{ 0x88009004, 0xff000000 }, { 0x8800900c, 0x02249000 }, { 0x88009018, 0x30001000 }, { 0x8800901c, 0x70005000 },
		{ 0x88009020, 0x00001000 }, { 0x88009024, 0x02000000 }, { 0x88009028, 0x0003c001 }, { 0x8800902c, 0x00000180 },
		/* capture into the frame memory, round and round */
		{ 0x82023090, 0 }, { 0x82023090, 0x2400 }, { 0x820230b0, 0 }, { 0x82023098, 0 }, { 0x8202309c, 0xfffc },
		{ 0x820230a4, 0x7fff }, { 0x820230b8, 0x08080000 }, { 0x82023090, 0x2401 }, { 0x82023090, 0x2403 },
	};
	int i, ret, quiet;

	stream_stop();
	if (!sdr.ready) {
		ring_free();
		ret = stream_prepare();
		if (ret)
			return ret;
	}
	ret = tune(mhz);
	if (ret)
		return ret;
	/* frames of the last stream */
	for (i = 0, quiet = 0; i < 4 * RING && quiet < 10;) {
		if (frame_ready()) {
			frame_done();
			i++;
			quiet = 0;
		} else {
			usleep_range(200, 300);
			quiet++;
		}
	}
	ring_kick();

	rf_wr(0, 0x100, 1);		/* filter for 40 MHz */
	rf_wr(1, 0x100, 1);
	for (i = 0; i < ARRAY_SIZE(regs); i++)
		wr(regs[i][0], regs[i][1]);
	if (sdr.dead)
		return -EIO;
	sdr.phase = 0;
	sdr.last = 0;
	sdr.slips = 0;
	sdr.frames = 0;
	sdr.bytes = 0;
	send(3, 0, 0);
	sdr.streaming = true;
	return 0;
}

/* --- /dev/mt7921_sdr --- */

static int sdr_open(struct inode *ino, struct file *f)
{
	return test_and_set_bit(0, &sdr.open) ? -EBUSY : 0;
}

static int sdr_release(struct inode *ino, struct file *f)
{
	mutex_lock(&sdr.lock);
	if (sdr.up)
		stream_stop();
	mutex_unlock(&sdr.lock);
	clear_bit(0, &sdr.open);
	return 0;
}

/* Whole frames only. Returns what is there once there is something, 0 when no stream runs. */
static ssize_t sdr_read(struct file *f, char __user *ub, size_t count, loff_t *pos)
{
	unsigned long limit = jiffies + HZ;
	ssize_t ret = 0;

	if (count < WFPV_MAX * 4)
		return -EINVAL;
	mutex_lock(&sdr.lock);
	while (sdr.up && sdr.streaming && !sdr.dead) {
		u32 batch = 0, n;

		while (count - ret >= WFPV_MAX * 4 && frame_ready()) {
			dma_rmb();
			n = 4 * wfpv_unpack(sdr.mem[sdr.tail / BLOCK] + sdr.tail % BLOCK * FRAME, sdr.out, &sdr.phase, &sdr.last,
					    &sdr.slips);
			frame_done();
			if (!sdr.frames++)
				sdr.slips = 0;	/* a stream may start anywhere in a group */
			sdr.bytes += n;
			if (++batch % 32 == 0)
				ring_kick();
			if (copy_to_user(ub + ret, sdr.out, n)) {
				ret = -EFAULT;
				break;
			}
			ret += n;
		}
		if (batch)
			ring_kick();
		if (ret)
			break;
		if (time_after(jiffies, limit)) {
			dev_err(sdr.dev->mt76.dev, "wfpv: no samples for a second after %llu frames, giving up\n", sdr.frames);
			ret = -EIO;
			break;
		}
		mutex_unlock(&sdr.lock);
		usleep_range(400, 600);
		if (signal_pending(current))
			return -ERESTARTSYS;
		mutex_lock(&sdr.lock);
	}
	if (sdr.dead && !ret)
		ret = -EIO;
	mutex_unlock(&sdr.lock);
	return ret;
}

static long sdr_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	void __user *up = (void __user *)arg;
	struct mt7921_sdr_start st;
	struct mt7921_sdr_info in = {};
	long ret = 0;
	u32 v;

	mutex_lock(&sdr.lock);
	if (!sdr.up || sdr.dead) {
		mutex_unlock(&sdr.lock);
		return -EIO;
	}
	switch (cmd) {
	case MT7921_SDR_START:
		if (copy_from_user(&st, up, sizeof(st)))
			ret = -EFAULT;
		else if (st.rate_msps != 40)
			ret = -EINVAL;
		else
			ret = stream_start(st.freq_mhz);
		break;
	case MT7921_SDR_STOP:
		stream_stop();
		break;
	case MT7921_SDR_INFO:
		in.packets = sdr.frames;
		in.bytes = sdr.bytes;
		in.dev_gaps = sdr.slips;
		in.streaming = sdr.streaming;
		in.rate_msps = 40;
		in.freq_mhz = sdr.freq;
		if (copy_to_user(up, &in, sizeof(in)))
			ret = -EFAULT;
		break;
	case MT7921_SDR_CHAIN:		/* one antenna is all we know how to read */
		if (get_user(v, (u32 __user *)up))
			ret = -EFAULT;
		else if (v)
			ret = -EOPNOTSUPP;
		break;
	default:			/* also GAIN: nobody has found the registers yet */
		ret = -EOPNOTSUPP;
	}
	mutex_unlock(&sdr.lock);
	return ret;
}

static const struct file_operations sdr_fops = {
	.owner = THIS_MODULE,
	.open = sdr_open,
	.release = sdr_release,
	.read = sdr_read,
	.unlocked_ioctl = sdr_ioctl,
};

/* --- start and stop, from the hooks in the stock driver --- */

static int load(struct mt76_dev *mdev, u32 addr, const void *data, u32 len)
{
	int ret = mt76_connac_mcu_init_download(mdev, addr, len, mt76_connac_mcu_gen_dl_mode(mdev, 0, false));

	return ret ? ret : __mt76_mcu_send_firmware(mdev, MCU_CMD(FW_SCATTER), data, len, len);
}

static int boot(struct mt792x_dev *dev)
{
	struct mt76_dev *mdev = &dev->mt76;
	struct {
		__le32 option, addr;
	} start = { cpu_to_le32(FW_START_OVERRIDE), cpu_to_le32(ENTRY) };
	__le32 magic[10] = { cpu_to_le32(0x4e4f4e43), cpu_to_le32(get_random_u32()) };
	int ret, i;

	if ((mt76_rr(dev, MT_CONN_ON_MISC) & MT_TOP_MISC_FW_STATE) != MT_TOP_MISC2_FW_PWR_ON)
		mt76_connac_mcu_restart(mdev);
	if (!mt76_poll_msec(dev, MT_CONN_ON_MISC, MT_TOP_MISC_FW_STATE, MT_TOP_MISC2_FW_PWR_ON, 1000)) {
		dev_err(mdev->dev, "wfpv: the card's loader is not ready\n");
		return -EIO;
	}
	ret = load(mdev, MAILBOX, magic, 16);
	if (ret)
		return ret;
	if (mbox(0, false, 0) != le32_to_cpu(magic[0]) || mbox(4, false, 0) != le32_to_cpu(magic[1])) {
		dev_err(mdev->dev, "wfpv: loading into the card doesn't work\n");
		return -EIO;
	}
	mt76_wr(dev, 0x54000808, 0x80000000);
	ret = load(mdev, ENTRY, wfpv_resident, sizeof(wfpv_resident));
	if (ret)
		return ret;
	usleep_range(5000, 6000);
	mt76_mcu_send_msg(mdev, MCU_CMD(FW_START_REQ), &start, sizeof(start), false);
	for (i = 0; i < 40; i++) {
		usleep_range(10000, 15000);
		if (mbox(36, false, 0) == RUNNING)
			return 0;
	}
	dev_err(mdev->dev, "wfpv: the program on the card didn't start\n");
	return -EIO;
}

/* In place of loading the Wi-Fi firmware. Always returns an error, so that the stock driver doesn't register a Wi-Fi card; it
 * tries ten times and then says "hardware init failed", which is expected here. */
int wfpv_sdr_start(struct mt792x_dev *dev)
{
	struct mt76_dev *mdev = &dev->mt76;
	int id = to_pci_dev(mdev->dev)->device, ret;

	if (sdr.dev)
		return -ENODEV;
	mutex_init(&sdr.lock);
	sdr.dev = dev;
	dev->pm.enable = false;		/* the card must not go to sleep */
	dev->pm.enable_user = false;
	if (id != 0x7925 && id != 0x0717) {
		dev_err(mdev->dev, "wfpv: not an MT7925\n");
		return -ENODEV;
	}
	ret = boot(dev);

	/* from here on nothing but us touches the card: the stock driver's interrupts end here */
	clear_bit(MT76_STATE_INITIALIZED, &dev->mphy.state);
	mt76_wr(dev, dev->irq_map->host_irq_enable, 0);
	synchronize_irq(to_pci_dev(mdev->dev)->irq);
	tasklet_kill(&mdev->irq_tasklet);
	cancel_delayed_work_sync(&dev->pm.ps_work);
	if (ret)
		return -ENODEV;

	sdr.misc.minor = MISC_DYNAMIC_MINOR;
	sdr.misc.name = "mt7921_sdr";	/* the name the app knows */
	sdr.misc.fops = &sdr_fops;
	sdr.misc.mode = 0666;
	sdr.up = true;
	if (misc_register(&sdr.misc))
		sdr.up = false;
	else
		dev_info(mdev->dev, "wfpv: receive mode is ready\n");
	return -ENODEV;
}

static void quiet(void)
{
	mutex_lock(&sdr.lock);
	if (sdr.up && !sdr.dead)
		stream_stop();
	sdr.streaming = false;
	sdr.dead = true;
	mutex_unlock(&sdr.lock);
}

/* The computer goes to sleep: the card forgets everything, so receiving is over */
void wfpv_sdr_suspend(void)
{
	if (sdr.dev)
		quiet();
}

/* In place of unregistering the Wi-Fi card */
void wfpv_sdr_stop(struct mt792x_dev *dev)
{
	int i;

	cancel_work_sync(&dev->init_work);
	if (sdr.dev) {
		quiet();
		if (sdr.up)
			misc_deregister(&sdr.misc);
	}
	set_bit(MT76_REMOVED, &dev->mphy.state);
	mt76_for_each_q_rx(&dev->mt76, i)
		napi_disable(&dev->mt76.napi[i]);
	cancel_delayed_work_sync(&dev->pm.ps_work);
	cancel_work_sync(&dev->pm.wake_work);
	mt792x_dma_cleanup(dev);
	mt792x_wfsys_reset(dev);
	/* only now the card has stopped writing to our memory */
	if (sdr.dev)
		ring_free();
	skb_queue_purge(&dev->mt76.mcu.res_q);
	tasklet_disable(&dev->mt76.irq_tasklet);
	sdr.up = false;
	sdr.dev = NULL;
}
