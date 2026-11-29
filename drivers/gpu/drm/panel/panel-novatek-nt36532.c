// SPDX-License-Identifier: GPL-2.0-only
/*
 * Novatek NT36532 DSI panels driven over two DSI links
 *
 * The panel takes one stripe of the frame on each link. Commands go to
 * both links at once; the host takes care of that.
 */

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>
#include <linux/suspend.h>

#include <drm/display/drm_dsc.h>
#include <drm/display/drm_dsc_helper.h>
#include <drm/drm_connector.h>
#include <drm/drm_crtc.h>
#include <drm/drm_mipi_dsi.h>
#include <drm/drm_modes.h>
#include <drm/drm_panel.h>

struct nt36532_mode {
	struct drm_display_mode mode;
	u8 rate_ctrl[2];
};

struct nt36532_desc {
	const struct nt36532_mode *const *modes;
	unsigned int num_modes;
	unsigned long hs_rate;
	bool touch_power_shared;
};

enum nt36532_supply {
	NT36532_VDDI,
	NT36532_AVDD,
	NT36532_AVEE,
	NT36532_NUM_SUPPLIES,
};

struct nt36532 {
	struct drm_panel panel;
	struct drm_connector *connector;
	struct mipi_dsi_device *dsi;
	const struct nt36532_desc *desc;
	struct regulator_bulk_data supplies[NT36532_NUM_SUPPLIES];
	/* References owned by this consumer, including any failed release. */
	unsigned int enabled_supplies;
	struct gpio_desc *reset_gpio;
	struct drm_dsc_config dsc;
};

static inline struct nt36532 *to_nt36532(struct drm_panel *panel)
{
	return container_of(panel, struct nt36532, panel);
}

/* Registers from 0xb0 up are manufacturer commands: generic writes. */
#define nt36532_write(ctx, cmd, seq...)					\
	do {								\
		if ((cmd) < 0xb0)					\
			mipi_dsi_dcs_write_seq_multi(ctx, cmd, seq);	\
		else							\
			mipi_dsi_generic_write_seq_multi(ctx, cmd, seq); \
	} while (0)

#define nt36532_page(ctx, page)						\
	do {								\
		nt36532_write(ctx, 0xff, page);				\
		nt36532_write(ctx, 0xfb, 0x01);				\
	} while (0)

static void nt36532_tianma_init(struct mipi_dsi_multi_context *ctx,
			       const struct nt36532_mode *mode)
{
	nt36532_page(ctx, 0x24);
	nt36532_write(ctx, 0x93, 0x1a, 0x00);
	nt36532_write(ctx, 0x94, 0xb8, 0x00);
	nt36532_write(ctx, 0xda, 0x06);
	nt36532_write(ctx, 0x5b, 0x53);
	nt36532_write(ctx, 0xdb, 0x78);
	nt36532_write(ctx, 0xde, 0x09);

	nt36532_page(ctx, 0x20);
	nt36532_write(ctx, 0x58, 0x43);
	nt36532_write(ctx, 0x01, 0x55);
	nt36532_write(ctx, 0x02, 0x55);
	nt36532_write(ctx, 0x08, 0x2d);
	nt36532_write(ctx, 0x65, 0xff);
	nt36532_write(ctx, 0x6d, 0xff);

	nt36532_page(ctx, 0x27);
	nt36532_write(ctx, 0x13, 0x06);
	nt36532_write(ctx, 0xd0, 0x71);
	nt36532_write(ctx, 0xd1, 0x84);
	nt36532_write(ctx, 0xd2, 0x38);
	nt36532_write(ctx, 0xde, 0x43);
	nt36532_write(ctx, 0xdf, 0x02);

	nt36532_page(ctx, 0x20);
	nt36532_write(ctx, 0x0d, 0x43);
	nt36532_write(ctx, 0x69, 0xdd);
	nt36532_write(ctx, 0xff, 0x2a);
	nt36532_write(ctx, 0xb1, 0x00, 0x01);

	nt36532_page(ctx, 0x2a);
	nt36532_write(ctx, 0x1a, 0x1d);

	nt36532_page(ctx, 0x25);
	nt36532_write(ctx, 0x0f, 0x20);
	nt36532_write(ctx, 0x20, 0x53);
	nt36532_write(ctx, 0x27, 0x53);
	nt36532_write(ctx, 0x49, 0x53);
	nt36532_write(ctx, 0x62, 0x53);

	nt36532_page(ctx, 0x26);
	nt36532_write(ctx, 0x52, 0x52);
	nt36532_write(ctx, 0x58, 0x52);
	nt36532_write(ctx, 0x5c, 0x52);
	nt36532_write(ctx, 0x65, 0x52);
	nt36532_write(ctx, 0x73, 0x52);
	nt36532_write(ctx, 0x84, 0x1c, 0x1c, 0x1c);

	nt36532_page(ctx, 0x10);
	nt36532_write(ctx, 0x35, 0x00);
	nt36532_write(ctx, 0x3b, 0x03, 0xb8, 0x1a, 0x0a, 0x0a, 0x00);
	nt36532_write(ctx, 0x9d, 0x01);
	mipi_dsi_generic_write_var_seq_multi(ctx, 0xb2, mode->rate_ctrl[0]);
	mipi_dsi_generic_write_var_seq_multi(ctx, 0xb3, mode->rate_ctrl[1]);
}

