/* SPDX-License-Identifier: GPL-2.0-only */

#ifndef __PMDOMAIN_MEDIATEK_MT6897_PM_DOMAINS_H
#define __PMDOMAIN_MEDIATEK_MT6897_PM_DOMAINS_H

#include "mtk-pm-domains.h"
#include <dt-bindings/power/mediatek,mt6897-power.h>

/*
 * MT6897 power domain support
 *
 * Audio, connectivity and PCIe: the bootloader leaves the display
 * and multimedia domains on, and the GPU has its own controller.
 */

/* INFRA bus protection registers */
#define MT6897_TOP_AXI_PROT_EN_SET		0x004
#define MT6897_TOP_AXI_PROT_EN_CLR		0x008
#define MT6897_TOP_AXI_PROT_EN_STA		0x00c
 #define MT6897_TOP_AXI_PROT_EN_CONN		BIT(25)
 #define MT6897_TOP_AXI_PROT_EN_CONN_2ND	BIT(26)

#define MT6897_TOP_AXI_PROT_EN_CONNSYS_SET	0x1c4
#define MT6897_TOP_AXI_PROT_EN_CONNSYS_CLR	0x1c8
#define MT6897_TOP_AXI_PROT_EN_CONNSYS_STA	0x1cc
 #define MT6897_TOP_AXI_PROT_EN_CONNSYS_CONN	BIT(1)
 #define MT6897_TOP_AXI_PROT_EN_CONNSYS_CONN_2ND	BIT(0)

#define MT6897_TOP_AXI_PROT_EN_PERISYS0_SET		0x0e4
#define MT6897_TOP_AXI_PROT_EN_PERISYS0_CLR		0x0e8
#define MT6897_TOP_AXI_PROT_EN_PERISYS0_STA		0x0ec
#define  MT6897_TOP_AXI_PROT_EN_PERISYS0_AUDIO		BIT(6)

/* VLP bus protection registers for the PCIe MAC and PHY */
#define MT6897_VLP_AXI_PROT_EN1_SET			0x234
#define MT6897_VLP_AXI_PROT_EN1_CLR			0x238
#define MT6897_VLP_AXI_PROT_EN1_STA			0x240

/* Multimedia bus protection */
#define MT6897_TOP_AXI_PROT_EN_MMSYS2_CLR		0x228
#define  MT6897_TOP_AXI_PROT_EN_MMSYS2_MM_PROC		BIT(12)
#define  MT6897_TOP_AXI_PROT_EN_MMSYS2_MM_PROC_2ND	BIT(15)
#define MT6897_TOP_AXI_PROT_EN_MMSYS2_SET		0x224
#define MT6897_TOP_AXI_PROT_EN_MMSYS2_STA		0x22c
#define MT6897_VLP_AXI_PROT_EN_CLR			0x218
#define  MT6897_VLP_AXI_PROT_EN_MM_PROC			BIT(11)
#define  MT6897_VLP_AXI_PROT_EN_MM_PROC_2ND		BIT(12)
#define MT6897_VLP_AXI_PROT_EN_SET			0x214
#define MT6897_VLP_AXI_PROT_EN_STA			0x220

/* PWR_CON registers */
#define MT6897_PWR_ACK				BIT(30)
#define MT6897_PWR_ACK_2ND			BIT(31)

static enum scpsys_bus_prot_block scpsys_bus_prot_blocks_mt6897[] = {
	BUS_PROT_BLOCK_INFRA,
	BUS_PROT_BLOCK_VLP,
};

