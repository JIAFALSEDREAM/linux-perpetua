// SPDX-License-Identifier: GPL-2.0-only
/*
 * MediaTek MT6375 SubPMIC core driver
 *
 * The chip answers on one I2C address per block. As on MT6370, a register
 * address carries the bank in its upper byte and the offset in its lower byte,
 * with the TCPC in bank 0 and the PMU (the address of the device node) in bank 1.
 * The PMU interrupt controller is initialized when the TCPC is enabled.
 *
 * Copyright (c) 2026 buntOS contributors
 */

#include <linux/bitfield.h>
#include <linux/bits.h>
#include <linux/i2c.h>
#include <linux/interrupt.h>
#include <linux/ioport.h>
#include <linux/mfd/core.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regmap.h>
#include <linux/string.h>
#include <linux/unaligned.h>

#define MT6375_TCPC_ADDR		0x4e
#define MT6375_REG_TCPC_LAST	0x0ff
#define MT6375_REG_DEV_INFO	0x100
#define MT6375_VENID_MASK	GENMASK(7, 4)
#define MT6375_REV_MASK		GENMASK(3, 0)
#define MT6375_VENID		0x7

#define MT6375_REG_PMU_FIRST	0x100
#define MT6375_REG_PMU_LAST	0x1ff
#define MT6375_REG_OFFSET_SIZE	2

#define MT6375_REG_CHG_TOP1	0x120
#define MT6375_REG_CHG_AICR	0x122
#define MT6375_REG_CHG_VCHG	0x125
#define MT6375_REG_CHG_ICHG	0x126
#define MT6375_BATFET_DIS	BIT(6)
#define MT6375_AICR_MASK	GENMASK(6, 0)
#define MT6375_CV_MASK		GENMASK(6, 0)
#define MT6375_ICHG_MASK	GENMASK(5, 0)

#define MT6375_REG_CHG_IRQ0	0x1d0
#define MT6375_REG_CHG_MSK0	0x1f0
#define MT6375_NUM_IRQ_REGS	16
#define MT6375_IRQ_PWR_RDY	0
#define MT6375_IRQ_DETACH	1
#define MT6375_IRQ_VBUS_OV	8
#define MT6375_IRQ_CHG_TOUT	11
#define MT6375_IRQ_PD_EVT	120

enum {
	MT6375_BANK_TCPC,
	MT6375_BANK_PMU,
	MT6375_NUM_BANKS,
};

struct mt6375_data {
	struct i2c_client *bank[MT6375_NUM_BANKS];
};

/*
 * Limit charging through the buck to the lowest stock maintenance CV
 * (4.34 V) and the stock 3 A input and charge current limits.
 */
static bool mt6375_valid_write(unsigned int reg, u8 val)
{
	switch (reg) {
	case MT6375_REG_CHG_TOP1:
		return !(val & MT6375_BATFET_DIS);
	case MT6375_REG_CHG_AICR:
		return FIELD_GET(MT6375_AICR_MASK, val) <= 118;
	case MT6375_REG_CHG_VCHG:
		return FIELD_GET(MT6375_CV_MASK, val) <= 44;
	case MT6375_REG_CHG_ICHG:
		return FIELD_GET(MT6375_ICHG_MASK, val) <= 60;
	default:
		return true;
	}
}

static int mt6375_regmap_read(void *context, const void *reg_buf,
			      size_t reg_size, void *val_buf, size_t val_size)
{
	struct mt6375_data *data = context;
	const u8 *reg = reg_buf;
	int ret;

	if (reg[0] >= MT6375_NUM_BANKS || !data->bank[reg[0]])
		return -ENODEV;

	ret = i2c_smbus_read_i2c_block_data(data->bank[reg[0]], reg[1],
					    val_size, val_buf);
	if (ret < 0)
		return ret;

	return ret == val_size ? 0 : -EIO;
}

