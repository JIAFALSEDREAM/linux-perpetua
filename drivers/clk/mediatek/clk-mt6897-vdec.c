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

/*
 * These blocks only answer while their power domain is on, and the driver has
 * no way to tell. So their gates have no .is_enabled, see the ops in
 * clk-gate.c. A consumer has to power the domain up before it enables a gate.
 */
static const struct mtk_gate_regs vde_cg0_regs = {
	.set_ofs = 0x0,
	.clr_ofs = 0x4,
	.sta_ofs = 0x0,
};

static const struct mtk_gate_regs vde_cg1_regs = {
	.set_ofs = 0x200,
	.clr_ofs = 0x204,
	.sta_ofs = 0x200,
};

#define GATE_VDE_CG0(_id, _name, _shift) {			\
		.id = _id,					\
		.name = _name,					\
		.parent_name = "vdec",				\
		.regs = &vde_cg0_regs,				\
		.shift = _shift,				\
		.ops = &mtk_clk_gate_ops_setclr_inv_no_status,	\
	}

#define GATE_VDE_CG1(_id, _name, _shift) {			\
		.id = _id,					\
		.name = _name,					\
		.parent_name = "vdec",				\
		.regs = &vde_cg1_regs,				\
		.shift = _shift,				\
		.ops = &mtk_clk_gate_ops_setclr_inv_no_status,	\
	}

static const struct mtk_gate vde1_clks[] = {
	GATE_VDE_CG0(CLK_VDE1_VDEC_CKEN, "vde1_vdec_cken", 0),
	GATE_VDE_CG0(CLK_VDE1_VDEC_ACTIVE, "vde1_vdec_active", 4),
	GATE_VDE_CG0(CLK_VDE1_VDEC_CKEN_ENG, "vde1_vdec_cken_eng", 8),
	GATE_VDE_CG1(CLK_VDE1_LAT_CKEN, "vde1_lat_cken", 0),
	GATE_VDE_CG1(CLK_VDE1_LAT_ACTIVE, "vde1_lat_active", 4),
	GATE_VDE_CG1(CLK_VDE1_LAT_CKEN_ENG, "vde1_lat_cken_eng", 8),
};

static const struct mtk_clk_desc vde1_mcd = {
	.clks = vde1_clks,
	.num_clks = ARRAY_SIZE(vde1_clks),
};

static const struct mtk_gate vde2_clks[] = {
	GATE_VDE_CG0(CLK_VDE2_VDEC_CKEN, "vde2_vdec_cken", 0),
	GATE_VDE_CG0(CLK_VDE2_VDEC_ACTIVE, "vde2_vdec_active", 4),
	GATE_VDE_CG0(CLK_VDE2_VDEC_CKEN_ENG, "vde2_vdec_cken_eng", 8),
	GATE_VDE_CG1(CLK_VDE2_LAT_CKEN, "vde2_lat_cken", 0),
	GATE_VDE_CG1(CLK_VDE2_LAT_ACTIVE, "vde2_lat_active", 4),
	GATE_VDE_CG1(CLK_VDE2_LAT_CKEN_ENG, "vde2_lat_cken_eng", 8),
};

static const struct mtk_clk_desc vde2_mcd = {
	.clks = vde2_clks,
	.num_clks = ARRAY_SIZE(vde2_clks),
};

static const struct of_device_id of_match_clk_mt6897_vdec[] = {
	{ .compatible = "mediatek,mt6897-vdecsys-soc", .data = &vde1_mcd },
	{ .compatible = "mediatek,mt6897-vdecsys", .data = &vde2_mcd },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, of_match_clk_mt6897_vdec);

static struct platform_driver clk_mt6897_vdec_drv = {
	.probe = mtk_clk_simple_probe,
	.remove = mtk_clk_simple_remove,
	.driver = {
		.name = "clk-mt6897-vdec",
		.of_match_table = of_match_clk_mt6897_vdec,
	},
};
module_platform_driver(clk_mt6897_vdec_drv);

MODULE_DESCRIPTION("MediaTek MT6897 video decoder clocks driver");
MODULE_LICENSE("GPL");
