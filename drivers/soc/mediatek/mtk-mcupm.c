// SPDX-License-Identifier: GPL-2.0-only
/*
 * The MCUPM firmware of the MT6897 does not finish its init until the kernel has
 * written a time base to its mailbox memory. Until then its task state stays at
 * "init", and the firmware at EL3 fails every PSCI CPU_SUSPEND.
 */

#include <clocksource/arm_arch_timer.h>
#include <linux/bits.h>
#include <linux/device.h>
#include <linux/io.h>
#include <linux/mod_devicetable.h>
#include <linux/platform_device.h>
#include <linux/sched/clock.h>

#define MBOX_SIZE		0xa0
#define MBOX_SLOT(mbox, slot)	((mbox) * MBOX_SIZE + (slot) * 4)

/* EL3 sets this on the first PSCI CPU_SUSPEND */
#define MCUPM_AP_READY		MBOX_SLOT(3, 0)

#define MCUPM_TS_TICK_H		MBOX_SLOT(4, 12)
#define MCUPM_TS_TICK_L		MBOX_SLOT(4, 13)
#define MCUPM_TS_TIME_H		MBOX_SLOT(4, 14)
#define MCUPM_TS_TIME_L		MBOX_SLOT(4, 15)
/* In the high words, so that MCUPM can tell a torn read */
#define MCUPM_TS_VERSION(ver)	((ver) << 28)

static int mtk_mcupm_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	u32 version = MCUPM_TS_VERSION(1);
	void __iomem *base;
	u64 tick, time;

	base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(base))
		return PTR_ERR(base);

	/* The order of the vendor kernel: the time base comes after EL3's turn */
	if (!readl(base + MCUPM_AP_READY))
		return dev_err_probe(dev, -EPROBE_DEFER,
				     "waiting for the first CPU_SUSPEND\n");

	tick = arch_timer_read_counter();
	time = sched_clock();

	/* The same order as the vendor kernel too, the tick first and high to low */
	writel(upper_32_bits(tick) | version, base + MCUPM_TS_TICK_H);
	writel(lower_32_bits(tick), base + MCUPM_TS_TICK_L);
	writel(lower_32_bits(time), base + MCUPM_TS_TIME_L);
	writel(upper_32_bits(time) | version, base + MCUPM_TS_TIME_H);

	return 0;
}

static const struct of_device_id mtk_mcupm_of_match[] = {
	{ .compatible = "mediatek,mt6897-mcupm" },
	{ }
};

static struct platform_driver mtk_mcupm_driver = {
	.probe = mtk_mcupm_probe,
	.driver = {
		.name = "mtk-mcupm",
		.of_match_table = mtk_mcupm_of_match,
		.suppress_bind_attrs = true,
	},
};
builtin_platform_driver(mtk_mcupm_driver);
