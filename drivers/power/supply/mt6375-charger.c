// SPDX-License-Identifier: GPL-2.0-only
/*
 * MediaTek MT6375 charger: battery charging and the boost that sources USB VBUS
 *
 * The USB switch, BC1.2 and the charge pumps stay as the bootloader left them,
 * and neither probing nor reading the state writes to the chip, apart from
 * unmasking the interrupts when the core driver has them. The first write to
 * the charger comes when the regulator is enabled, when charging is taken over
 * or when it has to stop.
 *
 * Charging is only taken over with a description of the battery and a fuel
 * gauge in the device tree, and once the gauge has given a good temperature and
 * voltage. Until then the chip goes on as the bootloader set it, unless told to
 * stop or the gauge keeps giving values that make no sense. After that the
 * driver follows the temperature in software as stock does, and stops charging
 * when it no longer knows the temperature.
 *
 * The registers, the parameters and their order come from the MediaTek driver
 * in the OnePlus MT6897 kernel, and the limits from the stock kernel of the
 * Lenovo TB375FC. The chip's own safety timer, overvoltage and thermal
 * protections are never turned off here. Its watchdog is, as on stock.
 *
 * Copyright (c) 2026 buntOS contributors
 */

#include <linux/bitfield.h>
#include <linux/bits.h>
#include <linux/iio/consumer.h>
#include <linux/interrupt.h>
#include <linux/kernel.h>
#include <linux/linear_range.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm.h>
#include <linux/power_supply.h>
#include <linux/property.h>
#include <linux/regmap.h>
#include <linux/regulator/driver.h>
#include <linux/workqueue.h>

#include "pps-port.h"

#define MT6375_REG_TM_PAS_CODE1		0x107
#define MT6375_REG_CHG_TOP1		0x120
#define MT6375_REG_CHG_TOP2		0x121
#define MT6375_REG_CHG_AICR		0x122
#define MT6375_REG_CHG_MIVR		0x123
#define MT6375_REG_CHG_VCHG		0x125
#define MT6375_REG_CHG_ICHG		0x126
#define MT6375_REG_CHG_TMR		0x127
#define MT6375_REG_CHG_EOC		0x128
#define MT6375_REG_CHG_VSYS		0x129
#define MT6375_REG_CHG_WDT		0x12a
#define MT6375_REG_OTG_LBP		0x130
#define MT6375_REG_OTG_V		0x131
#define MT6375_REG_OTG_C		0x132
#define MT6375_REG_BAT_COMP		0x133
#define MT6375_REG_CHG_STAT		0x134
#define MT6375_REG_CHG_DUMY0		0x135
#define MT6375_REG_CHG_HD_BUCK5		0x140
#define MT6375_REG_CHG_STAT0		0x1e0

#define MT6375_TM_PAS_CODE		0x69

#define MT6375_OTG_EN			BIT(2)
#define MT6375_CLK_FREQ_MASK		GENMASK(7, 6)
#define MT6375_BLEED_DIS_EN		BIT(7)
#define MT6375_OTG_LBP_MASK		GENMASK(3, 0)
#define MT6375_OTG_CV_MASK		GENMASK(5, 0)
#define MT6375_OTG_CC_MASK		GENMASK(2, 0)
#define MT6375_IC_STAT_MASK		GENMASK(3, 0)
#define MT6375_IC_STAT_OTG		15
#define MT6375_COMP_CLAMP_MASK		GENMASK(1, 0)
#define MT6375_BUCK_RAMPOFT_MASK	GENMASK(7, 6)
#define MT6375_ST_PWR_RDY		BIT(0)
#define MT6375_WDT_EN			BIT(3)

/*
 * OTG_LBP holds 2700 mV from 4 up in steps of 100 mV, OTG_V holds 4850 mV from
 * 20 up in steps of 25 mV, and OTG_C is an index into mt6375_otg_cc_ua. Stock
 * runs the boost at 5 V with a limit of 1.8 A, and stops it below a battery
 * voltage of 2800 mV. Consumers cannot change these: the regulator core would
 * write a limit out of the constraints when it registers the regulator, and
 * nothing may write before the first enable.
 */
#define MT6375_OTG_LBP_2800MV		5
#define MT6375_OTG_CV_5000MV		26
#define MT6375_OTG_UV			5000000
#define MT6375_OTG_CC_1800MA		4

/*
 * The most this driver ever asks for, from the stock tree: 4.34 V
 * (maintenance-v20-level0-cv, maintenance-v10-level3-cv), the lowest of its
 * battery maintenance table, and the stock 3 A input and charge current
 * limits (sc-charger-current). The core driver checks these limits for
 * every register write.
 */
#define MT6375_CHG_CV_MAX_UV		4340000
#define MT6375_CHG_CC_MAX_UA		3000000
#define MT6375_CHG_AICR_MAX_UA		3000000
#define MT6375_CHG_USB_UV		5000000
/*
 * usb-charger-current: for when nobody says more, and where the MediaTek LK2
 * code leaves both
 */
#define MT6375_CHG_USB_UA		500000
#define MT6375_CHG_CC_MIN_UA		300000
#define MT6375_CHG_CV_MIN_UV		3900000
#define MT6375_CHG_AICR_MIN_UA		100000
/* maintenance-v10-level0-fg-cv: the most that stock ever tells the gauge */
#define MT6375_CHG_OVP_MAX_UV		4530000
/* jeita-temp-t3-to-t4-cv and temp-t3-thres, in whole degrees as on stock */
#define MT6375_CHG_CV_WARM_UV		4240000
#define MT6375_CHG_TEMP_WARM		45
#define MT6375_CHG_TEMP_MIN		0
#define MT6375_CHG_TEMP_MAX		50
/*
 * temp-t4-thres-minus-x-degree, temp-t3-thres-minus-x-degree and
 * temp-t1-thres-plus-x-degree
 */
#define MT6375_CHG_TEMP_HYST		2
/* The gauge reads below absolute zero or wildly hot when something is wrong */
#define MT6375_CHG_TEMP_SANE_MIN	-40
#define MT6375_CHG_TEMP_SANE_MAX	100
/*
 * A battery cannot read outside of these either. The power goes off below 2.5 V
 * (uvlo-level), and the most this charger can reach is 4.934 V: the 4.71 V at
 * the end of its CV range and 224 mV of IR compensation.
 */
#define MT6375_CHG_VBAT_SANE_MIN_UV	2500000
#define MT6375_CHG_VBAT_SANE_MAX_UV	5000000
/* vrec: how far under the voltage limit charging comes back */
#define MT6375_CHG_VREC_UV		200000
#define MT6375_CHG_VREC_200MV		1
/* A charge ending further than this under the voltage limit did not end */
#define MT6375_CHG_EOC_MARGIN_UV	100000
/* chg-tmr, chg-tmr-en: 5 hours from 0 in steps of 5 hours */
#define MT6375_CHG_TMR_10H		1
/* The stock charger thread looks every 10 seconds */
#define MT6375_CHG_POLL_MS		10000
#define MT6375_CHG_MAX_READ_FAILS	3
/*
 * The USB connector, in millidegrees. Stock acts above the first like this
 * and comes back below 74 C, which would keep switching the input. A sensor
 * that has come open reads as the coldest of its table.
 */
#define MT6375_CHG_CONN_HOT_MC		75000
#define MT6375_CHG_CONN_COOL_MC		65000
#define MT6375_CHG_CONN_OPEN_MC		-40000

#define MT6375_DC_INPUT_UA		200000
#define MT6375_DC_POLL_MS		1000
#define MT6375_DC_RETRY_MS		60000
#define MT6375_DC_DETACH_MS		3000
#define MT6375_DC_MAX_ATTEMPTS		3
#define MT6375_DC_SESSION_MS		(8 * 60 * 60 * 1000)

enum mt6375_chg_irq_event {
	MT6375_CHG_IRQ_VBUS_OV,
	MT6375_CHG_IRQ_TIMEOUT,
};

enum mt6375_chg_field {
	F_CHG_EN, F_BUCK_EN, F_HZ, F_IAICR, F_ILIM_EN, F_VMIVR, F_CV, F_VREC,
	F_CC, F_CHG_TMR, F_CHG_TMR_EN, F_EOC_RST, F_TE, F_IEOC, F_BLEED_DIS_EN,
	F_WDT_EN, F_IC_STAT, F_ST_PWR_RDY, F_MAX,
};

static const struct reg_field mt6375_chg_reg_fields[F_MAX] = {
	[F_CHG_EN] = REG_FIELD(MT6375_REG_CHG_TOP1, 0, 0),
	[F_BUCK_EN] = REG_FIELD(MT6375_REG_CHG_TOP1, 1, 1),
	[F_HZ] = REG_FIELD(MT6375_REG_CHG_TOP1, 3, 3),
	[F_IAICR] = REG_FIELD(MT6375_REG_CHG_AICR, 0, 6),
	[F_ILIM_EN] = REG_FIELD(MT6375_REG_CHG_AICR, 7, 7),
	[F_VMIVR] = REG_FIELD(MT6375_REG_CHG_MIVR, 0, 6),
	[F_CV] = REG_FIELD(MT6375_REG_CHG_VCHG, 0, 6),
	[F_VREC] = REG_FIELD(MT6375_REG_CHG_VCHG, 7, 7),
	[F_CC] = REG_FIELD(MT6375_REG_CHG_ICHG, 0, 5),
	[F_CHG_TMR] = REG_FIELD(MT6375_REG_CHG_TMR, 4, 5),
	[F_CHG_TMR_EN] = REG_FIELD(MT6375_REG_CHG_TMR, 7, 7),
	[F_EOC_RST] = REG_FIELD(MT6375_REG_CHG_EOC, 0, 0),
	[F_TE] = REG_FIELD(MT6375_REG_CHG_EOC, 1, 1),
	[F_IEOC] = REG_FIELD(MT6375_REG_CHG_EOC, 4, 7),
	[F_BLEED_DIS_EN] = REG_FIELD(MT6375_REG_CHG_VSYS, 7, 7),
	[F_WDT_EN] = REG_FIELD(MT6375_REG_CHG_WDT, 3, 3),
	[F_IC_STAT] = REG_FIELD(MT6375_REG_CHG_STAT, 0, 3),
	[F_ST_PWR_RDY] = REG_FIELD(MT6375_REG_CHG_STAT0, 0, 0),
};

