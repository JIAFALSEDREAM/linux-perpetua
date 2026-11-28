// SPDX-License-Identifier: GPL-2.0-only
/*
 * Parade PS5170 USB Type-C redriver.
 * USB tuning sequence from the MediaTek downstream driver.
 *
 * Copyright (c) 2020 MediaTek Inc.
 */

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/pm.h>
#include <linux/regmap.h>
#include <linux/spmi.h>
#include <linux/usb/typec_mux.h>

#define PS5170_MODE		0x40
#define PS5170_POWER_DOWN	0x80
#define PS5170_USB		0xc0
#define PS5170_REVERSE		BIT(4)
#define PS5170_RESET		0x9d
#define PS5170_SW_RESET		BIT(7)

#define VS_VOTE_SET		1
#define VS_VOTE_CLEAR		2

struct ps5170 {
	struct device *dev;
	struct regmap *regmap;
	struct regmap *vote;
	struct gpio_desc *enable;
	struct typec_switch_dev *sw;
	/* Serialize orientation updates with system sleep. */
	struct mutex lock;
	unsigned int vote_reg;
	unsigned int vote_mask;
	enum typec_orientation orientation;
	bool powered;
	bool voted;
	bool suspended;
};

static const struct reg_sequence ps5170_init[] = {
	{ PS5170_RESET, PS5170_SW_RESET, 20000 },
	{ PS5170_RESET, 0x00 },
	{ PS5170_MODE, PS5170_POWER_DOWN },
	{ 0x9f, 0x02 },
	{ 0x51, 0x87 },
	{ 0x50, 0x20 },
	{ 0x54, 0x11 },
	{ 0x5d, 0x66 },
	{ 0x52, 0x20 },
	{ 0x55, 0x00 },
	{ 0x56, 0x00 },
	{ 0x57, 0x00 },
	{ 0x58, 0x00 },
	{ 0x59, 0x00 },
	{ 0x5a, 0x00 },
	{ 0x5b, 0x00 },
	{ 0x5e, 0x06 },
	{ 0x5f, 0x00 },
	{ 0x60, 0x00 },
	{ 0x61, 0x03 },
	{ 0x65, 0x40 },
	{ 0x66, 0x00 },
	{ 0x67, 0x03 },
	{ 0x75, 0x0c },
	{ 0x77, 0x00 },
	{ 0x78, 0x7c },
};

static const struct regmap_config ps5170_regmap = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = 0xa1,
};

static void ps5170_power_off(struct ps5170 *ps)
{
	int ret;

	if (ps->powered) {
		regmap_write(ps->regmap, PS5170_MODE, PS5170_POWER_DOWN);
		ret = gpiod_set_value_cansleep(ps->enable, 0);
		if (ret)
			dev_warn(ps->dev, "failed to deassert enable: %d\n", ret);
		ps->powered = false;
	}

	if (ps->voted) {
		ret = regmap_write(ps->vote, ps->vote_reg + VS_VOTE_CLEAR, ps->vote_mask);
		if (ret)
			dev_warn(ps->dev, "failed to clear VS vote: %d\n", ret);
		else
			ps->voted = false;
	}
}

static int ps5170_route_usb(struct ps5170 *ps)
{
	unsigned int mode = PS5170_USB;
	int ret;

	if (ps->orientation == TYPEC_ORIENTATION_NONE) {
		ps5170_power_off(ps);
		return 0;
	}

	if (!ps->powered) {
		if (ps->vote) {
			ret = regmap_write(ps->vote, ps->vote_reg + VS_VOTE_SET,
					   ps->vote_mask);
			if (ret)
				return ret;
			ps->voted = true;
		}

		ret = gpiod_set_value_cansleep(ps->enable, 1);
		if (ret)
			goto power_off;

		ps->powered = true;
		fsleep(20000);

		ret = regmap_multi_reg_write(ps->regmap, ps5170_init, ARRAY_SIZE(ps5170_init));
		if (ret)
			goto power_off;
	}

	if (ps->orientation == TYPEC_ORIENTATION_REVERSE)
		mode |= PS5170_REVERSE;

	ret = regmap_write(ps->regmap, PS5170_MODE, mode);
	if (!ret)
		return 0;

power_off:
	ps5170_power_off(ps);
	return ret;
}

static int ps5170_set_orientation(struct typec_switch_dev *sw,
				  enum typec_orientation orientation)
{
	struct ps5170 *ps = typec_switch_get_drvdata(sw);
	int ret;

