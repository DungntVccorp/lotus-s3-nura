// SPDX-License-Identifier: GPL-2.0-only
/*
 * MediaTek MT6328 PMIC linear charger, as wired on the VNPT Lotus S3 (MT6753).
 *
 * A 10 s loop measures the battery through the PMIC AUXADC (BATSNS, BATON NTC, VCDT), decides with
 * mt6328_chg_decide() (mt6328-charger-calc.h) and keeps the battery in a state-of-charge band
 * (default 50..70 %), for a phone that stays plugged in as a server. The charger watchdog (CHRWDT)
 * is kicked only right after a fresh, valid measurement while charging, so a hung kernel stops
 * charging by itself.
 *
 * Charging is only done when allowed: DT property "mediatek,allow-charging" or the writable module
 * parameter allow_charging. Without it the driver measures and reports, and writes no charger register.
 *
 * Register layout and sequences: MediaTek MT6735 BSP (upmu_hw.h, charging_hw_pmic.c, pmic_auxadc.c).
 */
#include <linux/delay.h>
#include <linux/devm-helpers.h>
#include <linux/mfd/mt6397/core.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/power_supply.h>
#include <linux/regmap.h>
#include <linux/workqueue.h>

#include "mt6328-charger-calc.h"

/* charger block */
#define CHR_CON0		0x0f48
#define  RGS_CHRDET		BIT(5)
#define BATON_STATUS		0x0f9a	/* CHR_CON41 */
#define  RGS_BATON_UNDET	BIT(0)

/* AUXADC */
#define TOP_CLKSQ		0x028a
#define  RG_CLKSQ_EN_AUX_AP	BIT(8)
#define AUXADC_CON0		0x0e94
#define  AUXADC_CK_AON		BIT(15)
#define AUXADC_CON12		0x0eb0
#define  RG_VBUF_EN		BIT(7)
#define AUXADC_RQST0_SET	0x0e8a
#define AUXADC_RDY		BIT(15)

enum { CH_BATSNS = 0, CH_ISENSE = 1, CH_VCDT = 2, CH_BATON = 3 };

static const struct { unsigned int reg, mask; } mt6328_adc_out[] = {
	[CH_BATSNS] = { 0x0e2e, 0x7fff },	/* AUXADC_ADC23: CH0 by AP */
	[CH_ISENSE] = { 0x0e32, 0x7fff },	/* AUXADC_ADC25: CH1 by AP */
	[CH_VCDT]   = { 0x0e04, 0x0fff },	/* AUXADC_ADC2 */
	[CH_BATON]  = { 0x0e06, 0x0fff },	/* AUXADC_ADC3 */
};

#define MT6328_LOOP_MS		10000
#define MT6328_LOG_EVERY	6	/* one status line per minute, plus every change */
#define MT6328_VBAT_SAMPLES	4

static bool allow_charging;
module_param(allow_charging, bool, 0644);
MODULE_PARM_DESC(allow_charging, "charge the battery (default: DT mediatek,allow-charging)");

struct mt6328_chg {
	struct device *dev;
	struct regmap *map;
	struct power_supply *bat, *usb;
	struct delayed_work work;
	struct mutex lock;		/* cfg, st, in, verdict */

	int start_soc, end_soc, current_ma;
	struct mt6328_chg_cfg cfg;
	struct mt6328_chg_state st;
	struct mt6328_chg_in in;
	enum mt6328_verdict verdict;
	unsigned int runs;
	bool have_data;		/* a fully valid measurement was taken since probe */
};

static void mt6328_update_cfg(struct mt6328_chg *c)
{
	c->cfg.start_mv = mt6328_soc_to_mv(c->start_soc);
	c->cfg.stop_mv = mt6328_soc_to_mv(c->end_soc);
	c->cfg.tmin_dc = 0;
	c->cfg.tmax_dc = 450;
	c->cfg.thyst_dc = 30;
	c->cfg.lowoff_mv = allow_charging ? 3450 : 0;
}

/* one AUXADC conversion; -ETIMEDOUT when the channel never reports ready */
static int mt6328_adc_read(struct mt6328_chg *c, int ch, unsigned int *raw)
{
	unsigned int val;
	int ret;

	regmap_update_bits(c->map, AUXADC_CON0, AUXADC_CK_AON, AUXADC_CK_AON);
	regmap_update_bits(c->map, AUXADC_CON12, RG_VBUF_EN, RG_VBUF_EN);
	regmap_update_bits(c->map, TOP_CLKSQ, RG_CLKSQ_EN_AUX_AP, RG_CLKSQ_EN_AUX_AP);
	ret = regmap_write(c->map, AUXADC_RQST0_SET, BIT(ch));
	if (ret)
		return ret;
	udelay(50);	/* as the BSP: let the request clear the old ready flag */
	ret = regmap_read_poll_timeout(c->map, mt6328_adc_out[ch].reg, val, val & AUXADC_RDY,
				       100, 20000);
	if (ret)
		return ret;
	*raw = val & mt6328_adc_out[ch].mask;
	return 0;
}

