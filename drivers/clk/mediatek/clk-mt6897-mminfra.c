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
#include "clk-mux.h"

static const struct mtk_gate_regs mm_cg0_regs = {
	.set_ofs = 0x104,
	.clr_ofs = 0x108,
	.sta_ofs = 0x100,
};

static const struct mtk_gate_regs mm_cg1_regs = {
	.set_ofs = 0x114,
	.clr_ofs = 0x118,
	.sta_ofs = 0x110,
};

static const struct mtk_gate_regs mminfra_hwv0_regs = {
	.set_ofs = 0x0058,
	.clr_ofs = 0x005c,
	.sta_ofs = 0x1c2c,
};

static const struct mtk_gate_regs mminfra_hwv1_regs = {
	.set_ofs = 0x0060,
	.clr_ofs = 0x0064,
	.sta_ofs = 0x1c30,
};

#define GATE_HWV_MM(_id, _name, _parent, _regs, _hwv_regs, _shift) {	\
		.id = _id,						\
		.name = _name,						\
		.parent_name = _parent,					\
		.regs = _regs,						\
		.hwv_regs = _hwv_regs,					\
		.shift = _shift,					\
		.ops = &mtk_clk_gate_hwv_ops_setclr_no_status,		\
	}

#define GATE_HWV_MMINFRA_0(_id, _name, _shift)			\
	GATE_HWV_MM(_id, _name, "mminfra", &mm_cg0_regs,	\
		    &mminfra_hwv0_regs, _shift)

#define GATE_HWV_MMINFRA_1(_id, _name, _shift)			\
	GATE_HWV_MM(_id, _name, "mminfra", &mm_cg1_regs,	\
		    &mminfra_hwv1_regs, _shift)

static const struct mtk_gate mminfra_clks[] = {
	GATE_HWV_MMINFRA_0(CLK_MMINFRA_GCE_D, "mminfra_gce_d", 0),
	GATE_HWV_MMINFRA_0(CLK_MMINFRA_GCE_M, "mminfra_gce_m", 1),
	GATE_HWV_MMINFRA_0(CLK_MMINFRA_SMI, "mminfra_smi", 2),
	GATE_HWV_MMINFRA_1(CLK_MMINFRA_GCE_26M, "mminfra_gce_26m", 17),
};

static const struct mtk_clk_desc mminfra_mcd = {
	.clks = mminfra_clks,
	.num_clks = ARRAY_SIZE(mminfra_clks),
};

static DEFINE_SPINLOCK(vlp_clk_lock);

static const char * const vlp_dvfsrc_parents[] = {
	"clk26m", "osc_d20",
};

static const struct mtk_mux vlp_muxes[] = {
	MUX_CLR_SET_UPD(CLK_VLP_DVFSRC, "vlp_dvfsrc", vlp_dvfsrc_parents,
			0x30, 0x34, 0x38, 8, 1, 0x04, 9),
};

static const struct mtk_clk_desc vlpckgen_mcd = {
	.mux_clks = vlp_muxes,
	.num_mux_clks = ARRAY_SIZE(vlp_muxes),
	.num_clk_ids = CLK_VLP_DVFSRC + 1,
	.clk_lock = &vlp_clk_lock,
};

static const struct of_device_id of_match_clk_mt6897_mminfra[] = {
	{ .compatible = "mediatek,mt6897-mminfra", .data = &mminfra_mcd },
	{ .compatible = "mediatek,mt6897-vlpckgen", .data = &vlpckgen_mcd },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, of_match_clk_mt6897_mminfra);

static struct platform_driver clk_mt6897_mminfra_drv = {
	.probe = mtk_clk_simple_probe,
	.remove = mtk_clk_simple_remove,
	.driver = {
		.name = "clk-mt6897-mminfra",
		.of_match_table = of_match_clk_mt6897_mminfra,
	},
};
module_platform_driver(clk_mt6897_mminfra_drv);

MODULE_DESCRIPTION("MediaTek MT6897 multimedia infrastructure clocks");
MODULE_LICENSE("GPL");
