// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nuvolta NU2115 and Unisemi UPM6720 charge pumps: the VBUS input switch
 *
 * These chips drive the back-to-back FETs between the USB connector and the rest
 * of the VBUS rail. The FETs close by themselves when a source on the connector
 * brings up VAC1. To source VBUS from the charger's boost they have to be closed
 * by hand first. The UPM6720 also supports direct charging under a main
 * charger policy and verifies input protection before USB PD starts.
 *
 * Copyright (c) 2026 buntOS contributors
 */

#include <linux/bitfield.h>
#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/pm.h>
#include <linux/power_supply.h>
#include <linux/property.h>
#include <linux/regmap.h>
#include <linux/regulator/driver.h>
#include <linux/unaligned.h>
#include <linux/workqueue.h>

#include "pps-port.h"

#define NU2115_REG_CONTROL		0x0d
#define NU2115_WDT_DIS			BIT(2)
#define NU2115_REG_VAC_PRESENT		0x2f
#define NU2115_VAC1_PRESENT		BIT(7)
#define NU2115_OTG_EN			BIT(1)
#define NU2115_REG_ACDRV_CTRL		0x30
#define NU2115_ACDRV1_STAT		BIT(7)
#define NU2115_REG_DEV_INFO		0x31
#define NU2115_DEV_ID_MASK		GENMASK(7, 4)
#define NU2115_DEV_ID			0x90

#define UPM6720_REG_VBATOVP		0x00
#define UPM6720_REG_VBATOVP_ALM		0x01
#define UPM6720_REG_IBATOCP		0x02
#define UPM6720_REG_IBATOCP_ALM		0x03
#define UPM6720_IBAT_DIS		BIT(7)
#define UPM6720_REG_CTRL1		0x05
#define UPM6720_IBUSUCP_DIS		BIT(7)
#define UPM6720_CHG_CONFIG		BIT(3)
#define UPM6720_REG_VBUSOVP		0x06
#define UPM6720_BUS_PD_EN		BIT(7)
#define UPM6720_REG_VBUSOVP_ALM		0x07
#define UPM6720_REG_IBUSOCP		0x08
#define UPM6720_REG_IBUSOCP_ALM		0x09
#define UPM6720_IBUSOCP_ALM_DIS		BIT(7)
#define UPM6720_REG_TEMP_CTRL		0x0a
#define UPM6720_UNUSED_NTC_DIS		(BIT(3) | BIT(2))
#define UPM6720_REG_VAC_CTRL		0x0e
#define UPM6720_VAC1_PD_EN		BIT(1)
#define UPM6720_REG_CTRL2		0x0f
#define UPM6720_OTG_EN			BIT(5)
#define UPM6720_CHG_EN			BIT(4)
#define UPM6720_DIS_ACDRV_BOTH		BIT(2)
#define UPM6720_ACDRV1_STAT		BIT(1)
#define UPM6720_REG_CTRL3		0x10
#define UPM6720_WDT_TIMER		GENMASK(4, 3)
#define UPM6720_WDT_5S			2
#define UPM6720_WDT_DIS			BIT(2)
#define UPM6720_REG_CTRL4		0x11
#define UPM6720_IBAT_RSENSE_5MOHM	BIT(7)
#define UPM6720_UCP_DEGLITCH		GENMASK(3, 2)
#define UPM6720_REG_STAT1		0x13
#define UPM6720_STAT1_OVP		(BIT(5) | BIT(1) | BIT(0))
#define UPM6720_REG_STAT3		0x15
#define UPM6720_VAC_OVP			(BIT(7) | BIT(6))
#define UPM6720_VOUT_PRESENT		BIT(5)
#define UPM6720_VAC1_PRESENT		BIT(4)
#define UPM6720_REG_STAT5		0x17
#define UPM6720_CP_SWITCHING		BIT(6)
#define UPM6720_VBUS_ERR_HI		BIT(4)
#define UPM6720_REG_FLAG4		0x1b
#define UPM6720_REG_PART_INFO		0x22
#define UPM6720_DEV_ID_MASK		GENMASK(3, 0)
#define UPM6720_DEV_ID			0x00
#define UPM6720_REG_ADC_CTRL		0x23
#define UPM6720_ADC_EN			BIT(7)
#define UPM6720_REG_IBUS_ADC		0x25
#define UPM6720_REG_VBUS_ADC		0x27
#define UPM6720_REG_VOUT_ADC		0x2d
#define UPM6720_REG_VBAT_ADC		0x2f
#define UPM6720_REG_TDIE_ADC		0x37

#define UPM6720_VAC_OVP_12V		0x48
#define UPM6720_VBUS_OVP_11V		0x50
#define UPM6720_VBUS_OVP_ALM_10500MV	0x46

#define UPM6720_PORT_FIXED		1
#define UPM6720_PORT_PPS		2
#define UPM6720_DC_POLL_MS		1000
#define UPM6720_DC_KEEPALIVE_MS		4000
#define UPM6720_DC_START_MA		1000
#define UPM6720_DC_MAX_MA		3000
#define UPM6720_DC_MAX_MV		10400
#define UPM6720_DC_MIN_CAP_MV		9000
#define UPM6720_IBUSOCP_MIN_MA		1075
#define UPM6720_IBUSOCP_STEP_MA		250

enum upm6720_dc_state {
	UPM6720_DC_OFF,
	UPM6720_DC_START,
	UPM6720_DC_CURRENT,
	UPM6720_DC_VOLTAGE,
	UPM6720_DC_ENABLE,
	UPM6720_DC_RUN,
	UPM6720_DC_STOPPING,
};

struct upm6720_sample {
	int ibus_ma, vbus_mv, vout_mv, vbat_mv, tdie_c;
	int gauge_mv, gauge_ma, gauge_temp;
	unsigned int control, stat1, stat3, stat5;
};

struct nu2115_reg_op {
	u8 reg;
	u8 mask;
	u8 val;
};