static int mt6375_regmap_write(void *context, const void *data, size_t count)
{
	struct mt6375_data *mt6375 = context;
	const u8 *buf = data;
	unsigned int reg = get_unaligned_be16(buf);
	size_t i;

	if (buf[0] >= MT6375_NUM_BANKS || !mt6375->bank[buf[0]])
		return -ENODEV;

	for (i = MT6375_REG_OFFSET_SIZE; i < count; i++, reg++) {
		if (!mt6375_valid_write(reg, buf[i])) {
			dev_err_ratelimited(&mt6375->bank[MT6375_BANK_PMU]->dev,
					    "Refused 0x%02x for register 0x%03x\n",
					    buf[i], reg);
			return -EPERM;
		}
	}

	return i2c_smbus_write_i2c_block_data(mt6375->bank[buf[0]], buf[1],
					      count - MT6375_REG_OFFSET_SIZE,
					      buf + MT6375_REG_OFFSET_SIZE);
}

static const struct regmap_bus mt6375_regmap_bus = {
	.read		= mt6375_regmap_read,
	.write		= mt6375_regmap_write,
	.max_raw_read	= I2C_SMBUS_BLOCK_MAX,
	.max_raw_write	= I2C_SMBUS_BLOCK_MAX,
};

static const struct regmap_range mt6375_rd_ranges[] = {
	regmap_reg_range(0, MT6375_REG_TCPC_LAST),
	regmap_reg_range(MT6375_REG_PMU_FIRST, MT6375_REG_PMU_LAST),
};

static const struct regmap_access_table mt6375_rd_table = {
	.yes_ranges	= mt6375_rd_ranges,
	.n_yes_ranges	= ARRAY_SIZE(mt6375_rd_ranges),
};

/*
 * Only TCPC, interrupt, charging and OTG boost registers may be written.
 */
static const struct regmap_range mt6375_wr_ranges[] = {
	regmap_reg_range(0x010, 0x014),		/* ALERT to POWER_STATUS_MASK */
	regmap_reg_range(0x019, 0x01a),		/* TCPC_CTRL, ROLE_CTRL */
	regmap_reg_range(0x01c, 0x01c),		/* POWER_CTRL */
	regmap_reg_range(0x01f, 0x020),		/* FAULT_STATUS, as 16 bits */
	regmap_reg_range(0x023, 0x023),		/* COMMAND */
	regmap_reg_range(0x02e, 0x02f),		/* MSG_HDR_INFO, RX_DETECT */
	regmap_reg_range(0x050, 0x06f),		/* TRANSMIT and its buffer */
	regmap_reg_range(0x080, 0x082),		/* PHYCTRL1 to PHYCTRL3 */
	regmap_reg_range(0x086, 0x086),		/* PHYCTRL7 */
	regmap_reg_range(0x08b, 0x08c),		/* VCONCTRL2, VCONCTRL3 */
	regmap_reg_range(0x08f, 0x09e),		/* SYSCTRL1/2, MTMASK and MTINT */
	regmap_reg_range(0x0ac, 0x0ac),		/* PHYCTRL9 */
	regmap_reg_range(0x0b0, 0x0b4),		/* SYSCTRL3, TCPCCTRL1 to 3 */
	regmap_reg_range(0x0bb, 0x0bb),		/* LPWRCTRL3 */
	regmap_reg_range(0x0be, 0x0bf),		/* WATCHDOGCTRL, I2CTORSTCTRL */
	regmap_reg_range(0x0c8, 0x0c8),		/* HILOCTRL9 */
	regmap_reg_range(0x0ca, 0x0ca),		/* SHIELDCTRL1 */
	regmap_reg_range(0x0cf, 0x0cf),		/* FODCTRL */
	regmap_reg_range(0x107, 0x107),		/* TM_PAS_CODE1 */
	regmap_reg_range(0x120, 0x122),		/* CHG_TOP1 through CHG_AICR */
	regmap_reg_range(0x125, 0x12a),		/* CHG_VCHG through CHG_WDT */
	regmap_reg_range(0x130, 0x132),		/* OTG_LBP, OTG_V, OTG_C */
	regmap_reg_range(0x135, 0x135),		/* CHG_DUMY0 */
	regmap_reg_range(0x140, 0x140),		/* CHG_HD_BUCK5 */
	regmap_reg_range(MT6375_REG_CHG_IRQ0,
			 MT6375_REG_CHG_IRQ0 + MT6375_NUM_IRQ_REGS - 1),
	regmap_reg_range(MT6375_REG_CHG_MSK0,
			 MT6375_REG_CHG_MSK0 + MT6375_NUM_IRQ_REGS - 1),
};