static const struct nt36532_mode *nt36532_current_mode(struct nt36532 *nt)
{
	const struct nt36532_desc *desc = nt->desc;
	struct drm_connector *connector = nt->connector;
	const struct drm_display_mode *mode;
	unsigned int i;

	if (!connector || !connector->state || !connector->state->crtc)
		return desc->modes[0];

	mode = &connector->state->crtc->state->mode;
	for (i = 0; i < desc->num_modes; i++)
		if (drm_mode_match(mode, &desc->modes[i]->mode,
				   DRM_MODE_MATCH_TIMINGS | DRM_MODE_MATCH_CLOCK))
			return desc->modes[i];

	return desc->modes[0];
}

static int nt36532_power_off(struct nt36532 *nt)
{
	int i, ret;

	if (!nt->enabled_supplies)
		return 0;

	gpiod_set_value_cansleep(nt->reset_gpio, 1);
	usleep_range(5000, 6000);
	for (i = NT36532_AVEE; i >= NT36532_VDDI; i--) {
		if (!(nt->enabled_supplies & BIT(i)))
			continue;
		ret = regulator_disable(nt->supplies[i].consumer);
		if (ret) {
			dev_err(&nt->dsi->dev, "failed to disable %s: %d\n",
				nt->supplies[i].supply, ret);
			return ret;
		}
		nt->enabled_supplies &= ~BIT(i);
		if (i == NT36532_AVEE)
			usleep_range(2000, 3000);
	}

	return 0;
}

static int nt36532_power_on(struct nt36532 *nt)
{
	int i, ret;

	for (i = NT36532_VDDI; i < NT36532_NUM_SUPPLIES; i++) {
		if (nt->enabled_supplies & BIT(i))
			continue;
		ret = regulator_enable(nt->supplies[i].consumer);
		if (ret) {
			nt36532_power_off(nt);
			return ret;
		}
		nt->enabled_supplies |= BIT(i);
		if (i != NT36532_AVEE)
			usleep_range(2000, 3000);
	}

	return 0;
}

static int nt36532_prepare(struct drm_panel *panel)
{
	struct nt36532 *nt = to_nt36532(panel);
	struct mipi_dsi_multi_context ctx = { .dsi = nt->dsi };
	int ret;

	ret = nt36532_power_on(nt);
	if (ret)
		return ret;

	gpiod_set_value_cansleep(nt->reset_gpio, 1);
	usleep_range(10000, 11000);
	gpiod_set_value_cansleep(nt->reset_gpio, 0);
	usleep_range(10000, 11000);
	gpiod_set_value_cansleep(nt->reset_gpio, 1);
	usleep_range(10000, 11000);
	gpiod_set_value_cansleep(nt->reset_gpio, 0);
	usleep_range(10000, 11000);

	nt36532_tianma_init(&ctx, nt36532_current_mode(nt));
	mipi_dsi_dcs_exit_sleep_mode_multi(&ctx);
	mipi_dsi_msleep(&ctx, 150);
	mipi_dsi_dcs_set_display_on_multi(&ctx);
	mipi_dsi_msleep(&ctx, 20);
	if (ctx.accum_err)
		nt36532_power_off(nt);

	return ctx.accum_err;
}

static int nt36532_unprepare(struct drm_panel *panel)
{
	struct nt36532 *nt = to_nt36532(panel);
	struct mipi_dsi_multi_context ctx = { .dsi = nt->dsi };

	mipi_dsi_dcs_set_display_off_multi(&ctx);
	mipi_dsi_msleep(&ctx, 20);
	mipi_dsi_dcs_enter_sleep_mode_multi(&ctx);
	mipi_dsi_msleep(&ctx, 120);

	if (!ctx.accum_err && nt->desc->touch_power_shared &&
	    system_state == SYSTEM_RUNNING && !pm_suspend_in_progress() &&
	    drm_panel_followers_need_power(panel))
		return 0;

	/* DSI has been shut down even if a supply cannot yet be released. */
	nt36532_power_off(nt);

	return 0;
}

static void nt36532_follower_power_lost(struct drm_panel *panel)
{
	nt36532_power_off(to_nt36532(panel));
}

