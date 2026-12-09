/* Probing: G31 / G38.2-G38.5 in the interpreter, the stop at the touch on the simulated
 * machine (a block of material: X 100-300, Y 50-150, top at Z -50; a bore for the centre
 * macro), and the package's probe macros end to end. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "t.h"
#include "core/machine.h"
#include "core/macro.h"
#include "sim/fpga_sim.h"
#include "hal/fpga_regs.h"
#include "ui/ui.h"
void macros_scan(void);

static bool load_text(const char *src)
{
	arg_t a = { .path = "probe.nc", .text = src, .len = strlen(src) };
	return act(C_LOAD, &a, SRC_PANEL) && C.load_ok;
}

static void setup(void)
{
	fx_reset();
	SET.queue_ms = 50;                       /* as on the unit: probing caps it at 30 ms */
	SET.probe_port = 5;
	C.homed = true;                          /* the test moves are in machine coordinates (G53): refused before homing */
	WD.active = 0;
	memset(WD.wcs[0].off, 0, sizeof WD.wcs[0].off);
}

static bool run(const char *src)
{
	if (!load_text(src)) { printf("  load: %s (line %d)\n", C.load_err, C.load_err_line + 1); return false; }
	if (!act(C_START, NULL, SRC_PANEL)) return false;
	fx_until_idle(600000);
	return true;
}

/* arm a probe macro by file name, Start it, run to the end */
static bool run_macro(const char *file)
{
	char path[300];
	snprintf(path, sizeof path, "%s/%s", macro_dir_sys, file);
	arg_t a = { .path = path };
	if (!act(C_PROBE, &a, SRC_PANEL) || !C.macro_on) { printf("  arm %s: %s\n", file, C.msg); return false; }
	if (!act(C_START, NULL, SRC_PANEL)) { printf("  start %s: %s\n", file, C.msg); return false; }
	fx_until_idle(600000);
	return true;
}

static void go(double x, double y, double z)
{
	char b[120];
	int p = U.pane[SCR_RUN], rj = U.rjmode;
	snprintf(b, sizeof b, "G90 G53 G0 Z%.3f\nG53 G0 X%.3f Y%.3f\nM30\n", fmax(z, -40), x, y);
	run(b);
	if (z < -40) { snprintf(b, sizeof b, "G90 G53 G1 Z%.3f F300\nM30\n", z); run(b); }
	/* the loads put the Run page back on the toolpath (at the next frame): a test move keeps the pane */
	static fb_t fb;
	if (!fb.px) { fb.w = SCR_W; fb.h = SCR_H; fb.px = calloc((size_t)SCR_W * SCR_H, 2); }
	ui_render(&fb);
	U.pane[SCR_RUN] = p; U.rjmode = rj;
}

static void psnap(const char *name)
{
	static fb_t fb;
	if (!fb.px) { fb.w = SCR_W; fb.h = SCR_H; fb.px = calloc((size_t)SCR_W * SCR_H, 2); }
	ui_render(&fb);
	char path[128];
	snprintf(path, sizeof path, "snapshots/%s.ppm", name);
	FILE *f = fopen(path, "wb");
	if (!f) return;
	fprintf(f, "P6\n%d %d\n255\n", SCR_W, SCR_H);
	for (int i = 0; i < SCR_W * SCR_H; i++) {
		uint16_t v = fb.px[i];
		unsigned char c[3] = { (unsigned char)((v >> 8) & 0xF8), (unsigned char)((v >> 3) & 0xFC), (unsigned char)((v << 3) & 0xF8) };
		fwrite(c, 1, 3, f);
	}
	fclose(f);
}

/* the value the digit editor holds */
static double ed_value(void)
{
	char s[24];
	int k = 0;
	for (int i = 0; i < U.ed.n; i++) { if (i == U.ed.nint) s[k++] = '.'; s[k++] = U.ed.d[i]; }
	s[k] = 0;
	return (U.ed.neg ? -1 : 1) * atof(s);
}

/* owner 2026-11-08: a jog key press moves the step (0.5 mm by default) and presses add up -
 * none is lost while the axis still moves; a key still held when its step would brake goes on
 * at the step's speed and ramps up from there; Reset stops it and drops the rest */