struct nu2115_info {
	u8 id_reg;
	u8 id_mask;
	u8 id;
	u8 vac1_reg;
	u8 vac1_present;
	u8 otg_reg;
	u8 otg_mask;
	const struct nu2115_reg_op *on;
	unsigned int n_on;
	const struct nu2115_reg_op *off;
	unsigned int n_off;
	const struct regmap_config *regmap_config;
	const struct regulator_desc *rdesc;
};

struct nu2115 {
	struct device *dev;
	struct regmap *regmap;
	struct regulator_dev *rdev;
	const struct nu2115_info *info;

	struct power_supply *input;
	struct delayed_work dc_work;
	struct mutex dc_lock;		/* Direct-charge state and register sequences */
	struct mutex switch_lock;	/* Input FET and discharge register sequences */
	enum upm6720_dc_state dc_state;
	struct upm6720_sample sample;
	unsigned long last_request;
	int health, iset_ma, vset_mv, min_mv, max_mv, max_ma, ocp_ma;
	unsigned int idle_ticks, busy_ticks;
	bool dc_enabled;
};

/* Goes through all of them whatever fails, to leave the FETs open if it can */
static int nu2115_switch_open(struct nu2115 *chip)
{
	const struct nu2115_info *info = chip->info;
	unsigned int i;
	int ret, err = 0;

	for (i = 0; i < info->n_off; i++) {
		ret = regmap_update_bits(chip->regmap, info->off[i].reg,
					 info->off[i].mask, info->off[i].val);
		if (ret && !err)
			err = ret;
	}

	return err;
}

/* Called with the switch lock held when it shares the direct-charge path. */
static int nu2115_switch_off(struct nu2115 *chip)
{
	int ret, bus, vac;

	ret = nu2115_switch_open(chip);
	if (ret)
		ret = nu2115_switch_open(chip);
	if (!chip->dc_enabled)
		return ret;

	/* Let the USB rails discharge, then restore the sink configuration. */
	msleep(30);
	bus = regmap_clear_bits(chip->regmap, UPM6720_REG_VBUSOVP, UPM6720_BUS_PD_EN);
	vac = regmap_clear_bits(chip->regmap, UPM6720_REG_VAC_CTRL, UPM6720_VAC1_PD_EN);
	if (bus || vac)
		dev_err(chip->dev, "Failed to restore the USB pull-downs: %d/%d\n", bus, vac);

	return ret;
}

static int nu2115_switch_close(struct nu2115 *chip)
{
	const struct nu2115_info *info = chip->info;
	unsigned int stat, i;
	int ret;

	/*
	 * With a source on the connector these FETs are already closed and
	 * carrying its current. Switching the chip to OTG mode now could open
	 * them and drop the USB session.
	 */
	ret = regmap_read(chip->regmap, info->vac1_reg, &stat);
	if (ret)
		return ret;
	if (stat & info->vac1_present) {
		dev_err(chip->dev, "VAC1 is present, not closing the switch\n");
		return -EBUSY;
	}

	for (i = 0; i < info->n_on; i++) {
		ret = regmap_update_bits(chip->regmap, info->on[i].reg,
					 info->on[i].mask, info->on[i].val);
		if (ret) {
			nu2115_switch_off(chip);
			return ret;
		}
	}

	return 0;
}

static int nu2115_switch_enable(struct regulator_dev *rdev)
{
	struct nu2115 *chip = rdev_get_drvdata(rdev);
	unsigned int control;
	int ret;

	if (!chip->dc_enabled)
		return nu2115_switch_close(chip);

	/* The PPS worker can be waiting for the TCPM worker which calls us. */
	if (!mutex_trylock(&chip->dc_lock))
		return -EBUSY;

	mutex_lock(&chip->switch_lock);
	ret = regmap_read(chip->regmap, UPM6720_REG_CTRL2, &control);
	if (!ret) {
		if (chip->dc_state != UPM6720_DC_OFF ||
		    control & (UPM6720_CHG_EN | UPM6720_OTG_EN))
			ret = -EBUSY;
		else
			ret = nu2115_switch_close(chip);
	}
	mutex_unlock(&chip->switch_lock);
	mutex_unlock(&chip->dc_lock);

	return ret;
}

static int nu2115_switch_disable(struct regulator_dev *rdev)
{
	struct nu2115 *chip = rdev_get_drvdata(rdev);

	guard(mutex)(&chip->switch_lock);
	return nu2115_switch_off(chip);
}

static int nu2115_switch_is_enabled(struct regulator_dev *rdev)
{
	struct nu2115 *chip = rdev_get_drvdata(rdev);
	const struct nu2115_info *info = chip->info;

	/* Automatic FET closure in sink mode is not an OTG enable. */
	return regmap_test_bits(chip->regmap, info->otg_reg, info->otg_mask);
}

static const struct regulator_ops nu2115_switch_ops = {
	.enable = nu2115_switch_enable,
	.disable = nu2115_switch_disable,
	.is_enabled = nu2115_switch_is_enabled,
};

static const struct regulator_desc nu2115_switch_desc = {
	.name = "nu2115-usb-otg-switch",
	.of_match = "usb-otg-switch-regulator",
	.ops = &nu2115_switch_ops,
	.owner = THIS_MODULE,
	.type = REGULATOR_VOLTAGE,
};

static const struct regulator_desc upm6720_switch_desc = {
	.name = "upm6720-usb-otg-switch",
	.of_match = "usb-otg-switch-regulator",
	.ops = &nu2115_switch_ops,
	.owner = THIS_MODULE,
	.type = REGULATOR_VOLTAGE,
};

/* ACDRV1_STAT is set last and cleared first, so it tells whether all this is done */
static const struct nu2115_reg_op nu2115_on[] = {
	{ NU2115_REG_CONTROL, NU2115_WDT_DIS, NU2115_WDT_DIS },
	{ NU2115_REG_VAC_PRESENT, NU2115_OTG_EN, NU2115_OTG_EN },
	{ NU2115_REG_ACDRV_CTRL, NU2115_ACDRV1_STAT, NU2115_ACDRV1_STAT },
};

static const struct nu2115_reg_op nu2115_off[] = {
	{ NU2115_REG_ACDRV_CTRL, NU2115_ACDRV1_STAT, 0 },
	{ NU2115_REG_VAC_PRESENT, NU2115_OTG_EN, 0 },
};

