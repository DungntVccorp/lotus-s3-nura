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
#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/devm-helpers.h>
#include <linux/mfd/mt6397/core.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/power_supply.h>
#include <linux/reboot.h>
#include <linux/regmap.h>
#include <linux/workqueue.h>

#include "mt6328-charger-calc.h"

/* charger block (MT6328 CHR_CONx) */
#define CHR_CON0		0x0f48
#define  RG_VCDT_HV_EN		BIT(0)
#define  RG_CSDAC_EN		BIT(3)
#define  RG_CHR_EN		BIT(4)
#define  RGS_CHRDET		BIT(5)
#define CHR_CON1		0x0f4a
#define  RG_VCDT_HV_VTH		GENMASK(7, 4)
#define CHR_CON2		0x0f4c
#define  RG_VBAT_CV_EN		BIT(1)
#define  RG_CS_EN		BIT(3)
#define CHR_CON3		0x0f4e
#define  RG_VBAT_CV_VTH		GENMASK(4, 0)
#define CHR_CON4		0x0f50
#define  RG_CS_VTH		GENMASK(3, 0)
#define CHR_CON6		0x0f54
#define  RG_VBAT_OV_EN		BIT(0)
#define  RG_VBAT_OV_VTH		GENMASK(3, 1)
#define CHR_CON7		0x0f56
#define  RG_BATON_EN		BIT(0)
#define CHR_CON10		0x0f5c
#define  RG_PCHR_FLAG_EN	BIT(4)
#define CHR_CON13		0x0f62
#define  RG_CHRWDT_TD		GENMASK(3, 0)
#define  RG_CHRWDT_EN		BIT(4)
#define  RG_CHRWDT_WR		BIT(8)
#define CHR_CON15		0x0f66
#define  RG_CHRWDT_INT_EN	BIT(0)
#define  RG_CHRWDT_FLAG_WR	BIT(1)
#define  RGS_CHRWDT_OUT		BIT(2)
#define CHR_CON22		0x0f74
#define  RG_CSDAC_STP_INC	GENMASK(2, 0)
#define  RG_CSDAC_STP_DEC	GENMASK(6, 4)
#define CHR_CON23		0x0f76
#define  RG_CSDAC_DLY		GENMASK(2, 0)
#define  RG_CSDAC_STP		GENMASK(6, 4)
#define CHR_CON24		0x0f78
#define  RG_LOW_ICH_DB		GENMASK(5, 0)
#define CHR_CON25		0x0f7a
#define  RG_VCDT_MODE		BIT(1)
#define  RG_CSDAC_MODE		BIT(2)
#define  RG_HWCV_EN		BIT(6)
#define  RG_ULC_DET_EN		BIT(7)
#define BATON_CON0		0x0f9e
#define  RG_BATON_HT_EN		BIT(0)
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

static bool stop_kicking;
module_param(stop_kicking, bool, 0644);
MODULE_PARM_DESC(stop_kicking, "debug: stop touching the charger, as a hung kernel would (CHRWDT test)");

static unsigned int td = 3;
module_param(td, uint, 0644);
MODULE_PARM_DESC(td, "RG_CHRWDT_TD code for the charger watchdog (0 = 4 s; LK uses 3)");

#define MT6328_VBAT_OV_4300MV	2
#define MT6328_VCDT_HV_6500MV	10
#define MT6328_LOWOFF_MV	3450
#define MT6328_CV_MARGIN_MV	100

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
	bool hw_touched;	/* the driver has enabled the charger at least once */
	bool hw_on;		/* RG_CHR_EN as read back after the last run */
	bool poweroff_sent;
};

static void mt6328_update_cfg(struct mt6328_chg *c)
{
	c->cfg.start_mv = mt6328_soc_to_mv(c->start_soc);
	c->cfg.stop_mv = mt6328_soc_to_mv(c->end_soc);
	c->cfg.tmin_dc = 0;
	c->cfg.tmax_dc = 450;
	c->cfg.thyst_dc = 30;
	c->cfg.lowoff_mv = allow_charging ? MT6328_LOWOFF_MV : 0;
}

static int mt6328_cv_target_code(struct mt6328_chg *c)
{
	return mt6328_cv_code(c->cfg.stop_mv + MT6328_CV_MARGIN_MV);
}

static void mt6328_bits(struct mt6328_chg *c, unsigned int reg, unsigned int mask, unsigned int val)
{
	regmap_update_bits(c->map, reg, mask, val);
}