static const struct scpsys_domain_data scpsys_domain_data_mt6897[] = {
	[MT6897_POWER_DOMAIN_AUDIO] = {
		.name = "audio",
		.sta_mask = MT6897_PWR_ACK,
		.sta2nd_mask = MT6897_PWR_ACK_2ND,
		.ctl_offs = 0xe2c,
		.pwr_sta_offs = 0xe2c,
		.pwr_sta2nd_offs = 0xe2c,
		.sram_pdn_bits = BIT(8),
		.sram_pdn_ack_bits = BIT(12),
		.bp_cfg = {
			BUS_PROT_WR_IGN(INFRA,
					MT6897_TOP_AXI_PROT_EN_PERISYS0_AUDIO,
					MT6897_TOP_AXI_PROT_EN_PERISYS0_SET,
					MT6897_TOP_AXI_PROT_EN_PERISYS0_CLR,
					MT6897_TOP_AXI_PROT_EN_PERISYS0_STA),
		},
		.caps = MTK_SCPD_KEEP_DEFAULT_OFF,
	},
	[MT6897_POWER_DOMAIN_PEXTP_MAC0] = {
		.name = "pextp-mac0",
		.sta_mask = MT6897_PWR_ACK,
		.sta2nd_mask = MT6897_PWR_ACK_2ND,
		.ctl_offs = 0xe18,
		.pwr_sta_offs = 0xe18,
		.pwr_sta2nd_offs = 0xe18,
		.sram_pdn_bits = BIT(8),
		.sram_pdn_ack_bits = BIT(12),
		.bp_cfg = {
			BUS_PROT_WR_IGN(VLP, BIT(10), MT6897_VLP_AXI_PROT_EN1_SET,
					MT6897_VLP_AXI_PROT_EN1_CLR, MT6897_VLP_AXI_PROT_EN1_STA),
		},
	},
	[MT6897_POWER_DOMAIN_PEXTP_PHY0] = {
		.name = "pextp-phy0",
		.sta_mask = MT6897_PWR_ACK,
		.sta2nd_mask = MT6897_PWR_ACK_2ND,
		.ctl_offs = 0xe20,
		.pwr_sta_offs = 0xe20,
		.pwr_sta2nd_offs = 0xe20,
		.bp_cfg = {
			BUS_PROT_WR_IGN(VLP, BIT(12), MT6897_VLP_AXI_PROT_EN1_SET,
					MT6897_VLP_AXI_PROT_EN1_CLR, MT6897_VLP_AXI_PROT_EN1_STA),
		},
	},
	[MT6897_POWER_DOMAIN_CONN] = {
		.name = "conn",
		.sta_mask = MT6897_PWR_ACK,
		.sta2nd_mask = MT6897_PWR_ACK_2ND,
		.ctl_offs = 0xe04,
		.pwr_sta_offs = 0xe04,
		.pwr_sta2nd_offs = 0xe04,
		.bp_cfg = {
			BUS_PROT_WR_IGN(INFRA, MT6897_TOP_AXI_PROT_EN_CONN,
					MT6897_TOP_AXI_PROT_EN_SET,
					MT6897_TOP_AXI_PROT_EN_CLR,
					MT6897_TOP_AXI_PROT_EN_STA),
			BUS_PROT_WR_IGN(INFRA, MT6897_TOP_AXI_PROT_EN_CONNSYS_CONN,
					MT6897_TOP_AXI_PROT_EN_CONNSYS_SET,
					MT6897_TOP_AXI_PROT_EN_CONNSYS_CLR,
					MT6897_TOP_AXI_PROT_EN_CONNSYS_STA),
			BUS_PROT_WR_IGN(INFRA, MT6897_TOP_AXI_PROT_EN_CONN_2ND,
					MT6897_TOP_AXI_PROT_EN_SET,
					MT6897_TOP_AXI_PROT_EN_CLR,
					MT6897_TOP_AXI_PROT_EN_STA),
			BUS_PROT_WR_IGN(INFRA, MT6897_TOP_AXI_PROT_EN_CONNSYS_CONN_2ND,
					MT6897_TOP_AXI_PROT_EN_CONNSYS_SET,
					MT6897_TOP_AXI_PROT_EN_CONNSYS_CLR,
					MT6897_TOP_AXI_PROT_EN_CONNSYS_STA),
		},
		.caps = MTK_SCPD_KEEP_DEFAULT_OFF | MTK_SCPD_ACTIVE_WAKEUP,
	},
	[MT6897_POWER_DOMAIN_MM_PROC_DORMANT] = {
		.name = "mm-proc-dormant",
		.sta_mask = MT6897_PWR_ACK,
		.sta2nd_mask = MT6897_PWR_ACK_2ND,
		.ctl_offs = 0xeb0,
		.pwr_sta_offs = 0xeb0,
		.pwr_sta2nd_offs = 0xeb0,
		/* Note: This is not managing powerdown (pdn), but sleep instead (slp) */
		.sram_pdn_bits = BIT(9),
		.sram_pdn_ack_bits = BIT(13),
		.bp_cfg = {
			BUS_PROT_WR_IGN(VLP,
					MT6897_VLP_AXI_PROT_EN_MM_PROC,
					MT6897_VLP_AXI_PROT_EN_SET,
					MT6897_VLP_AXI_PROT_EN_CLR,
					MT6897_VLP_AXI_PROT_EN_STA),
			BUS_PROT_WR_IGN(INFRA,
					MT6897_TOP_AXI_PROT_EN_MMSYS2_MM_PROC,
					MT6897_TOP_AXI_PROT_EN_MMSYS2_SET,
					MT6897_TOP_AXI_PROT_EN_MMSYS2_CLR,
					MT6897_TOP_AXI_PROT_EN_MMSYS2_STA),
			BUS_PROT_WR_IGN(VLP,
					MT6897_VLP_AXI_PROT_EN_MM_PROC_2ND,
					MT6897_VLP_AXI_PROT_EN_SET,
					MT6897_VLP_AXI_PROT_EN_CLR,
					MT6897_VLP_AXI_PROT_EN_STA),
			BUS_PROT_WR_IGN(INFRA,
					MT6897_TOP_AXI_PROT_EN_MMSYS2_MM_PROC_2ND,
					MT6897_TOP_AXI_PROT_EN_MMSYS2_SET,
					MT6897_TOP_AXI_PROT_EN_MMSYS2_CLR,
					MT6897_TOP_AXI_PROT_EN_MMSYS2_STA),
		},
		.caps = MTK_SCPD_SRAM_ISO | MTK_SCPD_SRAM_PDN_INVERTED |
			MTK_SCPD_KEEP_DEFAULT_OFF,
	},
};