static const struct linear_range mt6375_chg_ranges[F_MAX] = {
	[F_IAICR] = LINEAR_RANGE(100000, 2, 127, 25000),
	[F_VMIVR] = LINEAR_RANGE(3900000, 0, 95, 100000),
	[F_CV] = LINEAR_RANGE(3900000, 0, 81, 10000),
	[F_CC] = LINEAR_RANGE(300000, 6, 63, 50000),
	[F_IEOC] = LINEAR_RANGE(100000, 1, 15, 50000),
};

enum {
	MT6375_CHG_STAT_SLEEP,
	MT6375_CHG_STAT_VBUS_RDY,
	MT6375_CHG_STAT_TRICKLE,
	MT6375_CHG_STAT_PRE,
	MT6375_CHG_STAT_FAST,
	MT6375_CHG_STAT_EOC,
	MT6375_CHG_STAT_BKGND,
	MT6375_CHG_STAT_DONE,
	MT6375_CHG_STAT_FAULT,
};

enum mt6375_chg_temp {
	MT6375_CHG_TEMP_UNKNOWN,
	MT6375_CHG_TEMP_COLD,
	MT6375_CHG_TEMP_NORMAL,
	MT6375_CHG_TEMP_WARM_RANGE,
	MT6375_CHG_TEMP_HOT,
};

/* What the work reads without holding the lock */
struct mt6375_chg_reading {
	int err;
	int temp;
	int vbat_uv;
	int port_ua;
	int port_online;
	bool port_pps;
	int conn_err;
	int conn_temp;
};

struct mt6375_chg {
	struct device *dev;
	struct regmap *regmap;
	struct regmap_field *fields[F_MAX];
	struct regulator_dev *rdev;
	struct power_supply *psy;

	/* Set at probe, then fixed */
	bool wants_control;		/* the device tree asks for it */
	bool can_control;		/* and the battery description is ok */
	int cv_max_uv;
	int cc_max_ua;
	int ieoc_ua;
	int ovp_uv;
	int temp_cold;
	int temp_hot;
	struct iio_channel *connector_temp;
	struct power_supply *pump;
	struct power_supply *dc_port;
	struct mutex boost_lock;	/* Boost register sequences */

	struct delayed_work work;
	struct notifier_block port_nb;
	unsigned long irq_events;
	struct mutex lock;		/* the fields below */
	bool taken_over;
	bool boost;			/* the boost parameters may be set */
	bool overvoltage;
	unsigned int ovp_clear;		/* low readings since then */
	bool pwr_rdy;
	bool fault;			/* no charging until the source goes */
	bool conn_hot;			/* until the connector has cooled */
	unsigned int conn_clear;	/* low readings since then */
	bool conn_unknown;		/* its sensor cannot be read */
	enum mt6375_chg_temp temp;	/* the last one known, for hysteresis */
	bool gauge_lost;
	bool gauge_warned;
	bool setup_failed;
	unsigned int read_fails;
	int behaviour;
	bool held;			/* stopped, and not taken over yet */
	unsigned int chg_en_before;	/* what goes back after that */
	int user_cv_uv;
	int user_cc_ua;
	int user_aicr_ua;
	bool dc_hold;			/* buck charging held off for the pump */
	bool dc_started;
	bool dc_done;
	bool dc_session;
	bool dc_detached;
	unsigned int dc_attempts;
	unsigned long dc_retry_at;
	unsigned long dc_first_at;
	unsigned long dc_detached_at;
};

/* The chip wants these set differently for the boost than for charging */
static const struct mt6375_boost_param {
	u16 reg;
	u8 mask;
	u8 buck;
	u8 boost;
} mt6375_boost_params[] = {
	{ MT6375_REG_CHG_TOP2, MT6375_CLK_FREQ_MASK, 1, 0 },
	{ MT6375_REG_CHG_DUMY0, MT6375_COMP_CLAMP_MASK, 0, 3 },
	{ MT6375_REG_CHG_HD_BUCK5, MT6375_BUCK_RAMPOFT_MASK, 1, 3 },
	{ MT6375_REG_CHG_VSYS, MT6375_BLEED_DIS_EN, 1, 0 },
};

static int mt6375_chg_write_boost_param(struct mt6375_chg *chg,
					const struct mt6375_boost_param *param,
					bool boost)
{
	unsigned int val = boost ? param->boost : param->buck;

	return regmap_update_bits(chg->regmap, param->reg, param->mask,
				  val << __ffs(param->mask));
}

/* CHG_HD_BUCK5 sits behind a pass code, which stays open only for this */
static int mt6375_chg_set_boost_params(struct mt6375_chg *chg, bool boost)
{
	int i, ret;

	ret = regmap_write(chg->regmap, MT6375_REG_TM_PAS_CODE1,
			   MT6375_TM_PAS_CODE);
	if (ret)
		goto close;

	for (i = 0; i < ARRAY_SIZE(mt6375_boost_params); i++) {
		ret = mt6375_chg_write_boost_param(chg, &mt6375_boost_params[i],
						   boost);
		if (ret) {
			dev_err(chg->dev, "Failed to write register 0x%03x\n",
				mt6375_boost_params[i].reg);
			break;
		}
	}

	if (ret) {
		for (; i >= 0; i--)
			mt6375_chg_write_boost_param(chg, &mt6375_boost_params[i],
						     !boost);
	}

close:
	/* An I2C error does not say the chip missed the write, so always close */
	if (regmap_write(chg->regmap, MT6375_REG_TM_PAS_CODE1, 0) &&
	    regmap_write(chg->regmap, MT6375_REG_TM_PAS_CODE1, 0))
		dev_err(chg->dev, "Failed to close the pass code\n");

	return ret;
}

static int mt6375_otg_start(struct mt6375_chg *chg, struct regulator_dev *rdev)
{
	unsigned int stat;
	int ret;

	if (chg->conn_hot) {
		dev_err(chg->dev, "USB connector too hot, no boost\n");
		return -EBUSY;
	}

	/*
	 * Do not start the boost against a charger or a USB host that already
	 * drives VBUS. The switch has its own check on the connector side.
	 */
	ret = regmap_read(chg->regmap, MT6375_REG_CHG_STAT0, &stat);
	if (ret)
		return ret;
	if (stat & MT6375_ST_PWR_RDY) {
		dev_err(chg->dev, "VBUS is present, not starting the boost\n");
		return -EBUSY;
	}

	ret = regmap_field_write(chg->fields[F_CHG_EN], 0);
	if (ret)
		return ret;

	/* Stock keeps this watchdog off. It may stop the boost at its end */
	ret = regmap_update_bits(chg->regmap, MT6375_REG_CHG_WDT,
				 MT6375_WDT_EN, 0);
	if (ret)
		return ret;

	ret = regmap_update_bits(chg->regmap, MT6375_REG_OTG_LBP,
				 MT6375_OTG_LBP_MASK, MT6375_OTG_LBP_2800MV);
	if (ret)
		return ret;

	ret = regmap_update_bits(chg->regmap, MT6375_REG_OTG_V,
				 MT6375_OTG_CV_MASK, MT6375_OTG_CV_5000MV);
	if (ret)
		return ret;

	ret = regmap_update_bits(chg->regmap, MT6375_REG_OTG_C,
				 MT6375_OTG_CC_MASK, MT6375_OTG_CC_1800MA);
	if (ret)
		return ret;

	chg->boost = true;
	ret = mt6375_chg_set_boost_params(chg, true);
	if (ret)
		return ret;

	ret = regulator_enable_regmap(rdev);
	if (ret) {
		if (!mt6375_chg_set_boost_params(chg, false))
			chg->boost = false;
		regulator_disable_regmap(rdev);
	}

	return ret;
}

static int mt6375_otg_enable(struct regulator_dev *rdev)
{
	struct mt6375_chg *chg = rdev_get_drvdata(rdev);
	int ret;

	/* Charging policy can be waiting for PPS completion from TCPM. */
	if (!mutex_trylock(&chg->lock))
		return -EBUSY;
	mutex_lock(&chg->boost_lock);
	ret = mt6375_otg_start(chg, rdev);
	mutex_unlock(&chg->boost_lock);
	mutex_unlock(&chg->lock);

	if (ret)
		mod_delayed_work(system_freezable_wq, &chg->work, 0);

	return ret;
}

static int mt6375_otg_disable(struct regulator_dev *rdev)
{
	struct mt6375_chg *chg = rdev_get_drvdata(rdev);
	int ret;

	mutex_lock(&chg->boost_lock);

	/* An I2C error does not say the chip missed the write */
	ret = regulator_disable_regmap(rdev);
	if (ret && regulator_is_enabled_regmap(rdev) != 0) {
		ret = regulator_disable_regmap(rdev);
		if (ret && regulator_is_enabled_regmap(rdev) != 0)
			goto out;
	}

	/* Release the upstream switch even if the buck settings need a retry. */
	chg->boost = mt6375_chg_set_boost_params(chg, false) != 0;
	ret = 0;
out:
	mutex_unlock(&chg->boost_lock);
	mod_delayed_work(system_freezable_wq, &chg->work, 0);

	return ret;
}