static void test_jog_keys(void)
{
	SUITE("Jog keys: presses add up, a held key ramps slowly");
	ui_init();
	CHECK_NEAR(JOG_STEPS[U.step], 0.5, 0);                    /* the default step */
	go(150, 30, -20);
	U.screen = SCR_JOG; U.pane[SCR_JOG] = 0;
	/* ten quick presses (50 ms apart, quicker than a step takes) = 5 mm, exactly */
	double x0 = C.mo.pos[AX_X];
	for (int i = 0; i < 10; i++) { ui_key(K_XP); fx_run(20); ui_key_release(K_XP); fx_run(30); }
	fx_until_idle(5000);
	CHECK_NEAR(C.mo.pos[AX_X] - x0, 5, 1e-6);
	/* a press shorter than the hold time: the one step */
	x0 = C.mo.pos[AX_X];
	ui_key(K_XM); fx_run(150); ui_key_release(K_XM); fx_until_idle(5000);
	CHECK_NEAR(x0 - C.mo.pos[AX_X], 0.5, 1e-6);
	/* held (owner 2026-12-09): the step does not brake to a stop before the continuous jog. Where
	 * it would begin to brake the axis keeps the step's speed and the slow ramp goes on from it:
	 * the speed never drops between the press and the release, the acceleration stays within
	 * the axis. With the test machine's values, and with the unit's (accel 100 mm/s2,
	 * 16.67 mm/s, 50 ms queued; jog jerk 0 and 2000 mm/s3). */
	{
		axis_set_t ax0 = SET.ax[AX_Y];
		int q0 = SET.queue_ms; double jj0 = SET.jog_jerk, js0 = SET.jog_speed;
		for (int cfg = 0; cfg < 3; cfg++) {
			if (cfg) { SET.ax[AX_Y].accel = 100; SET.ax[AX_Y].jerk = 2000; SET.ax[AX_Y].max_speed = 16.67; SET.queue_ms = 50; SET.jog_jerk = cfg == 2 ? 2000 : 0; SET.jog_speed = 20; }
			const double A = SET.ax[AX_Y].accel, T = motion_jog_step_time(), vstep = 0.5 / T;
			double y0 = C.mo.pos[AX_Y];
			ui_key(K_YP);
			/* the plan's speed (jv, which runs the queue ahead) for "never slower"; the acceleration
			 * from what the simulated FPGA really moved per 10 ms, whole steps: one step of rounding
			 * is 0.05 mm/s, so up to 10 mm/s2 of noise on it */
			const double spm = SET.ax[AX_Y].steps_per_mm, qa = 2 / spm / 0.010 / 0.010;
			double prev = 0, amax = 0, vlow = 1e9, t_peak = -1, t_over = -1, v2 = 0, sv_prev = 0;
			int64_t sp = SIM.pos[AX_Y];
			bool mono = true;
			for (int t = 10; t <= 2000; t += 10) {
				fx_run(10);
				double v = C.mo.jv[AX_Y];
				if (v < prev - 1e-9) mono = false;
				double sv = (double)(SIM.pos[AX_Y] - sp) / spm / 0.010;
				sp = SIM.pos[AX_Y];
				amax = fmax(amax, fabs(sv - sv_prev) / 0.010);
				sv_prev = sv;
				if (t_peak < 0 && v >= vstep - 1e-9) t_peak = t / 1000.0;    /* at the step's speed */
				if (t_peak >= 0) vlow = fmin(vlow, v);                     /* the lowest speed from there on */
				if (t_over < 0 && C.mo.kh_v[AX_Y] > 0) t_over = t / 1000.0;  /* the hand-over */
				prev = v; v2 = v;
			}
			double vtop = fmin(fmin(SET.jog_speed, SET.ax[AX_Y].max_speed), vstep + JOG_RAMP_A * (2 - t_over));
			printf("  held key, %s: step %.2f mm/s for %.2f s, hand-over at %.2f s, lowest speed after the step's peak %.3f mm/s, largest accel %.1f of %.0f mm/s2, 2 s: %.2f mm/s\n",
				cfg == 0 ? "test machine" : cfg == 1 ? "unit values" : "unit values, jog jerk 2000", vstep, T, t_over, vlow, amax, A, v2);
			CHECK(mono);
			CHECK(t_peak > 0 && vlow >= vstep - 1e-6);
			CHECK(t_over >= JOG_HOLD_S && t_over <= T + 0.1 && fabs(C.mo.kh_v[AX_Y] - vstep) < 1e-6);
			CHECK(amax <= A * 1.05 + qa);
			CHECK(fabs(v2 - vtop) < 0.3);
			CHECK(fabs(C.mo.kstep[AX_Y]) < 1e-12 && C.mo.jog[AX_Y] == 1);
			/* released in the ramp: brakes to rest at the jog's deceleration, never speeds up */
			ui_key_release(K_YP);
			bool down = true; double dmax = 0; int ts = 0;
			for (; ts < 5000 && (!motion_idle(&C.mo) || fabs(sv_prev) > 1e-9); ts += 10) {
				fx_run(10);
				double v = C.mo.jv[AX_Y];
				if (v > prev + 1e-9) down = false;
				double sv = (double)(SIM.pos[AX_Y] - sp) / spm / 0.010;
				sp = SIM.pos[AX_Y];
				dmax = fmax(dmax, fabs(sv - sv_prev) / 0.010);
				sv_prev = sv; prev = v;
			}
			double dy = C.mo.pos[AX_Y] - y0;
			printf("    released at 2 s: at rest %.2f s later, largest decel %.1f mm/s2, Y moved %.3f mm\n", ts / 1000.0, dmax, dy);
			CHECK(down && motion_idle(&C.mo) && dmax <= A * 1.05 + qa && ts / 1000.0 < v2 / A + 0.3);
			CHECK(dy > 3 && dy < 25);
			/* a short press is exactly the step, also a press let go just before the hold time */
			for (int ms = 40; ms <= 190; ms += 50) {
				y0 = C.mo.pos[AX_Y];
				ui_key(K_YM); fx_run(ms); ui_key_release(K_YM);
				int tt = ms;
				for (; tt < 5000 && !motion_idle(&C.mo); tt += 10) fx_run(10);
				CHECK_NEAR(y0 - C.mo.pos[AX_Y], 0.5, 1e-6);
				if (ms == 40) printf("    a short press: 0.5 mm in %.2f s\n", tt / 1000.0);
			}
			/* released just after the hand-over: it brakes from the step's speed, a little past the step */
			y0 = C.mo.pos[AX_Y];
			ui_key(K_YP);
			for (int t = 0; t < 1000 && C.mo.kh_v[AX_Y] <= 0; t += 10) fx_run(10);
			CHECK(C.mo.kh_v[AX_Y] > 0);
			ui_key_release(K_YP); fx_until_idle(5000);
			CHECK(C.mo.pos[AX_Y] - y0 >= 0.5 - 1e-6 && C.mo.pos[AX_Y] - y0 < 0.5 + 0.1);
			/* held into a limit (the bench box 3 mm ahead): it stops on the limit */
			bool bl = SET.bench_limits; double bmax = SET.ax[AX_Y].bench_max, bmin = SET.ax[AX_Y].bench_min;
			SET.bench_limits = true; SET.ax[AX_Y].bench_max = C.mo.pos[AX_Y] + 3; SET.ax[AX_Y].bench_min = C.mo.pos[AX_Y] - 300;
			double lim = SET.ax[AX_Y].bench_max, over = 0;
			ui_key(K_YP);
			for (int t = 0; t < 6000; t += 10) { fx_run(10); over = fmax(over, C.mo.pos[AX_Y] - lim); if (t > 500 && motion_idle(&C.mo)) break; }
			CHECK(motion_idle(&C.mo) && fabs(C.mo.pos[AX_Y] - lim) < 0.001 && over < 1e-6);
			ui_key_release(K_YP); fx_until_idle(2000);
			SET.bench_limits = bl; SET.ax[AX_Y].bench_max = bmax; SET.ax[AX_Y].bench_min = bmin;
			/* back, for the next round */
			y0 = C.mo.pos[AX_Y];
			for (int i = 0; i < 40; i++) { ui_key(K_YM); ui_key_release(K_YM); }
			fx_until_idle(20000);
			CHECK_NEAR(y0 - C.mo.pos[AX_Y], 20, 1e-6);
		}
		SET.ax[AX_Y] = ax0; SET.queue_ms = q0; SET.jog_jerk = jj0; SET.jog_speed = js0;
	}
	/* Reset in the middle of twenty presses: it stops, the rest is dropped */
	x0 = C.mo.pos[AX_X];
	for (int i = 0; i < 20; i++) { ui_key(K_XP); ui_key_release(K_XP); }
	fx_run(100);
	ui_key(K_F3); fx_until_idle(5000);
	CHECK(C.mo.pos[AX_X] - x0 < 9 && fabs(C.mo.kstep[AX_X]) < 1e-12 && motion_idle(&C.mo));
	/* continuous: no step, the slow ramp from the press */
	U.step = NJOG_STEPS - 1;
	ui_key(K_YM); fx_run(300);
	CHECK(C.mo.jv[AX_Y] < 0 && C.mo.jv[AX_Y] >= -1 - 1e-6);
	ui_key_release(K_YM); fx_until_idle(5000);
	U.step = 2;
	/* the Run page's jog pane does the same */
	U.screen = SCR_RUN; U.pane[SCR_RUN] = 2; U.rjmode = 0;
	x0 = C.mo.pos[AX_X];
	for (int i = 0; i < 4; i++) { ui_key(K_XM); ui_key_release(K_XM); fx_run(10); }
	fx_until_idle(5000);
	CHECK_NEAR(x0 - C.mo.pos[AX_X], 2, 1e-6);
	/* a program loaded, or the Run page opened from another screen: the toolpath, not the jog pane */
	load_text("G0 X0\nM30\n");
	psnap("51_run_after_load");
	CHECK(ui_pane() == 0 && U.rjmode == 0);
	U.pane[SCR_RUN] = 2; U.rjmode = 2;
	ui_goto(SCR_JOG); ui_goto(SCR_RUN);
	CHECK(ui_pane() == 0 && U.rjmode == 0);
	U.screen = SCR_RUN; U.pane[SCR_RUN] = 0;
}

