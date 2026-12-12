// Host tests for charger/mt6328-charger-calc.h (pure arithmetic + charge decision).
// Run: tests/charger/run.sh  (builds with clang in the nura container)
#include <stdio.h>
#include <stdlib.h>
#include "mt6328-charger-calc.h"

static int checks;
#define CHECK(cond) do { checks++; if (!(cond)) { \
	fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); exit(1); } } while (0)

static void adc_scaling(void)
{
	CHECK(mt6328_batsns_mv(0x6741) == 4356);
	CHECK(mt6328_adc12_mv(0x53d) == 589);
	CHECK(mt6328_vcdt_charger_mv(589) == 5572);
}

static void ntc(void)
{
	int t;
	CHECK(mt6328_ntc_temp_dc(669, &t) && t >= 245 && t <= 255);
	CHECK(mt6328_ntc_temp_dc(406, &t) && t >= 445 && t <= 455);
}

static void ntc_out_of_table_false(void)
{
	int t;
	CHECK(!mt6328_ntc_temp_dc(0, &t));
	CHECK(!mt6328_ntc_temp_dc(1800, &t));
	CHECK(!mt6328_ntc_temp_dc(1500, &t));	/* R = 84500 > 68237: colder than -20 C */
}

static void ocv(void)
{
	CHECK(mt6328_soc_to_mv(70) == 3954);
	CHECK(mt6328_soc_to_mv(50) == 3789);
	CHECK(mt6328_soc_to_mv(100) == 4286);
	CHECK(mt6328_soc_to_mv(0) == 3403);
	CHECK(mt6328_mv_to_soc(3954) == 70);
	CHECK(mt6328_mv_to_soc(4300) == 100);
	CHECK(mt6328_mv_to_soc(3000) == 0);
}

static void cv_code_clamps(void)
{
	CHECK(mt6328_cv_code(4050) == 5);
	CHECK(mt6328_cv_code(4049) == 4);
	CHECK(mt6328_cv_code(4300) == 13);
	CHECK(mt6328_cv_mv(5) == 4050);
}

static void cs_code_clamps(void)
{
	CHECK(mt6328_cs_code(200) == 14);
	CHECK(mt6328_cs_code(450) == 12);
	CHECK(mt6328_cs_code(2000) == 12);
	CHECK(mt6328_cs_code(100) == 15);
	CHECK(mt6328_cs_ma(14) == 200);
}

static void ichg_from_raw(void)
{
	/* (ISENSE - BATSNS) across the 68 mOhm sense resistor; 1 LSB = 5400/32768 mV ~ 2.42 mA */
	int ma = mt6328_ichg_ma(1000 + 82, 1000);
	CHECK(ma >= 195 && ma <= 202);
	CHECK(mt6328_ichg_ma(1000, 1000) == 0);
	CHECK(mt6328_ichg_ma(1000, 1010) < 0);
}

static void band_valid_rejects(void)
{
	CHECK(mt6328_band_valid(50, 70));
	CHECK(mt6328_band_valid(0, 100));
	CHECK(!mt6328_band_valid(80, 70));	/* start above end */
	CHECK(!mt6328_band_valid(70, 70));	/* empty band */
	CHECK(!mt6328_band_valid(-1, 70));
	CHECK(!mt6328_band_valid(50, 101));
}

static const struct mt6328_chg_cfg cfg = {
	.start_mv = 3789, .stop_mv = 3954, .tmin_dc = 0, .tmax_dc = 450, .thyst_dc = 30, .lowoff_mv = 0,
};

static struct mt6328_chg_in valid(int vbat_mv)
{
	struct mt6328_chg_in in = {
		.adc_ok = true, .vbus = true, .bat_present = true,
		.vbat_mv = vbat_mv, .temp_dc = 300, .charger_mv = 5000,
	};
	return in;
}