static const struct nu2115_reg_op upm6720_on[] = {
	{ UPM6720_REG_CTRL3, UPM6720_WDT_DIS, UPM6720_WDT_DIS },
	{ UPM6720_REG_CTRL2, UPM6720_OTG_EN, UPM6720_OTG_EN },
	{ UPM6720_REG_CTRL2, UPM6720_DIS_ACDRV_BOTH, 0 },
	{ UPM6720_REG_CTRL2, UPM6720_ACDRV1_STAT, UPM6720_ACDRV1_STAT },
};

/*
 * The pull-downs discharge both sides of the FET. With managed charging they
 * are cleared again before the port returns to sink operation.
 */
static const struct nu2115_reg_op upm6720_off[] = {
	{ UPM6720_REG_VBUSOVP, UPM6720_BUS_PD_EN, UPM6720_BUS_PD_EN },
	{ UPM6720_REG_VAC_CTRL, UPM6720_VAC1_PD_EN, UPM6720_VAC1_PD_EN },
	{ UPM6720_REG_CTRL2, UPM6720_ACDRV1_STAT, 0 },
	{ UPM6720_REG_CTRL2, UPM6720_OTG_EN, 0 },
};

/* Everything else on these chips stays out of reach */
static const struct regmap_range nu2115_wr_ranges[] = {
	regmap_reg_range(NU2115_REG_CONTROL, NU2115_REG_CONTROL),
	regmap_reg_range(NU2115_REG_VAC_PRESENT, NU2115_REG_ACDRV_CTRL),
};

static const struct regmap_access_table nu2115_wr_table = {
	.yes_ranges = nu2115_wr_ranges,
	.n_yes_ranges = ARRAY_SIZE(nu2115_wr_ranges),
};

static const struct regmap_config nu2115_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = NU2115_REG_DEV_INFO,
	.wr_table = &nu2115_wr_table,
};

static const struct regmap_range upm6720_wr_ranges[] = {
	regmap_reg_range(UPM6720_REG_VBATOVP, UPM6720_REG_IBATOCP_ALM),
	regmap_reg_range(UPM6720_REG_CTRL1, UPM6720_REG_TEMP_CTRL),
	regmap_reg_range(UPM6720_REG_VAC_CTRL, UPM6720_REG_CTRL4),
	regmap_reg_range(UPM6720_REG_ADC_CTRL, UPM6720_REG_ADC_CTRL),
};

static const struct regmap_access_table upm6720_wr_table = {
	.yes_ranges = upm6720_wr_ranges,
	.n_yes_ranges = ARRAY_SIZE(upm6720_wr_ranges),
};

static const struct regmap_config upm6720_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = UPM6720_REG_TDIE_ADC + 1,
	.wr_table = &upm6720_wr_table,
};

static const struct nu2115_info nu2115_info = {
	.id_reg = NU2115_REG_DEV_INFO,
	.id_mask = NU2115_DEV_ID_MASK,
	.id = NU2115_DEV_ID,
	.vac1_reg = NU2115_REG_VAC_PRESENT,
	.vac1_present = NU2115_VAC1_PRESENT,
	.otg_reg = NU2115_REG_VAC_PRESENT,
	.otg_mask = NU2115_OTG_EN,
	.on = nu2115_on,
	.n_on = ARRAY_SIZE(nu2115_on),
	.off = nu2115_off,
	.n_off = ARRAY_SIZE(nu2115_off),
	.regmap_config = &nu2115_regmap_config,
	.rdesc = &nu2115_switch_desc,
};

static const struct nu2115_info upm6720_info = {
	.id_reg = UPM6720_REG_PART_INFO,
	.id_mask = UPM6720_DEV_ID_MASK,
	.id = UPM6720_DEV_ID,
	.vac1_reg = UPM6720_REG_STAT3,
	.vac1_present = UPM6720_VAC1_PRESENT,
	.otg_reg = UPM6720_REG_CTRL2,
	.otg_mask = UPM6720_OTG_EN,
	.on = upm6720_on,
	.n_on = ARRAY_SIZE(upm6720_on),
	.off = upm6720_off,
	.n_off = ARRAY_SIZE(upm6720_off),
	.regmap_config = &upm6720_regmap_config,
	.rdesc = &upm6720_switch_desc,
};

static const struct reg_sequence upm6720_input_limits[] = {
	{ UPM6720_REG_VBUSOVP, UPM6720_VBUS_OVP_11V },
	{ UPM6720_REG_VBUSOVP_ALM, UPM6720_VBUS_OVP_ALM_10500MV },
	{ UPM6720_REG_VAC_CTRL, UPM6720_VAC_OVP_12V },
};

static int upm6720_check_input_limits(struct nu2115 *chip)
{
	unsigned int i, value;
	int ret;

	for (i = 0; i < ARRAY_SIZE(upm6720_input_limits); i++) {
		ret = regmap_read(chip->regmap, upm6720_input_limits[i].reg,
				  &value);
		if (ret)
			return ret;
		if (value != upm6720_input_limits[i].def)
			return -EIO;
	}

	return 0;
}

/*
 * The board has no NTCs on the UPM6720's temperature inputs, and the
 * pump's battery current ADC does not measure the whole battery path.
 * Use the board sensors and keep the chip's thermal shutdown enabled.
 */
static const struct nu2115_reg_op upm6720_dc_limits[] = {
	{ UPM6720_REG_VBATOVP, 0xff, 0x5a },	/* 4.39 V */
	{ UPM6720_REG_VBATOVP_ALM, 0xff, 0x54 },	/* 4.34 V */
	{ UPM6720_REG_IBATOCP, UPM6720_IBAT_DIS, UPM6720_IBAT_DIS },
	{ UPM6720_REG_IBATOCP_ALM, UPM6720_IBAT_DIS, UPM6720_IBAT_DIS },
	{ UPM6720_REG_CTRL1, UPM6720_IBUSUCP_DIS, UPM6720_IBUSUCP_DIS },
	{ UPM6720_REG_IBUSOCP_ALM, UPM6720_IBUSOCP_ALM_DIS, UPM6720_IBUSOCP_ALM_DIS },
	{ UPM6720_REG_TEMP_CTRL, UPM6720_UNUSED_NTC_DIS, UPM6720_UNUSED_NTC_DIS },
	{ UPM6720_REG_CTRL4, UPM6720_IBAT_RSENSE_5MOHM | UPM6720_UCP_DEGLITCH,
	  UPM6720_IBAT_RSENSE_5MOHM | FIELD_PREP_CONST(UPM6720_UCP_DEGLITCH, 1) },
};