/* user 2026-11-08: the Run page's third pane (the DRO) jogs with the arrows while no program
 * runs; F4 Zero axis (0, then the tool radius), F5 probe in a direction (then the value of
 * the touch point, the radius remembered) and macros on F1-F4 / F6, F6 the outputs */
static void test_jog_pane(void)
{
	SUITE("Run page: the jog pane (jog, zero axis, directional probe, macro keys, outputs)");
	memset(WD.wcs[0].off, 0, sizeof WD.wcs[0].off); WD.active = 0;
	WD.loaded_tool = 1; WD.tool[0].dia = 6;
	SET.probe_dir_r = 0;
	ui_init();
	U.screen = SCR_RUN; U.pane[SCR_RUN] = 0;
	ui_key(K_TAB); ui_key(K_TAB);
	CHECK(ui_pane() == 2 && run_jog_pane());
	psnap("50_run_jog_pane");
	/* the arrows jog, the step as on the Jog page */
	go(80, 100, -55);
	U.step = 3;                                              /* 1 mm */
	ui_key(K_XP); ui_key_release(K_XP); fx_until_idle(5000);
	CHECK_NEAR(C.mo.pos[AX_X], 81, 1e-6);
	/* F4 Zero axis: a direction = 0, the same again = minus the direction times the tool radius */
	ui_key(K_F4);
	CHECK(U.rjmode == 1);
	ui_key(K_XP); CHECK_NEAR(WD.wcs[0].off[AX_X], 81, 1e-9);
	{ sk_t sk[7] = { { 0 } }; run_sk(sk); CHECK(sk[3].on && strncmp(sk[3].sub, "on", 2) != 0); }   /* F4 orange, no "on" */
	psnap("50b_run_zero_mode");
	ui_key(K_XP); CHECK_NEAR(WD.wcs[0].off[AX_X], 84, 1e-9);   /* X here = -3 */
	CHECK(U.rjmode == 0);                                      /* the radius ends zero mode (owner 2026-11-08) */
	{ sk_t sk[7] = { { 0 } }; run_sk(sk); CHECK(!sk[3].on); }
	ui_key(K_XP); ui_key_release(K_XP); fx_until_idle(5000); CHECK_NEAR(C.mo.pos[AX_X], 82, 1e-6);   /* the arrow jogs again */
	go(81, 100, -55); fx_until_idle(5000);
	ui_key(K_F4); ui_key(K_XP); CHECK_NEAR(WD.wcs[0].off[AX_X], 81, 1e-9);
	ui_key(K_YP); CHECK(U.rjmode == 1);                        /* another direction: still zero mode */
	ui_key(K_ENTER); CHECK_NEAR(WD.wcs[0].off[AX_Z], C.mo.pos[AX_Z], 1e-9);   /* Z: always 0 */
	CHECK_NEAR(C.mo.pos[AX_X], 81, 1e-6);                      /* nothing moved */
	ui_key(K_F4); CHECK(U.rjmode == 0);
	/* F5 + X+: touches the block's left side (X 100), then asks the value of that point */
	memset(WD.wcs[0].off, 0, sizeof WD.wcs[0].off);
	ui_key(K_F5); CHECK(U.rjmode == 2);
	ui_key(K_XP);
	CHECK(U.dp.on && C.macro_on);
	fx_until_idle(60000);
	run_probe_poll();
	CHECK(!C.macro_on && U.ed.on && strstr(U.ed.label, "X+") != NULL && fabs(ed_value()) < 1e-9);
	CHECK(C.probe_last.hit && fabs(C.probe_last.at[AX_X] - 100) < 0.05);
	CHECK_NEAR(C.mo.pos[AX_X], C.probe_last.at[AX_X] - SET.probe_retract, 1e-6);   /* backed off exactly 2 from the touch (it read 1.931) */
	CHECK(ui_pane() == 2 && U.rjmode == 2);                    /* back in the jog pane */
	U.ed.on = false; U.ed.ok(-3, U.ed.ctx);                    /* the tool's centre: 3 mm before the edge */
	CHECK_NEAR(WD.wcs[0].off[AX_X], C.probe_last.at[AX_X] + 3, 1e-9);
	CHECK_NEAR(SET.probe_dir_r, 3, 1e-9);                      /* remembered as the radius */
	/* the other way: the radius again, with its sign */
	go(320, 100, -55);
	ui_key(K_XM); fx_until_idle(60000); run_probe_poll();
	CHECK(U.ed.on && strstr(U.ed.label, "X-") && fabs(ed_value() - 3) < 1e-9);
	CHECK(fabs(C.probe_last.at[AX_X] - 300) < 0.05);
	U.ed.on = false; U.ed.ok(5, U.ed.ctx);                     /* came from + side: +5 is a radius */
	CHECK_NEAR(SET.probe_dir_r, 5, 1e-9);
	CHECK_NEAR(WD.wcs[0].off[AX_X], C.probe_last.at[AX_X] - 5, 1e-9);
	ui_key(K_XM); fx_until_idle(60000); run_probe_poll();
	CHECK(U.ed.on && fabs(ed_value() - 5) < 1e-9);
	U.ed.on = false; U.ed.ok(-2, U.ed.ctx);                    /* a value past the edge: not a radius */
	CHECK_NEAR(SET.probe_dir_r, 0, 1e-9);
	ui_key(K_XM); fx_until_idle(60000); run_probe_poll();    /* (still beside it) */
	CHECK(U.ed.on && fabs(ed_value()) < 1e-9);                 /* so 0 next time */
	U.ed.on = false;
	/* Z-: from above, always 0 */
	SET.probe_dir_r = 4;
	go(200, 100, -45);
	ui_key(K_ENTER); fx_until_idle(60000); run_probe_poll();
	CHECK(U.ed.on && strstr(U.ed.label, "Z-") && fabs(ed_value()) < 1e-9 && fabs(C.probe_last.at[AX_Z] + 50) < 0.05);
	U.ed.on = false; U.ed.ok(0, U.ed.ctx);
	CHECK_NEAR(WD.wcs[0].off[AX_Z], C.probe_last.at[AX_Z], 1e-9);
	CHECK_NEAR(SET.probe_dir_r, 4, 1e-9);                      /* Z leaves the radius alone */
	/* Z+: no probe */
	C.msg[0] = 0;
	ui_key(K_CANCEL); CHECK(!C.macro_on && strstr(C.msg, "Z+") != NULL);
	/* macros on keys: on the Macros page F5 Key, then F1-F4 or F6, puts the selected one on
	 * that key. A macro keeps its key unless that same key is given to another macro */
	memset(macro_keys, 0, sizeof macro_keys);
	U.screen = SCR_MACROS; macros_scan();
	{
		static macro_t ml[MACRO_MAX];
		int n = macro_scan(ml, MACRO_MAX), want = -1;
		for (int i = 0; i < n; i++) if (!strcmp(ml[i].name, "Probe Z-")) want = i;
		CHECK(want >= 0 && ml[want].builtin);
		U.macro = want;
		int other = want ? 0 : 1, third = -1;
		for (int i = 0; i < n; i++) if (i != want && i != other) { third = i; break; }
		CHECK(n >= 3 && third >= 0);
		const char *on = ml[other].name, *tn = ml[third].name;
		extern sk_t ui_sk_shown[7];
		psnap("53a_macros");
		CHECK(!ui_sk_shown[1].label && !strcmp(ui_sk_shown[4].label, "Key") && strstr(ui_sk_shown[4].sub, "no key"));
		ui_key(K_F2); CHECK(!macro_keys[0][0] && !macro_keys[1][0]);   /* F2 is nothing here now */
		ui_key(K_F5);
		psnap("53b_macros_assign");
		CHECK(!strcmp(ui_sk_shown[0].label, "Assign to F1") && !strcmp(ui_sk_shown[0].sub, "free") && !strcmp(ui_sk_shown[5].label, "Assign to F6"));
		CHECK(!strcmp(ui_sk_shown[4].label, "Key") && ui_sk_shown[4].on == 1);
		ui_key(K_F1);
		CHECK(!strcmp(macro_keys[0], "Probe Z-") && strstr(C.msg, "is on F1 now"));
		U.macro = other; ui_key(K_F5); ui_key(K_F2);        /* a second macro on another key: the first keeps F1 */
		CHECK(!strcmp(macro_keys[0], "Probe Z-") && !strcmp(macro_keys[1], on));
		U.macro = third; ui_key(K_F5);
		psnap("53c_macros_assign_taken");
		CHECK(!strncmp(ui_sk_shown[0].sub, "Probe Z-", 8) && !strcmp(ui_sk_shown[2].sub, "free"));
		ui_key(K_F6);                                       /* a third on F6: both stay */
		CHECK(!strcmp(macro_keys[0], "Probe Z-") && !strcmp(macro_keys[1], on) && !strcmp(macro_keys[4], tn));
		ui_key(K_F5); ui_key(K_F5);                         /* F5 again: nothing assigned */
		CHECK(!strcmp(macro_keys[0], "Probe Z-") && !strcmp(macro_keys[1], on) && !strcmp(macro_keys[4], tn));
		ui_key(K_F5); ui_key(K_YM); ui_key(K_F1);           /* left with another key: F1 arms again, assigns nothing */
		CHECK(!strcmp(macro_keys[0], "Probe Z-"));
		act(C_STOP, NULL, SRC_PANEL); U.screen = SCR_MACROS;
		U.macro = other; ui_key(K_F5); ui_key(K_F1);        /* the same key to another macro: that one loses it */
		CHECK(!strcmp(macro_keys[0], on) && !macro_keys[1][0] && !strcmp(macro_keys[4], tn) && strstr(C.msg, "Probe Z- has no key any more"));
		ui_key(K_F5);
		ui_key(K_F1);                                       /* its own key again: taken off */
		CHECK(!macro_keys[0][0] && strstr(C.msg, "has no key now"));
		U.macro = third; ui_key(K_F5); ui_key(K_F6);
		CHECK(!macro_keys[4][0]);
		U.macro = want; ui_key(K_F5); ui_key(K_F6);
	}
	CHECK(!macro_keys[0][0] && !strcmp(macro_keys[4], "Probe Z-"));
	memset(macro_keys, 0, sizeof macro_keys);
	macro_keys_load();                                         /* kept */
	CHECK(!strcmp(macro_keys[4], "Probe Z-") && macro_key_of("probe z-") == 4);
	/* ... and F5 + F6 on the Run page runs it at once (no value asked: it is a macro) */
	U.screen = SCR_RUN; U.pane[SCR_RUN] = 2; U.rjmode = 2;
	go(200, 100, -45);
	psnap("51_run_probe_macros");
	uint32_t seq = C.probe_seq;
	ui_key(K_F6);
	CHECK(C.macro_on && (C.m == M_RUN || C.m == M_PROBING));
	fx_until_idle(60000); run_probe_poll();
	CHECK(C.probe_seq == seq + 2 && C.probe_last.hit && !U.ed.on && !C.macro_on);   /* search, then the slow touch */
	memset(macro_keys, 0, sizeof macro_keys); macro_keys_save();
	/* F6 Outputs: OUT1 spindle (F6), OUT2 coolant, OUT3 free ("OUT3") */
	SET.out_spindle = 1; SET.out_flood = 2; SET.out_aux = 0; SET.out_enable = 0;
	CHECK(ui_pane() == 0);                                     /* the macro's start put the page on the toolpath */
	U.pane[SCR_RUN] = 2; U.rjmode = 0;
	ui_key(K_F6); CHECK(U.rjmode == 3);
	psnap("52_run_outputs");
	ui_key(K_F2); fx_run(20);
	CHECK(C.out_manual == 4 && (C.fp.outputs & 4));
	ui_key(K_F1); fx_run(20);
	CHECK((C.coolant & 1) && (C.fp.outputs & 2));
	ui_key(K_F6); fx_run(20);
	CHECK(C.spindle && (C.fp.outputs & 1));
	ui_key(K_F1); ui_key(K_F2); ui_key(K_F6); fx_run(20);
	CHECK(!C.coolant && !C.out_manual && !C.spindle && !(C.fp.outputs & 7));
	ui_key(K_F2); act(C_ESTOP_IN, NULL, SRC_MACHINE); fx_run(20);   /* an E-stop drops them */
	CHECK(!C.out_manual);
	act(C_ESTOP_OUT, NULL, SRC_MACHINE); act(C_DRIVES_ON, NULL, SRC_PANEL); fx_run(20);
	ui_key(K_F5); CHECK(U.rjmode == 0);
	/* not while a program runs: Tab skips the pane, and a start leaves it */
	U.pane[SCR_RUN] = 1;
	{
		const char *pr = "G21 G90\nG0 X150 Y20\nG0 X80\nM30\n";
		arg_t a = { .path = "p.nc", .text = pr, .len = strlen(pr) };
		act(C_LOAD, &a, SRC_PANEL);
		U.prog_line = 0;                                         /* the cursor on the start line: not browsing */
		act(C_START, NULL, SRC_PANEL);
		CHECK(C.m == M_RUN && !run_jog_allowed());
		ui_key(K_TAB);                                           /* the start put it on the toolpath: Program, */
		CHECK(ui_pane() == 1);
		ui_key(K_TAB);                                           /* then the toolpath again */
		CHECK(ui_pane() == 0);
		fx_until_idle(60000);
	}
	ui_key(K_TAB); ui_key(K_TAB);
	CHECK(ui_pane() == 2);
	U.pane[SCR_RUN] = 0; U.rjmode = 0;
	/* the view: G83 pecks numbered 1, 2, ... (each its own colour in the wireframe) */
	{
		const char *pr = "G21 G90\nG0 Z5\nG98 G83 X10 Y10 Z-6 R1 Q2 F100\nG80\nM30\n";
		arg_t a = { .path = "peck.nc", .text = pr, .len = strlen(pr) };
		act(C_LOAD, &a, SRC_PANEL);
		int feeds = 0, last = 0; bool order = true;
		for (int i = 0; i < C.prog.npv; i++) {
			const pv_t *v = &C.prog.pv[i];
			if (v->peck && !v->rapid) { feeds++; if (v->peck != last + 1) order = false; last = v->peck; }
		}
		printf("  G83 to Z-6 from R1, Q2: %d peck feeds\n", feeds);
		CHECK(feeds == 4 && order);                          /* -1, -3, -5, -6 */
		memset(WD.wcs[0].off, 0, sizeof WD.wcs[0].off);
		const char *p2 = "G21 G90\nG0 Z5\nG98 G83 X10 Y10 Z-6 R1 Q2 F100\nX30 Z-9\nG80\nG0 X0 Y0\nG1 Z-1 F200\nG1 X40\nY20\nX0\nY0\nG0 Z5\nM30\n";
		arg_t a2 = { .path = "peck2.nc", .text = p2, .len = strlen(p2) };
		act(C_LOAD, &a2, SRC_PANEL);
		U.screen = SCR_RUN; U.pane[SCR_RUN] = 0; U.view.iso = true; U.view.saver = false; U.view.zoom = 1; U.view.panx = U.view.pany = 0;
		psnap("53_peck_iso");
		U.view.iso = false; U.view.zoom = 1;
	}
}