static void decide_adc_fail_is_invalid(void)
{
	struct mt6328_chg_state st = { .charging = true };
	struct mt6328_chg_in in = valid(3800);
	in.adc_ok = false;
	CHECK(mt6328_chg_decide(&st, &in, &cfg) == MT6328_OFF_INVALID);
	CHECK(!st.charging);
	in = valid(2900);	/* VBAT outside 3000-4400 */
	CHECK(mt6328_chg_decide(&st, &in, &cfg) == MT6328_OFF_INVALID);
	in = valid(3800);
	in.bat_present = false;
	CHECK(mt6328_chg_decide(&st, &in, &cfg) == MT6328_OFF_INVALID);
}

static void decide_no_vbus_is_off(void)
{
	struct mt6328_chg_state st = { .charging = true };
	struct mt6328_chg_in in = valid(3700);
	in.vbus = false;
	CHECK(mt6328_chg_decide(&st, &in, &cfg) == MT6328_OFF);
	CHECK(!st.charging);
}

static void decide_idle_above_stop_stays_off(void)
{
	struct mt6328_chg_state st = { 0 };
	struct mt6328_chg_in in = valid(4356);
	CHECK(mt6328_chg_decide(&st, &in, &cfg) == MT6328_OFF);
	in = valid(3900);	/* inside the band, idle: stays idle */
	CHECK(mt6328_chg_decide(&st, &in, &cfg) == MT6328_OFF);
}

static void decide_starts_at_start(void)
{
	struct mt6328_chg_state st = { 0 };
	struct mt6328_chg_in in = valid(3789);
	CHECK(mt6328_chg_decide(&st, &in, &cfg) == MT6328_ON);
	CHECK(st.charging);
}

static void decide_hysteresis_keeps_on(void)
{
	struct mt6328_chg_state st = { .charging = true };
	struct mt6328_chg_in in = valid(3900);
	CHECK(mt6328_chg_decide(&st, &in, &cfg) == MT6328_ON);
}

static void decide_stops_at_stop(void)
{
	struct mt6328_chg_state st = { .charging = true };
	struct mt6328_chg_in in = valid(3954);
	CHECK(mt6328_chg_decide(&st, &in, &cfg) == MT6328_OFF);
	CHECK(!st.charging);
}

static void decide_hot_blocks_until_hyst(void)
{
	struct mt6328_chg_state st = { 0 };
	struct mt6328_chg_in in = valid(3700);
	in.temp_dc = 451;
	CHECK(mt6328_chg_decide(&st, &in, &cfg) == MT6328_OFF);
	in.temp_dc = 430;
	CHECK(mt6328_chg_decide(&st, &in, &cfg) == MT6328_OFF);
	in.temp_dc = 419;
	CHECK(mt6328_chg_decide(&st, &in, &cfg) == MT6328_ON);
	in.temp_dc = -1;	/* below 0 C blocks too */
	CHECK(mt6328_chg_decide(&st, &in, &cfg) == MT6328_OFF);
}

static void decide_charger_overvolt_invalid(void)
{
	struct mt6328_chg_state st = { 0 };
	struct mt6328_chg_in in = valid(3700);
	in.charger_mv = 6600;
	CHECK(mt6328_chg_decide(&st, &in, &cfg) == MT6328_OFF_INVALID);
}

static void decide_overcurrent_latches(void)
{
	struct mt6328_chg_state st = { .charging = true };
	struct mt6328_chg_in in = valid(3700);
	in.ichg_ma = 700;	/* far above the 450 mA hard limit */
	CHECK(mt6328_chg_decide(&st, &in, &cfg) == MT6328_OFF_INVALID);
	in.ichg_ma = 0;		/* stays off even once the current is gone */
	CHECK(mt6328_chg_decide(&st, &in, &cfg) == MT6328_OFF_INVALID);
	CHECK(st.overcurrent);
}

