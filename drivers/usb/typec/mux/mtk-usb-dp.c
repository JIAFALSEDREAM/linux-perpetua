// SPDX-License-Identifier: GPL-2.0-only
/*
 * MediaTek MT6897 USB/DisplayPort lane selector.
 */

#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm.h>
#include <linux/regmap.h>
#include <linux/usb/typec_mux.h>

#define MT6897_USB_DP_SELECT	0x600
#define MT6897_LANE_SWAP	BIT(18)
#define MT6897_DP_FOUR_LANES	BIT(19)

struct mtk_usb_dp {
	struct regmap *map;
	struct mutex lock;
	enum typec_orientation orientation;
};

static int mtk_usb_dp_route_usb(struct mtk_usb_dp *mux)
{
	u32 value = mux->orientation == TYPEC_ORIENTATION_REVERSE ? MT6897_LANE_SWAP : 0;

	return regmap_update_bits(mux->map, MT6897_USB_DP_SELECT,
				  MT6897_LANE_SWAP | MT6897_DP_FOUR_LANES, value);
}

static int mtk_usb_dp_set_orientation(struct typec_switch_dev *sw,
				      enum typec_orientation orientation)
{
	struct mtk_usb_dp *mux = typec_switch_get_drvdata(sw);

	guard(mutex)(&mux->lock);
	mux->orientation = orientation;
	return mtk_usb_dp_route_usb(mux);
}

static void mtk_usb_dp_unregister(void *data)
{
	typec_switch_unregister(data);
}

static int mtk_usb_dp_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct typec_switch_desc desc = {
		.fwnode = dev_fwnode(dev),
		.set = mtk_usb_dp_set_orientation,
	};
	struct typec_switch_dev *sw;
	struct device_node *pio;
	struct mtk_usb_dp *mux;
	int ret;

	mux = devm_kzalloc(dev, sizeof(*mux), GFP_KERNEL);
	if (!mux)
		return -ENOMEM;

	mutex_init(&mux->lock);
	platform_set_drvdata(pdev, mux);

	pio = of_parse_phandle(dev->of_node, "mediatek,pinctrl", 0);
	if (!pio)
		return -EINVAL;

	mux->map = device_node_to_regmap(pio);
	of_node_put(pio);
	if (IS_ERR(mux->map))
		return dev_err_probe(dev, PTR_ERR(mux->map), "cannot map USB/DP selector\n");

	/* Undo any DP-only routing left by firmware before exposing the switch. */
	ret = mtk_usb_dp_route_usb(mux);
	if (ret)
		return ret;

	desc.drvdata = mux;
	sw = typec_switch_register(dev, &desc);
	if (IS_ERR(sw))
		return PTR_ERR(sw);

	return devm_add_action_or_reset(dev, mtk_usb_dp_unregister, sw);
}

static int mtk_usb_dp_resume(struct device *dev)
{
	struct mtk_usb_dp *mux = dev_get_drvdata(dev);

	guard(mutex)(&mux->lock);
	return mtk_usb_dp_route_usb(mux);
}

static DEFINE_SIMPLE_DEV_PM_OPS(mtk_usb_dp_pm, NULL, mtk_usb_dp_resume);

static const struct of_device_id mtk_usb_dp_of_match[] = {
	{ .compatible = "mediatek,mt6897-usb-dp-selector" },
	{ }
};
MODULE_DEVICE_TABLE(of, mtk_usb_dp_of_match);

static struct platform_driver mtk_usb_dp_driver = {
	.probe = mtk_usb_dp_probe,
	.driver = {
		.name = "mtk-usb-dp",
		.of_match_table = mtk_usb_dp_of_match,
		.pm = pm_sleep_ptr(&mtk_usb_dp_pm),
	},
};
module_platform_driver(mtk_usb_dp_driver);

MODULE_DESCRIPTION("MediaTek MT6897 USB/DP lane selector");
MODULE_LICENSE("GPL");