static const struct regmap_access_table mt6375_wr_table = {
	.yes_ranges	= mt6375_wr_ranges,
	.n_yes_ranges	= ARRAY_SIZE(mt6375_wr_ranges),
};

static const struct regmap_config mt6375_regmap_config = {
	.reg_bits		= 16,
	.val_bits		= 8,
	.reg_format_endian	= REGMAP_ENDIAN_BIG,
	.max_register		= MT6375_REG_PMU_LAST,
	.rd_table		= &mt6375_rd_table,
	.wr_table		= &mt6375_wr_table,
};

static const struct mfd_cell mt6375_devices[] = {
	MFD_CELL_OF("mt6375-charger", NULL, NULL, 0, 0, "mediatek,mt6375-charger"),
};

static const struct regmap_irq mt6375_irqs[] = {
	REGMAP_IRQ_REG_LINE(MT6375_IRQ_PWR_RDY, 8),
	REGMAP_IRQ_REG_LINE(MT6375_IRQ_DETACH, 8),
	REGMAP_IRQ_REG_LINE(MT6375_IRQ_VBUS_OV, 8),
	REGMAP_IRQ_REG_LINE(MT6375_IRQ_CHG_TOUT, 8),
	REGMAP_IRQ_REG_LINE(MT6375_IRQ_PD_EVT, 8),
};

static const struct regmap_irq_chip mt6375_irq_chip = {
	.name		= "mt6375-irqs",
	.status_base	= MT6375_REG_CHG_IRQ0,
	.ack_base	= MT6375_REG_CHG_IRQ0,
	.mask_base	= MT6375_REG_CHG_MSK0,
	.num_regs	= MT6375_NUM_IRQ_REGS,
	.irqs		= mt6375_irqs,
	.num_irqs	= ARRAY_SIZE(mt6375_irqs),
};

static const struct resource mt6375_tcpc_irqs[] = {
	DEFINE_RES_IRQ_NAMED(MT6375_IRQ_PD_EVT, "pd_evt"),
};

static const struct resource mt6375_charger_irqs[] = {
	DEFINE_RES_IRQ_NAMED(MT6375_IRQ_PWR_RDY, "pwr_rdy"),
	DEFINE_RES_IRQ_NAMED(MT6375_IRQ_DETACH, "detach"),
	DEFINE_RES_IRQ_NAMED(MT6375_IRQ_VBUS_OV, "vbus_ov"),
	DEFINE_RES_IRQ_NAMED(MT6375_IRQ_CHG_TOUT, "chg_tout"),
};

static const struct mfd_cell mt6375_irq_devices[] = {
	MFD_CELL_OF("mt6375-charger", mt6375_charger_irqs, NULL, 0, 0,
		    "mediatek,mt6375-charger"),
	MFD_CELL_OF("mt6375-tcpc", mt6375_tcpc_irqs, NULL, 0, 0,
		    "mediatek,mt6375-tcpc"),
};

static int mt6375_add_tcpc(struct i2c_client *i2c, struct mt6375_data *data,
			  struct regmap *regmap)
{
	struct regmap_irq_chip_data *irq_data;
	struct device *dev = &i2c->dev;
	struct i2c_client *tcpc;
	u8 all[MT6375_NUM_IRQ_REGS];
	int ret;

