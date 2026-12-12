/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * MT6328 PMIC charger: pure arithmetic and the charge decision (no hardware access).
 * Shared by drivers/power/supply/mt6328-charger.c and the host tests (tests/charger/test_calc.c).
 *
 * Board data for the VNPT Lotus S3:
 *  - ADC scaling, CV/CS register tables, VCDT divider (330k/39k): MediaTek MT6735 BSP (pmic_auxadc.c,
 *    charging_hw_pmic.c, mt_battery_meter.h).
 *  - 10k NTC table and the 25 C OCV table: the phone's stock 3.18 kernel image.
 */
#ifndef MT6328_CHARGER_CALC_H
#define MT6328_CHARGER_CALC_H

#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdbool.h>
#endif

#define MT6328_ARRAY_LEN(a)	(sizeof(a) / sizeof((a)[0]))

/* rounded division of a non-negative numerator by a positive denominator */
static inline int mt6328_div_round(int num, int den)
{
	return (num + den / 2) / den;
}

/* CH0/CH1 (BATSNS/ISENSE, 15 bit): raw * 3 * 1800 / 32768 mV */
static inline int mt6328_batsns_mv(unsigned int raw15)
{
	return (int)(raw15 * 3u * 1800u / 32768u);
}

/*
 * Charge current from the CH1 (ISENSE) and CH0 (BATSNS) raw values: the drop across the 68 mOhm
 * sense resistor (R_SENSE, BSP mt_battery_meter.h), in mA; negative means ISENSE below BATSNS
 */
#define MT6328_RSENSE_MOHM	68
static inline int mt6328_ichg_ma(unsigned int isense_raw15, unsigned int batsns_raw15)
{
	int d = (int)isense_raw15 - (int)batsns_raw15;

	/* d * 3 * 1800 / 32768 mV / 68 mOhm * 1000 */
	return (int)((long long)d * 3 * 1800 * 1000 / (32768LL * MT6328_RSENSE_MOHM));
}

/* CH2..CH4 (12 bit): raw * 1800 / 4096 mV */
static inline int mt6328_adc12_mv(unsigned int raw12)
{
	return (int)(raw12 * 1800u / 4096u);
}

/* VCDT pin -> charger input voltage, divider R_CHARGER_1 330k / R_CHARGER_2 39k */
static inline int mt6328_vcdt_charger_mv(int adc_mv)
{
	return adc_mv * (330 + 39) / 39;
}

/* 10k NTC, pulled up by 16.9k to 1.8 V; resistance in ohms at -20..60 C, 5 C steps */
static const int mt6328_ntc_ohm[] = {
	68237, 53650, 42506, 33892, 27219, 22021, 17926, 14674, 12081,
	10000, 8315, 6948, 5834, 4917, 4161, 3535, 3014,
};
#define MT6328_NTC_T0_C		(-20)
#define MT6328_NTC_PULLUP_OHM	16900
#define MT6328_NTC_PULLUP_MV	1800

/* BATON voltage -> battery temperature in 0.1 C; false when outside the table (open, short, < -20 or > 60 C) */
static inline bool mt6328_ntc_temp_dc(int baton_mv, int *temp_dc)
{
	unsigned int i;
	int r;

	if (baton_mv <= 0 || baton_mv >= MT6328_NTC_PULLUP_MV)
		return false;
	r = MT6328_NTC_PULLUP_OHM * baton_mv / (MT6328_NTC_PULLUP_MV - baton_mv);
	if (r > mt6328_ntc_ohm[0] || r < mt6328_ntc_ohm[MT6328_ARRAY_LEN(mt6328_ntc_ohm) - 1])
		return false;
	for (i = 1; i < MT6328_ARRAY_LEN(mt6328_ntc_ohm); i++) {
		int hi = mt6328_ntc_ohm[i - 1], lo = mt6328_ntc_ohm[i];

		if (r >= lo) {
			*temp_dc = (MT6328_NTC_T0_C + 5 * (int)(i - 1)) * 10 +
				   mt6328_div_round(50 * (hi - r), hi - lo);
			return true;
		}
	}
	return false;
}

/* OCV at 25 C (stock profile, DOD -> soc = 100 - DOD), ascending state of charge */
static const struct { int soc, mv; } mt6328_ocv[] = {
	{ 0, 3403 }, { 1, 3477 }, { 3, 3578 }, { 8, 3626 }, { 14, 3646 }, { 19, 3675 },
	{ 24, 3693 }, { 29, 3712 }, { 34, 3728 }, { 39, 3742 }, { 44, 3761 }, { 49, 3783 },
	{ 54, 3813 }, { 59, 3857 }, { 64, 3907 }, { 69, 3943 }, { 75, 4010 }, { 80, 4051 },
	{ 85, 4105 }, { 90, 4159 }, { 95, 4218 }, { 100, 4286 },
};

static inline int mt6328_soc_to_mv(int soc)
{
	unsigned int i;

	if (soc <= 0)
		return mt6328_ocv[0].mv;
	for (i = 1; i < MT6328_ARRAY_LEN(mt6328_ocv); i++)
		if (soc <= mt6328_ocv[i].soc)
			return mt6328_ocv[i - 1].mv +
			       mt6328_div_round((soc - mt6328_ocv[i - 1].soc) *
						(mt6328_ocv[i].mv - mt6328_ocv[i - 1].mv),
						mt6328_ocv[i].soc - mt6328_ocv[i - 1].soc);
	return mt6328_ocv[MT6328_ARRAY_LEN(mt6328_ocv) - 1].mv;
}

