// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023 MediaTek Inc.
 * Author: Benjamin Chao <benjamin.chao@mediatek.com>
 *
 * Copyright (c) 2026 buntOS contributors
 */
#include <dt-bindings/clock/mediatek,mt6897-clock.h>

#include <linux/clk.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_device.h>
#include <linux/platform_device.h>

#include "clk-mtk.h"
#include "clk-mux.h"

/* Only the audio branch has consumers on this platform. */
#define CLK_CFG_UPDATE		0x0004
#define CLK_CFG_UPDATE1		0x0008
#define CLK_CFG_6		0x0070
#define CLK_CFG_6_SET		0x0074
#define CLK_CFG_6_CLR		0x0078
#define CLK_CFG_10		0x00b0
#define CLK_CFG_10_SET		0x00b4
#define CLK_CFG_10_CLR		0x00b8
#define CLK_CFG_11		0x00c0
#define CLK_CFG_11_SET		0x00c4
#define CLK_CFG_11_CLR		0x00c8
#define CLK_CFG_13		0x00e0
#define CLK_CFG_13_SET		0x00e4
#define CLK_CFG_13_CLR		0x00e8
#define TOP_MUX_AUD_INTBUS_SHIFT		26
#define TOP_MUX_AUD_ENGEN1_SHIFT		9
#define TOP_MUX_AUD_ENGEN2_SHIFT		10
#define TOP_MUX_AUD_1_SHIFT			15
#define TOP_MUX_AUD_2_SHIFT			16
#define TOP_MUX_AUDIO_H_SHIFT			23

static DEFINE_SPINLOCK(mt6897_top_clk_lock);

static const struct mtk_fixed_factor top_divs[] = {
	FACTOR(CLK_TOP_APLL1_D2, "apll1_d2", "apll1", 1, 2),
	FACTOR(CLK_TOP_APLL1_D4, "apll1_d4", "apll1", 1, 4),
	FACTOR(CLK_TOP_APLL1_D8, "apll1_d8", "apll1", 1, 8),
	FACTOR(CLK_TOP_APLL2_D2, "apll2_d2", "apll2", 1, 2),
	FACTOR(CLK_TOP_APLL2_D4, "apll2_d4", "apll2", 1, 4),
	FACTOR(CLK_TOP_APLL2_D8, "apll2_d8", "apll2", 1, 8),
};

static const char * const aud_intbus_parents[] = {
	"clk26m",
	"mainpll_d4_d4",
	"mainpll_d7_d4"
};

static const char * const aud_engen1_parents[] = {
	"clk26m",
	"apll1_d4",
	"apll1_d8"
};

static const char * const aud_engen2_parents[] = {
	"clk26m",
	"apll2_d4",
	"apll2_d8"
};

static const char * const aud_1_parents[] = {
	"clk26m",
	"apll1"
};

static const char * const aud_2_parents[] = {
	"clk26m",
	"apll2"
};

static const char * const audio_h_parents[] = {
	"clk26m",
	"apll1_d2",
	"apll2_d2"
};

static const struct mtk_mux top_muxes[] = {
	MUX_GATE_CLR_SET_UPD(CLK_TOP_AUD_INTBUS, "aud_intbus",
		aud_intbus_parents, CLK_CFG_6, CLK_CFG_6_SET,
		CLK_CFG_6_CLR, 16, 2,
		23, CLK_CFG_UPDATE, TOP_MUX_AUD_INTBUS_SHIFT),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_AUD_ENGEN1, "aud_engen1",
		aud_engen1_parents, CLK_CFG_10, CLK_CFG_10_SET,
		CLK_CFG_10_CLR, 0, 2,
		7, CLK_CFG_UPDATE1, TOP_MUX_AUD_ENGEN1_SHIFT),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_AUD_ENGEN2, "aud_engen2",
		aud_engen2_parents, CLK_CFG_10, CLK_CFG_10_SET,
		CLK_CFG_10_CLR, 8, 2,
		15, CLK_CFG_UPDATE1, TOP_MUX_AUD_ENGEN2_SHIFT),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_AUD_1, "aud_1",
		aud_1_parents, CLK_CFG_11, CLK_CFG_11_SET,
		CLK_CFG_11_CLR, 16, 1,
		23, CLK_CFG_UPDATE1, TOP_MUX_AUD_1_SHIFT),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_AUD_2, "aud_2",
		aud_2_parents, CLK_CFG_11, CLK_CFG_11_SET,
		CLK_CFG_11_CLR, 24, 1,
		31, CLK_CFG_UPDATE1, TOP_MUX_AUD_2_SHIFT),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_AUDIO_H, "audio_h",
		audio_h_parents, CLK_CFG_13, CLK_CFG_13_SET,
		CLK_CFG_13_CLR, 16, 2,
		23, CLK_CFG_UPDATE1, TOP_MUX_AUDIO_H_SHIFT),
};

static const struct mtk_clk_desc topck_desc = {
	.factor_clks = top_divs,
	.num_factor_clks = ARRAY_SIZE(top_divs),
	.mux_clks = top_muxes,
	.num_mux_clks = ARRAY_SIZE(top_muxes),
	.num_clk_ids = CLK_TOP_APLL2_D8 + 1,
	.clk_lock = &mt6897_top_clk_lock,
};

static const struct of_device_id of_match_clk_mt6897_topck[] = {
	{ .compatible = "mediatek,mt6897-topckgen", .data = &topck_desc },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, of_match_clk_mt6897_topck);

static struct platform_driver clk_mt6897_topck_drv = {
	.probe = mtk_clk_simple_probe,
	.remove = mtk_clk_simple_remove,
	.driver = {
		.name = "clk-mt6897-topck",
		.of_match_table = of_match_clk_mt6897_topck,
	},
};
module_platform_driver(clk_mt6897_topck_drv);

MODULE_DESCRIPTION("MediaTek MT6897 top clock generator driver");
MODULE_LICENSE("GPL");