static int nt36532_suspend(struct device *dev)
{
	struct nt36532 *nt = dev_get_drvdata(dev);
	struct drm_panel *panel = &nt->panel;
	int ret = 0;

	mutex_lock(&panel->follower_lock);
	if (!panel->prepared)
		ret = nt36532_power_off(nt);
	mutex_unlock(&panel->follower_lock);

	return ret;
}

static DEFINE_SIMPLE_DEV_PM_OPS(nt36532_pm_ops, nt36532_suspend, NULL);

static int nt36532_get_modes(struct drm_panel *panel,
			     struct drm_connector *connector)
{
	struct nt36532 *nt = to_nt36532(panel);
	const struct nt36532_desc *desc = nt->desc;
	const struct drm_display_mode *preferred = &desc->modes[0]->mode;
	unsigned int i;

	nt->connector = connector;
	connector->display_info.width_mm = preferred->width_mm;
	connector->display_info.height_mm = preferred->height_mm;

	for (i = 0; i < desc->num_modes; i++) {
		struct drm_display_mode *mode;

		mode = drm_mode_duplicate(connector->dev, &desc->modes[i]->mode);
		if (!mode)
			break;
		if (i == 0)
			mode->type |= DRM_MODE_TYPE_PREFERRED;
		drm_mode_probed_add(connector, mode);
	}

	return i;
}

static const struct drm_panel_funcs nt36532_funcs = {
	.prepare = nt36532_prepare,
	.unprepare = nt36532_unprepare,
	.follower_power_lost = nt36532_follower_power_lost,
	.get_modes = nt36532_get_modes,
};

/*
 * Each link carries one stripe, compressed to 8 bits per pixel in two
 * slices of 20 lines, with the DSC 1.1 rate control.
 */
static int nt36532_dsc_init(struct nt36532 *nt)
{
	struct drm_dsc_config *dsc = &nt->dsc;
	const struct drm_display_mode *mode = &nt->desc->modes[0]->mode;
	int ret;

	dsc->dsc_version_major = 1;
	dsc->dsc_version_minor = 1;
	dsc->pic_width = mode->hdisplay / 2;
	dsc->pic_height = mode->vdisplay;
	dsc->slice_count = 2;
	dsc->slice_width = dsc->pic_width / dsc->slice_count;
	dsc->slice_height = 20;
	dsc->bits_per_component = 8;
	dsc->bits_per_pixel = 8 << 4;
	dsc->line_buf_depth = 9;
	dsc->block_pred_enable = true;
	dsc->convert_rgb = true;

	drm_dsc_set_const_params(dsc);
	drm_dsc_set_rc_buf_thresh(dsc);
	ret = drm_dsc_setup_rc_params(dsc, DRM_DSC_1_1_PRE_SCR);
	if (ret)
		return ret;
	/* The panel's decoder takes the offset for 20-line slices. */
	dsc->first_line_bpg_offset = 13;
	dsc->initial_scale_value = drm_dsc_initial_scale_value(dsc);

	return drm_dsc_compute_rc_parameters(dsc);
}

static int nt36532_probe(struct mipi_dsi_device *dsi)
{
	struct device *dev = &dsi->dev;
	struct nt36532 *nt;
	int ret;

	nt = devm_drm_panel_alloc(dev, struct nt36532, panel, &nt36532_funcs,
				  DRM_MODE_CONNECTOR_DSI);
	if (IS_ERR(nt))
		return PTR_ERR(nt);

	nt->desc = of_device_get_match_data(dev);
	nt->dsi = dsi;

	ret = nt36532_dsc_init(nt);
	if (ret)
		return dev_err_probe(dev, ret, "invalid DSC configuration\n");

	nt->supplies[NT36532_VDDI].supply = "vddi";
	nt->supplies[NT36532_AVDD].supply = "avdd";
	nt->supplies[NT36532_AVEE].supply = "avee";
	ret = devm_regulator_bulk_get(dev, ARRAY_SIZE(nt->supplies), nt->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "failed to get panel supplies\n");

	/* Hold the panel in reset until it is prepared. */
	nt->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(nt->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(nt->reset_gpio),
				     "no reset gpio\n");

	ret = drm_panel_of_backlight(&nt->panel);
	if (ret)
		return dev_err_probe(dev, ret, "no backlight\n");

	dsi->lanes = 4;
	dsi->hs_rate = nt->desc->hs_rate;
	dsi->dsc = &nt->dsc;
	dsi->format = MIPI_DSI_FMT_RGB888;
	dsi->mode_flags = MIPI_DSI_MODE_VIDEO | MIPI_DSI_MODE_VIDEO_SYNC_PULSE |
			  MIPI_DSI_MODE_LPM;
	mipi_dsi_set_drvdata(dsi, nt);

	drm_panel_add(&nt->panel);

	ret = mipi_dsi_attach(dsi);
	if (ret) {
		drm_panel_remove(&nt->panel);
		return dev_err_probe(dev, ret, "cannot attach to the host\n");
	}

	return 0;
}