/* hardware limits and modes (BSP charging_hw_init); safe to repeat */
static void mt6328_hw_limits(struct mt6328_chg *c)
{
	mt6328_bits(c, CHR_CON6, RG_VBAT_OV_VTH, FIELD_PREP(RG_VBAT_OV_VTH, MT6328_VBAT_OV_4300MV));
	mt6328_bits(c, CHR_CON6, RG_VBAT_OV_EN, RG_VBAT_OV_EN);
	mt6328_bits(c, CHR_CON1, RG_VCDT_HV_VTH, FIELD_PREP(RG_VCDT_HV_VTH, MT6328_VCDT_HV_6500MV));
	mt6328_bits(c, CHR_CON0, RG_VCDT_HV_EN, RG_VCDT_HV_EN);
	mt6328_bits(c, CHR_CON25, RG_VCDT_MODE | RG_CSDAC_MODE | RG_ULC_DET_EN,
		    RG_CSDAC_MODE | RG_ULC_DET_EN);
	mt6328_bits(c, CHR_CON7, RG_BATON_EN, RG_BATON_EN);
	mt6328_bits(c, BATON_CON0, RG_BATON_HT_EN, 0);
	mt6328_bits(c, CHR_CON24, RG_LOW_ICH_DB, FIELD_PREP(RG_LOW_ICH_DB, 1));
	mt6328_bits(c, CHR_CON4, RG_CS_VTH, FIELD_PREP(RG_CS_VTH, mt6328_cs_code(c->current_ma)));
	mt6328_bits(c, CHR_CON3, RG_VBAT_CV_VTH, FIELD_PREP(RG_VBAT_CV_VTH, mt6328_cv_target_code(c)));
	mt6328_bits(c, CHR_CON13, RG_CHRWDT_TD, FIELD_PREP(RG_CHRWDT_TD, td));
}

/* BSP charging_enable(): on and off sequences */
static void mt6328_chg_enable(struct mt6328_chg *c, bool on)
{
	if (on) {
		mt6328_bits(c, CHR_CON23, RG_CSDAC_DLY | RG_CSDAC_STP,
			    FIELD_PREP(RG_CSDAC_DLY, 4) | FIELD_PREP(RG_CSDAC_STP, 1));
		mt6328_bits(c, CHR_CON22, RG_CSDAC_STP_INC | RG_CSDAC_STP_DEC,
			    FIELD_PREP(RG_CSDAC_STP_INC, 1) | FIELD_PREP(RG_CSDAC_STP_DEC, 2));
		mt6328_bits(c, CHR_CON2, RG_CS_EN, RG_CS_EN);
		mt6328_bits(c, CHR_CON25, RG_HWCV_EN, RG_HWCV_EN);
		mt6328_bits(c, CHR_CON2, RG_VBAT_CV_EN, RG_VBAT_CV_EN);
		mt6328_bits(c, CHR_CON0, RG_CSDAC_EN, RG_CSDAC_EN);
		mt6328_bits(c, CHR_CON10, RG_PCHR_FLAG_EN, RG_PCHR_FLAG_EN);
		mt6328_bits(c, CHR_CON0, RG_CHR_EN, RG_CHR_EN);
		mt6328_bits(c, CHR_CON25, RG_CSDAC_MODE, RG_CSDAC_MODE);
		mt6328_bits(c, CHR_CON0, RG_CSDAC_EN, RG_CSDAC_EN);
		c->hw_touched = true;
	} else {
		mt6328_bits(c, CHR_CON15, RG_CHRWDT_INT_EN, 0);
		mt6328_bits(c, CHR_CON13, RG_CHRWDT_EN, 0);
		mt6328_bits(c, CHR_CON15, RG_CHRWDT_FLAG_WR, 0);
		mt6328_bits(c, CHR_CON0, RG_CSDAC_EN, 0);
		mt6328_bits(c, CHR_CON0, RG_CHR_EN, 0);
		mt6328_bits(c, CHR_CON25, RG_HWCV_EN, 0);
	}
}