static int mt6328_measure(struct mt6328_chg *c, struct mt6328_chg_in *in)
{
	unsigned int raw = 0, sum = 0, val = 0;
	int i, ret = 0;

	in->adc_ok = true;
	for (i = 0; i < MT6328_VBAT_SAMPLES && !ret; i++) {
		ret = mt6328_adc_read(c, CH_BATSNS, &raw);
		sum += raw;
	}
	if (!ret) {
		in->vbat_mv = mt6328_batsns_mv(sum / MT6328_VBAT_SAMPLES);
		ret = mt6328_adc_read(c, CH_BATON, &raw);
	}
	if (!ret && !mt6328_ntc_temp_dc(mt6328_adc12_mv(raw), &in->temp_dc))
		in->adc_ok = false;	/* NTC open, short or outside the table */
	if (!ret)
		ret = mt6328_adc_read(c, CH_VCDT, &raw);
	if (!ret)
		in->charger_mv = mt6328_vcdt_charger_mv(mt6328_adc12_mv(raw));
	if (ret)
		in->adc_ok = false;

	if (regmap_read(c->map, CHR_CON0, &val))
		in->adc_ok = false;
	in->vbus = val & RGS_CHRDET;
	if (regmap_read(c->map, BATON_STATUS, &val))
		in->adc_ok = false;
	in->bat_present = !(val & RGS_BATON_UNDET);
	return ret;
}

static const char * const verdict_name[] = {
	[MT6328_OFF_INVALID] = "off-invalid", [MT6328_OFF] = "off",
	[MT6328_ON] = "on", [MT6328_POWEROFF] = "poweroff",
};

static void mt6328_work(struct work_struct *work)
{
	struct mt6328_chg *c = container_of(work, struct mt6328_chg, work.work);
	struct mt6328_chg_in in = { 0 };
	enum mt6328_verdict v;
	int ret;

	ret = mt6328_measure(c, &in);

	mutex_lock(&c->lock);
	c->in = in;
	if (in.adc_ok)
		c->have_data = true;
	v = mt6328_chg_decide(&c->st, &in, &c->cfg);
	if (v != c->verdict || c->runs % MT6328_LOG_EVERY == 0)
		dev_info(c->dev, "vbat=%d temp=%d.%d charger=%d chrdet=%d bat=%d adc=%d%s verdict=%s%s\n",
			 in.vbat_mv, in.temp_dc / 10, abs(in.temp_dc % 10), in.charger_mv, in.vbus,
			 in.bat_present, in.adc_ok, ret ? " (adc timeout)" : "", verdict_name[v],
			 allow_charging ? "" : " (charging not allowed: measure only)");
	c->verdict = v;
	c->runs++;
	mutex_unlock(&c->lock);

	power_supply_changed(c->bat);
	schedule_delayed_work(&c->work, msecs_to_jiffies(MT6328_LOOP_MS));
}

static enum power_supply_property mt6328_bat_props[] = {
	POWER_SUPPLY_PROP_STATUS,
	POWER_SUPPLY_PROP_PRESENT,
	POWER_SUPPLY_PROP_HEALTH,
	POWER_SUPPLY_PROP_VOLTAGE_NOW,
	POWER_SUPPLY_PROP_TEMP,
	POWER_SUPPLY_PROP_CAPACITY,
	POWER_SUPPLY_PROP_CHARGE_CONTROL_START_THRESHOLD,
	POWER_SUPPLY_PROP_CHARGE_CONTROL_END_THRESHOLD,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE,
};

static int mt6328_bat_get(struct power_supply *psy, enum power_supply_property psp,
			  union power_supply_propval *val)
{
	struct mt6328_chg *c = power_supply_get_drvdata(psy);
	int ret = 0;