static int upm6720_program_dc_limits(struct nu2115 *chip)
{
	unsigned int i, val;
	int ret;

	ret = upm6720_check_input_limits(chip);
	if (ret)
		return ret;

	for (i = 0; i < ARRAY_SIZE(upm6720_dc_limits); i++) {
		const struct nu2115_reg_op *op = &upm6720_dc_limits[i];

		ret = regmap_update_bits(chip->regmap, op->reg, op->mask, op->val);
		if (ret)
			return ret;

		ret = regmap_read(chip->regmap, op->reg, &val);
		if (ret)
			return ret;
		if ((val & op->mask) != op->val)
			return -EIO;
	}

	return 0;
}

static int upm6720_set_ibus_limit(struct nu2115 *chip, int ma)
{
	unsigned int sel, readback;
	int ret;

	sel = DIV_ROUND_UP(ma + 500 - UPM6720_IBUSOCP_MIN_MA,
			   UPM6720_IBUSOCP_STEP_MA);
	ret = regmap_write(chip->regmap, UPM6720_REG_IBUSOCP, sel);
	if (ret)
		return ret;
	ret = regmap_read(chip->regmap, UPM6720_REG_IBUSOCP, &readback);
	if (ret)
		return ret;
	if (readback != sel)
		return -EIO;

	chip->ocp_ma = UPM6720_IBUSOCP_MIN_MA + sel * UPM6720_IBUSOCP_STEP_MA;
	return 0;
}

static int upm6720_chip_off(struct nu2115 *chip)
{
	unsigned int control;
	int ret;

	ret = regmap_clear_bits(chip->regmap, UPM6720_REG_CTRL2, UPM6720_CHG_EN);
	if (ret)
		return ret;
	ret = regmap_read(chip->regmap, UPM6720_REG_CTRL2, &control);
	if (ret)
		return ret;
	if (control & UPM6720_CHG_EN)
		return -EIO;

	/* Leave the watchdog armed until CHG_EN has been read back clear. */
	regmap_set_bits(chip->regmap, UPM6720_REG_CTRL3, UPM6720_WDT_DIS);
	regmap_clear_bits(chip->regmap, UPM6720_REG_ADC_CTRL, UPM6720_ADC_EN);
	return 0;
}

static int upm6720_chip_on(struct nu2115 *chip)
{
	unsigned int control;
	int ret;

	ret = regmap_update_bits(chip->regmap, UPM6720_REG_CTRL3,
				 UPM6720_WDT_TIMER | UPM6720_WDT_DIS,
				 FIELD_PREP(UPM6720_WDT_TIMER, UPM6720_WDT_5S));
	if (ret)
		return ret;
	ret = regmap_read(chip->regmap, UPM6720_REG_CTRL3, &control);
	if (ret)
		return ret;
	if ((control & (UPM6720_WDT_TIMER | UPM6720_WDT_DIS)) !=
	    FIELD_PREP(UPM6720_WDT_TIMER, UPM6720_WDT_5S))
		return -EIO;

	ret = regmap_set_bits(chip->regmap, UPM6720_REG_CTRL1, UPM6720_CHG_CONFIG);
	if (ret)
		return ret;

	usleep_range(1000, 2000);
	return regmap_set_bits(chip->regmap, UPM6720_REG_CTRL2, UPM6720_CHG_EN);
}

static int upm6720_psy_read(struct power_supply *psy,
			    enum power_supply_property prop, int *value)
{
	union power_supply_propval val;
	int ret;

	ret = power_supply_get_property(psy, prop, &val);
	if (!ret)
		*value = val.intval;
	return ret;
}

static int upm6720_read_adc(struct nu2115 *chip, unsigned int reg,
			    int multiplier, int divisor, int *value)
{
	u8 raw[2];
	int ret;

	ret = regmap_bulk_read(chip->regmap, reg, raw, sizeof(raw));
	if (!ret)
		*value = (s16)get_unaligned_be16(raw) * multiplier / divisor;
	return ret;
}

static int upm6720_sample(struct nu2115 *chip)
{
	struct upm6720_sample s;
	struct power_supply *gauge;
	int ret;

	gauge = power_supply_get_by_reference(dev_fwnode(chip->dev),
					      "unisemi,fuel-gauge");
	if (IS_ERR_OR_NULL(gauge))
		return -ENODEV;

	/* ADC scaling follows the corrections in the stock driver. */
	ret = upm6720_read_adc(chip, UPM6720_REG_IBUS_ADC, 9972, 10000, &s.ibus_ma) ?:
	      upm6720_read_adc(chip, UPM6720_REG_VBUS_ADC, 1002, 1000, &s.vbus_mv) ?:
	      upm6720_read_adc(chip, UPM6720_REG_VOUT_ADC, 1003, 1000, &s.vout_mv) ?:
	      upm6720_read_adc(chip, UPM6720_REG_VBAT_ADC, 1017, 1000, &s.vbat_mv) ?:
	      upm6720_read_adc(chip, UPM6720_REG_TDIE_ADC, 5079, 10000, &s.tdie_c) ?:
	      regmap_read(chip->regmap, UPM6720_REG_CTRL2, &s.control) ?:
	      regmap_read(chip->regmap, UPM6720_REG_STAT1, &s.stat1) ?:
	      regmap_read(chip->regmap, UPM6720_REG_STAT3, &s.stat3) ?:
	      regmap_read(chip->regmap, UPM6720_REG_STAT5, &s.stat5) ?:
	      upm6720_psy_read(gauge, POWER_SUPPLY_PROP_TEMP, &s.gauge_temp) ?:
	      upm6720_psy_read(gauge, POWER_SUPPLY_PROP_VOLTAGE_NOW, &s.gauge_mv) ?:
	      upm6720_psy_read(gauge, POWER_SUPPLY_PROP_CURRENT_NOW, &s.gauge_ma);
	power_supply_put(gauge);
	if (ret)
		return ret;

	s.gauge_mv /= 1000;
	s.gauge_ma /= 1000;
	chip->sample = s;
	return 0;
}