static int mt6375_otg_get_status(struct regulator_dev *rdev)
{
	struct mt6375_chg *chg = rdev_get_drvdata(rdev);
	unsigned int stat;
	int ret;

	ret = regmap_read(chg->regmap, MT6375_REG_CHG_STAT, &stat);
	if (ret)
		return ret;
	if (FIELD_GET(MT6375_IC_STAT_MASK, stat) == MT6375_IC_STAT_OTG)
		return REGULATOR_STATUS_ON;

	ret = regulator_is_enabled_regmap(rdev);
	if (ret < 0)
		return ret;

	return ret ? REGULATOR_STATUS_ERROR : REGULATOR_STATUS_OFF;
}

static const struct regulator_ops mt6375_otg_ops = {
	.enable = mt6375_otg_enable,
	.disable = mt6375_otg_disable,
	.is_enabled = regulator_is_enabled_regmap,
	.get_status = mt6375_otg_get_status,
	.list_voltage = regulator_list_voltage_linear,
	.get_current_limit = regulator_get_current_limit_regmap,
};

static const unsigned int mt6375_otg_cc_ua[] = {
	500000, 700000, 1100000, 1300000, 1800000, 2100000, 2400000,
};

static const struct regulator_desc mt6375_otg_desc = {
	.name = "mt6375-usb-otg-vbus",
	.supply_name = "vbus-switch",
	.of_match = "usb-otg-vbus-regulator",
	.ops = &mt6375_otg_ops,
	.owner = THIS_MODULE,
	.type = REGULATOR_VOLTAGE,
	.min_uV = MT6375_OTG_UV,
	.fixed_uV = MT6375_OTG_UV,
	.n_voltages = 1,
	.curr_table = mt6375_otg_cc_ua,
	.n_current_limits = ARRAY_SIZE(mt6375_otg_cc_ua),
	.csel_reg = MT6375_REG_OTG_C,
	.csel_mask = MT6375_OTG_CC_MASK,
	.enable_reg = MT6375_REG_CHG_TOP1,
	.enable_mask = MT6375_OTG_EN,
};

/*
 * Reads a limit. A selector out of the range reads as the end of the range, as
 * the chip treats it in the MediaTek driver.
 */
static int mt6375_chg_get_limit(struct mt6375_chg *chg,
				enum mt6375_chg_field fd, int *val)
{
	const struct linear_range *r = &mt6375_chg_ranges[fd];
	unsigned int sel, uval;
	int ret;

	ret = regmap_field_read(chg->fields[fd], &sel);
	if (ret)
		return ret;

	ret = linear_range_get_value(r, clamp(sel, r->min_sel, r->max_sel),
				     &uval);
	if (ret)
		return ret;

	*val = uval;

	return 0;
}

static bool mt6375_chg_online(struct mt6375_chg *chg, int *err)
{
	unsigned int pwr_rdy, stat;

	*err = regmap_field_read(chg->fields[F_ST_PWR_RDY], &pwr_rdy);
	if (*err)
		return false;

	*err = regmap_field_read(chg->fields[F_IC_STAT], &stat);
	if (*err)
		return false;

	return pwr_rdy && stat != MT6375_IC_STAT_OTG;
}

static int mt6375_chg_get_status(struct mt6375_chg *chg, int *val)
{
	unsigned int stat, chg_en;
	bool online;
	int ret;

	online = mt6375_chg_online(chg, &ret);
	if (ret)
		return ret;
	if (!online) {
		*val = POWER_SUPPLY_STATUS_DISCHARGING;
		return 0;
	}

	ret = regmap_field_read(chg->fields[F_IC_STAT], &stat);
	if (ret)
		return ret;

	ret = regmap_field_read(chg->fields[F_CHG_EN], &chg_en);
	if (ret)
		return ret;

	switch (stat) {
	case MT6375_CHG_STAT_VBUS_RDY:
	case MT6375_CHG_STAT_TRICKLE:
	case MT6375_CHG_STAT_PRE:
	case MT6375_CHG_STAT_FAST:
	case MT6375_CHG_STAT_EOC:
	case MT6375_CHG_STAT_BKGND:
		*val = chg_en ? POWER_SUPPLY_STATUS_CHARGING :
				POWER_SUPPLY_STATUS_NOT_CHARGING;
		break;
	case MT6375_CHG_STAT_DONE:
		*val = POWER_SUPPLY_STATUS_FULL;
		break;
	case MT6375_CHG_STAT_SLEEP:
	case MT6375_CHG_STAT_FAULT:
		*val = POWER_SUPPLY_STATUS_NOT_CHARGING;
		break;
	default:
		*val = POWER_SUPPLY_STATUS_UNKNOWN;
		break;
	}

	return 0;
}

static int mt6375_chg_get_charge_type(struct mt6375_chg *chg, int *val)
{
	unsigned int stat;
	int ret;

	ret = regmap_field_read(chg->fields[F_IC_STAT], &stat);
	if (ret)
		return ret;

	switch (stat) {
	case MT6375_CHG_STAT_TRICKLE:
	case MT6375_CHG_STAT_PRE:
		*val = POWER_SUPPLY_CHARGE_TYPE_TRICKLE;
		break;
	case MT6375_CHG_STAT_FAST:
		*val = POWER_SUPPLY_CHARGE_TYPE_FAST;
		break;
	default:
		*val = POWER_SUPPLY_CHARGE_TYPE_NONE;
		break;
	}

	return 0;
}

/* What the driver knows. Called with the lock held */
static int mt6375_chg_health(struct mt6375_chg *chg)
{
	if (chg->conn_hot)
		return POWER_SUPPLY_HEALTH_OVERHEAT;

	if (chg->gauge_lost)
		return POWER_SUPPLY_HEALTH_UNKNOWN;

	switch (chg->temp) {
	case MT6375_CHG_TEMP_COLD:
		return POWER_SUPPLY_HEALTH_COLD;
	case MT6375_CHG_TEMP_HOT:
		return POWER_SUPPLY_HEALTH_OVERHEAT;
	case MT6375_CHG_TEMP_UNKNOWN:
		return POWER_SUPPLY_HEALTH_UNKNOWN;
	default:
		break;
	}

	if (chg->overvoltage)
		return POWER_SUPPLY_HEALTH_OVERVOLTAGE;

	return chg->fault ? POWER_SUPPLY_HEALTH_UNSPEC_FAILURE :
			    POWER_SUPPLY_HEALTH_GOOD;
}

static int mt6375_chg_get_health(struct mt6375_chg *chg, int *val)
{
	unsigned int stat;
	int ret;

	mutex_lock(&chg->lock);
	*val = mt6375_chg_health(chg);
	mutex_unlock(&chg->lock);

	ret = regmap_field_read(chg->fields[F_IC_STAT], &stat);
	if (ret)
		return ret;
	if (stat == MT6375_CHG_STAT_FAULT)
		*val = POWER_SUPPLY_HEALTH_UNSPEC_FAILURE;

	return 0;
}

static int mt6375_chg_get_property(struct power_supply *psy,
				   enum power_supply_property psp,
				   union power_supply_propval *val)
{
	struct mt6375_chg *chg = power_supply_get_drvdata(psy);
	int ret;

	switch (psp) {
	case POWER_SUPPLY_PROP_ONLINE:
		val->intval = mt6375_chg_online(chg, &ret);
		return ret;
	case POWER_SUPPLY_PROP_STATUS:
		return mt6375_chg_get_status(chg, &val->intval);
	case POWER_SUPPLY_PROP_CHARGE_TYPE:
		return mt6375_chg_get_charge_type(chg, &val->intval);
	case POWER_SUPPLY_PROP_HEALTH:
		return mt6375_chg_get_health(chg, &val->intval);
	case POWER_SUPPLY_PROP_CHARGE_BEHAVIOUR:
		mutex_lock(&chg->lock);
		val->intval = chg->behaviour;
		mutex_unlock(&chg->lock);
		return 0;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT_MAX:
		val->intval = chg->cc_max_ua;
		return 0;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE_MAX:
		val->intval = chg->cv_max_uv;
		return 0;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT:
		return mt6375_chg_get_limit(chg, F_CC, &val->intval);
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE:
		return mt6375_chg_get_limit(chg, F_CV, &val->intval);
	case POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT:
		return mt6375_chg_get_limit(chg, F_IAICR, &val->intval);
	case POWER_SUPPLY_PROP_INPUT_VOLTAGE_LIMIT:
		return mt6375_chg_get_limit(chg, F_VMIVR, &val->intval);
	case POWER_SUPPLY_PROP_CHARGE_TERM_CURRENT:
		return mt6375_chg_get_limit(chg, F_IEOC, &val->intval);
	default:
		return -EINVAL;
	}
}

/*
 * Whether the chip sources VBUS, so that the work and the limits stay away: 1
 * or 0, or an error. OTG_EN says it, before the state of the chip does and
 * after. The flag goes up before the parameters of the boost are written and
 * falls once they are back, as either can fail half way, so this puts them
 * back. Called with the lock held.
 */
static int mt6375_chg_check_boost(struct mt6375_chg *chg)
{
	int ret;

	guard(mutex)(&chg->boost_lock);
	ret = regmap_test_bits(chg->regmap, MT6375_REG_CHG_TOP1, MT6375_OTG_EN);
	if (ret > 0 || (ret < 0 && chg->boost))
		return 1;
	if (ret < 0)
		return ret;

	if (chg->boost) {
		ret = mt6375_chg_set_boost_params(chg, false);
		if (ret)
			return ret;

		chg->boost = false;
	}

	return 0;
}