void test_probe(void)
{
	SUITE("probing: G31 / G38.x and the probe macros");
	setup();
	snprintf(macro_dir_sys, sizeof macro_dir_sys, "../install/usb/ddcsv4");

	/* no probe input: a program that probes does not load, the routines refuse */
	SET.probe_port = 0;
	CHECK(!load_text("G21 G90\nG38.2 Z-10 F100\n") && strstr(C.load_err, "Settings > Probe"));
	{ arg_t a = { .path = "macro-probe-z.nc" }; CHECK(can(C_PROBE, &a, SRC_PANEL) != NULL); }
	SET.probe_port = 5;

	/* the interpreter: one feed move tagged as probing, the result vars as if it touched at
	 * the target (G38.2 / G31) or not (G38.3) until the machine reports */
	{
		gc_t g; gc_op_t op; double p0[NAXES] = { 0, 0, 0, 0 };
		const char *src = "G21 G90 F120\nG38.2 Z-5\n#100 = #5063\n#101 = #5070\nG38.3 X4\n#102 = #5070\nG31 Y3 F50\n#103 = #5062\nM30\n";
		gc_begin(&g, src, strlen(src), p0);
		int n = 0, probes = 0;
		while (gc_next(&g, &op) == 1 && op.kind != OP_END) { n++; if (op.kind == OP_LINE && op.probe) probes++; }
		CHECK(probes == 3 && !g.err[0]);
		CHECK_NEAR(g.com[0], -5, 1e-9); CHECK_NEAR(g.com[1], 1, 0); CHECK_NEAR(g.com[2], 0, 0); CHECK_NEAR(g.com[3], 3, 1e-9);
		gc_begin(&g, "G21 G90\nG38.2 Z-5\n", 18, p0);
		gc_next(&g, &op);
		CHECK(op.probe == PROBE_TOUCH_ERR && !op.rapid && op.feed > 0);   /* F from the default feed */
		gc_begin(&g, "G21 G38.2 F100\n", 15, p0);
		CHECK(gc_next(&g, &op) < 0 && strstr(g.err, "axis word"));
		SET.gc_cutcomp = 2;
		gc_begin(&g, "G21 G90 T1 G41 D1 G1 X10 F100\nG38.2 Z-5\n", 41, p0);
		while (gc_next(&g, &op) == 1) {}
		CHECK(strstr(g.err, "G40") != NULL);
		SET.gc_cutcomp = 0;
	}

	/* G38.2 down onto the block: stops at the top (Z -50), the program goes on from there */
	go(200, 100, -40);
	CHECK(run("G21 G90 F100\nG38.2 Z-60\n#100 = #5063\n#101 = #5070\nG91 G0 Z5\nG90\nM30\n"));
	printf("  touched at Z %.4f, then up 5 to %.4f (fpga queue while probing: %d ms)\n", C.gc.com[0], C.mo.pos[AX_Z], PROBE_QUEUE_BLOCKS * 10);
	CHECK_NEAR(C.gc.com[0], -50, 0.02);
	CHECK_NEAR(C.gc.com[1], 1, 0);
	CHECK(C.probe_last.valid && C.probe_last.hit);
	CHECK(C.mo.pos[AX_Z] > -45.15 && C.mo.pos[AX_Z] < -44.99);   /* stopped within 0.15 mm past the touch */
	CHECK(C.m == M_IDLE && SIM.crashes == 0);
	/* owner (local-69): the result stays readable with "Finished", not gone in 0.4 s */
	CHECK(strstr(C.msg, "Finished · probe Z-50.0") != NULL && C.msg_ms >= 10000);

	/* a touch while jogging stops the jog (owner, local-69) */
	{
		go(200, 100, -45);
		motion_jog_cont(&C.mo, AX_Z, -1);
		fx_run(6000);
		CHECK(!motion_jogging(&C.mo) && strstr(C.msg, "jog stopped") != NULL);
		printf("  jog Z- onto the block: stopped at Z %.3f (top -50)\n", C.mo.pos[AX_Z]);
		CHECK(C.mo.pos[AX_Z] > -53 && C.mo.pos[AX_Z] < -49.9);   /* the jog's own braking distance */
		/* moving away from it: a contact bouncing as it lifts off does not stop the jog */
		C.msg[0] = 0;
		SIM.probe_force = true; fx_run(100);
		motion_jog_cont(&C.mo, AX_Z, 1);
		fx_run(50);
		SIM.probe_force = false; fx_run(10); SIM.probe_force = true; fx_run(10); SIM.probe_force = false;
		fx_run(200);
		CHECK(motion_jogging(&C.mo) && !strstr(C.msg, "jog stopped"));
		motion_jog_cont(&C.mo, AX_Z, 0);
		fx_until_idle(10000);
	}
	/* local-78 B1 + R1: turning the wheel on through the touch. The stop brakes within its
	 * ramp (never "cut dead"), clicks during the braking are dropped, and that axis/direction
	 * stays blocked for the wheel until the dead-man is released; the other way is free */
	{
		go(200, 100, -48);
		SIM.pendant_held = true; SIM.pendant_axis = AX_Z; SIM.pendant_mult = 100;
		fx_run(30);
		bool homed = C.homed;
		int stopped_at = -1;
		for (int i = 0; i < 400; i++) {
			arg_t j = { .axis = AX_Z, .dir = -1, .kind = 1, .dist = 0.15 };
			act(C_JOG, &j, SRC_PANEL);
			fx_run(10);
			if (stopped_at < 0 && strstr(C.msg, "jog stopped")) stopped_at = i;
		}
		fx_until_idle(5000);
		printf("  wheel onto the block: stopped at Z %.3f, wheel blocked: %s\n", C.mo.pos[AX_Z], C.probe_block.axis == AX_Z ? "yes" : "no");
		CHECK(stopped_at >= 0 && !strstr(C.msg, "cut dead") && C.homed == homed);
		CHECK(C.mo.pos[AX_Z] > -53 && C.mo.pos[AX_Z] < -49.9);
		CHECK(C.probe_block.axis == AX_Z && C.probe_block.dir == -1);
		{ arg_t j = { .axis = AX_Z, .dir = -1, .kind = 1, .dist = 0.1 }; CHECK(!act(C_JOG, &j, SRC_PANEL)); }
		{ arg_t j = { .axis = AX_Z, .dir = 1, .kind = 1, .dist = 0.01 }; CHECK(act(C_JOG, &j, SRC_PANEL)); }
		fx_until_idle(5000);
		CHECK(ctl_probe_active() && C.probe_block.axis == AX_Z);   /* still touching: still blocked */
		/* R1b (owner, local-86): the probe free again (30 ms) frees the direction, dead-man still held */
		{ arg_t j = { .axis = AX_Z, .dir = 1, .kind = 1, .dist = 4 }; CHECK(act(C_JOG, &j, SRC_PANEL)); }
		fx_until_idle(5000);
		CHECK(!ctl_probe_active() && SIM.pendant_held);
		fx_run(40);
		CHECK(C.probe_block.axis == -1);
		{ arg_t j = { .axis = AX_Z, .dir = -1, .kind = 1, .dist = 0.1 }; CHECK(act(C_JOG, &j, SRC_PANEL)); }
		fx_until_idle(5000);
		SIM.pendant_held = false; fx_run(30);
		CHECK(C.probe_block.axis == -1);                     /* dead-man released: free (also clears a block) */
		SIM.pendant_axis = -1;
	}
	/* local-78 B2: a step jog in X running into the probe stops too */
	{
		go(95, 100, -55);
		arg_t j = { .axis = AX_X, .dir = 1, .dist = 10 };
		CHECK(act(C_JOG, &j, SRC_PANEL));
		fx_until_idle(10000);
		printf("  X step jog into the block side (X 100): stopped at X %.3f\n", C.mo.pos[AX_X]);
		CHECK(strstr(C.msg, "jog stopped") != NULL && C.mo.pos[AX_X] > 99.9 && C.mo.pos[AX_X] < 103);
		go(95, 100, -40);
	}
	/* TryCut assumes the probe result: a routine's G10 must not write a real offset */
	{
		go(20, 20, -40);
		WD.wcs[0].off[AX_Z] = -45;                       /* TryCut holds Z above work zero: keep it in the sim's travel */
		double z0 = WD.wcs[0].off[AX_Z];
		load_text("G21 G91 G38.2 Z-15 F100\nG10 L20 P1 Z0\nG90\nM30\n");
		C.armed = ARM_TRYCUT;
		act(C_START, NULL, SRC_PANEL);
		fx_until_idle(600000);
		CHECK_NEAR(WD.wcs[0].off[AX_Z], z0, 0);
		CHECK(C.m == M_IDLE);
		C.armed = ARM_RUN; WD.wcs[0].off[AX_Z] = 0;
	}
	/* a bounce just before a probing move is not "already touching": it settles first */
	{
		go(20, 20, -40);
		load_text("G21 G90 F300\nG38.3 Z-42\nM30\n");
		SIM.probe_force = true; fx_run(10); SIM.probe_force = false;
		act(C_START, NULL, SRC_PANEL);
		fx_until_idle(600000);
		CHECK(!strstr(C.msg, "already touching") && C.m == M_IDLE);
		CHECK_NEAR(C.mo.pos[AX_Z], -42, 1e-6);
		CHECK(strstr(C.msg, "probe: no contact") != NULL);
	}

	/* local-58 on the unit: after a touch the app stayed "moving" for good (Start refused) and
	 * the program never went on. (a) controlled stop off: the touch still brakes on the path,
	 * nothing is flushed, the program goes on; (b) the FPGA's "playing" flag stuck after the
	 * touch with the queue empty: ignored after 500 ms, the program ends, Start works again */
	{
		go(200, 100, -40);
		bool gs = SET.graceful_stop; SET.graceful_stop = false; SIM.flush_on_mode_off = true;
		CHECK(run("G21 G91 G38.2 Z-15 F100\nG90\nM30\n"));
		CHECK(C.m == M_IDLE && motion_idle(&C.mo) && C.probe_last.valid && C.probe_last.hit);
		CHECK_NEAR(C.probe_last.at[AX_Z], -50, 0.02);
		CHECK(SIM.cnt[AX_Z] == (int32_t)C.mo.steps[AX_Z]);   /* nothing dropped: the counter is the command */
		SET.graceful_stop = gs; SIM.flush_on_mode_off = false;

		go(200, 100, -40);
		uint32_t stale0 = C.mo.busy_stale;
		SIM.status_stuck = (uint16_t)FR_STATUS_BLOCK(AX_Z);
		CHECK(run("G21 G91 G38.2 Z-15 F100\nG90\nM30\n"));
		CHECK(C.m == M_IDLE && motion_idle(&C.mo) && C.probe_last.hit);
		CHECK(C.mo.busy_stale == stale0 + 1);
		CHECK(run("G21 G91 G0 Z5\nG90\nM30\n"));             /* Start is not refused, no new 500 ms wait */
		CHECK(C.m == M_IDLE && motion_idle(&C.mo) && C.mo.busy_stale == stale0 + 1);
		CHECK_NEAR(C.mo.pos[AX_Z], C.probe_last.at[AX_Z] + 5, 0.2);
		/* stuck while idle (Reset after the touch, then a jog): clears by itself within 0.5 s */
		act(C_STOP, NULL, SRC_PANEL);
		SIM.status_stuck = (uint16_t)FR_STATUS_BLOCK(AX_Y);
		fx_run(20);
		CHECK(!motion_idle(&C.mo));                           /* a fresh bit: busy until proven stale */
		fx_run(600);
		CHECK(motion_idle(&C.mo) && C.mo.busy_stale == stale0 + 2);
		CHECK(run("G21 G91 G0 Z1\nG90\nM30\n") && C.m == M_IDLE);
		SIM.status_stuck = 0;
		fx_run(100);
		CHECK(C.mo.stale_bits == 0);                          /* cleared once the flag reads clear */
	}

	/* G38.2 in the air: no contact = the program stops at the end of the move */
	go(20, 20, -40);
	load_text("G21 G90 F300\nG38.2 Z-45\nG0 Z-20\nM30\n");
	act(C_START, NULL, SRC_PANEL);
	fx_until_idle(600000);
	CHECK(C.m == M_IDLE && strstr(C.msg, "no contact"));
	CHECK_NEAR(C.mo.pos[AX_Z], -45, 1e-6);                 /* not on to Z -20 */
	/* G38.3: the same, but it goes on and #5070 = 0 */
	go(20, 20, -40);
	CHECK(run("G21 G90 F300\nG38.3 Z-45\n#100 = #5070\nG0 Z-20\nM30\n"));
	CHECK_NEAR(C.gc.com[0], 0, 0);
	CHECK_NEAR(C.mo.pos[AX_Z], -20, 1e-6);

	/* touching before it moves: refused with not one step of the probing move (test manager,
	 * local-57: it moved Z 0.08 mm first). The move before it runs to its end as programmed */
	go(20, 20, -40);
	SIM.probe_force = true;
	load_text("G21 G90 F100\nG0 Z-41\nG38.2 Z-45\nM30\n");
	act(C_START, NULL, SRC_PANEL);
	fx_until_idle(600000);
	SIM.probe_force = false;
	CHECK(strstr(C.msg, "already touching") != NULL);
	CHECK(SIM.cnt[AX_Z] == -41 * 2000);
	CHECK_NEAR(C.mo.pos[AX_Z], -41, 1e-9);

	/* G38.4: inside the block, up until contact is lost (at its top) */
	go(200, 100, -55);
	CHECK(run("G21 G90 F100\nG38.4 Z-40\n#100 = #5063\nM30\n"));
	CHECK_NEAR(C.gc.com[0], -50, 0.02);

	/* a resume past a probing line: the state is rebuilt as if it touched at the target */
	{
		gc_t g; double p0[NAXES] = { 0, 0, 0, 0 };
		const char *src = "G21 G90 F100\nG38.2 Z-5\nG0 Z[#5063 + 2]\nM30\n";
		gc_begin(&g, src, strlen(src), p0);
		CHECK(gc_seek(&g, 2) == 0 && g.probed);
		CHECK_NEAR(g.pos[AX_Z], -5, 1e-9);
	}

	/* --- the package's probe macros (two touches: search, back off, slow touch) --- */
	SET.probe_feed = 100; SET.probe_slow = 25; SET.probe_retract = 2; SET.probe_travel = 25;
	SET.probe_clear = 10; SET.probe_depth = 5; SET.probe_tip = 2; SET.probe_plate = 10;
	{
		static macro_t ml[MACRO_MAX];
		int nm = macro_scan(ml, MACRO_MAX), np = 0;
		for (int k = 0; k < nm; k++) np += !strncmp(ml[k].name, "Probe", 5);
		CHECK(np == 15);                                    /* 10 in the package, 5 built in (X+ X- Y+ Y- Z-) */
		/* every one loads (placeholders, expressions, labels) */
		for (int k = 0; k < nm; k++) {
			if (strncmp(ml[k].name, "Probe", 5)) continue;
			arg_t a = { .path = ml[k].path };
			bool ok = act(C_PROBE, &a, SRC_PANEL) && C.macro_on;
			if (!ok) printf("  %s: %s\n", ml[k].name, C.msg);
			CHECK(ok);
			act(C_STOP, NULL, SRC_PANEL);
		}
	}
	/* Z plate (10 mm on the block's top): Z0 = the block's top */
	go(200, 100, -40);
	CHECK(run_macro("macro-probe-z.nc"));
	printf("  Z plate: G54 Z = %.4f (expected -60), now at work Z %.3f\n", WD.wcs[0].off[AX_Z], ctl_work(AX_Z));
	CHECK_NEAR(WD.wcs[0].off[AX_Z], -60, 0.01);
	CHECK(!C.macro_on && C.m == M_IDLE);

	/* left edge (tip 2 mm): X0 = 101 (the probe centre touches at 100, the edge is a radius on) */
	memset(WD.wcs[0].off, 0, sizeof WD.wcs[0].off);
	go(105, 100, -46);
	CHECK(run_macro("macro-probe-left-edge.nc"));
	CHECK_NEAR(WD.wcs[0].off[AX_X], 101, 0.01);
	CHECK_NEAR(C.mo.pos[AX_X], 105, 1e-6); CHECK_NEAR(C.mo.pos[AX_Z], -46, 1e-6);   /* back at the start */
	/* back edge (search -Y from behind): Y0 = 150 - 1 */
	go(200, 145, -46);
	CHECK(run_macro("macro-probe-back-edge.nc"));
	CHECK_NEAR(WD.wcs[0].off[AX_Y], 149, 0.01);

	/* outside corner front-left: X0 Y0 = (101, 51) */
	memset(WD.wcs[0].off, 0, sizeof WD.wcs[0].off);
	go(105, 55, -46);
	CHECK(run_macro("macro-probe-corner-front-left.nc"));
	printf("  corner front-left: G54 X %.4f Y %.4f (expected 101, 51)\n", WD.wcs[0].off[AX_X], WD.wcs[0].off[AX_Y]);
	CHECK_NEAR(WD.wcs[0].off[AX_X], 101, 0.01); CHECK_NEAR(WD.wcs[0].off[AX_Y], 51, 0.01);
	/* back-right: (299, 149) */
	go(295, 145, -46);
	CHECK(run_macro("macro-probe-corner-back-right.nc"));
	CHECK_NEAR(WD.wcs[0].off[AX_X], 299, 0.01); CHECK_NEAR(WD.wcs[0].off[AX_Y], 149, 0.01);

	/* started over the work, too far from the edge: it touches on the way down and stops,
	 * the work offset unchanged */
	memset(WD.wcs[0].off, 0, sizeof WD.wcs[0].off);
	go(150, 100, -46);
	run_macro("macro-probe-left-edge.nc");
	CHECK(C.m == M_IDLE && strstr(C.msg, "on the way down") != NULL);
	CHECK_NEAR(WD.wcs[0].off[AX_X], 0, 0);

	/* bore centre: a 20 mm hole at (200, 100), started off centre inside it */
	SIM.box_on = false; SIM.bore_on = true; SIM.bore_x = 200; SIM.bore_y = 100; SIM.bore_r = 10; SIM.bore_top = -50;
	go(203, 98, -55);
	CHECK(run_macro("macro-probe-bore-centre.nc"));
	printf("  bore centre: G54 X %.4f Y %.4f (expected 200, 100)\n", WD.wcs[0].off[AX_X], WD.wcs[0].off[AX_Y]);
	CHECK_NEAR(WD.wcs[0].off[AX_X], 200, 0.01); CHECK_NEAR(WD.wcs[0].off[AX_Y], 100, 0.01);
	CHECK(SIM.crashes == 0);
	SIM.bore_on = false; SIM.box_on = true;
	test_jog_pane();
	test_jog_keys();
	macro_dir_sys[0] = 0;
}
