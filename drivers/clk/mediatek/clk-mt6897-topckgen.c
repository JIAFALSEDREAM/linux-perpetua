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

/* Audio and multimedia clocks. */
#define CLK_CFG_UPDATE2		0x000c
#define CLK_CFG_2		0x0030
#define CLK_CFG_2_SET		0x0034
#define CLK_CFG_2_CLR		0x0038
#define CLK_CFG_20		0x0150
#define CLK_CFG_20_SET		0x0154
#define CLK_CFG_20_CLR		0x0158
#define TOP_MUX_MMINFRA_SHIFT			10
#define TOP_MUX_MMUP_SHIFT			19
#define HWV_CG_19_SET	0x0098
#define HWV_CG_19_CLR	0x009c
#define HWV_CG_19_DONE	0x1c4c

#define CLK_CFG_UPDATE		0x0004
#define CLK_CFG_UPDATE1		0x0008
#define CLK_CFG_6		0x0070
#define CLK_CFG_6_SET		0x0074
#define CLK_CFG_6_CLR		0x0078
#define CLK_CFG_7		0x0080
#define CLK_CFG_7_SET		0x0084
#define CLK_CFG_7_CLR		0x0088
#define CLK_CFG_10		0x00b0
#define CLK_CFG_10_SET		0x00b4
#define CLK_CFG_10_CLR		0x00b8
#define CLK_CFG_11		0x00c0
#define CLK_CFG_11_SET		0x00c4
#define CLK_CFG_11_CLR		0x00c8
#define CLK_CFG_13		0x00e0
#define CLK_CFG_13_SET		0x00e4
#define CLK_CFG_13_CLR		0x00e8
#define TOP_MUX_MSDC30_1_SHIFT		24
#define TOP_MUX_AUD_INTBUS_SHIFT		26
#define TOP_MUX_USB_TOP_SHIFT		30
#define TOP_MUX_AUD_ENGEN1_SHIFT		9
#define TOP_MUX_AUD_ENGEN2_SHIFT		10
#define TOP_MUX_AUD_1_SHIFT			15
#define TOP_MUX_AUD_2_SHIFT			16
#define TOP_MUX_AUDIO_H_SHIFT			23
#define TOP_MUX_VDEC_SHIFT			21

static DEFINE_SPINLOCK(mt6897_top_clk_lock);

static const struct mtk_fixed_factor top_divs[] = {
	FACTOR(CLK_TOP_MAINPLL_D3, "mainpll_d3", "mainpll", 1, 3),
	FACTOR(CLK_TOP_MAINPLL_D4, "mainpll_d4", "mainpll", 1, 4),
	FACTOR(CLK_TOP_MAINPLL_D4_D2, "mainpll_d4_d2", "mainpll", 1, 8),
	FACTOR(CLK_TOP_MAINPLL_D5, "mainpll_d5", "mainpll", 1, 5),
	FACTOR(CLK_TOP_MAINPLL_D5_D2, "mainpll_d5_d2", "mainpll", 1, 10),
	FACTOR(CLK_TOP_MAINPLL_D6_D2, "mainpll_d6_d2", "mainpll", 1, 12),
	FACTOR(CLK_TOP_MAINPLL_D7, "mainpll_d7", "mainpll", 1, 7),
	FACTOR(CLK_TOP_MAINPLL_D7_D2, "mainpll_d7_d2", "mainpll", 1, 14),
	FACTOR(CLK_TOP_MAINPLL_D9, "mainpll_d9", "mainpll", 1, 9),
	FACTOR(CLK_TOP_UNIVPLL_D4, "univpll_d4", "univpll", 1, 4),
	FACTOR(CLK_TOP_UNIVPLL_D5, "univpll_d5", "univpll", 1, 5),
	FACTOR(CLK_TOP_UNIVPLL_D5_D2, "univpll_d5_d2", "univpll", 1, 10),
	FACTOR(CLK_TOP_UNIVPLL_D6, "univpll_d6", "univpll", 1, 6),
	FACTOR(CLK_TOP_UNIVPLL_D7, "univpll_d7", "univpll", 1, 7),
	FACTOR(CLK_TOP_MMPLL_D4, "mmpll_d4", "mmpll", 1, 4),
	FACTOR(CLK_TOP_MMPLL_D4_D2, "mmpll_d4_d2", "mmpll", 1, 8),
	FACTOR(CLK_TOP_MMPLL_D6, "mmpll_d6", "mmpll", 1, 6),
	FACTOR(CLK_TOP_MMPLL_D6_D2, "mmpll_d6_d2", "mmpll", 1, 12),
	FACTOR(CLK_TOP_MMPLL_D7, "mmpll_d7", "mmpll", 1, 7),
	FACTOR(CLK_TOP_IMGPLL_D2, "imgpll_d2", "imgpll", 1, 2),
	FACTOR(CLK_TOP_OSC_D4, "osc_d4", "ulposc", 1, 4),
	FACTOR(CLK_TOP_OSC_D20, "osc_d20", "ulposc", 1, 20),
	FACTOR(CLK_TOP_UNIVPLL_D6_D2, "univpll_camtm_d12", "univpll", 1, 12),
	FACTOR(CLK_TOP_APLL1_D2, "apll1_d2", "apll1", 1, 2),
	FACTOR(CLK_TOP_APLL1_D4, "apll1_d4", "apll1", 1, 4),
	FACTOR(CLK_TOP_APLL1_D8, "apll1_d8", "apll1", 1, 8),
	FACTOR(CLK_TOP_APLL2_D2, "apll2_d2", "apll2", 1, 2),
	FACTOR(CLK_TOP_APLL2_D4, "apll2_d4", "apll2", 1, 4),
	FACTOR(CLK_TOP_APLL2_D8, "apll2_d8", "apll2", 1, 8),
	FACTOR(CLK_TOP_MSDCPLL_D2, "msdcpll_d2", "msdcpll", 1, 2),
	FACTOR(CLK_TOP_UNIVPLL_D6_D4, "univpll_d6_d4", "univpll_d6_d2", 1, 2),
};