/* BSP charging_reset_watch_dog_timer(): restart CHRWDT, clear an expired flag */
static void mt6328_wdt_kick(struct mt6328_chg *c)
{
	/* always written, even when the bits already read 1: WR and FLAG_WR act on the write */
	regmap_write_bits(c->map, CHR_CON13, RG_CHRWDT_TD, FIELD_PREP(RG_CHRWDT_TD, td));
	regmap_write_bits(c->map, CHR_CON13, RG_CHRWDT_WR, RG_CHRWDT_WR);
	regmap_write_bits(c->map, CHR_CON15, RG_CHRWDT_INT_EN, RG_CHRWDT_INT_EN);
	regmap_write_bits(c->map, CHR_CON13, RG_CHRWDT_EN, RG_CHRWDT_EN);
	regmap_write_bits(c->map, CHR_CON15, RG_CHRWDT_FLAG_WR, RG_CHRWDT_FLAG_WR);
}

/* charging as far as the registers show: CHR_EN set and the charger watchdog not expired */
static bool mt6328_chr_en(struct mt6328_chg *c)
{
	unsigned int con0 = 0, con15 = 0;

	if (regmap_read(c->map, CHR_CON0, &con0) || regmap_read(c->map, CHR_CON15, &con15))
		return false;
	return (con0 & RG_CHR_EN) && !(con15 & RGS_CHRWDT_OUT);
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
	unsigned int raw = 0, sum = 0, isum = 0, val = 0;
	int i, ret = 0;

	in->adc_ok = true;
	/* BATSNS and ISENSE in pairs, so both sides of the sense resistor are read close together */
	for (i = 0; i < MT6328_VBAT_SAMPLES && !ret; i++) {
		ret = mt6328_adc_read(c, CH_BATSNS, &raw);
		sum += raw;
		if (!ret)
			ret = mt6328_adc_read(c, CH_ISENSE, &raw);
		isum += raw;
	}
	if (!ret) {
		in->vbat_mv = mt6328_batsns_mv(sum / MT6328_VBAT_SAMPLES);
		in->ichg_ma = mt6328_ichg_ma(isum / MT6328_VBAT_SAMPLES, sum / MT6328_VBAT_SAMPLES);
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
	c->cfg.lowoff_mv = allow_charging ? MT6328_LOWOFF_MV : 0;
	if (td > 3)
		td = 3;		/* never a longer watchdog than LK's */
	v = mt6328_chg_decide(&c->st, &in, &c->cfg);

	if (stop_kicking) {
		/* debug: behave like a hung kernel, touch nothing; CHRWDT must stop charging */
	} else if (allow_charging && v == MT6328_ON && !ret && in.adc_ok) {
		/* fresh, valid measurement from this run: keep charging alive */
		mt6328_wdt_kick(c);
		if (!mt6328_chr_en(c)) {
			mt6328_hw_limits(c);
			mt6328_chg_enable(c, true);
		}
	} else if (allow_charging || c->hw_touched) {
		mt6328_chg_enable(c, false);
	}
	c->hw_on = mt6328_chr_en(c);

	if (v == MT6328_POWEROFF && !c->poweroff_sent) {
		c->poweroff_sent = true;
		dev_crit(c->dev, "battery at %d mV: powering off\n", in.vbat_mv);
		orderly_poweroff(true);
	}
	if (v != c->verdict || c->runs % MT6328_LOG_EVERY == 0)
		dev_info(c->dev, "vbat=%d ichg=%d temp=%d.%d charger=%d chrdet=%d bat=%d adc=%d%s verdict=%s chr_en=%d%s%s%s\n",
			 in.vbat_mv, in.ichg_ma, in.temp_dc / 10, abs(in.temp_dc % 10), in.charger_mv, in.vbus,
			 in.bat_present, in.adc_ok, ret ? " (adc timeout)" : "", verdict_name[v], c->hw_on,
			 allow_charging ? "" : " (charging not allowed: measure only)",
			 stop_kicking ? " (stop_kicking)" : "",
			 c->st.overcurrent ? " (OVERCURRENT latched)" : "");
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
	POWER_SUPPLY_PROP_CURRENT_NOW,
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
			      psp == POWER_SUPPLY_PROP_CAPACITY || psp == POWER_SUPPLY_PROP_CURRENT_NOW)) {
		mutex_unlock(&c->lock);
		return -ENODATA;
	}
	switch (psp) {
	case POWER_SUPPLY_PROP_STATUS:
		if (!c->in.vbus)
			val->intval = POWER_SUPPLY_STATUS_DISCHARGING;
		else if (c->hw_on)
			val->intval = POWER_SUPPLY_STATUS_CHARGING;
		else
			val->intval = POWER_SUPPLY_STATUS_NOT_CHARGING;
		break;
	case POWER_SUPPLY_PROP_PRESENT:
		val->intval = c->in.bat_present;
		break;
	case POWER_SUPPLY_PROP_HEALTH:
		if (c->st.overcurrent)
			val->intval = POWER_SUPPLY_HEALTH_OVERCURRENT;
		else if (c->verdict == MT6328_OFF_INVALID)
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
	case POWER_SUPPLY_PROP_CURRENT_NOW:
		/* charge current through the sense resistor (positive into the battery) */
		val->intval = c->in.ichg_ma * 1000;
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
		val->intval = mt6328_cv_mv(mt6328_cv_target_code(c)) * 1000;
		break;
	default:
		ret = -EINVAL;
	}
	mutex_unlock(&c->lock);
	return ret;
}