	guard(mutex)(&ps->lock);
	if (ps->orientation == orientation && ps->powered)
		return 0;

	ps->orientation = orientation;
	if (ps->suspended)
		return 0;

	ret = ps5170_route_usb(ps);
	/* A failed SuperSpeed redriver must leave TCPM and USB 2.0 usable. */
	if (ret)
		dev_err_ratelimited(ps->dev, "cannot route SuperSpeed: %d\n", ret);

	return 0;
}

static int ps5170_get_vote(struct ps5170 *ps)
{
	struct device *dev = ps->dev;
	struct of_phandle_args args;
	struct spmi_device *pmic;
	int ret;

	if (!of_property_present(dev->of_node, "mediatek,vs-voter"))
		return 0;

	ret = of_parse_phandle_with_fixed_args(dev->of_node, "mediatek,vs-voter",
					      2, 0, &args);
	if (ret)
		return ret;

	pmic = spmi_find_device_by_of_node(args.np);
	of_node_put(args.np);
	if (!pmic)
		return -EPROBE_DEFER;

	ps->vote_reg = args.args[0];
	ps->vote_mask = args.args[1];
	if (!device_link_add(dev, &pmic->dev, DL_FLAG_AUTOREMOVE_CONSUMER)) {
		put_device(&pmic->dev);
		return -EINVAL;
	}

	ps->vote = dev_get_regmap(&pmic->dev, NULL);
	put_device(&pmic->dev);
	return ps->vote ? 0 : -EPROBE_DEFER;
}

static int ps5170_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct typec_switch_desc desc = {
		.fwnode = dev_fwnode(dev),
		.set = ps5170_set_orientation,
	};
	struct ps5170 *ps;
	int ret;

	ps = devm_kzalloc(dev, sizeof(*ps), GFP_KERNEL);
	if (!ps)
		return -ENOMEM;

	ps->dev = dev;
	mutex_init(&ps->lock);
	i2c_set_clientdata(client, ps);

	ret = ps5170_get_vote(ps);
	if (ret)
		return dev_err_probe(dev, ret, "cannot get VS voter\n");

	ps->enable = devm_gpiod_get(dev, "enable", GPIOD_OUT_LOW);
	if (IS_ERR(ps->enable))
		return dev_err_probe(dev, PTR_ERR(ps->enable), "cannot get enable GPIO\n");

	ps->regmap = devm_regmap_init_i2c(client, &ps5170_regmap);
	if (IS_ERR(ps->regmap))
		return PTR_ERR(ps->regmap);

	desc.drvdata = ps;
	ps->sw = typec_switch_register(dev, &desc);
	return PTR_ERR_OR_ZERO(ps->sw);
}

static void ps5170_remove(struct i2c_client *client)
{
	struct ps5170 *ps = i2c_get_clientdata(client);

	typec_switch_unregister(ps->sw);
	guard(mutex)(&ps->lock);
	ps5170_power_off(ps);
}

static int ps5170_suspend(struct device *dev)
{
	struct ps5170 *ps = dev_get_drvdata(dev);

	guard(mutex)(&ps->lock);
	ps->suspended = true;
	ps5170_power_off(ps);
	return 0;
}

static int ps5170_resume(struct device *dev)
{
	struct ps5170 *ps = dev_get_drvdata(dev);
	int ret;

	guard(mutex)(&ps->lock);
	ps->suspended = false;
	ret = ps5170_route_usb(ps);
	if (ret)
		dev_err(dev, "cannot restore SuperSpeed: %d\n", ret);
	return ret;
}

static DEFINE_SIMPLE_DEV_PM_OPS(ps5170_pm, ps5170_suspend, ps5170_resume);

static const struct of_device_id ps5170_of_match[] = {
	{ .compatible = "parade,ps5170" },
	{ }
};
MODULE_DEVICE_TABLE(of, ps5170_of_match);

static struct i2c_driver ps5170_driver = {
	.driver = {
		.name = "ps5170",
		.of_match_table = ps5170_of_match,
		.pm = pm_sleep_ptr(&ps5170_pm),
	},
	.probe = ps5170_probe,
	.remove = ps5170_remove,
};
module_i2c_driver(ps5170_driver);

MODULE_DESCRIPTION("Parade PS5170 USB Type-C redriver");
MODULE_LICENSE("GPL");