static const char * const msdc30_1_parents[] = {
	"clk26m",
	"univpll_d6_d2",
	"mainpll_d6_d2",
	"univpll_d6_d4",
	"msdcpll_d2"
};

static const char * const aud_intbus_parents[] = {
	"clk26m",
	"mainpll_d4_d4",
	"mainpll_d7_d4"
};

static const char * const usb_parents[] = {
	"clk26m",
	"univpll_d5_d4",
	"univpll_d6_d4",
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

static const char * const mminfra_parents[] = {
	"clk26m",
	"osc_d4",
	"univpll_camtm_d12",
	"mainpll_d5_d2",
	"mmpll_d6_d2",
	"mainpll_d9",
	"mainpll_d4_d2",
	"mmpll_d4_d2",
	"univpll_d6",
	"mainpll_d5",
	"mmpll_d6",
	"univpll_d5",
	"mainpll_d4",
	"univpll_d4",
	"mmpll_d4"
};

static const char * const mmup_parents[] = {
	"clk26m",
	"mainpll_d5_d2",
	"mmpll_d4_d2",
	"univpll_d4",
	"mmpll_d4",
	"mainpll_d3"
};

static const char * const vdec_parents[] = {
	"clk26m",
	"mainpll_d7_d2",
	"mainpll_d6_d2",
	"mainpll_d4",
	"mainpll_d5_d2",
	"mmpll_d6_d2",
	"mainpll_d4_d2",
	"univpll_d5_d2",
	"mainpll_d7",
	"univpll_d7",
	"mmpll_d7",
	"univpll_d6",
	"mainpll_d5",
	"tvdpll",
	"imgpll_d2",
};

static const struct mtk_mux top_muxes[] = {
	/* The decoder firmware and its driver manage the mux gate. */
	MUX_CLR_SET_UPD(CLK_TOP_VDEC, "vdec", vdec_parents,
		CLK_CFG_13, CLK_CFG_13_SET, CLK_CFG_13_CLR,
		0, 4, CLK_CFG_UPDATE1, TOP_MUX_VDEC_SHIFT),
	MUX_GATE_HWV_CLR_SET_UPD(CLK_TOP_MMINFRA, "mminfra", mminfra_parents,
		CLK_CFG_2, CLK_CFG_2_SET, CLK_CFG_2_CLR,
		HWV_CG_19_DONE, HWV_CG_19_SET, HWV_CG_19_CLR,
		16, 4, 23, CLK_CFG_UPDATE, TOP_MUX_MMINFRA_SHIFT),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_MMUP, "mmup",
		mmup_parents, CLK_CFG_20, CLK_CFG_20_SET,
		CLK_CFG_20_CLR, 8, 3,
		15, CLK_CFG_UPDATE2, TOP_MUX_MMUP_SHIFT),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_MSDC30_1, "msdc30_1",
		msdc30_1_parents, CLK_CFG_6, CLK_CFG_6_SET,
		CLK_CFG_6_CLR, 0, 3,
		7, CLK_CFG_UPDATE, TOP_MUX_MSDC30_1_SHIFT),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_AUD_INTBUS, "aud_intbus",
		aud_intbus_parents, CLK_CFG_6, CLK_CFG_6_SET,
		CLK_CFG_6_CLR, 16, 2,
		23, CLK_CFG_UPDATE, TOP_MUX_AUD_INTBUS_SHIFT),
	MUX_GATE_CLR_SET_UPD(CLK_TOP_USB_TOP, "usb",
		usb_parents, CLK_CFG_7, CLK_CFG_7_SET,
		CLK_CFG_7_CLR, 16, 2,
		23, CLK_CFG_UPDATE, TOP_MUX_USB_TOP_SHIFT),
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
	.num_clk_ids = CLK_TOP_OSC_D40 + 1,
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