static int mt6328_bat_set(struct power_supply *psy, enum power_supply_property psp,
			  const union power_supply_propval *val)
{
	struct mt6328_chg *c = power_supply_get_drvdata(psy);
	int start, end, ret = 0;

	mutex_lock(&c->lock);
	start = c->start_soc;
	end = c->end_soc;
	switch (psp) {
	case POWER_SUPPLY_PROP_CHARGE_CONTROL_START_THRESHOLD:
		start = val->intval;
		break;
	case POWER_SUPPLY_PROP_CHARGE_CONTROL_END_THRESHOLD:
		end = val->intval;
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT:
		/* µA in, clamped to the hard limit and rounded down to a register step */
		c->current_ma = mt6328_cs_ma(mt6328_cs_code(val->intval < 0 ? 0 : val->intval / 1000));
		if (allow_charging || c->hw_touched)
			mt6328_bits(c, CHR_CON4, RG_CS_VTH,
				    FIELD_PREP(RG_CS_VTH, mt6328_cs_code(c->current_ma)));
		goto out;
	default:
		ret = -EINVAL;
		goto out;
	}
	if (!mt6328_band_valid(start, end)) {
		ret = -EINVAL;
		goto out;
	}
	c->start_soc = start;
	c->end_soc = end;
	mt6328_update_cfg(c);
	if (allow_charging || c->hw_touched)
		mt6328_bits(c, CHR_CON3, RG_VBAT_CV_VTH,
			    FIELD_PREP(RG_VBAT_CV_VTH, mt6328_cv_target_code(c)));
out:
	mutex_unlock(&c->lock);
	if (!ret)
		mod_delayed_work(system_wq, &c->work, 0);
	return ret;
}

static int mt6328_bat_writeable(struct power_supply *psy, enum power_supply_property psp)
{
	return psp == POWER_SUPPLY_PROP_CHARGE_CONTROL_START_THRESHOLD ||
	       psp == POWER_SUPPLY_PROP_CHARGE_CONTROL_END_THRESHOLD ||
	       psp == POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT;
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
	.set_property = mt6328_bat_set,
	.property_is_writeable = mt6328_bat_writeable,
};

static const struct power_supply_desc mt6328_usb_desc = {
	.name = "usb",
	.type = POWER_SUPPLY_TYPE_USB,
	.properties = mt6328_usb_props,
	.num_properties = ARRAY_SIZE(mt6328_usb_props),
	.get_property = mt6328_usb_get,
};

static void mt6328_chg_off_action(void *data)
{
	struct mt6328_chg *c = data;

	if (allow_charging || c->hw_touched)
		mt6328_chg_enable(c, false);
}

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

	if (allow_charging) {
		/* start from a known state: limits programmed, charger off until the first valid run */
		mt6328_hw_limits(c);
		mt6328_chg_enable(c, false);
	}
	/* registered before the work, so on unbind the work is cancelled first, then charging stops */
	ret = devm_add_action_or_reset(&pdev->dev, mt6328_chg_off_action, c);
	if (ret)
		return ret;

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

static void mt6328_chg_shutdown(struct platform_device *pdev)
{
	struct mt6328_chg *c = platform_get_drvdata(pdev);

	cancel_delayed_work_sync(&c->work);
	mt6328_chg_off_action(c);
}

static struct platform_driver mt6328_chg_driver = {
	.probe = mt6328_chg_probe,
	.shutdown = mt6328_chg_shutdown,
	.driver = {
		.name = "mt6328-charger",
		.of_match_table = mt6328_chg_of_match,
	},
};
module_platform_driver(mt6328_chg_driver);

MODULE_DESCRIPTION("MediaTek MT6328 PMIC linear charger (server-mode band)");
MODULE_LICENSE("GPL");