	if (i2c->irq <= 0)
		return dev_err_probe(dev, -EINVAL, "Missing TCPC interrupt\n");

	tcpc = devm_i2c_new_dummy_device(dev, i2c->adapter, MT6375_TCPC_ADDR);
	if (IS_ERR(tcpc))
		return dev_err_probe(dev, PTR_ERR(tcpc),
				     "Failed to reserve the TCPC address\n");
	data->bank[MT6375_BANK_TCPC] = tcpc;

	/*
	 * Mask and acknowledge all pending interrupts before enabling PD_EVT.
	 * An interrupt left enabled by the bootloader could hold the line low.
	 */
	memset(all, 0xff, sizeof(all));
	ret = regmap_bulk_write(regmap, MT6375_REG_CHG_MSK0, all, sizeof(all));
	if (ret)
		return dev_err_probe(dev, ret, "Failed to mask the interrupts\n");
	ret = regmap_bulk_write(regmap, MT6375_REG_CHG_IRQ0, all, sizeof(all));
	if (ret)
		return dev_err_probe(dev, ret, "Failed to acknowledge the interrupts\n");

	ret = devm_regmap_add_irq_chip(dev, regmap, i2c->irq, IRQF_ONESHOT, 0,
				       &mt6375_irq_chip, &irq_data);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to register IRQ chip\n");

	return devm_mfd_add_devices(dev, PLATFORM_DEVID_AUTO,
				    mt6375_irq_devices,
				    ARRAY_SIZE(mt6375_irq_devices), NULL, 0,
				    regmap_irq_get_domain(irq_data));
}

static int mt6375_probe(struct i2c_client *i2c)
{
	struct device *dev = &i2c->dev;
	struct device_node *tcpc __free(device_node) =
		of_get_compatible_child(dev->of_node, "mediatek,mt6375-tcpc");
	struct mt6375_data *data;
	struct regmap *regmap;
	unsigned int devinfo;
	int ret;

	data = devm_kzalloc(dev, sizeof(*data), GFP_KERNEL);
	if (!data)
		return -ENOMEM;

	data->bank[MT6375_BANK_PMU] = i2c;
	regmap = devm_regmap_init(dev, &mt6375_regmap_bus, data,
				  &mt6375_regmap_config);
	if (IS_ERR(regmap))
		return dev_err_probe(dev, PTR_ERR(regmap),
				     "Failed to init regmap\n");

	ret = regmap_read(regmap, MT6375_REG_DEV_INFO, &devinfo);
	if (ret)
		return dev_err_probe(dev, ret,
				     "Failed to read the device information\n");

	if (FIELD_GET(MT6375_VENID_MASK, devinfo) != MT6375_VENID)
		return dev_err_probe(dev, -ENODEV,
				     "Unknown device information 0x%02x\n",
				     devinfo);

	dev_info(dev, "MT6375 revision %lu\n",
		 FIELD_GET(MT6375_REV_MASK, devinfo));

	if (of_device_is_available(tcpc))
		return mt6375_add_tcpc(i2c, data, regmap);

	return devm_mfd_add_devices(dev, PLATFORM_DEVID_AUTO, mt6375_devices,
				    ARRAY_SIZE(mt6375_devices), NULL, 0, NULL);
}

static const struct of_device_id mt6375_of_match[] = {
	{ .compatible = "mediatek,mt6375" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, mt6375_of_match);

static struct i2c_driver mt6375_driver = {
	.driver = {
		.name = "mt6375",
		.of_match_table = mt6375_of_match,
	},
	.probe = mt6375_probe,
};
module_i2c_driver(mt6375_driver);

MODULE_DESCRIPTION("MediaTek MT6375 SubPMIC core driver");
MODULE_LICENSE("GPL");