/*
 * Turning charging off takes the fault of the chip away, and turning it on
 * again would start a new safety timer. So a fault has to be seen before that,
 * and it stays until the source goes.
 */
static void mt6375_chg_check_fault(struct mt6375_chg *chg)
{
	unsigned int stat, chg_en;

	if (regmap_field_read(chg->fields[F_IC_STAT], &stat) ||
	    stat != MT6375_CHG_STAT_FAULT ||
	    regmap_field_read(chg->fields[F_CHG_EN], &chg_en) || !chg_en)
		return;

	if (!chg->fault)
		dev_err(chg->dev, "Charger fault, stopping until the source goes\n");
	chg->fault = true;
}

static int mt6375_chg_stop_charging(struct mt6375_chg *chg)
{
	mt6375_chg_check_fault(chg);

	return regmap_field_write(chg->fields[F_CHG_EN], 0);
}

static int mt6375_dc_set(struct mt6375_chg *chg, bool on)
{
	union power_supply_propval val = { .intval = on };

	if (!chg->pump)
		return 0;

	return power_supply_set_property(chg->pump, POWER_SUPPLY_PROP_ONLINE, &val);
}

static bool mt6375_dc_user_allows(struct mt6375_chg *chg)
{
	return chg->behaviour == POWER_SUPPLY_CHARGE_BEHAVIOUR_AUTO &&
	       chg->user_aicr_ua == MT6375_CHG_AICR_MAX_UA &&
	       chg->user_cc_ua == chg->cc_max_ua &&
	       chg->user_cv_uv == chg->cv_max_uv;
}

/* What stops charging even before it is taken over */
static bool mt6375_chg_must_stop(struct mt6375_chg *chg)
{
	return chg->behaviour != POWER_SUPPLY_CHARGE_BEHAVIOUR_AUTO ||
	       chg->read_fails >= MT6375_CHG_MAX_READ_FAILS ||
	       chg->temp == MT6375_CHG_TEMP_HOT ||
	       chg->temp == MT6375_CHG_TEMP_COLD ||
	       chg->overvoltage || chg->conn_hot;
}

/* Not taken over yet: back to what the chip did before inhibit-charge */
static int mt6375_chg_release(struct mt6375_chg *chg)
{
	int ret;

	if (!chg->held || chg->fault || mt6375_chg_must_stop(chg))
		return 0;

	ret = mt6375_chg_check_boost(chg);
	if (ret)
		return min(ret, 0);

	ret = regmap_field_write(chg->fields[F_CHG_EN], chg->chg_en_before);
	if (!ret)
		chg->held = false;

	return ret;
}

/*
 * The way to stop charging in an emergency, so it does not wait for the work or
 * the gauge. It writes now, also during the boost: charging is off then anyway,
 * and this keeps it off for when the boost ends.
 */
static int mt6375_chg_set_behaviour(struct mt6375_chg *chg, int behaviour)
{
	switch (behaviour) {
	case POWER_SUPPLY_CHARGE_BEHAVIOUR_INHIBIT_CHARGE:
		if (!chg->taken_over && !chg->held) {
			if (regmap_field_read(chg->fields[F_CHG_EN],
					      &chg->chg_en_before))
				chg->chg_en_before = 0;
			chg->held = true;
		}
		chg->behaviour = behaviour;
		return mt6375_chg_stop_charging(chg);
	case POWER_SUPPLY_CHARGE_BEHAVIOUR_AUTO:
		chg->behaviour = behaviour;
		return mt6375_chg_release(chg);
	default:
		return -EINVAL;
	}
}

/*
 * User space can only ask for less than the limits, or stop charging. Without a
 * description of the battery the chip is not ours to change.
 */
static int mt6375_chg_set_property(struct power_supply *psy,
				   enum power_supply_property psp,
				   const union power_supply_propval *val)
{
	struct mt6375_chg *chg = power_supply_get_drvdata(psy);
	int ret = 0;

	mutex_lock(&chg->lock);
	if (!chg->can_control) {
		mutex_unlock(&chg->lock);
		return -EPERM;
	}

	switch (psp) {
	case POWER_SUPPLY_PROP_CHARGE_BEHAVIOUR:
		ret = mt6375_chg_set_behaviour(chg, val->intval);
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT:
		if (val->intval < MT6375_CHG_CC_MIN_UA ||
		    val->intval > chg->cc_max_ua)
			ret = -EINVAL;
		else
			chg->user_cc_ua = val->intval;
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE:
		if (val->intval < MT6375_CHG_CV_MIN_UV ||
		    val->intval > chg->cv_max_uv)
			ret = -EINVAL;
		else
			chg->user_cv_uv = val->intval;
		break;
	case POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT:
		if (val->intval < MT6375_CHG_AICR_MIN_UA ||
		    val->intval > MT6375_CHG_AICR_MAX_UA)
			ret = -EINVAL;
		else
			chg->user_aicr_ua = val->intval;
		break;
	default:
		ret = -EINVAL;
		break;
	}
	if (chg->dc_hold && !mt6375_dc_user_allows(chg)) {
		int stop_ret = mt6375_dc_set(chg, false);

		if (!ret)
			ret = stop_ret;
	}
	mutex_unlock(&chg->lock);

	/* Also after a failed write: the work tries it again */
	if (ret != -EINVAL)
		mod_delayed_work(system_freezable_wq, &chg->work, 0);

	return ret;
}

static int mt6375_chg_property_is_writeable(struct power_supply *psy,
					    enum power_supply_property psp)
{
	struct mt6375_chg *chg = power_supply_get_drvdata(psy);

	if (!chg->wants_control)
		return 0;

	switch (psp) {
	case POWER_SUPPLY_PROP_CHARGE_BEHAVIOUR:
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT:
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE:
	case POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT:
		return 1;
	default:
		return 0;
	}
}

static const enum power_supply_property mt6375_chg_properties[] = {
	POWER_SUPPLY_PROP_ONLINE,
	POWER_SUPPLY_PROP_STATUS,
	POWER_SUPPLY_PROP_CHARGE_TYPE,
	POWER_SUPPLY_PROP_HEALTH,
	POWER_SUPPLY_PROP_CHARGE_BEHAVIOUR,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT_MAX,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE_MAX,
	POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,
	POWER_SUPPLY_PROP_INPUT_VOLTAGE_LIMIT,
	POWER_SUPPLY_PROP_CHARGE_TERM_CURRENT,
};

static const struct power_supply_desc mt6375_chg_psy_desc = {
	.name = "mt6375-charger",
	.type = POWER_SUPPLY_TYPE_USB,
	.properties = mt6375_chg_properties,
	.num_properties = ARRAY_SIZE(mt6375_chg_properties),
	.charge_behaviours = BIT(POWER_SUPPLY_CHARGE_BEHAVIOUR_AUTO) |
			     BIT(POWER_SUPPLY_CHARGE_BEHAVIOUR_INHIBIT_CHARGE),
	.get_property = mt6375_chg_get_property,
	.set_property = mt6375_chg_set_property,
	.property_is_writeable = mt6375_chg_property_is_writeable,
};

/*
 * Taken as it is or not at all. A value over a limit, in this file or in the
 * device tree, is a mistake that must not reach the battery. Clamping would
 * hide it. A charge current under the USB default would not hold when nobody
 * says more.
 */
static int mt6375_chg_get_battery(struct mt6375_chg *chg)
{
	const struct linear_range *ieoc = &mt6375_chg_ranges[F_IEOC];
	struct power_supply_battery_info *info;
	int ret, cv, cc, term, ovp;

	ret = power_supply_get_battery_info(chg->psy, &info);
	if (ret)
		return ret;

	cv = info->constant_charge_voltage_max_uv;
	cc = info->constant_charge_current_max_ua;
	term = info->charge_term_current_ua;
	ovp = info->overvoltage_limit_uv;

	if (cv < MT6375_CHG_CV_MIN_UV || cv > MT6375_CHG_CV_MAX_UV ||
	    cc < MT6375_CHG_USB_UA || cc > MT6375_CHG_CC_MAX_UA ||
	    term < (int)ieoc->min ||
	    term > (int)linear_range_get_max_value(ieoc) ||
	    ovp <= cv || ovp > MT6375_CHG_OVP_MAX_UV ||
	    info->temp_min == INT_MIN || info->temp_max == INT_MAX ||
	    info->temp_min < MT6375_CHG_TEMP_MIN ||
	    info->temp_max > MT6375_CHG_TEMP_MAX ||
	    info->temp_min >= info->temp_max) {
		ret = -EINVAL;
		goto out;
	}

	chg->cv_max_uv = cv;
	chg->cc_max_ua = cc;
	chg->ieoc_ua = term;
	chg->ovp_uv = ovp;
	chg->temp_cold = info->temp_min;
	chg->temp_hot = info->temp_max;

	chg->user_cv_uv = chg->cv_max_uv;
	chg->user_cc_ua = chg->cc_max_ua;
	chg->user_aicr_ua = MT6375_CHG_AICR_MAX_UA;

out:
	power_supply_put_battery_info(chg->psy, info);

	return ret;
}

/*
 * Every write of a limit goes through here. The callers already stay under the
 * maximum, so getting over it means a bug, which must not reach the battery.
 */
static int mt6375_chg_set_limit(struct mt6375_chg *chg,
				enum mt6375_chg_field fd, unsigned int val)
{
	const struct linear_range *r = &mt6375_chg_ranges[fd];
	unsigned int max, sel;