static void decide_normal_current_ok(void)
{
	struct mt6328_chg_state st = { .charging = true };
	struct mt6328_chg_in in = valid(3700);
	in.ichg_ma = 230;
	CHECK(mt6328_chg_decide(&st, &in, &cfg) == MT6328_ON);
}

static void decide_lowoff_after_3(void)
{
	struct mt6328_chg_cfg c = cfg;
	struct mt6328_chg_state st = { 0 };
	struct mt6328_chg_in in = valid(3440);
	in.vbus = false;		/* on battery */
	c.lowoff_mv = 3450;
	c.lowoff_usb_mv = 3400;
	CHECK(mt6328_chg_decide(&st, &in, &c) != MT6328_POWEROFF);
	CHECK(mt6328_chg_decide(&st, &in, &c) != MT6328_POWEROFF);
	CHECK(mt6328_chg_decide(&st, &in, &c) == MT6328_POWEROFF);
	/* disabled (0): never */
	st = (struct mt6328_chg_state){ 0 };
	for (int i = 0; i < 5; i++)
		CHECK(mt6328_chg_decide(&st, &in, &cfg) != MT6328_POWEROFF);
}

/* USB present: a reading between the two thresholds keeps the phone up (the boot-on-USB case);
 * only a battery still falling below lowoff_usb_mv, i.e. a supply too weak for the load, powers off */
static void decide_lowoff_on_usb_needs_lower(void)
{
	struct mt6328_chg_cfg c = cfg;
	struct mt6328_chg_state st = { 0 };
	struct mt6328_chg_in in = valid(3440);
	c.lowoff_mv = 3450;
	c.lowoff_usb_mv = 3400;
	for (int i = 0; i < 5; i++)
		CHECK(mt6328_chg_decide(&st, &in, &c) != MT6328_POWEROFF);
	in = valid(3390);
	CHECK(mt6328_chg_decide(&st, &in, &c) != MT6328_POWEROFF);
	CHECK(mt6328_chg_decide(&st, &in, &c) != MT6328_POWEROFF);
	CHECK(mt6328_chg_decide(&st, &in, &c) == MT6328_POWEROFF);
}

/* the 3-reading count restarts when a reading is above the threshold that applies to it */
static void decide_lowoff_count_resets(void)
{
	struct mt6328_chg_cfg c = cfg;
	struct mt6328_chg_state st = { 0 };
	struct mt6328_chg_in low = valid(3440), usb_mid = valid(3440);
	low.vbus = false;
	c.lowoff_mv = 3450;
	c.lowoff_usb_mv = 3400;
	CHECK(mt6328_chg_decide(&st, &low, &c) != MT6328_POWEROFF);
	CHECK(mt6328_chg_decide(&st, &low, &c) != MT6328_POWEROFF);
	CHECK(mt6328_chg_decide(&st, &usb_mid, &c) != MT6328_POWEROFF);	/* USB back: resets */
	CHECK(mt6328_chg_decide(&st, &low, &c) != MT6328_POWEROFF);
	CHECK(mt6328_chg_decide(&st, &low, &c) != MT6328_POWEROFF);
	CHECK(mt6328_chg_decide(&st, &low, &c) == MT6328_POWEROFF);
}

int main(void)
{
	adc_scaling();
	ntc();
	ntc_out_of_table_false();
	ocv();
	cv_code_clamps();
	cs_code_clamps();
	band_valid_rejects();
	ichg_from_raw();
	decide_adc_fail_is_invalid();
	decide_no_vbus_is_off();
	decide_idle_above_stop_stays_off();
	decide_starts_at_start();
	decide_hysteresis_keeps_on();
	decide_stops_at_stop();
	decide_hot_blocks_until_hyst();
	decide_charger_overvolt_invalid();
	decide_overcurrent_latches();
	decide_normal_current_ok();
	decide_lowoff_after_3();
	decide_lowoff_on_usb_needs_lower();
	decide_lowoff_count_resets();
	printf("all %d checks passed\n", checks);
	return 0;
}