static inline int mt6328_mv_to_soc(int mv)
{
	unsigned int i;

	if (mv <= mt6328_ocv[0].mv)
		return 0;
	for (i = 1; i < MT6328_ARRAY_LEN(mt6328_ocv); i++)
		if (mv <= mt6328_ocv[i].mv)
			return mt6328_ocv[i - 1].soc +
			       mt6328_div_round((mv - mt6328_ocv[i - 1].mv) *
						(mt6328_ocv[i].soc - mt6328_ocv[i - 1].soc),
						mt6328_ocv[i].mv - mt6328_ocv[i - 1].mv);
	return 100;
}

/* RG_VBAT_CV_VTH codes 0..13 (BSP VBAT_CV_VTH[], mV); the code never selects more than the hard limit */
static const int mt6328_cv_tbl[] = {
	3775, 3800, 3850, 3900, 4000, 4050, 4100, 4125, 4137, 4150, 4162, 4175, 4187, 4200,
};
#define MT6328_CV_MAX_MV	4200

/* RG_CS_VTH codes 0..15 (BSP CS_VTH[], mA) */
static const int mt6328_cs_tbl[] = {
	2000, 1600, 1500, 1350, 1200, 1100, 1000, 900, 800, 700, 650, 550, 450, 300, 200, 70,
};
#define MT6328_CS_MAX_MA	450

/* code of the largest CV not above min(mv, 4200 mV) */
static inline int mt6328_cv_code(int mv)
{
	int code = 0;
	unsigned int i;

	if (mv > MT6328_CV_MAX_MV)
		mv = MT6328_CV_MAX_MV;
	for (i = 0; i < MT6328_ARRAY_LEN(mt6328_cv_tbl); i++)
		if (mt6328_cv_tbl[i] <= mv)
			code = (int)i;
	return code;
}

static inline int mt6328_cv_mv(int code)
{
	return mt6328_cv_tbl[code];
}

/* code of the largest charge current not above min(ma, 450 mA); 70 mA below that */
static inline int mt6328_cs_code(int ma)
{
	unsigned int i;

	if (ma > MT6328_CS_MAX_MA)
		ma = MT6328_CS_MAX_MA;
	for (i = 0; i < MT6328_ARRAY_LEN(mt6328_cs_tbl); i++)
		if (mt6328_cs_tbl[i] <= ma)
			return (int)i;
	return (int)MT6328_ARRAY_LEN(mt6328_cs_tbl) - 1;
}

static inline int mt6328_cs_ma(int code)
{
	return mt6328_cs_tbl[code];
}

/* a state-of-charge band for charge_control_{start,end}_threshold: 0 <= start < end <= 100 */
static inline bool mt6328_band_valid(int start, int end)
{
	return start >= 0 && start < end && end <= 100;
}

/* ---- charge decision ---- */

#define MT6328_VBAT_MIN_MV	3000
#define MT6328_VBAT_MAX_MV	4400
#define MT6328_CHARGER_MAX_MV	6500
#define MT6328_LOWOFF_COUNT	3
#define MT6328_ICHG_TRIP_MA	600	/* well above the 450 mA hard limit: something is wrong */

struct mt6328_chg_in {
	bool adc_ok, vbus, bat_present;
	int vbat_mv, temp_dc, charger_mv;
	int ichg_ma;			/* measured charge current */
};

struct mt6328_chg_cfg {
	int start_mv, stop_mv;		/* band: start charging at or below, stop at or above */
	int tmin_dc, tmax_dc, thyst_dc;	/* charge only within [tmin, tmax]; once blocked, need hyst back */
	int lowoff_mv;			/* on battery: power off after 3 readings at or below; 0 disables */
	int lowoff_usb_mv;		/* same with USB present (supply too weak for the load); 0 disables */
};

struct mt6328_chg_state {
	bool charging, temp_block;
	bool overcurrent;		/* latched until the state is reset (reboot) */
	int low_count;
};

enum mt6328_verdict { MT6328_OFF_INVALID, MT6328_OFF, MT6328_ON, MT6328_POWEROFF };

static inline enum mt6328_verdict mt6328_chg_decide(struct mt6328_chg_state *st,
						    const struct mt6328_chg_in *in,
						    const struct mt6328_chg_cfg *cfg)
{
	if (in->ichg_ma > MT6328_ICHG_TRIP_MA)
		st->overcurrent = true;
	if (st->overcurrent || !in->adc_ok || !in->bat_present || in->vbat_mv < MT6328_VBAT_MIN_MV ||
	    in->vbat_mv > MT6328_VBAT_MAX_MV || in->charger_mv > MT6328_CHARGER_MAX_MV) {
		st->charging = false;
		return MT6328_OFF_INVALID;
	}

	int lowoff = in->vbus ? cfg->lowoff_usb_mv : cfg->lowoff_mv;

	if (lowoff > 0 && in->vbat_mv <= lowoff) {
		if (++st->low_count >= MT6328_LOWOFF_COUNT) {
			st->charging = false;
			return MT6328_POWEROFF;
		}
	} else {
		st->low_count = 0;
	}

	if (!in->vbus) {
		st->charging = false;
		return MT6328_OFF;
	}

	if (in->temp_dc < cfg->tmin_dc || in->temp_dc > cfg->tmax_dc)
		st->temp_block = true;
	else if (in->temp_dc >= cfg->tmin_dc + cfg->thyst_dc &&
		 in->temp_dc <= cfg->tmax_dc - cfg->thyst_dc)
		st->temp_block = false;
	if (st->temp_block) {
		st->charging = false;
		return MT6328_OFF;
	}

	if (st->charging && in->vbat_mv >= cfg->stop_mv)
		st->charging = false;
	else if (!st->charging && in->vbat_mv <= cfg->start_mv)
		st->charging = true;
	return st->charging ? MT6328_ON : MT6328_OFF;
}

#endif /* MT6328_CHARGER_CALC_H */