static int upm6720_check_sample(struct nu2115 *chip)
{
	const struct upm6720_sample *s = &chip->sample;
	const unsigned int present = UPM6720_VOUT_PRESENT | UPM6720_VAC1_PRESENT;

	if (s->gauge_temp >= 380 || s->tdie_c >= 85)
		return POWER_SUPPLY_HEALTH_OVERHEAT;
	if (s->gauge_temp < 150)
		return POWER_SUPPLY_HEALTH_COLD;
	if (s->stat1 & UPM6720_STAT1_OVP || s->stat3 & UPM6720_VAC_OVP ||
	    s->vbus_mv >= 10500 || s->vbat_mv >= 4340)
		return POWER_SUPPLY_HEALTH_OVERVOLTAGE;
	if (s->gauge_mv >= 4280)
		return POWER_SUPPLY_HEALTH_GOOD;
	if (s->gauge_ma >= 9500)
		return POWER_SUPPLY_HEALTH_OVERCURRENT;
	if ((s->stat3 & present) != present || s->control & UPM6720_OTG_EN ||
	    s->gauge_mv < 3500 || s->vout_mv < 3000 || s->vout_mv > 4500 ||
	    s->vbat_mv < 3000 || s->tdie_c < -40 || s->vbus_mv < 3500)
		return POWER_SUPPLY_HEALTH_UNSPEC_FAILURE;

	return 0;
}

static int upm6720_port_request(struct nu2115 *chip, struct power_supply *port,
				enum power_supply_property prop, int value)
{
	union power_supply_propval val = { .intval = value };
	int ret;

	ret = power_supply_set_property(port, prop, &val);
	if (!ret)
		chip->last_request = jiffies;
	return ret;
}

/*
 * Keep the main charger idle until both CHG_EN and the PPS contract are
 * gone. A failed stop leaves the hardware watchdog armed and gets retried.
 */
static int upm6720_finish(struct nu2115 *chip, struct power_supply *port)
{
	int online, ret;

	ret = upm6720_chip_off(chip);
	if (ret)
		return ret;

	if (IS_ERR(port))
		return PTR_ERR(port);

	if (port) {
		ret = upm6720_psy_read(port, POWER_SUPPLY_PROP_ONLINE, &online);
		if (ret)
			return ret;
		if (online == UPM6720_PORT_PPS) {
			ret = upm6720_port_request(chip, port, POWER_SUPPLY_PROP_ONLINE,
						   UPM6720_PORT_FIXED);
			if (ret)
				return ret;
		}
	}

	dev_info(chip->dev, "Direct charge stopped, health %d\n", chip->health);
	chip->dc_state = UPM6720_DC_OFF;
	chip->sample = (struct upm6720_sample) { };
	chip->iset_ma = 0;
	chip->vset_mv = 0;
	chip->ocp_ma = 0;
	power_supply_changed(chip->input);
	return 0;
}

static int upm6720_start(struct nu2115 *chip, struct power_supply *port)
{
	unsigned int control;
	int ret;

	ret = regmap_read(chip->regmap, UPM6720_REG_CTRL2, &control);
	if (ret)
		return ret;
	if (control & (UPM6720_CHG_EN | UPM6720_OTG_EN))
		return -EBUSY;

	ret = upm6720_program_dc_limits(chip) ?:
	      upm6720_set_ibus_limit(chip, UPM6720_DC_START_MA) ?:
	      regmap_set_bits(chip->regmap, UPM6720_REG_ADC_CTRL, UPM6720_ADC_EN);
	if (ret)
		return ret;
	msleep(70);

	ret = upm6720_sample(chip);
	if (ret)
		return ret;
	ret = upm6720_check_sample(chip);
	if (ret)
		return ret;

	return upm6720_port_request(chip, port, POWER_SUPPLY_PROP_ONLINE,
				    UPM6720_PORT_PPS);
}

static int upm6720_read_pps_caps(struct nu2115 *chip, struct power_supply *port)
{
	int min_uv, max_uv, max_ua, ret;

	ret = upm6720_psy_read(port, POWER_SUPPLY_PROP_VOLTAGE_MIN, &min_uv) ?:
	      upm6720_psy_read(port, POWER_SUPPLY_PROP_VOLTAGE_MAX, &max_uv) ?:
	      upm6720_psy_read(port, POWER_SUPPLY_PROP_CURRENT_MAX, &max_ua);
	if (ret)
		return ret;

	chip->min_mv = min_uv / 1000;
	chip->max_mv = min(max_uv / 1000, UPM6720_DC_MAX_MV);
	chip->max_ma = min(max_ua / 1000, UPM6720_DC_MAX_MA);
	if (chip->min_mv > chip->max_mv || chip->max_mv < UPM6720_DC_MIN_CAP_MV ||
	    chip->max_ma < UPM6720_DC_START_MA)
		return -EOPNOTSUPP;

	return 0;
}

