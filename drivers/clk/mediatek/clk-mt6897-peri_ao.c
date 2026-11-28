// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023 MediaTek Inc.
 * Author: Benjamin Chao <benjamin.chao@mediatek.com>
 *
 * Copyright (c) 2026 buntOS contributors
 */
#include <dt-bindings/clock/mediatek,mt6897-clock.h>

#include <linux/clk-provider.h>
#include <linux/module.h>
#include <linux/of_device.h>
#include <linux/platform_device.h>

#include "clk-gate.h"
#include "clk-mtk.h"

static const struct mtk_gate_regs peri_ao1_cg_regs = {
	.set_ofs = 0x2c,
	.clr_ofs = 0x30,
	.sta_ofs = 0x14,
};

static const struct mtk_gate_regs peri_ao2_cg_regs = {
	.set_ofs = 0x34,
	.clr_ofs = 0x38,
	.sta_ofs = 0x18,
};

#define GATE_PERI_AO2(_id, _name, _parent, _shift) {	\
		.id = _id,				\
		.name = _name,				\
		.parent_name = _parent,			\
		.regs = &peri_ao2_cg_regs,		\
		.shift = _shift,			\
		.ops = &mtk_clk_gate_ops_setclr,	\
	}

static const struct mtk_gate peri_ao_clks[] = {
	GATE_MTK(CLK_PERI_AO_MSDC1, "peri_ao_msdc1", "msdc30_1",
		 &peri_ao1_cg_regs, 10, &mtk_clk_gate_ops_setclr),
	GATE_MTK(CLK_PERI_AO_MSDC1_FCLK, "peri_ao_msdc1_fclk", "peri_faxi",
		 &peri_ao1_cg_regs, 11, &mtk_clk_gate_ops_setclr),
	GATE_MTK(CLK_PERI_AO_MSDC1_HCLK, "peri_ao_msdc1_hclk", "peri_faxi",
		 &peri_ao1_cg_regs, 12, &mtk_clk_gate_ops_setclr),
	/* PERI_AO2 */
	GATE_PERI_AO2(CLK_PERI_AO_AUDIO_SLV_CK, "peri_ao_audio_slv_ck", "peri_faxi", 0),
	GATE_PERI_AO2(CLK_PERI_AO_AUDIO_MST_CK, "peri_ao_audio_mst_ck", "peri_faxi", 1),
	GATE_PERI_AO2(CLK_PERI_AO_AUDIO_INTBUS_CK, "peri_ao_aud_intbusck", "aud_intbus", 2),
};

static const struct mtk_clk_desc peri_ao_mcd = {
	.clks = peri_ao_clks,
	.num_clks = ARRAY_SIZE(peri_ao_clks),
	.num_clk_ids = CLK_PERI_AO_AUDIO_INTBUS_CK + 1,
};

static const struct mtk_gate_regs pextpcfg_ao_regs = {
	.set_ofs = 0x18,
	.clr_ofs = 0x1c,
	.sta_ofs = 0x14,
};

static const struct mtk_gate pextpcfg_ao_clks[] = {
	GATE_MTK(CLK_PEXTPCFG_AO_MAC_REF, "pextp_mac_ref", "clk26m",
		 &pextpcfg_ao_regs, 0, &mtk_clk_gate_ops_setclr),
};

static const struct mtk_clk_desc pextpcfg_ao_desc = {
	.clks = pextpcfg_ao_clks,
	.num_clks = ARRAY_SIZE(pextpcfg_ao_clks),
};

static const struct of_device_id of_match_clk_mt6897_peri_ao[] = {
	{ .compatible = "mediatek,mt6897-pextpcfg-ao", .data = &pextpcfg_ao_desc },
	{ .compatible = "mediatek,mt6897-pericfg-ao", .data = &peri_ao_mcd },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, of_match_clk_mt6897_peri_ao);

static struct platform_driver clk_mt6897_peri_ao_drv = {
	.probe = mtk_clk_simple_probe,
	.remove = mtk_clk_simple_remove,
	.driver = {
		.name = "clk-mt6897-peri-ao",
		.of_match_table = of_match_clk_mt6897_peri_ao,
	},
};
module_platform_driver(clk_mt6897_peri_ao_drv);

MODULE_DESCRIPTION("MediaTek MT6897 pericfg_ao clock controller driver");
MODULE_LICENSE("GPL");