static void nt36532_remove(struct mipi_dsi_device *dsi)
{
	struct nt36532 *nt = mipi_dsi_get_drvdata(dsi);

	mipi_dsi_detach(dsi);
	drm_panel_remove(&nt->panel);

	mutex_lock(&nt->panel.follower_lock);
	nt36532_power_off(nt);
	mutex_unlock(&nt->panel.follower_lock);
}

static void nt36532_shutdown(struct mipi_dsi_device *dsi)
{
	nt36532_suspend(&dsi->dev);
}

/* The 144 Hz mode; the frame is 2 x 1472 pixels wide, one stripe per link. */
static const struct nt36532_mode tianma_mode_144hz = {
	.mode = {
		DRM_MODE("2944x1840", DRM_MODE_TYPE_DRIVER,
			 890618, 2944, 2944 + 36, 2944 + 36 + 6, 2944 + 36 + 6 + 31, 0,
			 1840, 1840 + 26, 1840 + 26 + 2, 1840 + 26 + 2 + 182, 0, 0),
		.width_mm = 274,
		.height_mm = 171,
	},
	.rate_ctrl = { 0x80, 0x00 },
};

/*
 * The MediaTek DPU takes per-link horizontal porches for this bonded
 * DSI panel.
 */
static const struct nt36532_mode tianma_mode_120hz = {
	.mode = {
		DRM_MODE("2944x1840", DRM_MODE_TYPE_DRIVER,
			 770472, 2944, 2944 + 90, 2944 + 90 + 10, 2944 + 90 + 10 + 88, 0,
			 1840, 1840 + 26, 1840 + 26 + 2, 1840 + 26 + 2 + 182, 0, 0),
		.width_mm = 274,
		.height_mm = 171,
	},
	.rate_ctrl = { 0x91, 0x40 },
};

/* The 60 and 30 Hz modes extend the 120 Hz mode's vertical front porch. */
static const struct nt36532_mode tianma_mode_60hz = {
	.mode = {
		DRM_MODE("2944x1840", DRM_MODE_TYPE_DRIVER,
			 770472, 2944, 2944 + 90, 2944 + 90 + 10, 2944 + 90 + 10 + 88, 0,
			 1840, 1840 + 2076, 1840 + 2076 + 2, 1840 + 2076 + 2 + 182, 0, 0),
		.width_mm = 274,
		.height_mm = 171,
	},
	.rate_ctrl = { 0x91, 0x40 },
};

static const struct nt36532_mode tianma_mode_30hz = {
	.mode = {
		DRM_MODE("2944x1840", DRM_MODE_TYPE_DRIVER,
			 770472, 2944, 2944 + 90, 2944 + 90 + 10, 2944 + 90 + 10 + 88, 0,
			 1840, 1840 + 6176, 1840 + 6176 + 2, 1840 + 6176 + 2 + 182, 0, 0),
		.width_mm = 274,
		.height_mm = 171,
	},
	.rate_ctrl = { 0x91, 0x40 },
};

static const struct nt36532_mode *const tb373fu_tianma_modes[] = {
	&tianma_mode_144hz,
};

/* The TB375FC pen reports at 120 Hz. */
static const struct nt36532_mode *const tb375fc_tianma_modes[] = {
	&tianma_mode_120hz,
	&tianma_mode_144hz,
	&tianma_mode_60hz,
	&tianma_mode_30hz,
};

static const struct nt36532_desc tb373fu_tianma = {
	.modes = tb373fu_tianma_modes,
	.num_modes = ARRAY_SIZE(tb373fu_tianma_modes),
	.hs_rate = 998137000,
};

static const struct nt36532_desc tb375fc_tianma = {
	.modes = tb375fc_tianma_modes,
	.num_modes = ARRAY_SIZE(tb375fc_tianma_modes),
	.hs_rate = 998137000,
	.touch_power_shared = true,
};

static const struct of_device_id nt36532_of_match[] = {
	{ .compatible = "lenovo,tb373fu-tianma-nt36532", .data = &tb373fu_tianma },
	{ .compatible = "lenovo,tb375fc-tianma-nt36532", .data = &tb375fc_tianma },
	{ }
};
MODULE_DEVICE_TABLE(of, nt36532_of_match);

static struct mipi_dsi_driver nt36532_driver = {
	.probe = nt36532_probe,
	.remove = nt36532_remove,
	.shutdown = nt36532_shutdown,
	.driver = {
		.name = "panel-novatek-nt36532",
		.of_match_table = nt36532_of_match,
		.pm = pm_sleep_ptr(&nt36532_pm_ops),
	},
};
module_mipi_dsi_driver(nt36532_driver);

MODULE_DESCRIPTION("Novatek NT36532 DSI panel driver");
MODULE_LICENSE("GPL");