static int upm6720_run(struct nu2115 *chip, struct power_supply *port)
{
	const struct upm6720_sample *s = &chip->sample;
	int ma = chip->iset_ma, mv, ret, step;
	unsigned int flag;

	if (!(s->control & UPM6720_CHG_EN)) {
		if (!regmap_read(chip->regmap, UPM6720_REG_FLAG4, &flag))
			dev_warn(chip->dev, "Pump disabled by hardware, FLAG4 %#02x\n", flag);
		return POWER_SUPPLY_HEALTH_UNSPEC_FAILURE;
	}

	if (s->ibus_ma > ma * 13 / 10 + 200)
		return POWER_SUPPLY_HEALTH_OVERCURRENT;

	if (s->stat5 & UPM6720_CP_SWITCHING && s->ibus_ma >= 100)
		chip->idle_ticks = 0;
	else if (++chip->idle_ticks >= 3)
		return POWER_SUPPLY_HEALTH_UNSPEC_FAILURE;

	if (s->vbat_mv >= 4280 || s->gauge_ma >= 9000) {
		ma -= 100;
		if (ma < 1150)
			return POWER_SUPPLY_HEALTH_GOOD;
	} else if (s->vbat_mv < 4250 && s->ibus_ma > ma * 7 / 10) {
		step = 250;
		if (s->vbat_mv >= 4200)
			step = 50;
		else if (s->vbat_mv >= 4000)
			step = 100;
		ma = min(ma + step, chip->max_ma);
	}

	if (ma != chip->iset_ma) {
		if (ma > chip->iset_ma) {
			ret = upm6720_set_ibus_limit(chip, ma);
			if (ret)
				return ret;
		}
		ret = upm6720_port_request(chip, port, POWER_SUPPLY_PROP_CURRENT_NOW,
					   ma * 1000);
		if (ret)
			return ret;
		chip->iset_ma = ma;
		return upm6720_set_ibus_limit(chip, ma);
	}

	/* Estimate cable drop and cap the requested headroom at the pump. */
	mv = min(s->vbus_mv + s->ibus_ma * 250 / 1000 + 300,
		 s->vout_mv * 212 / 100 + s->ibus_ma * 300 / 1000 + 300);
	if (s->ibus_ma > ma * 115 / 100 + 150)
		mv = chip->vset_mv - 100;
	mv = clamp(roundup(mv, 20), chip->min_mv, chip->max_mv);
	if (abs(mv - chip->vset_mv) < 40 &&
	    time_before(jiffies, chip->last_request + msecs_to_jiffies(UPM6720_DC_KEEPALIVE_MS)))
		return 0;

	ret = upm6720_port_request(chip, port, POWER_SUPPLY_PROP_VOLTAGE_NOW,
				   mv * 1000);
	if (!ret)
		chip->vset_mv = mv;
	return ret;
}

static int upm6720_tick(struct nu2115 *chip, struct power_supply *port)
{
	int online, ret, mv;

	if (IS_ERR(port))
		return PTR_ERR(port);
	if (!port)
		return -ENODEV;

	ret = upm6720_psy_read(port, POWER_SUPPLY_PROP_ONLINE, &online);
	if (ret)
		return ret;
	if (chip->dc_state == UPM6720_DC_START)
		return online == UPM6720_PORT_FIXED ? upm6720_start(chip, port) : -ENOTCONN;
	if (online != UPM6720_PORT_PPS)
		return -ENOTCONN;

	ret = upm6720_sample(chip) ?: upm6720_check_sample(chip);
	if (ret)
		return ret;

	switch (chip->dc_state) {
	case UPM6720_DC_CURRENT:
		ret = upm6720_read_pps_caps(chip, port);
		if (ret)
			return ret;
		ret = upm6720_port_request(chip, port, POWER_SUPPLY_PROP_CURRENT_NOW,
					   UPM6720_DC_START_MA * 1000);
		if (!ret)
			chip->iset_ma = UPM6720_DC_START_MA;
		return ret;
	case UPM6720_DC_VOLTAGE:
		mv = roundup(chip->sample.vout_mv * 210 / 100, 20);
		if (mv < chip->min_mv || mv > chip->max_mv)
			return -ERANGE;
		ret = upm6720_port_request(chip, port, POWER_SUPPLY_PROP_VOLTAGE_NOW,
					   mv * 1000);
		if (!ret)
			chip->vset_mv = mv;
		return ret;
	case UPM6720_DC_ENABLE:
		if (abs(chip->sample.vbus_mv - chip->vset_mv) > 400 ||
		    chip->sample.stat5 & UPM6720_VBUS_ERR_HI)
			return -ERANGE;
		ret = upm6720_chip_on(chip);
		if (!ret)
			dev_info(chip->dev, "Direct charge enabled at %d mV / %d mA\n",
				 chip->vset_mv, chip->iset_ma);
		return ret;
	case UPM6720_DC_RUN:
		return upm6720_run(chip, port);
	default:
		return -EINVAL;
	}
}

static struct power_supply *upm6720_get_port(struct nu2115 *chip)
{
	struct power_supply *port;

	if (chip->rdev)
		return pps_port_get(chip->dev, "unisemi,usb-port", true);

	port = power_supply_get_by_reference(dev_fwnode(chip->dev), "unisemi,usb-port");
	return IS_ERR(port) ? NULL : port;
}

static void upm6720_put_port(struct nu2115 *chip, struct power_supply *port)
{
	if (IS_ERR_OR_NULL(port))
		return;

	if (chip->rdev)
		pps_port_put(port);
	else
		power_supply_put(port);
}

static void upm6720_dc_work(struct work_struct *work)
{
	struct nu2115 *chip = container_of(to_delayed_work(work), struct nu2115, dc_work);
	struct power_supply *port;
	int ret;

	mutex_lock(&chip->dc_lock);
	if (chip->dc_state == UPM6720_DC_OFF)
		goto unlock;

	port = upm6720_get_port(chip);
	if (chip->dc_state != UPM6720_DC_STOPPING) {
		ret = upm6720_tick(chip, port);
		if (!ret) {
			chip->busy_ticks = 0;
			if (chip->dc_state < UPM6720_DC_RUN)
				chip->dc_state++;
		} else if ((ret != -EAGAIN && ret != -EBUSY) || ++chip->busy_ticks >= 3) {
			chip->health = ret > 0 ? ret : POWER_SUPPLY_HEALTH_UNSPEC_FAILURE;
			dev_dbg(chip->dev, "Direct charge exit in state %d: %d\n",
				chip->dc_state, ret);
			chip->dc_state = UPM6720_DC_STOPPING;
		}
	}
	if (chip->dc_state == UPM6720_DC_STOPPING) {
		ret = upm6720_finish(chip, port);
		if (ret)
			dev_warn_ratelimited(chip->dev, "Direct charge stop pending: %d\n", ret);
	}

	upm6720_put_port(chip, port);
	if (chip->dc_state != UPM6720_DC_OFF)
		queue_delayed_work(system_freezable_wq, &chip->dc_work,
				   msecs_to_jiffies(UPM6720_DC_POLL_MS));
unlock:
	mutex_unlock(&chip->dc_lock);
}