static const struct scpsys_hwv_domain_data scpsys_hwv_domain_data_mt6897[] = {
	[MT6897_POWER_DOMAIN_MM_INFRA] = {
		.name = "mm-infra",
		.set = 0x0198,
		.clr = 0x019c,
		.done = 0x141c,
		.en = 0x1410,
		.set_sta = 0x146c,
		.clr_sta = 0x1470,
		.setclr_bit = 0,
		.caps = MTK_SCPD_ALWAYS_ON,
	},
	[MT6897_POWER_DOMAIN_VDE0] = {
		.name = "vde0",
		.set = 0x0198,
		.clr = 0x019c,
		.done = 0x141c,
		.en = 0x1410,
		.set_sta = 0x146c,
		.clr_sta = 0x1470,
		.setclr_bit = 1,
		.caps = MTK_SCPD_KEEP_DEFAULT_OFF,
	},
	[MT6897_POWER_DOMAIN_VDE1] = {
		.name = "vde1",
		.set = 0x0198,
		.clr = 0x019c,
		.done = 0x141c,
		.en = 0x1410,
		.set_sta = 0x146c,
		.clr_sta = 0x1470,
		.setclr_bit = 2,
		.caps = MTK_SCPD_KEEP_DEFAULT_OFF,
	},
};

static const struct scpsys_soc_data mt6897_scpsys_data = {
	.domains_data = scpsys_domain_data_mt6897,
	.num_domains = ARRAY_SIZE(scpsys_domain_data_mt6897),
	.bus_prot_blocks = scpsys_bus_prot_blocks_mt6897,
	.num_bus_prot_blocks = ARRAY_SIZE(scpsys_bus_prot_blocks_mt6897),
	.num_optional_bus_prot_blocks = 1,
	.hwv_domains_data = scpsys_hwv_domain_data_mt6897,
	.num_hwv_domains = ARRAY_SIZE(scpsys_hwv_domain_data_mt6897),
	.type = SCPSYS_MTCMOS_TYPE_MIXED,
};

#endif /* __PMDOMAIN_MEDIATEK_MT6897_PM_DOMAINS_H */