	switch (fd) {
	case F_CV:
		max = MT6375_CHG_CV_MAX_UV;
		break;
	case F_CC:
		max = MT6375_CHG_CC_MAX_UA;
		break;
	case F_IAICR:
		max = MT6375_CHG_AICR_MAX_UA;
		break;
	default:
		max = linear_range_get_max_value(r);
		break;
	}
	if (WARN_ON(val > max))
		return -ERANGE;

	/* Rounds down, which is the safe way for all of these */
	linear_range_get_selector_within(r, val, &sel);

	return regmap_field_write(chg->fields[fd], sel);
}

/* Back to what the bootloader sets, for when nobody is watching the battery */
static void mt6375_chg_set_unsupervised(struct mt6375_chg *chg)
{
	unsigned int input = MT6375_CHG_USB_UA;
	int i, cc, aicr;

	/* A connector that is too hot stays at the lowest */
	if (chg->conn_hot)
		input = MT6375_CHG_AICR_MIN_UA;

	/* Either one helps without the other, and nothing comes back later */
	for (i = 0; i < 2; i++) {
		cc = mt6375_chg_set_limit(chg, F_CC, MT6375_CHG_USB_UA);
		aicr = mt6375_chg_set_limit(chg, F_IAICR, input);
		if (!cc && !aicr)
			return;
	}

	dev_err(chg->dev, "Failed to lower the charge current\n");
}

/*
 * Only an actual reading counts. A gauge that is not there yet is a failed
 * read, and it is looked up each time because it may be a module that comes and
 * goes. -ERANGE says that it is there but makes no sense, with a value out of
 * range or with a temperature and no voltage.
 */
static int mt6375_chg_read_battery(struct mt6375_chg *chg, int *temp, int *uv)
{
	union power_supply_propval val;
	struct power_supply *gauge;
	int ret;

	gauge = power_supply_get_by_reference(dev_fwnode(chg->dev),
					      "mediatek,fuel-gauge");
	if (IS_ERR_OR_NULL(gauge))
		return -ENODEV;

	ret = power_supply_get_property(gauge, POWER_SUPPLY_PROP_TEMP, &val);
	if (ret)
		goto out;
	*temp = val.intval / 10;

	ret = -ERANGE;
	if (*temp < MT6375_CHG_TEMP_SANE_MIN ||
	    *temp > MT6375_CHG_TEMP_SANE_MAX)
		goto out;

	if (power_supply_get_property(gauge, POWER_SUPPLY_PROP_VOLTAGE_NOW,
				      &val))
		goto out;
	*uv = val.intval;
	if (*uv < MT6375_CHG_VBAT_SANE_MIN_UV ||
	    *uv > MT6375_CHG_VBAT_SANE_MAX_UV)
		goto out;

	ret = 0;
out:
	power_supply_put(gauge);

	return ret;
}

/* The same steps as the stock JEITA state machine, with its thresholds */
static enum mt6375_chg_temp mt6375_chg_next_temp(struct mt6375_chg *chg,
						 int temp)
{
	if (temp >= chg->temp_hot)
		return MT6375_CHG_TEMP_HOT;
	if (chg->temp == MT6375_CHG_TEMP_HOT &&
	    temp >= chg->temp_hot - MT6375_CHG_TEMP_HYST)
		return MT6375_CHG_TEMP_HOT;
	if (temp < chg->temp_cold)
		return MT6375_CHG_TEMP_COLD;
	if (chg->temp == MT6375_CHG_TEMP_COLD &&
	    temp <= chg->temp_cold + MT6375_CHG_TEMP_HYST)
		return MT6375_CHG_TEMP_COLD;
	if (temp > MT6375_CHG_TEMP_WARM)
		return MT6375_CHG_TEMP_WARM_RANGE;
	if (chg->temp == MT6375_CHG_TEMP_WARM_RANGE &&
	    temp >= MT6375_CHG_TEMP_WARM - MT6375_CHG_TEMP_HYST)
		return MT6375_CHG_TEMP_WARM_RANGE;

	return MT6375_CHG_TEMP_NORMAL;
}

/*
 * The USB port says how much it can give, which goes above the USB default only
 * with the Type-C current or a PD contract. BC1.2 stays unused: it would take
 * D+ and D- away from the USB controller.
 */
static int mt6375_chg_input_limit(struct mt6375_chg *chg,
				   struct mt6375_chg_reading *now)
{
	union power_supply_propval val;
	struct power_supply *port;
	int limit = MT6375_CHG_USB_UA;
	int max_ua;

	if (chg->rdev)
		port = pps_port_get(chg->dev, "mediatek,usb-port", false);
	else
		port = power_supply_get_by_reference(dev_fwnode(chg->dev),
						     "mediatek,usb-port");
	if (IS_ERR_OR_NULL(port))
		return limit;

	if (power_supply_get_property(port, POWER_SUPPLY_PROP_ONLINE, &val))
		goto put_port;
	now->port_online = val.intval;
	if (chg->pump &&
	    !power_supply_get_property(port, POWER_SUPPLY_PROP_USB_TYPE, &val))
		now->port_pps = val.intval == POWER_SUPPLY_USB_TYPE_PD_PPS ||
				val.intval == POWER_SUPPLY_USB_TYPE_PD_PPS_SPR_AVS;

	if (now->port_online != 1 ||
	    power_supply_get_property(port, POWER_SUPPLY_PROP_VOLTAGE_NOW, &val))
		goto put_port;

	switch (val.intval) {
	case MT6375_CHG_USB_UV:
		max_ua = MT6375_CHG_AICR_MAX_UA;
		break;
	case 9000000:
		max_ua = 2000000;
		break;
	default:
		goto put_port;
	}

	if (!power_supply_get_property(port, POWER_SUPPLY_PROP_CURRENT_MAX, &val))
		limit = clamp(val.intval, MT6375_CHG_USB_UA, max_ua);

put_port:
	if (chg->rdev)
		pps_port_put(port);
	else
		power_supply_put(port);

	return limit;
}

/*
 * The settings stock makes at its probe that matter here. The limits go first:
 * they share their registers with ILIM_EN and VREC, and the core driver refuses
 * any write that carries a value over the maximum.
 */
static int mt6375_chg_take_over(struct mt6375_chg *chg, int cv_uv)
{
	int ret;

	ret = mt6375_chg_set_limit(chg, F_IAICR, MT6375_CHG_USB_UA);
	if (ret)
		return ret;

	ret = mt6375_chg_set_limit(chg, F_CC, MT6375_CHG_USB_UA);
	if (ret)
		return ret;

	ret = mt6375_chg_set_limit(chg, F_CV, cv_uv);
	if (ret)
		return ret;

	ret = regmap_field_write(chg->fields[F_ILIM_EN], 0);
	if (ret)
		return ret;

	ret = regmap_field_write(chg->fields[F_VREC], MT6375_CHG_VREC_200MV);
	if (ret)
		return ret;

	ret = regmap_field_write(chg->fields[F_CHG_TMR], MT6375_CHG_TMR_10H);
	if (ret)
		return ret;

	ret = regmap_field_write(chg->fields[F_CHG_TMR_EN], 1);
	if (ret)
		return ret;

	ret = mt6375_chg_set_limit(chg, F_IEOC, chg->ieoc_ua);
	if (ret)
		return ret;

	ret = regmap_field_write(chg->fields[F_TE], 1);
	if (ret)
		return ret;

	/* Stock turns it off at probe too and never turns it on here */
	return regmap_field_write(chg->fields[F_WDT_EN], 0);
}

/*
 * Before taking over, a gauge that cannot be read says nothing: it may just not
 * be there yet, and the chip goes on as the bootloader set it. One that keeps
 * making no sense is another matter. Taking that as no reading would stop
 * charging at 99 C and not at 101 C. It stays stopped until a good reading.
 */
static void mt6375_chg_before_take_over(struct mt6375_chg *chg, int err,
					int temp, int vbat)
{
	unsigned int pwr_rdy;
	int ret;

	if (err != -ERANGE) {
		if (!chg->gauge_warned)
			dev_warn(chg->dev, "Cannot read the fuel gauge: %d, not taking over charging\n",
				 err);
		chg->gauge_warned = true;
	} else if (chg->read_fails < MT6375_CHG_MAX_READ_FAILS &&
		   ++chg->read_fails == MT6375_CHG_MAX_READ_FAILS) {
		dev_err(chg->dev, "Fuel gauge makes no sense (%d C, %d uV), stopping charging\n",
			temp, vbat);
	}

	if (chg->fault &&
	    !regmap_field_read(chg->fields[F_ST_PWR_RDY], &pwr_rdy) && !pwr_rdy)
		chg->fault = false;

	/* The work stays away during the boost, and this comes round again */
	if (mt6375_chg_check_boost(chg) > 0)
		return;

	if (mt6375_chg_must_stop(chg))
		ret = mt6375_chg_stop_charging(chg);
	else
		ret = mt6375_chg_release(chg);

	if (ret && !chg->setup_failed)
		dev_err(chg->dev, "Failed to set charging: %d\n", ret);
	chg->setup_failed = ret != 0;
}

static void mt6375_chg_update_battery(struct mt6375_chg *chg, int temp,
				      int vbat)
{
	enum mt6375_chg_temp next = mt6375_chg_next_temp(chg, temp);

	if (next != chg->temp)
		dev_info(chg->dev, "Battery at %d C, temperature state %d\n",
			 temp, next);
	chg->temp = next;
	chg->gauge_lost = false;
	chg->read_fails = 0;

	if (vbat >= chg->ovp_uv) {
		if (!chg->overvoltage)
			dev_err(chg->dev, "Battery at %d uV, stopping charging\n",
				vbat);
		chg->overvoltage = true;
	}

	/* The gauge can be wrong in range too. One low value is not enough */
	if (chg->overvoltage && vbat < chg->cv_max_uv - MT6375_CHG_VREC_UV)
		chg->ovp_clear++;
	else
		chg->ovp_clear = 0;
	if (chg->ovp_clear >= MT6375_CHG_MAX_READ_FAILS)
		chg->overvoltage = false;
}