static int upm6720_dc_quiesce(struct nu2115 *chip);

static int upm6720_input_set_property(struct power_supply *psy,
				      enum power_supply_property prop,
				      const union power_supply_propval *val)
{
	struct nu2115 *chip = power_supply_get_drvdata(psy);
	struct power_supply *port;
	unsigned int control;
	int ret = 0;

	if (!chip->dc_enabled)
		return -EINVAL;
	if (prop == POWER_SUPPLY_PROP_CHARGE_BEHAVIOUR &&
	    val->intval == POWER_SUPPLY_CHARGE_BEHAVIOUR_INHIBIT_CHARGE)
		return upm6720_dc_quiesce(chip);
	if (prop != POWER_SUPPLY_PROP_ONLINE)
		return -EINVAL;

	mutex_lock(&chip->dc_lock);
	if (val->intval) {
		if (chip->dc_state != UPM6720_DC_OFF) {
			ret = -EBUSY;
			goto unlock;
		}

		if (chip->rdev) {
			scoped_guard(mutex, &chip->switch_lock)
				ret = regmap_read(chip->regmap, UPM6720_REG_CTRL2, &control);
			if (ret)
				goto unlock;
			if (control & (UPM6720_CHG_EN | UPM6720_OTG_EN)) {
				ret = -EBUSY;
				goto unlock;
			}
		}

		chip->health = POWER_SUPPLY_HEALTH_UNKNOWN;
		chip->idle_ticks = 0;
		chip->busy_ticks = 0;
		chip->dc_state = UPM6720_DC_START;
		mod_delayed_work(system_freezable_wq, &chip->dc_work, 0);
	} else if (chip->dc_state != UPM6720_DC_OFF) {
		if (chip->dc_state != UPM6720_DC_STOPPING)
			chip->health = POWER_SUPPLY_HEALTH_UNKNOWN;
		chip->dc_state = UPM6720_DC_STOPPING;
		port = upm6720_get_port(chip);
		ret = upm6720_finish(chip, port);
		upm6720_put_port(chip, port);
		if (ret)
			mod_delayed_work(system_freezable_wq, &chip->dc_work,
					 msecs_to_jiffies(UPM6720_DC_POLL_MS));
	}
unlock:
	mutex_unlock(&chip->dc_lock);
	return ret;
}

static int upm6720_dc_get_property(struct nu2115 *chip,
				   enum power_supply_property prop,
				   union power_supply_propval *val)
{
	guard(mutex)(&chip->dc_lock);

	switch (prop) {
	case POWER_SUPPLY_PROP_ONLINE:
		val->intval = chip->dc_state != UPM6720_DC_OFF;
		break;
	case POWER_SUPPLY_PROP_STATUS:
		val->intval = chip->dc_state == UPM6720_DC_RUN &&
			      (chip->sample.stat5 & UPM6720_CP_SWITCHING) ?
			      POWER_SUPPLY_STATUS_CHARGING : POWER_SUPPLY_STATUS_NOT_CHARGING;
		break;
	case POWER_SUPPLY_PROP_HEALTH:
		val->intval = chip->health;
		break;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		val->intval = chip->sample.vbus_mv * 1000;
		break;
	case POWER_SUPPLY_PROP_CURRENT_NOW:
		val->intval = chip->sample.ibus_ma * 1000;
		break;
	case POWER_SUPPLY_PROP_TEMP:
		val->intval = chip->sample.tdie_c * 10;
		break;
	case POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT:
		val->intval = chip->ocp_ma * 1000;
		break;
	default:
		return -EINVAL;
	}

	return 0;
}

/* MT6375 stops the session before the linked TCPC and pump go down. */
static int upm6720_dc_quiesce(struct nu2115 *chip)
{
	if (!chip->dc_enabled)
		return 0;

	cancel_delayed_work_sync(&chip->dc_work);
	guard(mutex)(&chip->dc_lock);
	if (chip->dc_state != UPM6720_DC_OFF) {
		chip->dc_state = UPM6720_DC_STOPPING;
		return upm6720_finish(chip, NULL);
	}

	return 0;
}

static void upm6720_dc_release(void *data)
{
	struct nu2115 *chip = data;

	if (upm6720_dc_quiesce(chip))
		dev_err(chip->dev, "Unable to verify charge pump stopped\n");
}

static int upm6720_input_get_property(struct power_supply *psy,
				      enum power_supply_property property,
				      union power_supply_propval *val)
{
	struct nu2115 *chip = power_supply_get_drvdata(psy);
	int ret;

	if (property != POWER_SUPPLY_PROP_VOLTAGE_MAX)
		return upm6720_dc_get_property(chip, property, val);

	ret = upm6720_check_input_limits(chip);
	if (ret)
		return ret;

	val->intval = 11000000;
	return 0;
}

static const enum power_supply_property upm6720_input_props[] = {
	POWER_SUPPLY_PROP_VOLTAGE_MAX,
};

static const struct power_supply_desc upm6720_input_desc = {
	.name = "upm6720-input",
	.type = POWER_SUPPLY_TYPE_UNKNOWN,
	.properties = upm6720_input_props,
	.num_properties = ARRAY_SIZE(upm6720_input_props),
	.get_property = upm6720_input_get_property,
};

static const enum power_supply_property upm6720_direct_props[] = {
	POWER_SUPPLY_PROP_VOLTAGE_MAX,
	POWER_SUPPLY_PROP_ONLINE,
	POWER_SUPPLY_PROP_STATUS,
	POWER_SUPPLY_PROP_HEALTH,
	POWER_SUPPLY_PROP_VOLTAGE_NOW,
	POWER_SUPPLY_PROP_CURRENT_NOW,
	POWER_SUPPLY_PROP_TEMP,
	POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,
};