	mutex_lock(&c->lock);
	if (!c->have_data && (psp == POWER_SUPPLY_PROP_VOLTAGE_NOW || psp == POWER_SUPPLY_PROP_TEMP ||
			      psp == POWER_SUPPLY_PROP_CAPACITY)) {
		mutex_unlock(&c->lock);
		return -ENODATA;
	}
	switch (psp) {
	case POWER_SUPPLY_PROP_STATUS:
		if (!c->in.vbus)
			val->intval = POWER_SUPPLY_STATUS_DISCHARGING;
		else if (allow_charging && c->verdict == MT6328_ON)
			val->intval = POWER_SUPPLY_STATUS_CHARGING;
		else
			val->intval = POWER_SUPPLY_STATUS_NOT_CHARGING;
		break;
	case POWER_SUPPLY_PROP_PRESENT:
		val->intval = c->in.bat_present;
		break;
	case POWER_SUPPLY_PROP_HEALTH:
		if (c->verdict == MT6328_OFF_INVALID)
			val->intval = POWER_SUPPLY_HEALTH_UNSPEC_FAILURE;
		else if (c->st.temp_block)
			val->intval = c->in.temp_dc > c->cfg.tmax_dc - c->cfg.thyst_dc ?
				      POWER_SUPPLY_HEALTH_OVERHEAT : POWER_SUPPLY_HEALTH_COLD;
		else
			val->intval = POWER_SUPPLY_HEALTH_GOOD;
		break;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		val->intval = c->in.vbat_mv * 1000;
		break;
	case POWER_SUPPLY_PROP_TEMP:
		val->intval = c->in.temp_dc;
		break;
	case POWER_SUPPLY_PROP_CAPACITY:
		val->intval = mt6328_mv_to_soc(c->in.vbat_mv);
		break;
	case POWER_SUPPLY_PROP_CHARGE_CONTROL_START_THRESHOLD:
		val->intval = c->start_soc;
		break;
	case POWER_SUPPLY_PROP_CHARGE_CONTROL_END_THRESHOLD:
		val->intval = c->end_soc;
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT:
		val->intval = mt6328_cs_ma(mt6328_cs_code(c->current_ma)) * 1000;
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE:
		val->intval = mt6328_cv_mv(mt6328_cv_code(c->cfg.stop_mv + 100)) * 1000;
		break;
	default:
		ret = -EINVAL;
	}
	mutex_unlock(&c->lock);
	return ret;
}

static enum power_supply_property mt6328_usb_props[] = {
	POWER_SUPPLY_PROP_ONLINE,
	POWER_SUPPLY_PROP_VOLTAGE_NOW,
};

static int mt6328_usb_get(struct power_supply *psy, enum power_supply_property psp,
			  union power_supply_propval *val)
{
	struct mt6328_chg *c = power_supply_get_drvdata(psy);

	mutex_lock(&c->lock);
	if (psp == POWER_SUPPLY_PROP_ONLINE)
		val->intval = c->in.vbus;
	else
		val->intval = c->in.charger_mv * 1000;
	mutex_unlock(&c->lock);
	return 0;
}

static const struct power_supply_desc mt6328_bat_desc = {
	.name = "battery",
	.type = POWER_SUPPLY_TYPE_BATTERY,
	.properties = mt6328_bat_props,
	.num_properties = ARRAY_SIZE(mt6328_bat_props),
	.get_property = mt6328_bat_get,
};

static const struct power_supply_desc mt6328_usb_desc = {
	.name = "usb",
	.type = POWER_SUPPLY_TYPE_USB,
	.properties = mt6328_usb_props,
	.num_properties = ARRAY_SIZE(mt6328_usb_props),
	.get_property = mt6328_usb_get,
};

static int mt6328_chg_probe(struct platform_device *pdev)
{
	struct mt6397_chip *pmic = dev_get_drvdata(pdev->dev.parent);
	struct power_supply_config psy_cfg = {};
	struct mt6328_chg *c;
	int ret;

	c = devm_kzalloc(&pdev->dev, sizeof(*c), GFP_KERNEL);
	if (!c)
		return -ENOMEM;
	c->dev = &pdev->dev;
	c->map = pmic->regmap;
	mutex_init(&c->lock);
	platform_set_drvdata(pdev, c);

	if (of_property_read_bool(pdev->dev.of_node, "mediatek,allow-charging"))
		allow_charging = true;
	c->start_soc = 50;
	c->end_soc = 70;
	c->current_ma = 200;
	c->verdict = MT6328_OFF;
	mt6328_update_cfg(c);

	psy_cfg.drv_data = c;
	psy_cfg.fwnode = dev_fwnode(&pdev->dev);
	c->bat = devm_power_supply_register(&pdev->dev, &mt6328_bat_desc, &psy_cfg);
	if (IS_ERR(c->bat))
		return dev_err_probe(&pdev->dev, PTR_ERR(c->bat), "battery supply\n");
	c->usb = devm_power_supply_register(&pdev->dev, &mt6328_usb_desc, &psy_cfg);
	if (IS_ERR(c->usb))
		return dev_err_probe(&pdev->dev, PTR_ERR(c->usb), "usb supply\n");

	ret = devm_delayed_work_autocancel(&pdev->dev, &c->work, mt6328_work);
	if (ret)
		return ret;
	schedule_delayed_work(&c->work, 0);
	dev_info(&pdev->dev, "registered (charging %s)\n", allow_charging ? "allowed" : "not allowed");
	return 0;
}

static const struct of_device_id mt6328_chg_of_match[] = {
	{ .compatible = "mediatek,mt6328-charger" },
	{ }
};
MODULE_DEVICE_TABLE(of, mt6328_chg_of_match);

static struct platform_driver mt6328_chg_driver = {
	.probe = mt6328_chg_probe,
	.driver = {
		.name = "mt6328-charger",
		.of_match_table = mt6328_chg_of_match,
	},
};
module_platform_driver(mt6328_chg_driver);

MODULE_DESCRIPTION("MediaTek MT6328 PMIC linear charger (server-mode band)");
MODULE_LICENSE("GPL");