/* Read the processed thermistor temperature outside of the charger lock. */
static int mt6375_chg_read_connector(struct mt6375_chg *chg, int *temp)
{
	int ret;

	if (!chg->connector_temp)
		return 0;

	ret = iio_read_channel_processed(chg->connector_temp, temp);
	if (ret)
		return ret;

	return *temp <= MT6375_CHG_CONN_OPEN_MC ? -ERANGE : 0;
}

/*
 * Stop charging and limit input current until the connector has cooled.
 * An unreadable sensor holds the current state and caps input at USB default.
 */
static void mt6375_chg_update_connector(struct mt6375_chg *chg,
					const struct mt6375_chg_reading *now)
{
	bool hot = chg->conn_hot;

	if (!chg->connector_temp)
		return;

	scoped_guard(mutex, &chg->boost_lock)
		if (chg->boost)
			return;

	if (now->conn_err) {
		if (!chg->conn_unknown)
			dev_warn(chg->dev, "Cannot read the USB connector temperature: %d, keeping the input at the USB default\n",
				 now->conn_err);
		chg->conn_unknown = true;
		chg->conn_clear = 0;
		return;
	}

	if (chg->conn_unknown)
		dev_info(chg->dev, "USB connector temperature is back: %d mC\n",
			 now->conn_temp);
	chg->conn_unknown = false;

	/* One low value is not enough, as with the overvoltage */
	if (now->conn_temp >= MT6375_CHG_CONN_COOL_MC)
		chg->conn_clear = 0;
	else if (hot)
		chg->conn_clear++;

	if (now->conn_temp >= MT6375_CHG_CONN_HOT_MC)
		hot = true;
	else if (chg->conn_clear >= MT6375_CHG_MAX_READ_FAILS)
		hot = false;

	if (hot == chg->conn_hot)
		return;

	chg->conn_hot = hot;
	chg->conn_clear = 0;
	if (hot)
		dev_err(chg->dev, "USB connector at %d mC, limiting input\n",
			now->conn_temp);
	else
		dev_info(chg->dev, "USB connector down to %d mC, input back\n",
			 now->conn_temp);
}

static bool mt6375_dc_want(struct mt6375_chg *chg,
			   const struct mt6375_chg_reading *now,
			   bool present, bool active)
{
	union power_supply_propval health;

	if (chg->dc_started && !active) {
		chg->dc_started = false;
		chg->dc_retry_at = jiffies + msecs_to_jiffies(MT6375_DC_RETRY_MS);
		if (!power_supply_get_property(chg->pump, POWER_SUPPLY_PROP_HEALTH, &health)) {
			if (health.intval == POWER_SUPPLY_HEALTH_GOOD)
				chg->dc_done = true;
			if (health.intval == POWER_SUPPLY_HEALTH_UNKNOWN && chg->dc_attempts)
				chg->dc_attempts--;
		}
	}

	/* A PD hard reset can drop VBUS briefly without removing the source. */
	if (present) {
		chg->dc_detached = false;
	} else if (!chg->dc_detached) {
		chg->dc_detached_at = jiffies;
		chg->dc_detached = true;
	} else if (time_after_eq(jiffies, chg->dc_detached_at +
				 msecs_to_jiffies(MT6375_DC_DETACH_MS))) {
		chg->dc_attempts = 0;
		chg->dc_session = false;
		chg->dc_done = false;
		chg->dc_retry_at = jiffies;
	}

	if (!now->err && now->vbat_uv < 3900000)
		chg->dc_done = false;

	if (!present || !now->port_pps || now->err || now->conn_err ||
	    chg->fault || chg->overvoltage || chg->conn_hot ||
	    chg->temp != MT6375_CHG_TEMP_NORMAL || !mt6375_dc_user_allows(chg) ||
	    now->temp < 15 || now->temp >= 38 || now->conn_temp >= 50000)
		return false;

	if (chg->dc_session && time_after_eq(jiffies, chg->dc_first_at +
					     msecs_to_jiffies(MT6375_DC_SESSION_MS)))
		return false;

	if (active)
		return true;

	return now->port_online == 1 && now->temp >= 16 && now->temp <= 36 &&
	       now->conn_temp <= 45000 && now->vbat_uv >= 3500000 &&
	       now->vbat_uv < 4150000 && !chg->dc_done &&
	       chg->dc_attempts < MT6375_DC_MAX_ATTEMPTS &&
	       time_after_eq(jiffies, chg->dc_retry_at);
}

static bool mt6375_dc_update(struct mt6375_chg *chg,
			     const struct mt6375_chg_reading *now, bool pwr_rdy)
{
	union power_supply_propval online;
	bool active, want;

	if (!chg->pump)
		return false;

	if (power_supply_get_property(chg->pump, POWER_SUPPLY_PROP_ONLINE, &online)) {
		/* Keep the buck off until the pump acknowledges the stop. */
		chg->dc_hold = mt6375_dc_set(chg, false) != 0;
		return false;
	}
	active = online.intval;
	want = mt6375_dc_want(chg, now, pwr_rdy && now->port_online, active);
	if (active && !chg->dc_started)
		want = false;
	if (active && !want)
		active = mt6375_dc_set(chg, false) != 0;

	chg->dc_hold = active || want;
	return want && !active;
}

static int mt6375_dc_start(struct mt6375_chg *chg)
{
	unsigned int enable, aicr;
	int ret;

	ret = regmap_field_read(chg->fields[F_CHG_EN], &enable);
	if (ret)
		return ret;
	ret = regmap_field_read(chg->fields[F_IAICR], &aicr);
	if (ret)
		return ret;
	if (enable || linear_range_get_value(&mt6375_chg_ranges[F_IAICR],
					     aicr, &aicr) || aicr > MT6375_DC_INPUT_UA)
		return -EIO;

	ret = mt6375_dc_set(chg, true);
	if (ret)
		return ret;

	chg->dc_started = true;
	chg->dc_attempts++;
	if (!chg->dc_session) {
		chg->dc_session = true;
		chg->dc_first_at = jiffies;
	}

	return 0;
}

static void mt6375_chg_control(struct mt6375_chg *chg,
			       const struct mt6375_chg_reading *now)
{
	bool charge, new_source, first = !chg->taken_over;
	bool start_pump;
	int cv, cc, aicr, ret = now->err, stop_ret = 0;
	unsigned int pwr_rdy, stat;

	if (ret && !chg->taken_over) {
		mt6375_chg_before_take_over(chg, ret, now->temp, now->vbat_uv);
		return;
	}

	if (!ret) {
		mt6375_chg_update_battery(chg, now->temp, now->vbat_uv);
	} else {
		/* The last temperature holds for now, and VBUS needs care */
		if (chg->read_fails < MT6375_CHG_MAX_READ_FAILS)
			chg->read_fails++;
		if (chg->read_fails == MT6375_CHG_MAX_READ_FAILS) {
			if (!chg->gauge_lost)
				dev_err(chg->dev, "Lost the fuel gauge (%d), stopping charging\n",
					ret);
			chg->gauge_lost = true;
		}
	}

	/* The chip uses these registers differently while it sources VBUS */
	ret = mt6375_chg_check_boost(chg);
	if (ret < 0)
		goto stop;
	if (ret)
		return;

	ret = regmap_field_read(chg->fields[F_IC_STAT], &stat);
	if (ret)
		goto stop;
	if (stat == MT6375_IC_STAT_OTG)
		return;

	cv = min(chg->cv_max_uv, chg->user_cv_uv);
	if (chg->temp != MT6375_CHG_TEMP_NORMAL || chg->gauge_lost)
		cv = min(cv, MT6375_CHG_CV_WARM_UV);

	if (!chg->taken_over) {
		ret = mt6375_chg_take_over(chg, cv);
		if (ret)
			goto stop;
		chg->taken_over = true;
		chg->held = false;
		dev_info(chg->dev, "Took over charging\n");
	}

	ret = regmap_field_read(chg->fields[F_ST_PWR_RDY], &pwr_rdy);
	if (ret)
		goto stop;

	/*
	 * A fault at a new source is from before it. Any other stays until the
	 * source goes: nothing else may start the safety timer anew. That goes
	 * for one found on taking over too, with the source already there.
	 */
	new_source = pwr_rdy && !chg->pwr_rdy && !first;
	if (!pwr_rdy)
		chg->fault = false;
	else if (!new_source && stat == MT6375_CHG_STAT_FAULT)
		mt6375_chg_check_fault(chg);

	start_pump = mt6375_dc_update(chg, now, pwr_rdy);

	/* Stock changes this one with VBUS. It drains the rail after VBUS */
	ret = regmap_field_write(chg->fields[F_BLEED_DIS_EN], !pwr_rdy);
	if (ret)
		goto stop;

	charge = (chg->temp == MT6375_CHG_TEMP_NORMAL ||
		  chg->temp == MT6375_CHG_TEMP_WARM_RANGE) &&
		 !chg->gauge_lost && !chg->overvoltage && !chg->fault &&
		 !chg->conn_hot &&
		 chg->behaviour == POWER_SUPPLY_CHARGE_BEHAVIOUR_AUTO &&
		 !chg->dc_hold;

	aicr = pwr_rdy ? now->port_ua : MT6375_CHG_USB_UA;
	aicr = min(aicr, chg->user_aicr_ua);
	if (chg->dc_hold)
		aicr = min(aicr, MT6375_DC_INPUT_UA);
	if (chg->conn_hot)
		aicr = MT6375_CHG_AICR_MIN_UA;
	else if (!chg->connector_temp || chg->conn_unknown)
		aicr = min(aicr, MT6375_CHG_USB_UA);

	/* Stays low with charging off, in case turning it off fails */
	cc = MT6375_CHG_USB_UA;
	if (charge && aicr > MT6375_CHG_USB_UA)
		cc = chg->cc_max_ua;
	cc = min(cc, chg->user_cc_ua);

	/*
	 * Only turning charging off and on starts the safety timer anew for the
	 * chip. A new source does that, as on stock. The limits below still
	 * help if turning it off fails.
	 */
	if (!charge || (new_source && stat == MT6375_CHG_STAT_FAULT))
		stop_ret = regmap_field_write(chg->fields[F_CHG_EN], 0);
	chg->pwr_rdy = pwr_rdy;

	ret = mt6375_chg_set_limit(chg, F_CV, cv);
	if (ret)
		goto stop;

	ret = mt6375_chg_set_limit(chg, F_CC, cc);
	if (ret)
		goto stop;

	ret = mt6375_chg_set_limit(chg, F_IAICR, aicr);
	if (ret)
		goto stop;

	if (charge) {
		ret = regmap_field_write(chg->fields[F_CHG_EN], 1);
		if (ret)
			goto stop;

		/*
		 * The chip ends a charge on a low current alone, anywhere above
		 * where charging comes back. The current as a source comes up
		 * does that, at 73 % here, and it then stays "full" with the
		 * source carrying the system. A charge that ended for real did
		 * so at the voltage limit.
		 */
		if (!now->err && now->vbat_uv < cv - MT6375_CHG_EOC_MARGIN_UV &&
		    (stat == MT6375_CHG_STAT_EOC ||
		     stat == MT6375_CHG_STAT_BKGND ||
		     stat == MT6375_CHG_STAT_DONE)) {
			ret = regmap_field_write(chg->fields[F_EOC_RST], 1);
			if (ret)
				goto stop;
		}
	}

	ret = stop_ret;
	if (ret)
		goto stop;

	if (start_pump) {
		ret = mt6375_dc_start(chg);
		if (ret) {
			chg->dc_retry_at = jiffies + msecs_to_jiffies(MT6375_DC_RETRY_MS);
			goto stop;
		}
	}

	chg->setup_failed = false;

	return;

stop:
	/*
	 * A limit may be stale now. With taking over unfinished this is still
	 * safe. The next round tries it all again.
	 */
	if (!chg->setup_failed)
		dev_err(chg->dev, "Failed to set up charging: %d\n", ret);
	chg->setup_failed = true;
	mt6375_dc_set(chg, false);
	mt6375_chg_stop_charging(chg);
}