static const struct power_supply_desc upm6720_direct_desc = {
	.name = "upm6720-input",
	.type = POWER_SUPPLY_TYPE_UNKNOWN,
	.properties = upm6720_direct_props,
	.num_properties = ARRAY_SIZE(upm6720_direct_props),
	.get_property = upm6720_input_get_property,
	.set_property = upm6720_input_set_property,
};

static int upm6720_init_input(struct nu2115 *chip)
{
	struct device *dev = chip->dev;
	const struct power_supply_desc *desc = &upm6720_input_desc;
	struct power_supply_config cfg = {
		.drv_data = chip,
		.fwnode = dev_fwnode(dev),
	};
	unsigned int control, vac, vbus;
	int ret;

	ret = device_property_read_u32(dev, "unisemi,vac-ovp-microvolt", &vac);
	if (ret)
		return ret;
	ret = device_property_read_u32(dev, "unisemi,vbus-ovp-microvolt", &vbus);
	if (ret)
		return ret;
	if (vac != 12000000 || vbus != 11000000)
		return -EINVAL;

	ret = regmap_read(chip->regmap, UPM6720_REG_CTRL2, &control);
	if (ret)
		return ret;
	if (control & (UPM6720_CHG_EN | UPM6720_OTG_EN))
		return -EBUSY;

	ret = regmap_multi_reg_write(chip->regmap, upm6720_input_limits,
				     ARRAY_SIZE(upm6720_input_limits));
	if (ret)
		return ret;
	ret = upm6720_check_input_limits(chip);
	if (ret)
		return ret;

	if (device_property_present(dev, "unisemi,usb-port") &&
	    device_property_present(dev, "unisemi,fuel-gauge")) {
		chip->dc_enabled = true;
		chip->health = POWER_SUPPLY_HEALTH_UNKNOWN;
		mutex_init(&chip->dc_lock);
		INIT_DELAYED_WORK(&chip->dc_work, upm6720_dc_work);
		desc = &upm6720_direct_desc;
	}
	chip->input = devm_power_supply_register(dev, desc, &cfg);
	if (IS_ERR(chip->input))
		return PTR_ERR(chip->input);

	if (chip->dc_enabled) {
		ret = devm_add_action_or_reset(dev, upm6720_dc_release, chip);
		if (ret)
			return ret;
	}

	dev_info(dev, "VAC 12 V and VBUS 11 V overvoltage limits verified\n");

	return 0;
}

static int nu2115_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct device_node *sw __free(device_node) = NULL;
	struct regulator_config cfg = { };
	struct nu2115 *chip;
	unsigned int id;
	int ret;

	chip = devm_kzalloc(dev, sizeof(*chip), GFP_KERNEL);
	if (!chip)
		return -ENOMEM;

	chip->dev = dev;
	mutex_init(&chip->switch_lock);
	chip->info = i2c_get_match_data(client);
	if (!chip->info)
		return -ENODEV;

	chip->regmap = devm_regmap_init_i2c(client, chip->info->regmap_config);
	if (IS_ERR(chip->regmap))
		return dev_err_probe(dev, PTR_ERR(chip->regmap),
				     "Failed to init regmap\n");

	ret = regmap_read(chip->regmap, chip->info->id_reg, &id);
	if (ret)
		return dev_err_probe(dev, ret, "No chip here\n");
	if ((id & chip->info->id_mask) != chip->info->id)
		return dev_err_probe(dev, -ENODEV, "Unknown device ID 0x%02x\n",
				     id);

	i2c_set_clientdata(client, chip);

	sw = of_get_available_child_by_name(dev->of_node, "usb-otg-switch-regulator");
	if (chip->info == &upm6720_info &&
	    device_property_present(dev, "unisemi,vac-ovp-microvolt")) {
		/* Open a switch left in OTG by a reset before programming OVP. */
		if (sw) {
			ret = regmap_test_bits(chip->regmap, UPM6720_REG_CTRL2, UPM6720_OTG_EN);
			if (ret > 0)
				ret = nu2115_switch_open(chip);
			if (ret)
				return dev_err_probe(dev, ret,
						     "Failed to check the boot OTG switch\n");
		}

		ret = upm6720_init_input(chip);
		if (ret)
			return dev_err_probe(dev, ret,
					     "Failed to configure input protection\n");
	}

	dev_info(dev, "Detected charge pump, part ID 0x%02x\n", id);
	if (!sw)
		return 0;

	cfg.dev = dev;
	cfg.driver_data = chip;
	cfg.regmap = chip->regmap;
	chip->rdev = devm_regulator_register(dev, chip->info->rdesc, &cfg);
	if (IS_ERR(chip->rdev))
		return dev_err_probe(dev, PTR_ERR(chip->rdev),
				     "Failed to register the switch\n");

	return 0;
}

static void nu2115_shutdown(struct i2c_client *client)
{
	struct nu2115 *chip = i2c_get_clientdata(client);

	upm6720_dc_release(chip);
	if (chip->rdev && nu2115_switch_is_enabled(chip->rdev) != 0)
		nu2115_switch_disable(chip->rdev);
}

static int nu2115_suspend(struct device *dev)
{
	return upm6720_dc_quiesce(dev_get_drvdata(dev));
}

static DEFINE_SIMPLE_DEV_PM_OPS(nu2115_pm_ops, nu2115_suspend, NULL);

static const struct of_device_id nu2115_of_match[] = {
	{ .compatible = "nuvolta,nu2115", .data = &nu2115_info },
	{ .compatible = "unisemi,upm6720", .data = &upm6720_info },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, nu2115_of_match);

static struct i2c_driver nu2115_driver = {
	.driver = {
		.name = "nu2115",
		.of_match_table = nu2115_of_match,
		.pm = pm_sleep_ptr(&nu2115_pm_ops),
	},
	.probe = nu2115_probe,
	.shutdown = nu2115_shutdown,
};
module_i2c_driver(nu2115_driver);

MODULE_DESCRIPTION("Nuvolta NU2115 and Unisemi UPM6720 charger driver");
MODULE_LICENSE("GPL");