static void mt6375_chg_work(struct work_struct *work)
{
	struct mt6375_chg *chg = container_of(to_delayed_work(work),
					      struct mt6375_chg, work);
	struct mt6375_chg_reading now = { };
	unsigned long events;
	int health, poll_ms = MT6375_CHG_POLL_MS;

	/* A slow gauge must not hold up inhibit-charge or the boost */
	now.err = mt6375_chg_read_battery(chg, &now.temp, &now.vbat_uv);
	now.port_ua = mt6375_chg_input_limit(chg, &now);
	now.conn_err = mt6375_chg_read_connector(chg, &now.conn_temp);

	mutex_lock(&chg->lock);
	health = mt6375_chg_health(chg);
	events = xchg(&chg->irq_events, 0);
	if (events & BIT(MT6375_CHG_IRQ_TIMEOUT) ||
	    (events & BIT(MT6375_CHG_IRQ_VBUS_OV) && chg->dc_hold))
		chg->fault = true;
	mt6375_chg_update_connector(chg, &now);
	mt6375_chg_control(chg, &now);
	if (chg->dc_hold || (chg->dc_detached && chg->dc_session))
		poll_ms = MT6375_DC_POLL_MS;
	if (health != mt6375_chg_health(chg))
		power_supply_changed(chg->psy);
	mutex_unlock(&chg->lock);

	queue_delayed_work(system_freezable_wq, &chg->work,
			   msecs_to_jiffies(poll_ms));
}

/* What the bootloader left. It is the first thing to know about a new board */
static void mt6375_chg_log_state(struct mt6375_chg *chg)
{
	unsigned int en, buck, hz, wdt, bat_comp;
	int cv, ichg, aicr;

	if (mt6375_chg_get_limit(chg, F_CV, &cv) ||
	    mt6375_chg_get_limit(chg, F_CC, &ichg) ||
	    mt6375_chg_get_limit(chg, F_IAICR, &aicr) ||
	    regmap_field_read(chg->fields[F_CHG_EN], &en) ||
	    regmap_field_read(chg->fields[F_BUCK_EN], &buck) ||
	    regmap_field_read(chg->fields[F_HZ], &hz) ||
	    regmap_field_read(chg->fields[F_WDT_EN], &wdt) ||
	    regmap_read(chg->regmap, MT6375_REG_BAT_COMP, &bat_comp))
		return;

	dev_info(chg->dev, "CV %d uV, ICHG %d uA, AICR %d uA, CHG_EN %u, BUCK_EN %u, HZ %u, WDT_EN %u, BAT_COMP 0x%02x\n",
		 cv, ichg, aicr, en, buck, hz, wdt, bat_comp);
}

static irqreturn_t mt6375_chg_vbus_irq(int irq, void *data)
{
	struct mt6375_chg *chg = data;

	/* Does nothing when the work never started */
	mod_delayed_work(system_freezable_wq, &chg->work, 0);
	power_supply_changed(chg->psy);

	return IRQ_HANDLED;
}

static irqreturn_t mt6375_chg_vbus_ov_irq(int irq, void *data)
{
	struct mt6375_chg *chg = data;

	dev_err(chg->dev, "VBUS over voltage\n");
	set_bit(MT6375_CHG_IRQ_VBUS_OV, &chg->irq_events);
	mod_delayed_work(system_freezable_wq, &chg->work, 0);
	power_supply_changed(chg->psy);

	return IRQ_HANDLED;
}

static irqreturn_t mt6375_chg_tout_irq(int irq, void *data)
{
	struct mt6375_chg *chg = data;

	dev_err(chg->dev, "Charging safety timer expired\n");
	set_bit(MT6375_CHG_IRQ_TIMEOUT, &chg->irq_events);
	mod_delayed_work(system_freezable_wq, &chg->work, 0);
	power_supply_changed(chg->psy);

	return IRQ_HANDLED;
}

/* The core driver gives these only when it has an interrupt itself */
static int mt6375_chg_init_irqs(struct platform_device *pdev)
{
	static const struct {
		const char *name;
		irq_handler_t handler;
	} irqs[] = {
		{ "pwr_rdy", mt6375_chg_vbus_irq },
		{ "detach", mt6375_chg_vbus_irq },
		{ "vbus_ov", mt6375_chg_vbus_ov_irq },
		{ "chg_tout", mt6375_chg_tout_irq },
	};
	struct mt6375_chg *chg = platform_get_drvdata(pdev);
	int i, irq, ret;

	for (i = 0; i < ARRAY_SIZE(irqs); i++) {
		irq = platform_get_irq_byname_optional(pdev, irqs[i].name);
		if (irq == -ENXIO)
			continue;
		if (irq < 0)
			return irq;

		ret = devm_request_threaded_irq(chg->dev, irq, NULL,
						irqs[i].handler, IRQF_ONESHOT,
						irqs[i].name, chg);
		if (ret)
			return dev_err_probe(chg->dev, ret,
					     "Failed to request %s\n",
					     irqs[i].name);
	}

	return 0;
}

static int mt6375_chg_stop_control(struct mt6375_chg *chg)
{
	int ret;

	disable_delayed_work_sync(&chg->work);

	mutex_lock(&chg->lock);
	ret = mt6375_dc_set(chg, false);
	if (!ret)
		chg->dc_hold = false;
	if (!ret && mt6375_chg_check_boost(chg) <= 0 && chg->taken_over)
		mt6375_chg_set_unsupervised(chg);
	mutex_unlock(&chg->lock);

	return ret;
}

static void mt6375_chg_release_control(void *data)
{
	struct mt6375_chg *chg = data;
	union power_supply_propval inhibit = {
		.intval = POWER_SUPPLY_CHARGE_BEHAVIOUR_INHIBIT_CHARGE,
	};
	int ret;

	ret = mt6375_chg_stop_control(chg);
	if (ret) {
		dev_warn(chg->dev, "Direct charge stop pending: %d\n", ret);
		/* Stop using the port before its supplier can unbind. */
		mutex_lock(&chg->lock);
		power_supply_set_property(chg->pump, POWER_SUPPLY_PROP_CHARGE_BEHAVIOUR,
					   &inhibit);
		mutex_unlock(&chg->lock);
	}
}

static int mt6375_chg_port_changed(struct notifier_block *nb,
				   unsigned long event, void *data)
{
	struct mt6375_chg *chg = container_of(nb, struct mt6375_chg, port_nb);
	struct power_supply *psy = data;

	if (event == PSY_EVENT_PROP_CHANGED &&
	    (psy == chg->pump || psy == chg->dc_port ||
	     (!chg->dc_port && psy->desc->type == POWER_SUPPLY_TYPE_USB)))
		mod_delayed_work(system_freezable_wq, &chg->work, 0);

	return NOTIFY_OK;
}

static void mt6375_chg_port_unwatch(void *data)
{
	struct mt6375_chg *chg = data;

	power_supply_unreg_notifier(&chg->port_nb);
}

static void mt6375_chg_start_work(struct mt6375_chg *chg)
{
	enable_delayed_work(&chg->work);
	queue_delayed_work(system_freezable_wq, &chg->work, 0);
}

static struct power_supply *mt6375_dc_supplier(struct device *dev,
						const char *property)
{
	struct power_supply *psy;

	psy = devm_power_supply_get_by_reference(dev, property);
	if (IS_ERR(psy))
		return psy;
	if (!psy)
		return ERR_PTR(-EPROBE_DEFER);
	if (!device_link_add(dev, psy->dev.parent, DL_FLAG_AUTOREMOVE_CONSUMER))
		return ERR_PTR(-ENODEV);

	return psy;
}

static int mt6375_chg_init_control(struct mt6375_chg *chg, bool has_otg)
{
	struct device *dev = chg->dev;
	struct power_supply *gauge;
	int ret = -ENOENT;

	if (chg->wants_control) {
		ret = mt6375_chg_get_battery(chg);
		if (ret)
			dev_err(dev, "Unusable battery description: %d\n", ret);
	}

	if (ret) {
		dev_info(dev, "Leaving charging as the bootloader set it\n");
		return 0;
	}

	if (device_property_present(dev, "io-channels")) {
		chg->connector_temp = devm_iio_channel_get(dev, "connector");
		if (IS_ERR(chg->connector_temp))
			return dev_err_probe(dev, PTR_ERR(chg->connector_temp),
					     "Failed to get connector temperature\n");
	}

	if (device_property_present(dev, "mediatek,charge-pump")) {
		if (!chg->connector_temp)
			return -EINVAL;

		chg->pump = mt6375_dc_supplier(dev, "mediatek,charge-pump");
		if (IS_ERR(chg->pump))
			return dev_err_probe(dev, PTR_ERR(chg->pump), "Charge pump unavailable\n");
		if (!has_otg) {
			chg->dc_port = mt6375_dc_supplier(dev, "mediatek,usb-port");
			if (IS_ERR(chg->dc_port))
				return dev_err_probe(dev, PTR_ERR(chg->dc_port),
						     "PPS port unavailable\n");
		}
		gauge = mt6375_dc_supplier(dev, "mediatek,fuel-gauge");
		if (IS_ERR(gauge))
			return dev_err_probe(dev, PTR_ERR(gauge), "PPS fuel gauge unavailable\n");
		chg->dc_retry_at = jiffies;
	}

	ret = devm_add_action_or_reset(dev, mt6375_chg_release_control, chg);
	if (ret)
		return ret;

	if (device_property_present(dev, "mediatek,usb-port")) {
		chg->port_nb.notifier_call = mt6375_chg_port_changed;
		ret = power_supply_reg_notifier(&chg->port_nb);
		if (ret)
			return ret;
		ret = devm_add_action_or_reset(dev, mt6375_chg_port_unwatch, chg);
		if (ret)
			return ret;
	}

	mutex_lock(&chg->lock);
	chg->can_control = true;
	mutex_unlock(&chg->lock);

	return 0;
}

static int mt6375_chg_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct power_supply_config psy_cfg = { };
	struct regulator_config cfg = { };
	struct device_node *otg __free(device_node) = NULL;
	struct mt6375_chg *chg;
	int ret;

	chg = devm_kzalloc(dev, sizeof(*chg), GFP_KERNEL);
	if (!chg)
		return -ENOMEM;

	chg->dev = dev;
	mutex_init(&chg->lock);
	mutex_init(&chg->boost_lock);
	/* It starts last, so that a failed probe leaves the chip alone */
	INIT_DELAYED_WORK(&chg->work, mt6375_chg_work);
	disable_delayed_work(&chg->work);
	chg->behaviour = POWER_SUPPLY_CHARGE_BEHAVIOUR_AUTO;
	chg->cv_max_uv = MT6375_CHG_CV_MAX_UV;
	chg->cc_max_ua = MT6375_CHG_CC_MAX_UA;
	chg->regmap = dev_get_regmap(dev->parent, NULL);
	if (!chg->regmap)
		return dev_err_probe(dev, -ENODEV, "Failed to get regmap\n");

	ret = devm_regmap_field_bulk_alloc(dev, chg->regmap, chg->fields,
					   mt6375_chg_reg_fields, F_MAX);
	if (ret)
		return dev_err_probe(dev, ret,
				     "Failed to allocate the fields\n");

	mt6375_chg_log_state(chg);

	otg = of_get_available_child_by_name(dev->of_node, "usb-otg-vbus-regulator");
	if (otg) {
		if (device_property_present(dev, "mediatek,charge-pump") &&
		    !of_property_present(otg, "vbus-switch-supply"))
			return -EINVAL;

		/* Recover a boost left running by a reset during OTG. */
		ret = regmap_test_bits(chg->regmap, MT6375_REG_CHG_TOP1, MT6375_OTG_EN);
		if (ret > 0) {
			ret = regmap_clear_bits(chg->regmap, MT6375_REG_CHG_TOP1, MT6375_OTG_EN);
			if (!ret)
				ret = mt6375_chg_set_boost_params(chg, false);
		}
		if (ret)
			return dev_err_probe(dev, ret, "Failed to check the boot VBUS state\n");
	}

	/* Decides which attributes are writable, so this comes before that */
	chg->wants_control =
		fwnode_property_present(dev_fwnode(dev), "monitored-battery") &&
		fwnode_property_present(dev_fwnode(dev), "mediatek,fuel-gauge");

	psy_cfg.drv_data = chg;
	psy_cfg.fwnode = dev_fwnode(dev);
	chg->psy = devm_power_supply_register(dev, &mt6375_chg_psy_desc,
					      &psy_cfg);
	if (IS_ERR(chg->psy))
		return dev_err_probe(dev, PTR_ERR(chg->psy),
				     "Failed to register the power supply\n");

	platform_set_drvdata(pdev, chg);

	ret = mt6375_chg_init_control(chg, !!otg);
	if (ret)
		return ret;

	ret = mt6375_chg_init_irqs(pdev);
	if (ret)
		return ret;

	/* A port may start sourcing as soon as the regulator is published. */
	if (otg) {
		cfg.dev = dev;
		cfg.driver_data = chg;
		cfg.regmap = chg->regmap;
		chg->rdev = devm_regulator_register(dev, &mt6375_otg_desc, &cfg);
		if (IS_ERR(chg->rdev))
			return dev_err_probe(dev, PTR_ERR(chg->rdev),
					     "Failed to register the OTG regulator\n");
	}

	if (chg->can_control)
		mt6375_chg_start_work(chg);

	return 0;
}

/* The stock kernel too turns VBUS off on its way down */
static void mt6375_chg_shutdown(struct platform_device *pdev)
{
	struct mt6375_chg *chg = platform_get_drvdata(pdev);
	int i, ret = 0;

	/* Nothing comes back to try again */
	for (i = 0; chg->rdev && i < 2; i++) {
		ret = regulator_is_enabled_regmap(chg->rdev);
		if (!ret)
			break;

		ret = mt6375_otg_disable(chg->rdev);
		if (!ret)
			break;
	}
	if (ret)
		dev_err(chg->dev, "Failed to turn off the boost: %d\n", ret);

	if (chg->can_control)
		mt6375_chg_release_control(chg);
}

/*
 * The work does not run in suspend, so nothing would follow the temperature,
 * and charging stops until resume once it is taken over. Stock wakes every 10
 * seconds to look instead. Before that it stops if it should have already. The
 * boost is no exception, as it can end with the system asleep: only CHG_EN
 * changes, and the work turns that on again after the boost. If this fails the
 * system must stay up, and no resume comes to start the work again.
 */
static int mt6375_chg_suspend(struct device *dev)
{
	struct mt6375_chg *chg = dev_get_drvdata(dev);
	int ret = 0;

	if (!chg->can_control)
		return 0;

	ret = mt6375_chg_stop_control(chg);
	if (ret) {
		dev_err(dev, "Failed to stop direct charging: %d\n", ret);
		mt6375_chg_start_work(chg);
		return ret;
	}

	mutex_lock(&chg->lock);
	if (chg->taken_over || mt6375_chg_must_stop(chg))
		ret = mt6375_chg_stop_charging(chg);
	mutex_unlock(&chg->lock);

	if (ret) {
		dev_err(dev, "Failed to stop charging: %d\n", ret);
		mt6375_chg_start_work(chg);
	}

	return ret;
}

static int mt6375_chg_resume(struct device *dev)
{
	struct mt6375_chg *chg = dev_get_drvdata(dev);

	if (chg->can_control)
		mt6375_chg_start_work(chg);

	return 0;
}

static DEFINE_SIMPLE_DEV_PM_OPS(mt6375_chg_pm_ops, mt6375_chg_suspend,
				mt6375_chg_resume);

static const struct of_device_id mt6375_chg_of_match[] = {
	{ .compatible = "mediatek,mt6375-charger" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, mt6375_chg_of_match);

static struct platform_driver mt6375_chg_driver = {
	.probe = mt6375_chg_probe,
	.shutdown = mt6375_chg_shutdown,
	.driver = {
		.name = "mt6375-charger",
		.of_match_table = mt6375_chg_of_match,
		.pm = pm_sleep_ptr(&mt6375_chg_pm_ops),
		/* A consumer of the boost would go on to use freed memory */
		.suppress_bind_attrs = true,
	},
};
module_platform_driver(mt6375_chg_driver);

MODULE_ALIAS("platform:mt6375-charger");
MODULE_IMPORT_NS("IIO_CONSUMER");
MODULE_DESCRIPTION("MediaTek MT6375 charger driver");
MODULE_LICENSE("GPL");
