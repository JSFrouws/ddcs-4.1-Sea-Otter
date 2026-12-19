/* Controller + state machine against the simulated machine: guards, homing, limits,
 * E-stop, touch-off, programs (run, TryCut, simulate, multi-part, resume), remote start. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "t.h"
#include <sys/stat.h>
#include <unistd.h>
#include "core/machine.h"
#include "core/macro.h"
#include "perf.h"
#include "sim/fpga_sim.h"

static const char *PROG =
	"G21 G90 G54\nG0 Z5\nG0 X0 Y0\nM3 S10000\nG1 Z-1 F300\nG1 X20 F1200\nG1 Y10\nG2 X10 Y20 I-10 J0\nG0 Z5\nM5\nM30\n";

static arg_t J(int axis, int dir, double d) { return (arg_t){ .axis = axis, .dir = dir, .dist = d }; }

static void load(const char *src)
{
	arg_t a = { .path = "test.nc", .text = src, .len = strlen(src) };
	CHECK(act(C_LOAD, &a, SRC_PANEL));
}

/* 2026-10-31 on the machine: steps/mm 500 -> 2000 over the API, drives on, IDLE, and the
 * emitter streamed pos * new - steps: X +336.6 mm at full speed, Y, Z too. */
static void test_scale_safety(void)
{
	SUITE("steps/mm change, runaway guard, level gate");
	fx_reset();
	CHECK(act(C_HOME, NULL, SRC_PANEL));
	fx_until_idle(60000);
	CHECK(C.homed);
	int64_t sim0[NAXES]; memcpy(sim0, SIM.pos, sizeof sim0);
	double spm0 = SET.ax[AX_X].steps_per_mm;

	/* 1. a new scale while idle with the drives on: not one step, position follows the motors */
	for (int a = 0; a < 3; a++) SET.ax[a].steps_per_mm = spm0 * 4;
	ctl_apply_axis_config();
	fx_run(2000);
	for (int a = 0; a < NAXES; a++) CHECK(SIM.pos[a] == sim0[a]);
	for (int a = 0; a < 3; a++) CHECK_NEAR(C.mo.pos[a], (double)C.mo.steps[a] / (spm0 * 4), 1e-9);
	CHECK(!C.homed && C.m == M_IDLE && C.pos_faults == 0);
	for (int a = 0; a < 3; a++) SET.ax[a].steps_per_mm = spm0;
	ctl_apply_axis_config();
	fx_run(500);
	for (int a = 0; a < NAXES; a++) CHECK(SIM.pos[a] == sim0[a]);

	/* the same while a jog runs: it stops where it is, nothing jumps */
	arg_t j = { .axis = AX_X, .dir = 1, .dist = 20 };
	CHECK(act(C_JOG, &j, SRC_PANEL));
	fx_run(300);
	int64_t mid = SIM.pos[AX_X];
	SET.ax[AX_X].steps_per_mm = spm0 * 4;
	fx_run(1000);
	CHECK(llabs(SIM.pos[AX_X] - mid) < 2000);        /* at most what was already queued in the FPGA */
	CHECK(motion_idle(&C.mo));
	SET.ax[AX_X].steps_per_mm = spm0;
	fx_run(200);

	/* 2. a delta no plan can produce is refused, not sent */
	memcpy(sim0, SIM.pos, sizeof sim0);
	C.mo.pos[AX_Y] += 100;                            /* 100 mm out of nowhere */
	fx_run(500);
	CHECK(SIM.pos[AX_Y] == sim0[AX_Y]);
	CHECK_NEAR(C.mo.pos[AX_Y], (double)C.mo.steps[AX_Y] / spm0, 1e-9);
	CHECK(C.mo.runaway == 0);                         /* reported and cleared by the controller */

	/* 3a. E-stop: a pending delta is held back at the level, whatever put it there */
	SIM.ext_estop = true;
	fx_run(100);
	CHECK(C.m == M_ESTOP);
	uint32_t b0 = C.mo.blocked;
	C.mo.pos[AX_X] += 1;
	motion_tick(&C.mo, 0.010);                        /* even if something ticks motion anyway */
	fx_run(100);
	CHECK(SIM.pos[AX_X] == sim0[AX_X] && C.mo.blocked > b0);
	SIM.ext_estop = false;
	fx_run(100);
	CHECK(C.m == M_IDLE);

	/* 3b. a tripped switch: that direction held at the level, the way off still free */
	C.lim_active[AX_Z] = true; C.lim_dir[AX_Z] = 1;
	int64_t z0 = SIM.pos[AX_Z];
	b0 = C.mo.blocked;
	C.mo.pos[AX_Z] += 0.5;
	motion_tick(&C.mo, 0.010);
	CHECK(SIM.pos[AX_Z] == z0 && C.mo.blocked > b0);
	C.mo.pos[AX_Z] -= 0.5;
	motion_tick(&C.mo, 0.010);
	fx_run(100);
	CHECK(SIM.pos[AX_Z] < z0);
	C.lim_active[AX_Z] = false; C.lim_dir[AX_Z] = 0;
	fx_run(200);
}

/* 2026-10-31: jogs and the wheel on S-curves, exact distances; axes on any connector; enable */
static void test_jog_ramp_outputs(void)
{
	SUITE("jog / wheel ramps, drive outputs, drive enable, ports");
	fx_reset();
	const double spm = SET.ax[AX_X].steps_per_mm, A = SET.ax[AX_X].accel;

	/* 50 wheel clicks of 1 mm at once: exactly 50 mm, speed and accel within the axis */
	int64_t x0 = SIM.pos[AX_X];
	for (int i = 0; i < 50; i++) motion_nudge(&C.mo, AX_X, 1.0);
	double vmax = 0, amax = 0, last_v = 0;
	for (int t = 0; t < 20000 && !motion_idle(&C.mo); t += 10) {
		fx_run(10);
		vmax = fmax(vmax, fabs(C.mo.jv[AX_X]));
		double ac = fabs(C.mo.jv[AX_X] - last_v) / 0.010;
		amax = fmax(amax, ac);
		last_v = C.mo.jv[AX_X];
	}
	fx_run(100);
	CHECK(SIM.pos[AX_X] - x0 == (int64_t)llround(50 * spm));
	CHECK(vmax > 1 && vmax <= SET.ax[AX_X].max_speed + 1e-6);
	CHECK(amax <= A * 1.05);                            /* the last 10 ms tick lands at ~A */
	CHECK(C.pos_faults == 0);

	/* turned back while moving: +5 then -8 = -3 mm net, braking first, nothing lost */
	x0 = SIM.pos[AX_X];
	motion_nudge(&C.mo, AX_X, 5);
	fx_run(150);
	motion_nudge(&C.mo, AX_X, -8);
	fx_until_idle(20000); fx_run(100);
	CHECK(SIM.pos[AX_X] - x0 == (int64_t)llround(-3 * spm));

	/* continuous jog: ramps up (no full-speed first slice), released = brakes, runs on */
	x0 = SIM.pos[AX_Y];
	motion_jog_cont(&C.mo, AX_Y, 1);
	fx_run(10);
	CHECK(C.mo.jv[AX_Y] > 0 && C.mo.jv[AX_Y] < SET.jog_speed * 0.2);
	fx_run(1500);
	CHECK_NEAR(C.mo.jv[AX_Y], fmin(SET.jog_speed, CAP_SPS / spm), 1e-6);
	int64_t at_release = SIM.pos[AX_Y];
	motion_jog_cont(&C.mo, AX_Y, 0);
	CHECK(!motion_idle(&C.mo));                         /* still braking */
	fx_until_idle(5000); fx_run(100);
	CHECK(SIM.pos[AX_Y] > at_release);                  /* ran on */
	CHECK(C.pos_faults == 0 && C.fpos[AX_Y] == (int32_t)C.mo.steps[AX_Y]);

	/* X on the A connector: the A channel steps, the X channel stays put, no fault */
	const setting_desc_t *out = setting_find("axis.X.output");
	double v;
	CHECK(out && setting_parse_port(out, "A", &v) && v == 4);
	CHECK(setting_parse_port(out, "a (ap/ad)", &v) && v == 4);
	CHECK(setting_parse_port(out, "-", &v) && v == 0);
	CHECK(!setting_parse_port(out, "B", &v));
	CHECK(!strcmp(setting_port_name(out, 4), "A") && !strcmp(setting_port_name(out, 0), "-"));
	int64_t chx = SIM.pos[AX_X], cha = SIM.pos[AX_A];
	SET.ax[AX_A].output = 0;                            /* A gives its connector to X */
	bool rev_a = SIM.wiring_rev[AX_A];
	SIM.wiring_rev[AX_A] = SIM.wiring_rev[AX_X];        /* the X drive (and its wiring) moves with it */
	setting_set(out, 4); ctl_apply_axis_config();
	fx_run(100);
	arg_t j = { .axis = AX_X, .dir = 1, .dist = 2 };
	CHECK(act(C_JOG, &j, SRC_PANEL));
	fx_until_idle(5000); fx_run(100);
	CHECK(SIM.pos[AX_X] == chx && SIM.pos[AX_A] - cha == (int64_t)llround(2 * spm));
	CHECK(C.pos_faults == 0);
	/* "-": nothing is sent, the axis still counts */
	setting_set(out, 0); ctl_apply_axis_config();
	cha = SIM.pos[AX_A];
	double px = C.mo.pos[AX_X];
	CHECK(act(C_JOG, &j, SRC_PANEL));
	fx_until_idle(5000); fx_run(100);
	CHECK(SIM.pos[AX_X] == chx && SIM.pos[AX_A] == cha);
	CHECK_NEAR(C.mo.pos[AX_X], px + 2, 1e-6);
	CHECK(C.pos_faults == 0);
	setting_set(out, 1); SET.ax[AX_A].output = 4; SIM.wiring_rev[AX_A] = rev_a; ctl_apply_axis_config(); fx_run(100);
	CHECK(C.pos_faults == 0);

	/* drive enable: one output, on while the drives are on (low = OUT on) */
	SET.out_enable = 0;
	const setting_desc_t *en = setting_find("drives.enable_out");
	CHECK(en && setting_conflict(en, 1) != NULL);       /* OUT1 is the spindle */
	SET.out_aux = 0;
	CHECK(setting_conflict(en, 3) == NULL);
	SET.out_enable = 3; SET.enable_level = 0;
	fx_run(20);
	CHECK(SIM.outputs & 4);
	CHECK(act(C_DRIVES_OFF, NULL, SRC_PANEL) && C.m == M_OFF);
	fx_run(20);
	CHECK(!(SIM.outputs & 4));
	SET.enable_level = 1;
	fx_run(20);
	CHECK(SIM.outputs & 4);                             /* high while on = OUT on while off */
	CHECK(act(C_DRIVES_ON, NULL, SRC_PANEL) && C.m == M_IDLE);
	fx_run(20);
	CHECK(!(SIM.outputs & 4));
	SET.out_enable = 0; SET.out_aux = 3; SET.enable_level = 0;
	fx_run(20);
}

/* 2026-10-31 (slow wheel): jogs and the wheel ramp on acceleration only by default, the
 * velocity follow mode drops what the axis cannot keep up with, the approach zone caps the
 * speed towards the nearer limit */
static void test_wheel_follow_zone(void)
{
	SUITE("wheel: accel-only ramp, velocity follow, approach zone");
	fx_reset();
	const double spm = SET.ax[AX_X].steps_per_mm, A = SET.ax[AX_X].accel, V = SET.ax[AX_X].max_speed;
	CHECK(SET.jog_jerk == 0 && SET.pendant_follow == 0 && SET.approach_pct == 40);
	/* accel only: full acceleration from the first tick, the click still lands exactly */
	int64_t x0 = SIM.pos[AX_X];
	motion_nudge(&C.mo, AX_X, 1.0);
	fx_run(10);
	CHECK(C.mo.jv[AX_X] > A * 0.010 * 0.9 && C.mo.jv[AX_X] <= A * 0.010 + 1e-6);
	fx_until_idle(5000); fx_run(100);
	CHECK(SIM.pos[AX_X] - x0 == (int64_t)llround(1.0 * spm));
	/* with a jog jerk the first tick is softer, the distance still exact */
	SET.jog_jerk = 10000;
	x0 = SIM.pos[AX_X];
	motion_nudge(&C.mo, AX_X, 1.0);
	fx_run(10);
	CHECK(C.mo.jv[AX_X] > 0 && C.mo.jv[AX_X] < A * 0.010 * 0.5);
	fx_until_idle(5000); fx_run(100);
	CHECK(SIM.pos[AX_X] - x0 == (int64_t)llround(1.0 * spm));
	SET.jog_jerk = 0;
	/* velocity follow: a 100 mm spin at once is cut to ~100 ms of travel plus the stop */
	SET.pendant_follow = 1;
	x0 = SIM.pos[AX_X];
	motion_nudge(&C.mo, AX_X, 100);
	fx_until_idle(20000); fx_run(100);
	double moved = (double)(SIM.pos[AX_X] - x0) / spm;
	CHECK(moved > 0.5 && moved < V * 0.1 + V * V / (2 * A) + 0.01);
	CHECK(C.pos_faults == 0);
	SET.pendant_follow = 0;
	/* approach zone: within 10 mm of the bench limit 40 % of max_speed towards it, full speed away */
	bool bl = SET.bench_limits; double bmax = SET.ax[AX_X].bench_max, bmin = SET.ax[AX_X].bench_min;
	SET.bench_limits = true; SET.ax[AX_X].bench_max = C.mo.pos[AX_X] + 8; SET.ax[AX_X].bench_min = C.mo.pos[AX_X] - 200;
	double vmax = 0;
	motion_nudge(&C.mo, AX_X, 6);
	for (int t = 0; t < 10000 && !motion_idle(&C.mo); t += 10) { fx_run(10); vmax = fmax(vmax, fabs(C.mo.jv[AX_X])); }
	fx_run(100);
	CHECK(vmax > 1 && vmax <= V * 0.4 + 1e-6);
	double vin = vmax; vmax = 0; x0 = SIM.pos[AX_X];
	motion_nudge(&C.mo, AX_X, -14);
	for (int t = 0; t < 10000 && !motion_idle(&C.mo); t += 10) { fx_run(10); vmax = fmax(vmax, fabs(C.mo.jv[AX_X])); }
	fx_run(100);
	printf("  approach zone: towards the limit %.1f, away %.1f mm/s (max %.1f), moved %.3f mm\n", vin, vmax, V, (double)(SIM.pos[AX_X] - x0) / spm);
	CHECK(vmax > V * 0.4 + 1);
	SET.bench_limits = bl; SET.ax[AX_X].bench_max = bmax; SET.ax[AX_X].bench_min = bmin;
	CHECK(C.pos_faults == 0);
}

/* the real loop's slices come every 10-34 ms (the panel redraw); measured 2026-10-31. As in
 * main.c, a slice covers the time that has PASSED; the FPGA plays its queue meanwhile, so
 * the queue must never run dry between two slices */
static void tick_jitter(int ms)
{
	static uint64_t planned_to;                          /* wall time the last slice covered */
	for (int i = 0; i < ms; i++) { sim_step(1); clock_advance(1); }
	uint64_t now = now_ms();
	uint32_t el = now <= planned_to ? 2 : (uint32_t)(now - planned_to);
	ctl_tick((el > 40 ? 40 : el) / 1000.0); planned_to = now;
}

/* 2026-10-31 trace on the machine (burst era): slices skipped, then double - 2x speed spikes
 * and stops. The block queue absorbs an irregular loop: never much faster, never a stop. */
static void test_pacing(void)
{
	SUITE("block pacing under an irregular loop, braking time bound");
	fx_reset();
	SET.ax[AX_Y].steps_per_mm = 400;                     /* the machine: the FPGA has 5x headroom here */
	SET.queue_ms = 50;                                   /* block mode at its real queue depth: the irregular loop must not run it dry */
	fx_run(50);
	const double spm = SET.ax[AX_Y].steps_per_mm, v = SET.jog_speed;
	arg_t j = { .axis = AX_Y, .dir = 1, .dist = 20 };
	CHECK(act(C_JOG, &j, SRC_PANEL));
	double vmax = 0; int64_t y0 = SIM.pos[AX_Y], last = y0;
	int still = 0, stops = 0, t = 0;
	for (int k = 0; t < 8000 && !(motion_idle(&C.mo) && k > 5); k++) {
		int ms = k % 3 == 2 ? 34 : 10;
		tick_jitter(ms); t += ms;
		double sv = (double)(SIM.pos[AX_Y] - last) / spm / (ms / 1000.0);
		last = SIM.pos[AX_Y];
		double done = (double)(SIM.pos[AX_Y] - y0) / spm;
		if (done > 2 && done < 18) {                       /* the cruise, ramps excluded */
			vmax = fmax(vmax, sv);
			if (sv < 0.05 * v) { if (!still++) { stops++; printf("  STOP at t=%d ms (tick %d) done %.2f blocks %u queue %d\n", t, ms, done, C.mo.blocks, C.mo.q_est); } } else still = 0;
		}
	}
	fx_run(200);
	CHECK(SIM.pos[AX_Y] - y0 == (int64_t)llround(20 * spm));
	printf("  pacing: vmax %.2f mm/s (plan %.2f), stops %d\n", vmax, v, stops);
	CHECK(vmax <= v * 1.3);                              /* was ~2.35x: a skipped slice sent double */
	CHECK(stops == 0);
	CHECK(C.pos_faults == 0);

	/* a 300 ms stall mid-jog (the FPGA not playing, the loop going on): the queue stays at its
	 * depth, nothing is banked, the axis never runs faster than its top speed + 15 % after it,
	 * and the move still lands exactly */
	y0 = SIM.pos[AX_Y];
	j.dist = 20;
	CHECK(act(C_JOG, &j, SRC_PANEL));
	fx_run(400);
	for (int k = 0; k < 30; k++) { ctl_tick(0.010); clock_advance(10); }   /* no sim_step: the axis stays busy */
	CHECK(C.mo.q_est <= SET.queue_ms / 10 && !C.mo.fpga_stuck);
	int64_t peak = 0;
	for (int t2 = 0; t2 < 8000 && !motion_idle(&C.mo); t2 += 10) {
		int64_t p = SIM.pos[AX_Y];
		fx_run(10);
		if (llabs(SIM.pos[AX_Y] - p) > peak) peak = llabs(SIM.pos[AX_Y] - p);
	}
	fx_run(200);
	double top = SET.ax[AX_Y].max_speed * spm;
	CHECK(peak <= top * 0.010 * 1.15 + 2);               /* steps per 10 ms */
	CHECK(SIM.pos[AX_Y] - y0 == (int64_t)llround(20 * spm));
	CHECK(C.pos_faults == 0);

	/* a controlled stop that can't finish in time is cut dead, and says so */
	motion_jog_cont(&C.mo, AX_Y, -1);
	fx_run(1000);
	CHECK(C.mo.jv[AX_Y] < -0.5 * v);
	double acc = SET.ax[AX_Y].accel;
	motion_stop(&C.mo, false);                           /* brakes on its ramp ... */
	CHECK(C.mo.stopping);
	SET.ax[AX_Y].accel = 1;                              /* ... which now would take 20 s */
	fx_run(1500);
	CHECK(!C.mo.stopping && motion_idle(&C.mo) && C.mo.jv[AX_Y] == 0);
	CHECK(!C.mo.stop_cut);                               /* reported and cleared */
	SET.ax[AX_Y].accel = acc;
	fx_run(200);
	CHECK(C.pos_faults == 0);
}

/* 2026-11-07: a CAM post ends with G53 G0 Z0 (machine Z0 = the top on this machine). Before
 * homing the machine position is wherever the power came on, so that move could go down:
 * a program or tool-change macro with G53/G28 is refused until homed; Simulate still runs. */
static void test_machine_coords_need_homing(void)
{
	SUITE("G53 / G28 need homing");
	fx_reset();
	SET.spindle_delay = 0;
	CHECK(!C.homed);
	load("G21 G90 G54\nG0 Z5\nG1 X1 F600\nG53 G0 Z0\nM30\n");
	CHECK(C.prog.mc_line == 3);
	const char *why = can(C_START, NULL, SRC_PANEL);
	CHECK(why && strstr(why, "Line 4") && strstr(why, "home first"));
	CHECK(!act(C_START, NULL, SRC_PANEL) && C.m == M_IDLE);
	C.armed = ARM_SIM;
	CHECK(can(C_START, NULL, SRC_PANEL) == NULL);         /* simulate: nothing moves */
	C.armed = ARM_RUN;
	load("G21 G90\nG53\nG0 X1\nM30\n");                  /* G53 on its own moves nothing */
	CHECK(C.prog.mc_line == -1 && can(C_START, NULL, SRC_PANEL) == NULL);
	load("G21 G90\nG28 Z0\nM30\n");
	CHECK(C.prog.mc_line == 1 && can(C_START, NULL, SRC_PANEL) != NULL);
	CHECK(act(C_HOME, NULL, SRC_PANEL));
	fx_until_idle(60000);
	CHECK(C.homed && can(C_START, NULL, SRC_PANEL) == NULL);

	/* a tool-change macro that parks in machine coordinates: not run un-homed, by hand instead */
	C.homed = false;
	snprintf(macro_dir_user, sizeof macro_dir_user, "%s", ".");
	FILE *mf = fopen("toolchange.nc", "w");
	if (mf) { fputs("G90\nG53 G0 Z0\nM0\n", mf); fclose(mf); }
	SET.tc_mode = 1; SET.tc_where = 0; WD.loaded_tool = 1;
	load("G21 G90 G54\nG0 Z5\nT2 M6\nG0 X2\nM30\n");
	CHECK(C.prog.mc_line == -1 && act(C_START, NULL, SRC_PANEL));
	int t = 0;
	while (C.m == M_RUN && t < 30000) { fx_run(10); t += 10; }
	CHECK(C.m == M_TOOL && C.tc_state != TC_MACRO);         /* changing by hand, the macro not run */
	act(C_STOP, NULL, SRC_PANEL);
	fx_until_idle(5000);
	remove("toolchange.nc"); macro_dir_user[0] = 0;
	SET.tc_mode = 0;
}

/* run until the state leaves `st` (or time out); returns the ms it took */
static int run_while(mstate_t st, int max_ms)
{
	int t = 0;
	while (C.m == st && t < max_ms) { fx_run(10); t += 10; }
	return t;
}

/* 2026-11-07: tool setter (a fixed length sensor), the way bCNC / CNCjs / BitSetter setups
 * work: measure the tool in, change, measure the new one, shift the work Z by the difference */
static void test_tool_setter(void)
{
	SUITE("tool setter: probe move, M6 measures before and after");
	fx_reset();
	SET.spindle_delay = 0;
	{
		settings_t d;
		settings_defaults(&d);
		CHECK(d.setter == 0 && d.probe_port == 0 && !d.probe_level_high);   /* off until fitted */
	}
	arg_t pr = { .kind = 1 };
	CHECK(can(C_PROBE, &pr, SRC_PANEL) && strstr(can(C_PROBE, &pr, SRC_PANEL), "setter is off"));
	SET.setter = 1;
	CHECK(strstr(can(C_PROBE, &pr, SRC_PANEL), "no probe input") != NULL);
	SET.probe_port = 5; SET.probe_level_high = false;
	CHECK(strstr(can(C_PROBE, &pr, SRC_PANEL), "not homed") != NULL);
	CHECK(act(C_HOME, NULL, SRC_PANEL));
	fx_until_idle(60000);
	CHECK(C.homed);
	arg_t other = { .kind = 0 };
	CHECK(can(C_PROBE, &other, SRC_PANEL) != NULL);       /* Z plate etc.: not built */

	/* the setter at machine X20 Y20, its button at Z-80; the tool reaches 30 mm below Z */
	SIM.probe_input = 0;                                  /* the simulated touch probe and its block: not in this test */
	SIM.setter_input = 5; SIM.setter_mm[0] = 20; SIM.setter_mm[1] = 20; SIM.setter_mm[2] = -80; SIM.tool_len = 30;
	SET.setter_pos[0] = 20; SET.setter_pos[1] = 20; SET.setter_pos[2] = -10;
	SET.setter_travel = 80; SET.setter_seek = 300; SET.setter_latch = 20;
	CHECK(can(C_PROBE, &pr, SRC_PANEL) == NULL);
	SET.gc_tlo = 1;                                        /* G43 Apply: the Tools table sets lengths - not both */
	CHECK(strstr(can(C_PROBE, &pr, SRC_PANEL), "G43") != NULL);
	SET.gc_tlo = 0;
	C.spindle = true;
	CHECK(strstr(can(C_PROBE, &pr, SRC_PANEL), "spindle") != NULL);   /* never a spinning tool onto the setter */
	C.spindle = false;
	SET.bench_limits = true; SET.ax[AX_X].bench_min = 30;
	CHECK(strstr(can(C_PROBE, &pr, SRC_PANEL), "outside the limits") != NULL);
	SET.ax[AX_X].bench_min = SET.ax[AX_X].soft_min; SET.bench_limits = false;
	WD.active = 0;
	for (int i = 0; i < NWCS; i++) WD.wcs[i].job = false;
	WD.wcs[0].off[AX_X] = 100; WD.wcs[0].off[AX_Y] = 100; WD.wcs[0].off[AX_Z] = -60;
	WD.wcs[1].off[AX_Z] = -70;

	/* across at the work's safe height even when the setter's start Z is lower (clamps) */
	{
		arg_t jd = { .axis = AX_Z, .dir = -1, .dist = 45 };   /* tool down at machine Z-60 */
		CHECK(act(C_JOG, &jd, SRC_PANEL));
		fx_until_idle(20000);
		SET.setter_pos[2] = -70; SIM.tool_len = 0;            /* start below the safe height (-55) */
		CHECK(act(C_PROBE, &pr, SRC_PANEL));
		double zmin_across = 0;
		int tt = 0;
		while (C.m == M_PROBING && tt < 60000) {
			if (fabs(C.mo.pos[AX_X] - 20) > 0.01 || fabs(C.mo.pos[AX_Y] - 20) > 0.01) zmin_across = fmin(zmin_across, C.mo.pos[AX_Z]);
			fx_run(10); tt += 10;
		}
		CHECK(zmin_across >= -60 - 1e-6);                    /* only where it started, going up */
		CHECK(C.m == M_IDLE && ctl_setter_ref_ok());
		CHECK_NEAR(C.mo.pos[AX_Z], -55, 1e-6);                /* back up to the travel height */
		SET.setter_pos[2] = -10;
		/* stopped on the way (here: a runaway-style stop of the approach): no probing elsewhere */
		C.ts_ref_ok = false;
		CHECK(act(C_PROBE, &pr, SRC_PANEL));
		fx_run(100);
		motion_stop(&C.mo, true);
		run_while(M_PROBING, 10000);
		CHECK(C.m == M_IDLE && !ctl_setter_ref_ok() && strstr(C.msg, "did not get to the setter"));
		fx_until_idle(5000);
		arg_t ju = { .axis = AX_Z, .dir = 1, .dist = -10 - C.mo.pos[AX_Z] };   /* up, off the setter */
		CHECK(act(C_JOG, &ju, SRC_PANEL));
		fx_until_idle(20000);
		SIM.tool_len = 30;                                     /* the 30 mm tool back in */
	}

	/* Work > Probe > Tool length: the reference for the tool in now */
	CHECK(act(C_PROBE, &pr, SRC_PANEL) && C.m == M_PROBING);
	run_while(M_PROBING, 60000);
	CHECK(C.m == M_IDLE && ctl_setter_ref_ok());
	CHECK_NEAR(C.ts_ref, -50, 0.02);                        /* -80 + 30: where this tool touches */
	CHECK_NEAR(C.mo.pos[AX_Z], -10, 1e-6);                  /* back up at the start height */
	CHECK_NEAR(C.mo.pos[AX_X], 20, 1e-6);
	CHECK(SIM.crashes == 0);

	/* an M6 by hand: T1 is measured already, so straight to the change; a 5 mm longer T2 */
	SET.tc_mode = 0; SET.tc_where = 0;
	WD.loaded_tool = 1;
	load("G21 G90 G54\nG0 Z3\nG0 X5 Y5\nG1 Z-1 F600\nG0 Z3\nT2 M6\nG0 X10\nG1 Z-1 F600\nG0 Z3\nM30\n");
	CHECK(act(C_START, NULL, SRC_PANEL));
	bool measured_old = false;
	int t = 0;
	while (C.m == M_RUN && t < 60000) { measured_old |= C.tc_state == TC_MEASURE; fx_run(10); t += 10; }
	CHECK(C.m == M_TOOL && C.tc_setter && !measured_old);
	SIM.tool_len = 35;                                       /* the operator fits T2 */
	CHECK(act(C_START, NULL, SRC_PANEL) && C.tc_confirm && strstr(C.msg, "tool setter"));
	CHECK(act(C_START, NULL, SRC_PANEL) && C.m == M_TOOL && C.ts.phase);   /* measuring, still M_TOOL */
	arg_t jz = { .axis = AX_Z, .dir = 1, .dist = 1 };
	CHECK(!act(C_JOG, &jz, SRC_PANEL));                     /* nothing else moves meanwhile */
	run_while(M_TOOL, 60000);
	CHECK(C.m == M_RUN && C.tc_measured && WD.loaded_tool == 2);
	CHECK_NEAR(WD.wcs[0].off[AX_Z], -55, 0.02);              /* 5 mm longer: work Z 5 mm higher */
	CHECK_NEAR(WD.wcs[1].off[AX_Z], -65, 0.02);              /* every WCS: the tool changed for all */
	CHECK_NEAR(C.ts_ref, -45, 0.02);
	run_while(M_RUN, 60000);
	CHECK(C.m == M_IDLE);
	CHECK_NEAR(ctl_work(AX_Z), 3, 1e-6);
	CHECK_NEAR(sim_pos_mm(AX_Z) - SIM.tool_len, (-60 + 3) - 30, 0.03);   /* T2's tip where T1's was at work Z3 */
	CHECK(ctl_setter_ref_ok());                               /* T2 is the reference now */

	/* Z touched off again: the reference is gone, the next M6 measures the old tool first */
	WD.wcs[0].off[AX_Z] = -54;
	CHECK(!ctl_setter_ref_ok());
	WD.loaded_tool = 1; C.resume_line = -1; C.work_done = -1;
	CHECK(act(C_START, NULL, SRC_PANEL));
	measured_old = false; t = 0;
	while (C.m == M_RUN && t < 60000) { measured_old |= C.tc_state == TC_MEASURE; fx_run(10); t += 10; }
	CHECK(C.m == M_TOOL && measured_old && ctl_setter_ref_ok());
	CHECK_NEAR(C.ts_ref, -45, 0.02);                          /* T2 (35 mm) still in when measured */
	/* the new tool is not reached (travel too short): stays in M_TOOL, says so */
	SET.setter_travel = 5;
	SIM.tool_len = 20;
	act(C_START, NULL, SRC_PANEL); act(C_START, NULL, SRC_PANEL);
	run_while(M_TOOL, 200);
	t = 0; while (C.ts.phase && t < 30000) { fx_run(10); t += 10; }
	CHECK(C.m == M_TOOL && !C.tc_measured && strstr(C.msg, "not reached"));
	CHECK_NEAR(WD.wcs[0].off[AX_Z], -54, 1e-9);              /* nothing shifted */
	SET.setter_travel = 80;
	act(C_START, NULL, SRC_PANEL); act(C_START, NULL, SRC_PANEL);
	run_while(M_TOOL, 60000);
	CHECK(C.m == M_RUN);
	CHECK_NEAR(WD.wcs[0].off[AX_Z], -54 - 15, 0.02);          /* 15 mm shorter */
	run_while(M_RUN, 60000);
	CHECK(C.m == M_IDLE);

	/* touched off by hand during the change: that is the length, the setter is skipped */
	WD.loaded_tool = 1; C.resume_line = -1; C.work_done = -1;
	CHECK(act(C_START, NULL, SRC_PANEL));
	run_while(M_RUN, 60000);
	CHECK(C.m == M_TOOL);
	WD.wcs[0].off[AX_Z] -= 1;                                 /* = a touch-off */
	double z0 = WD.wcs[0].off[AX_Z];
	act(C_START, NULL, SRC_PANEL); act(C_START, NULL, SRC_PANEL);
	CHECK(C.m == M_RUN && !C.tc_measured);
	CHECK_NEAR(WD.wcs[0].off[AX_Z], z0, 1e-9);
	run_while(M_RUN, 60000);
	CHECK(!ctl_setter_ref_ok());                              /* no reference for this tool */

	/* Pause while the old tool is measured: the probe stops; after Start it changes by hand */
	WD.loaded_tool = 1; C.resume_line = -1; C.work_done = -1;
	CHECK(act(C_START, NULL, SRC_PANEL));
	t = 0; while (!(C.tc_state == TC_MEASURE && C.ts.phase == 2) && t < 60000) { fx_run(10); t += 10; }
	CHECK(C.tc_state == TC_MEASURE && C.ts.phase == 2 && C.mo.probe.on);
	fx_run(100);
	CHECK(act(C_PAUSE, NULL, SRC_PANEL) && C.m == M_HOLD);
	fx_run(500);
	CHECK(!C.mo.probe.on && !C.ts.phase && motion_idle(&C.mo));
	CHECK(act(C_START, NULL, SRC_PANEL) && C.m == M_RUN);
	run_while(M_RUN, 30000);
	CHECK(C.m == M_TOOL && !C.tc_setter);
	CHECK(act(C_STOP, NULL, SRC_PANEL) && C.m == M_IDLE);
	fx_until_idle(5000);

	/* the probe input already active at the start: refused as a fault, nothing moves down */
	SIM.extra_inputs_closed = 1u << 4;
	double zb = C.mo.pos[AX_Z];
	CHECK(act(C_PROBE, &pr, SRC_PANEL));
	run_while(M_PROBING, 10000);
	CHECK(C.m == M_IDLE && strstr(C.msg, "active before probing"));
	CHECK(C.mo.pos[AX_Z] >= zb - 1e-9);
	SIM.extra_inputs_closed = 0;
	SIM.setter_input = 0; SET.setter = 0; SET.probe_port = 0; SIM.probe_input = 5;
}

/* Issue #2 (seen in the simulator at 48df9a7, with the old step-burst emitter): the homing
 * search advanced the commanded position every tick while bursts were deferred, so the
 * command ran ever further ahead of the motor - 30 mm past the switch after a 300 mm search,
 * onto the mechanical stop, and the search budget ran out before the axis arrived. In block
 * mode the FPGA's queue is the clock: the command is at most the queue (queue_ms) ahead,
 * whatever the distance. This homes from the power-up position (X 464, Y 274 mm: the
 * issue's cases) with the real 50 ms queue and holds the motor to that. */
static void test_home_search_lag(void)
{
	SUITE("homing search: commanded position stays with the motor (issue #2)");
	fx_reset();
	SET.queue_ms = 50;
	double over[NAXES] = { 0 }, lag[NAXES] = { 0 }, start_mm[NAXES], search_s[NAXES] = { 0 };
	for (int a = 0; a < NAXES; a++) start_mm[a] = sim_pos_mm(a);
	CHECK(act(C_HOME, NULL, SRC_PANEL));
	for (int t = 0; t < 120000; t += 10) {
		fx_run(10);
		int32_t cnt[NAXES];
		fpga_positions(C.mo.f, cnt);
		for (int a = 0; a < 3; a++) {
			double p = sim_pos_mm(a);                      /* the sim's physical frame: switch at 0 */
			if (SIM.switch_side[a]) over[a] = fmax(over[a], SIM.switch_side[a] < 0 ? -p : p);
			if (C.mo.home.on && C.mo.home.axis == a) {
				lag[a] = fmax(lag[a], fabs((double)(C.mo.steps[a] - cnt[a])) / SET.ax[a].steps_per_mm);
				if (C.mo.home.phase == 0) search_s[a] += 0.010;
			}
		}
		if (motion_idle(&C.mo) && C.m == M_IDLE) break;
	}
	CHECK(C.homed);
	CHECK(SIM.crashes == 0);                               /* never onto the mechanical stop (3 mm past the switch) */
	for (int a = 0; a < 3; a++) {
		const axis_set_t *s = &SET.ax[a];
		double v = s->home_search / 60.0;
		/* what may still be travelled after the switch trips: the queue, one sample, and the
		 * braking ramp (acceleration + its jerk ramp-in) */
		double ramp = SET.jog_jerk > 0 ? v * s->accel / SET.jog_jerk : 0;
		double bound = v * (SET.queue_ms / 1000.0 + 0.020) + v * v / (2 * s->accel) + ramp;
		double dist = fabs(start_mm[a]);
		printf("  %c: searched %.0f mm in %.1f s (%.1f s at the search speed), command at most %.2f mm ahead, %.2f mm past the switch (bound %.2f)\n",
			AXIS_CH[a], dist, search_s[a], dist / v, lag[a], over[a], bound);
		CHECK(lag[a] <= v * (SET.queue_ms / 1000.0 + 0.020) + 0.01);    /* the queue, not the distance */
		CHECK(over[a] <= bound);
		CHECK(search_s[a] <= dist / v * 1.02 + 1.0);         /* the motor really runs at the search speed */
	}

	/* the other half of the issue: a search that runs out of its budget (no switch) must end
	 * with the axis braked right there - the budget is what the motor travelled, and nothing
	 * coasts on afterwards */
	SIM.switch_side[AX_X] = 0;
	SIM.hard_lo[AX_X] = (int64_t)(-5000 * 2000.0);
	arg_t hx = { .kind = 1, .axis = AX_X };
	double from = sim_pos_mm(AX_X), budget = fabs(SET.ax[AX_X].soft_max - SET.ax[AX_X].soft_min) + 100;
	CHECK(act(C_HOME, &hx, SRC_PANEL));
	for (int t = 0; t < 120000 && C.mo.home.on; t += 10) fx_run(10);
	CHECK(!C.mo.home.on && !C.homed);
	fx_run(1000);                                          /* braking and the queue: well under a second */
	double at = sim_pos_mm(AX_X);
	fx_run(2000);
	double v = SET.ax[AX_X].home_search / 60.0;
	printf("  no switch: stopped after %.1f mm (budget %.0f mm), then moved %.4f mm more\n", fabs(at - from), budget, fabs(sim_pos_mm(AX_X) - at));
	CHECK(fabs(at - from) <= budget + v * v / (2 * SET.ax[AX_X].accel) + v * 0.1);
	CHECK(fabs(at - from) >= budget - 1);
	CHECK_NEAR(sim_pos_mm(AX_X), at, 1e-9);
	CHECK(SIM.crashes == 0);
}

void test_machine(void)
{
	test_scale_safety();
	test_home_search_lag();
	test_jog_ramp_outputs();
	test_wheel_follow_zone();
	test_pacing();
	test_machine_coords_need_homing();
	test_tool_setter();
	SUITE("state machine and controller vs simulated machine");
	fx_reset();
	SET.spindle_delay = 0;
	CHECK(C.m == M_IDLE);
	arg_t j = J(AX_X, 1, 1);

	/* --- every state's table: directional commands only where allowed --- */
	CHECK(can(C_JOG, &j, SRC_PANEL) == NULL);
	CHECK(can(C_START, NULL, SRC_PANEL) != NULL);          /* nothing loaded */
	load(PROG);
	CHECK(C.prog.loaded && C.prog.nlines == 11);
	CHECK(act(C_START, NULL, SRC_PANEL) && C.m == M_RUN);
	cmd_t motion_cmds[] = { C_JOG, C_TOUCHOFF, C_GOTOZERO, C_HOME, C_PROBE, C_SPINDLE, C_LOAD, C_EDIT_TABLE };
	for (size_t i = 0; i < ARRAY_LEN(motion_cmds); i++) {
		CHECK(can(motion_cmds[i], &j, SRC_PANEL) != NULL);
		CHECK(can(motion_cmds[i], &j, SRC_API) != NULL);
	}
	CHECK(can(C_OVERRIDE, NULL, SRC_PANEL) == NULL);
	CHECK(act(C_PAUSE, NULL, SRC_PANEL) && C.m == M_HOLD);
	for (size_t i = 0; i < ARRAY_LEN(motion_cmds); i++) CHECK(can(motion_cmds[i], &j, SRC_PANEL) != NULL);
	CHECK(act(C_START, NULL, SRC_PANEL) && C.m == M_RUN);
	for (int i = 0; i < 3000 && !C.spindle; i++) fx_run(10);
	fx_run(20);
	CHECK(C.spindle && SIM.outputs == 1 && SIM.pwm == 1250);  /* M3 S10000 -> OUT1 + 10000/24000*3000 */
	fx_until_idle(60000);
	CHECK(C.m == M_IDLE && !C.spindle && SIM.outputs == 0);
	CHECK_NEAR(ctl_work(AX_Z), 5, 0.001);
	CHECK_NEAR(sim_pos_mm(AX_X) - WD.wcs[0].off[0], 10, 0.001);  /* arc end X10 Y20 */
	CHECK_NEAR(sim_pos_mm(AX_Y) - WD.wcs[0].off[1], 20, 0.001);
	CHECK(C.work_done == C.prog.nlines - 1);
	/* the FPGA's own counters agree with every commanded step (checked at rest by ctl_tick) */
	fx_run(100);                                   /* 3 heartbeats at rest */
	if (C.pos_faults) printf("  pos faults %u, err %d %d %d\n", C.pos_faults, C.pos_err[0], C.pos_err[1], C.pos_err[2]);
	CHECK(C.pos_checks > 0 && C.pos_faults == 0);
	for (int a = 0; a < NAXES; a++) CHECK(C.fpos[a] == (int32_t)C.mo.steps[a]);

	/* --- feed override: rapid follows it down, caps at 100 --- */
	arg_t ov = { .kind = 0, .delta = 50 };
	act(C_OVERRIDE, &ov, SRC_PANEL);
	CHECK(C.mo.feed_ov == 150 && rapid_override(C.mo.feed_ov) == 100);
	ov.delta = -100;
	act(C_OVERRIDE, &ov, SRC_PANEL);
	CHECK(C.mo.feed_ov == 50 && rapid_override(C.mo.feed_ov) == 50);
	ov.delta = 50; act(C_OVERRIDE, &ov, SRC_PANEL);
	{	/* the rapid set on its own: the feed no longer moves it; back at the feed's value it follows again */
		arg_t rp = { .kind = 2, .delta = -30 };
		act(C_OVERRIDE, &rp, SRC_PANEL);
		CHECK(C.mo.rapid_free && motion_rapid_ov(&C.mo) == 70 && C.mo.feed_ov == 100);
		ov.delta = -20; act(C_OVERRIDE, &ov, SRC_PANEL);
		CHECK(C.mo.feed_ov == 80 && motion_rapid_ov(&C.mo) == 70);
		rp.delta = 60; act(C_OVERRIDE, &rp, SRC_PANEL);          /* never above 100 */
		CHECK(motion_rapid_ov(&C.mo) == 100 && C.mo.rapid_free);
		rp.delta = -20; act(C_OVERRIDE, &rp, SRC_PANEL);         /* 80 = what the feed gives: linked */
		CHECK(!C.mo.rapid_free && motion_rapid_ov(&C.mo) == 80);
		ov.delta = -10; act(C_OVERRIDE, &ov, SRC_PANEL);
		CHECK(motion_rapid_ov(&C.mo) == 70);
		ov.delta = 30; act(C_OVERRIDE, &ov, SRC_PANEL);
		CHECK(C.mo.feed_ov == 100 && motion_rapid_ov(&C.mo) == 100);
	}

	/* --- homing against the simulated switches: Z, X, Y --- */
	CHECK(act(C_HOME, NULL, SRC_PANEL) && C.m == M_HOMING);
	CHECK(can(C_JOG, &j, SRC_PANEL) != NULL);
	fx_until_idle(400000);
	CHECK(C.m == M_IDLE && C.homed);
	CHECK_NEAR(C.mo.pos[AX_X], 50, 1e-6);          /* switch = 0, backed off 50 */
	/* the machine frame sits on the switch edge within one tick's travel at the locate
	 * speed plus the counter latch (2026-11-02: the reference is the counter at the release) */
	for (int a = 0; a < 3; a++) CHECK_NEAR(sim_pos_mm(a), C.mo.pos[a], 0.015);
	CHECK_NEAR(C.mo.pos[AX_Y], 50, 1e-6);
	CHECK_NEAR(C.mo.pos[AX_Z], -15, 1e-6);
	CHECK_NEAR(sim_pos_mm(AX_X), 50, 0.06);        /* machine frame now equals the physical one */
	CHECK_NEAR(sim_pos_mm(AX_Z), -15, 0.06);
	CHECK(SIM.crashes == 0);

	/* --- macros are files: the package's macro-*.nc plus the operator's own folder. Picking
	 * one arms it as the program on the Run page; Start runs it, Pause holds, Start goes on,
	 * Reset stops it - and the loaded program comes back afterwards --- */
	{
		snprintf(macro_dir_sys, sizeof macro_dir_sys, "../install/usb/ddcsv4");
		mkdir("umacros", 0755);
		FILE *f = fopen("umacros/nudge-x.nc", "w");
		fputs("(name: Nudge X)\n(info: my own macro)\nG91\nG0 X{max:2,1}\nG90\n", f);
		fclose(f);
		snprintf(macro_dir_user, sizeof macro_dir_user, "umacros");
		static macro_t ml[MACRO_MAX];
		int nm = macro_scan(ml, MACRO_MAX);
		bool park = false, mine = false;
		for (int k = 0; k < nm; k++) { park |= !strcmp(ml[k].name, "Park") && ml[k].needs_homed && !ml[k].user; mine |= !strcmp(ml[k].name, "Nudge X") && ml[k].user; }
		CHECK(nm >= 7 && park && mine);

		/* placeholders: settings, position, max/min; an unknown name is an error */
		char out[200], err[120];
		const char *src = "G0 Z{max:work.z,jog.safe_z} F{jog.feed}";
		CHECK(macro_expand(src, strlen(src), out, sizeof out, err, sizeof err) > 0);
		char want[120];
		snprintf(want, sizeof want, "G0 Z%.4f F%.4f", fmax(ctl_work(AX_Z), SET.safe_z), SET.jog_speed * 60);
		CHECK(!strcmp(out, want));
		src = "G0 X{no.such.key}";
		CHECK(macro_expand(src, strlen(src), out, sizeof out, err, sizeof err) < 0 && strstr(err, "no.such.key"));

		char prog_name[128];
		snprintf(prog_name, sizeof prog_name, "%s", C.prog.name);
		double back[NAXES];
		memcpy(back, C.mo.pos, sizeof back);
		SET.park[0] = 60; SET.park[1] = 70; SET.park[2] = -12;
		arg_t m = { .path = "Park" };
		CHECK(act(C_MACRO, &m, SRC_PANEL) && C.macro_on && C.m == M_IDLE);   /* armed, nothing moves yet */
		CHECK(!strcmp(C.prog.name, "Park") && fabs(C.mo.pos[AX_X] - back[AX_X]) < 1e-9);
		CHECK(act(C_START, NULL, SRC_PANEL) && C.m == M_RUN);
		fx_until_idle(60000);
		CHECK(C.m == M_IDLE && !C.macro_on && !strcmp(C.prog.name, prog_name));   /* program back */
		CHECK_NEAR(C.mo.pos[AX_X], 60, 1e-6); CHECK_NEAR(C.mo.pos[AX_Y], 70, 1e-6); CHECK_NEAR(C.mo.pos[AX_Z], -12, 1e-6);

		/* warm-up: Pause holds it, Start continues, Reset stops it halfway */
		SET.warm_s = 4; SET.warm_rpm = 6000;
		m.path = "macro-warm-up.nc";                          /* by file name works too */
		CHECK(act(C_MACRO, &m, SRC_PANEL) && C.macro_on);
		CHECK(act(C_START, NULL, SRC_PANEL));
		fx_run(400);
		CHECK(C.m == M_RUN && C.spindle);
		CHECK(act(C_PAUSE, NULL, SRC_PANEL) && C.m == M_HOLD && C.macro_on);
		CHECK(act(C_START, NULL, SRC_PANEL) && C.m == M_RUN);
		fx_run(300);
		CHECK(act(C_STOP, NULL, SRC_PANEL) && C.m == M_IDLE);
		CHECK(!C.spindle && !C.macro_on && !strcmp(C.prog.name, prog_name));

		/* Reset before Start just cancels; the user's own macro from the share folder runs */
		m.path = "Nudge X";
		CHECK(act(C_MACRO, &m, SRC_PANEL) && C.macro_on);
		CHECK(act(C_STOP, NULL, SRC_PANEL) && !C.macro_on && !strcmp(C.prog.name, prog_name));
		double x0 = C.mo.pos[AX_X];
		CHECK(act(C_MACRO, &m, SRC_PANEL) && act(C_START, NULL, SRC_PANEL));
		fx_until_idle(30000);
		CHECK_NEAR(C.mo.pos[AX_X], x0 + 2, 1e-6);

		/* needs: homed - refused un-homed; and a macro whose rapid leaves the bench box is
		 * refused at Start (rapids count for the limit check, not only cutting moves) */
		C.homed = false;
		m.path = "Park";
		CHECK(can(C_MACRO, &m, SRC_PANEL) != NULL);
		C.homed = true;
		SET.bench_limits = true;
		for (int a = 0; a < 3; a++) { SET.ax[a].bench_min = C.mo.pos[a] - 5; SET.ax[a].bench_max = C.mo.pos[a] + 5; }
		CHECK(act(C_MACRO, &m, SRC_PANEL) && C.macro_on);
		const char *why = can(C_START, NULL, SRC_PANEL);
		CHECK(why && strstr(why, "bench limit"));
		CHECK(!act(C_START, NULL, SRC_PANEL) && C.m == M_IDLE);
		act(C_STOP, NULL, SRC_PANEL);
		SET.bench_limits = false;
		CHECK(!C.macro_on && !strcmp(C.prog.name, prog_name));
		remove("umacros/nudge-x.nc"); rmdir("umacros");

		motion_move_to(&C.mo, back, 0, true);                /* back where homing left it */
		fx_until_idle(60000);
		CHECK_NEAR(C.mo.pos[AX_X], back[AX_X], 1e-6);
	}

	/* --- soft limits after homing: a jog past the limit stops exactly AT it (the planner
	 * brakes into the endpoint), the next one that way is refused --- */
	SET.soft_limits = true;                          /* off by default since 2026-11-02 */
	/* the soft limit 0.5 mm clear of the simulated switch (which sits ~0.02 mm inside 0): a stop
	 * that lands exactly on 0 brushed the switch on its last micrometres (2026-11-07) */
	double smin = SET.ax[AX_X].soft_min;
	SET.ax[AX_X].soft_min = smin + 0.5;
	arg_t sj = J(AX_X, -1, 55);
	CHECK(can(C_JOG, &sj, SRC_PANEL) == NULL);      /* 50 - 55 = -5 < soft min 0: clamped, not refused */
	CHECK(act(C_JOG, &sj, SRC_PANEL));
	fx_until_idle(20000);
	CHECK_NEAR(C.mo.pos[AX_X], SET.ax[AX_X].soft_min, 1e-6);
	CHECK(can(C_JOG, &sj, SRC_PANEL) != NULL);      /* at the limit: nothing more that way */
	arg_t back10 = J(AX_X, 1, 10);
	CHECK(act(C_JOG, &back10, SRC_PANEL));
	fx_until_idle(20000);
	CHECK_NEAR(C.mo.pos[AX_X], SET.ax[AX_X].soft_min + 10, 1e-6);
	SET.ax[AX_X].soft_min = smin;

	/* --- config files: replaced in one step (never half-written by a power cut), and not
	 * rewritten at all when nothing changed (flash wear) --- */
	{
		struct stat a, b;
		CHECK(settings_save("t_settings.cfg") == 0 && workdata_save("t_work.cfg") == 0);
		stat("t_settings.cfg", &a);
		CHECK(settings_save("t_settings.cfg") == 0);
		stat("t_settings.cfg", &b);
		CHECK(a.st_ino == b.st_ino && a.st_mtime == b.st_mtime);    /* unchanged: untouched */
		double keep = SET.jog_speed; SET.jog_speed = keep + 1;
		CHECK(settings_save("t_settings.cfg") == 0);
		stat("t_settings.cfg", &b);
		CHECK(a.st_ino != b.st_ino);                                /* changed: a new file renamed over */
		CHECK(access("t_settings.cfg.new", F_OK) != 0);             /* nothing left behind */
		SET.jog_speed = 0; settings_load("t_settings.cfg");
		CHECK_NEAR(SET.jog_speed, keep + 1, 1e-9);
		SET.jog_speed = keep; settings_save("t_settings.cfg");
		stat("t_work.cfg", &a);
		CHECK(workdata_save("t_work.cfg") == 0);
		stat("t_work.cfg", &b);
		CHECK(a.st_ino == b.st_ino);
		/* a cfg saved before burst mode was removed (2026-11-02) still loads: the old
		 * motion.block_mode key is ignored, the keys around it are read */
		FILE *of = fopen("t_old.cfg", "w");
		int qk = SET.queue_ms;
		if (of) { fputs("motion.block_mode=0\nmotion.queue_ms=70\n", of); fclose(of); }
		CHECK(settings_load("t_old.cfg") == 0 && SET.queue_ms == 70);
		SET.queue_ms = qk; remove("t_old.cfg");
	}

	/* --- keep the homed state over a restart: off by default, and only from a position at rest --- */
	{
		settings_t d; settings_defaults(&d);
		CHECK(!d.retain_homed);
		CHECK(d.ax[AX_X].soft_max == 400 && d.ax[AX_Y].soft_max == 200 && d.ax[AX_Z].soft_min == -100);   /* 400 x 200 x 100 */
		CHECK(C.homed);
		double keep[NAXES]; memcpy(keep, C.mo.pos, sizeof keep);
		fx_run(2500);                                     /* 2 s at rest: written as rest + homed */
		fx_restart();
		CHECK(!C.homed);                                  /* the setting is off */
		SET.retain_homed = true; settings_save("t_settings.cfg");
		fx_restart();
		CHECK(C.homed && SET.retain_homed);
		for (int a = 0; a < NAXES; a++) CHECK_NEAR(C.mo.pos[a], keep[a], 1e-3);
		arg_t mv = J(AX_X, 1, 5);
		act(C_JOG, &mv, SRC_PANEL); fx_run(100);          /* moving: the file says so at once */
		fx_restart();
		CHECK(!C.homed);                                  /* "power cut" mid-move: not trusted */
		fx_until_idle(20000); fx_run(2500);
		fx_restart();
		CHECK(!C.homed);                                  /* and it stays lost until homed again */
		C.homed = true;                                   /* (as if re-homed, for the tests below) */
		SET.retain_homed = false; settings_save("t_settings.cfg");
	}

	/* --- Goto 0: Pause holds it, Start continues it, Reset ends it --- */
	{
		double s0[NAXES]; memcpy(s0, C.mo.pos, sizeof s0);
		CHECK(act(C_GOTOZERO, NULL, SRC_PANEL) && C.m == M_MOVE);
		fx_run(300);
		CHECK(act(C_PAUSE, NULL, SRC_PANEL) && C.m == M_HOLD && C.hold_move);
		fx_run(1500);
		double h[NAXES]; memcpy(h, C.mo.pos, sizeof h);
		fx_run(500);
		CHECK_NEAR(C.mo.pos[AX_Z], h[AX_Z], 1e-9);       /* standing still on hold */
		CHECK(act(C_START, NULL, SRC_PANEL) && C.m == M_MOVE);
		fx_until_idle(60000);
		CHECK(C.m == M_IDLE);
		CHECK_NEAR(ctl_work(AX_X), 0, 1e-6);
		CHECK_NEAR(ctl_work(AX_Y), 0, 1e-6);
		arg_t back = J(AX_X, 1, 5); act(C_JOG, &back, SRC_PANEL); fx_until_idle(20000);
		act(C_GOTOZERO, NULL, SRC_PANEL); fx_run(100); act(C_PAUSE, NULL, SRC_PANEL);
		CHECK(act(C_STOP, NULL, SRC_PANEL) && C.m == M_IDLE && !C.hold_move);
		fx_until_idle(20000);
		(void)s0;
	}

	/* --- Reset stops a jog in progress (jogs run in IDLE) --- */
	{
		double x0 = C.mo.pos[AX_X];
		arg_t lj = J(AX_X, 1, 40);
		act(C_JOG, &lj, SRC_PANEL);
		fx_run(500);
		CHECK(!motion_idle(&C.mo));
		CHECK(act(C_STOP, NULL, SRC_API));
		fx_until_idle(5000);
		CHECK(C.mo.pos[AX_X] - x0 < 20);
	}

	/* --- relative jogs sent faster than they run chain correctly (10 x +1/-1 = 0) --- */
	double y0 = C.mo.pos[AX_Y];
	for (int i = 0; i < 10; i++) { arg_t p = J(AX_Y, 1, 1), q = J(AX_Y, -1, 1); act(C_JOG, &p, SRC_API); act(C_JOG, &q, SRC_API); }
	fx_until_idle(30000);
	CHECK_NEAR(C.mo.pos[AX_Y], y0, 1e-9);

	/* --- touch-off with an edge Ø: X+ -> -6, same key again -> 0 --- */
	SET.edge_dia = 12;
	arg_t to = { .axis = AX_X, .dir = 1 };
	CHECK(act(C_TOUCHOFF, &to, SRC_PANEL));
	CHECK_NEAR(ctl_work(AX_X), -6, 1e-9);
	CHECK(act(C_TOUCHOFF, &to, SRC_PANEL));
	CHECK_NEAR(ctl_work(AX_X), 0, 1e-9);
	to.axis = AX_Y; to.dir = -1;
	act(C_TOUCHOFF, &to, SRC_PANEL);
	CHECK_NEAR(ctl_work(AX_Y), 6, 1e-9);
	to.axis = AX_Z; to.dir = -1;
	act(C_TOUCHOFF, &to, SRC_PANEL);
	CHECK_NEAR(ctl_work(AX_Z), 0, 1e-9);           /* Z ignores the Ø */
	SET.edge_dia = 0;

	/* --- goto zero: Z up to safe, then XY --- */
	sj = J(AX_Z, -1, 3); act(C_JOG, &sj, SRC_PANEL); fx_until_idle(5000);
	CHECK(act(C_GOTOZERO, NULL, SRC_PANEL) && C.m == M_MOVE);
	fx_until_idle(30000);
	CHECK(C.m == M_IDLE);
	CHECK_NEAR(ctl_work(AX_X), 0, 1e-6); CHECK_NEAR(ctl_work(AX_Y), 0, 1e-6); CHECK_NEAR(ctl_work(AX_Z), 5, 1e-6);

	/* --- a limit switch during a jog: only that direction blocked, clears itself --- */
	SIM.switch_at[AX_Y] = (int64_t)((C.mo.pos[AX_Y] - 2) * 2000);   /* pretend the switch is 2 mm away */
	sj = J(AX_Y, -1, 5); act(C_JOG, &sj, SRC_PANEL);
	fx_until_idle(5000);
	CHECK(C.m == M_LIMIT && C.limit_axis == AX_Y && C.limit_dir == -1);
	CHECK(can(C_JOG, &sj, SRC_PANEL) != NULL);     /* Y- blocked */
	arg_t ok1 = J(AX_X, 1, 1), ok2 = J(AX_Y, 1, 3);   /* 3 mm: the brake from 20 mm/s + a queue of motion overran the switch by ~1.3 mm */
	CHECK(can(C_JOG, &ok1, SRC_PANEL) == NULL);    /* other axes free */
	CHECK(can(C_START, NULL, SRC_PANEL) != NULL);
	CHECK(act(C_JOG, &ok2, SRC_PANEL));            /* the way off */
	fx_until_idle(5000);
	if (C.m != M_IDLE) printf("  after jogging off the switch: state %d, limit axis %d dir %d, switch %d, y %.3f, q %d busy %u idle %d\n", (int)C.m, C.limit_axis, C.limit_dir, sim_switch_active(AX_Y), sim_pos_mm(AX_Y), C.mo.q_est, C.mo.hw_busy, motion_idle(&C.mo));
	CHECK(C.m == M_IDLE);
	SIM.switch_at[AX_Y] = 0;

	/* --- each axis into its own switch: X-, Y-, Z+ (the switch sides of this machine).
	 * Controlled stop, only that direction blocked, sideways / back / up-down free,
	 * jogging back off clears it, and no step lost --- */
	{
		bool sl = SET.soft_limits; SET.soft_limits = false;
		const int dir[3] = { -1, -1, +1 };
		for (int ax = 0; ax < 3; ax++) {
			int d = dir[ax];
			SIM.switch_at[ax] = SIM.pos[ax] + d * 3000;                /* the switch 1.5 mm away */
			arg_t in = J(ax, d, 4);
			CHECK(act(C_JOG, &in, SRC_PANEL));
			fx_until_idle(8000);
			CHECK(C.m == M_LIMIT && C.lim_dir[ax] == d);
			CHECK(can(C_JOG, &in, SRC_PANEL) != NULL);               /* further in: blocked */
			for (int o = 0; o < 3; o++) if (o != ax) {                 /* the other axes, both ways */
				arg_t s1 = J(o, 1, 0.5), s2 = J(o, -1, 0.5);
				CHECK(can(C_JOG, &s1, SRC_PANEL) == NULL && can(C_JOG, &s2, SRC_PANEL) == NULL);
			}
			arg_t off = J(ax, -d, 3);
			CHECK(act(C_JOG, &off, SRC_PANEL));
			fx_until_idle(8000);
			CHECK(C.m == M_IDLE && C.lim_dir[ax] == 0);
			SIM.switch_at[ax] = 0;
		}
		fx_run(100);
		CHECK(C.pos_faults == 0);
		for (int k = 0; k < NAXES; k++) CHECK(C.fpos[k] == (int32_t)C.mo.steps[k]);

		/* two switches at the same moment: both stop the move and both block their way;
		 * releasing one leaves LIMIT on until the second is released too */
		arg_t yj = J(AX_Y, -1, 4);
		CHECK(act(C_JOG, &yj, SRC_PANEL));
		fx_run(150);
		SIM.switch_at[AX_X] = SIM.pos[AX_X] + 1;                        /* X- and Y- trip together */
		SIM.switch_at[AX_Y] = SIM.pos[AX_Y] + 1;
		fx_until_idle(8000);
		CHECK(C.m == M_LIMIT && C.lim_dir[AX_X] != 0 && C.lim_dir[AX_Y] == -1);
		SIM.switch_at[AX_Y] = 0; fx_run(30);                            /* Y released, X still on */
		CHECK(C.m == M_LIMIT && C.lim_dir[AX_Y] == 0 && C.lim_dir[AX_X] != 0);
		SIM.switch_at[AX_X] = 0; fx_run(30);
		CHECK(C.m == M_IDLE);
		SET.soft_limits = sl;
	}

	/* --- bench limits: a work box enforced even un-homed. A continuous jog slows down on
	 * the way in (v <= sqrt(2 a d)) and comes to a standstill exactly on the edge --- */
	{
		SET.bench_limits = true;
		for (int a = 0; a < 3; a++) { SET.ax[a].bench_min = C.mo.pos[a] - 50; SET.ax[a].bench_max = C.mo.pos[a] + 50; }
		SET.ax[AX_X].bench_max = C.mo.pos[AX_X] + 3;
		arg_t cj = { .axis = AX_X, .dir = 1, .cont = true };
		CHECK(act(C_JOG, &cj, SRC_PANEL));
		double last = C.mo.pos[AX_X], vprev = 1e9, vin = 0;
		bool slowing = true;
		for (int i = 0; i < 400 && motion_jogging(&C.mo); i++) {
			fx_run(10);
			double v = (C.mo.pos[AX_X] - last) / 0.01; last = C.mo.pos[AX_X];
			if (SET.ax[AX_X].bench_max - C.mo.pos[AX_X] < 0.5) { if (v > vprev + 1e-6) slowing = false; if (!vin) vin = v; }
			vprev = v;
		}
		CHECK(!motion_jogging(&C.mo));                                  /* it stopped by itself */
		CHECK_NEAR(C.mo.pos[AX_X], SET.ax[AX_X].bench_max, 0.001);
		CHECK(slowing);                                                 /* never sped up in the last 0.5 mm */
		printf("  bench edge: arrived within %.4f mm, last-0.5mm speed %.1f mm/s (jog %.1f)\n",
			fabs(C.mo.pos[AX_X] - SET.ax[AX_X].bench_max), vin, SET.jog_speed);
		CHECK(can(C_JOG, &cj, SRC_PANEL) != NULL);                     /* at the edge: refused */
		fx_until_idle(5000); fx_run(100);
		CHECK(C.pos_faults == 0);

		/* a program that leaves the box is refused (Run, TryCut); Simulate still runs */
		load("G21 G90 G54\nG0 X0 Y0 Z1\nG1 X500 F1000\nM30\n");
		const char *why = can(C_START, NULL, SRC_PANEL);
		CHECK(why && strstr(why, "Program goes past the X+"));
		if (why) printf("  refused: %s\n", why);
		C.armed = ARM_SIM;
		CHECK(can(C_START, NULL, SRC_PANEL) == NULL);
		C.armed = ARM_RUN;
		SET.bench_limits = false;
		load(PROG);
	}

	/* --- E-stop from the pendant: everything stops, release -> IDLE, drives stay on --- */
	act(C_SPINDLE, NULL, SRC_PANEL);
	SIM.pendant_estop = true; fx_run(20);
	CHECK(C.m == M_ESTOP && !C.spindle && SIM.outputs == 0 && SIM.pwm == 0);
	CHECK(can(C_DRIVES_ON, NULL, SRC_PANEL) != NULL);
	SIM.pendant_estop = false; fx_run(20);
	CHECK(C.m == M_IDLE);                           /* user: the E-stop is for motion, not power */
	CHECK(can(C_JOG, &j, SRC_PANEL) == NULL);

	/* --- controlled stop (motion.graceful_stop, default on): an E-stop mid-move brakes along
	 * the path at the axis' deceleration - no lost steps, overshoot ~ v^2/2a; the drives stay
	 * on. With the setting off the stop is immediate (only what is queued in the FPGA). --- */
	for (int graceful = 1; graceful >= 0; graceful--) {
		SET.graceful_stop = graceful;
		arg_t gj = J(AX_X, 1, 30);
		CHECK(act(C_JOG, &gj, SRC_PANEL));
		fx_run(400);
		double v = C.mo.v, x0 = C.mo.pos[AX_X], a = SET.ax[AX_X].accel;
		CHECK(v > 1);
		SIM.pendant_estop = true; fx_run(20);
		CHECK(C.m == M_ESTOP);
		for (int i = 0; i < 500 && !motion_idle(&C.mo); i++) fx_run(10);
		double over = fabs(C.mo.pos[AX_X] - x0), want = v * v / (2 * a);
		printf("  %s stop at %.0f mm/s: overshoot %.3f mm (v^2/2a %.3f)\n", graceful ? "controlled" : "immediate", v, over, want);
		if (graceful) CHECK(over > 0.5 * want && over < 2 * want + 0.5);
		else CHECK(over < 0.5);
		SIM.pendant_estop = false; fx_run(100);
		CHECK(C.m == M_IDLE);
		CHECK(C.pos_faults == 0);
		for (int k = 0; k < NAXES; k++) CHECK(C.fpos[k] == (int32_t)C.mo.steps[k]);
	}
	SET.graceful_stop = true;

	/* --- TryCut: spindle stays off; Z goes to the clearance level once and never changes --- */
	C.armed = ARM_TRYCUT;
	act(C_START, NULL, SRC_PANEL);
	double minz = 1e9, maxz = -1e9;
	bool at_clear = false;
	for (int i = 0; i < 6000 && C.m == M_RUN; i++) {
		fx_run(10);
		if (fabs(ctl_work(AX_Z) - SET.safe_z) < 1e-6) at_clear = true;
		if (at_clear) { minz = fmin(minz, ctl_work(AX_Z)); maxz = fmax(maxz, ctl_work(AX_Z)); }
		CHECK(!C.spindle || 0); if (C.spindle) break;
	}
	CHECK(C.m == M_IDLE && at_clear && fabs(minz - SET.safe_z) < 1e-6 && fabs(maxz - SET.safe_z) < 1e-6);

	/* --- Simulate: no pulses at all, position restored --- */
	C.armed = ARM_SIM;
	uint32_t b0 = SIM.blocks; double xs = C.mo.pos[AX_X];
	act(C_START, NULL, SRC_PANEL);
	fx_until_idle(60000);
	CHECK(SIM.blocks == b0 && C.mo.pos[AX_X] == xs && C.m == M_IDLE);

	/* --- Simulate, then Reset in the middle of a move: still nothing may move, before or
	 * after the stop (found on the unit 2026-10-21: the braking simulated move kept going
	 * once real output was back on and drove the FPGA to the simulated position) --- */
	{
		load("G21 G90 G54\nG0 X0 Y0 Z5\nG1 X200 F3000\nM30\n");
		int64_t p0[NAXES];
		for (int k = 0; k < NAXES; k++) p0[k] = SIM.pos[k];
		uint32_t b1 = SIM.blocks;
		double keep[NAXES];
		memcpy(keep, C.mo.pos, sizeof keep);
		C.armed = ARM_SIM;
		CHECK(act(C_START, NULL, SRC_PANEL));
		fx_run(1500);                                        /* mid-move, at speed */
		CHECK(C.m == M_RUN && fabs(C.mo.pos[AX_X] - keep[AX_X]) > 1);
		CHECK(act(C_STOP, NULL, SRC_PANEL));
		fx_run(2000);                                        /* long after the stop */
		CHECK(SIM.blocks == b1);
		for (int k = 0; k < NAXES; k++) CHECK(SIM.pos[k] == p0[k]);
		for (int k = 0; k < NAXES; k++) CHECK_NEAR(C.mo.pos[k], keep[k], 1e-9);
		CHECK(C.m == M_IDLE && !C.mo.dry && motion_idle(&C.mo));
		load(PROG);
	}
	C.armed = ARM_RUN;

	/* --- stop mid-program, resume from a line --- */
	act(C_START, NULL, SRC_PANEL);
	fx_run(1500);
	CHECK(C.m == M_RUN);
	act(C_STOP, NULL, SRC_PANEL);
	fx_until_idle(5000);
	CHECK(C.m == M_IDLE && C.work_done >= 1);
	C.resume_line = 6;                                   /* "G1 Y10" */
	act(C_START, NULL, SRC_PANEL);
	CHECK(C.gc.spindle == 3 && C.gc.feed == 1200);      /* modal state rebuilt */
	fx_until_idle(60000);
	CHECK(C.m == M_IDLE);
	CHECK_NEAR(ctl_work(AX_Y), 20, 0.001);

	/* --- multi-part job: G54 and G55 both marked, the program runs on each --- */
	memcpy(WD.wcs[1].off, WD.wcs[0].off, sizeof WD.wcs[1].off);
	WD.wcs[1].off[AX_X] += 40;    /* inside the 400 mm X travel */
	WD.wcs[0].job = WD.wcs[1].job = true;
	act(C_START, NULL, SRC_PANEL);
	fx_until_idle(120000);
	CHECK(C.m == M_IDLE);
	CHECK_NEAR(C.mo.pos[AX_X] - WD.wcs[1].off[AX_X], 10, 1e-6);       /* finished on the second part */
	CHECK_NEAR(sim_pos_mm(AX_X), C.mo.pos[AX_X], 0.015);             /* sim = machine, within homing's switch-sampling granularity */
	WD.wcs[1].job = false;

	/* --- tool change by hand: Z up, M_TOOL (jog + touch-off allowed), Start asks, Start goes --- */
	{
		const char *tp = "G21 G90 G54\nT1 M6\nG0 X5 Y5\nG1 Z-1 F600\nG1 X10\nG0 Z3\nT2 M6\nG0 X20 Y5\nG1 Z-1 F600\nG1 X25\nG0 Z3\nM30\n";
		arg_t ld = { .path = "tools.nc", .text = tp, .len = strlen(tp) };
		act(C_LOAD, &ld, SRC_PANEL);
		CHECK(C.prog.loaded && C.prog.ntc == 2 && C.prog.tc_line[0] == 1 && C.prog.tc_line[1] == 6 && C.prog.tc_tool[1] == 2);
		SET.tc_mode = 0; SET.tc_where = 0; SET.tc_return_pct = 50;
		WD.loaded_tool = 1;                                 /* T1 already in: the first M6 doesn't stop */
		for (int i = 0; i < NWCS; i++) WD.wcs[i].job = false;
		WD.active = 0;
		act(C_START, NULL, SRC_PANEL);
		int t = 0;
		while (C.m == M_RUN && t < 60000) { fx_run(10); t += 10; }
		CHECK(C.m == M_TOOL && C.tc_tool == 2);
		CHECK_NEAR(ctl_work(AX_Z), SET.safe_z, 1e-6);         /* went up to the safe height */
		CHECK_NEAR(ctl_work(AX_X), 10, 1e-6);                 /* and stayed above the part */
		CHECK(!C.spindle);
		/* jog while changing; touch off Z with the new (0.5 mm longer) tool */
		double zoff = WD.wcs[0].off[AX_Z];
		arg_t j = { .axis = AX_Z, .dir = -1, .dist = 2 };
		CHECK(act(C_JOG, &j, SRC_PANEL));
		fx_until_idle(5000);
		CHECK(C.m == M_TOOL);
		double zm = C.mo.pos[AX_Z];
		WD.wcs[0].off[AX_Z] = zm - (SET.safe_z - 2 + 0.5);   /* = a touch-off with a 0.5 mm shorter tool */
		CHECK(act(C_START, NULL, SRC_PANEL) && C.m == M_TOOL && C.tc_confirm);   /* first Start: asks */
		j.dir = 1; act(C_JOG, &j, SRC_PANEL); fx_until_idle(5000);
		CHECK(!C.tc_confirm);                                /* moved: asks again */
		act(C_START, NULL, SRC_PANEL);
		CHECK(C.tc_confirm);
		CHECK(act(C_START, NULL, SRC_PANEL) && C.m == M_RUN);
		CHECK(WD.loaded_tool == 2);
		t = 0;
		while (C.m == M_RUN && t < 60000) { fx_run(10); t += 10; }
		CHECK(C.m == M_IDLE);
		CHECK_NEAR(ctl_work(AX_X), 25, 1e-6);
		CHECK_NEAR(ctl_work(AX_Z), 3, 1e-6);
		/* Reset in M_TOOL stops the program */
		WD.loaded_tool = 1; act(C_START, NULL, SRC_PANEL);
		t = 0; while (C.m == M_RUN && t < 60000) { fx_run(10); t += 10; }
		CHECK(C.m == M_TOOL);
		CHECK(act(C_STOP, NULL, SRC_PANEL) && C.m == M_IDLE && !C.feed_wait && C.work_done >= 0);
		fx_until_idle(5000);
		WD.wcs[0].off[AX_Z] = zoff;

		/* --- the spindle by hand at a tool change (owner 2026-12-19): the panel may switch it,
		 * the API may not; Start gives it back to the program - on at the program's speed, or
		 * off when the program had it off --- */
		for (int v = 0; v < 2; v++) {
			const char *sp = v == 0 ? "G21 G90 G54\nT1 M6\nM3 S8000\nG0 X5 Y5\nG1 Z-1 F600\nG1 X10\nG0 Z3\nT2 M6\nG0 X20 Y5\nG1 X25\nM5\nM30\n"
			                        : "G21 G90 G54\nT1 M6\nG0 X5 Y5\nG1 X10 F600\nT2 M6\nG0 X20 Y5\nG1 X25\nM30\n";
			arg_t l2 = { .path = "spin.nc", .text = sp, .len = strlen(sp) };
			act(C_LOAD, &l2, SRC_PANEL);
			WD.loaded_tool = 1; C.armed = ARM_RUN;
			act(C_START, NULL, SRC_PANEL);
			t = 0; while (C.m == M_RUN && t < 60000) { fx_run(10); t += 10; }
			CHECK(C.m == M_TOOL && !C.spindle && C.run_mode == ARM_RUN);
			CHECK(!act(C_SPINDLE, NULL, SRC_API) && !C.spindle);          /* not over the network */
			CHECK(act(C_SPINDLE, NULL, SRC_PANEL) && C.spindle);
			if (v == 0) CHECK(act(C_SPINDLE, NULL, SRC_PANEL) && !C.spindle);   /* and off again */
			act(C_START, NULL, SRC_PANEL);
			CHECK(act(C_START, NULL, SRC_PANEL) && C.m == M_RUN);
			fx_run(100);
			CHECK(C.spindle == (v == 0));                        /* the program's state, not the key's */
			if (v == 0) CHECK_NEAR(C.rpm, 8000, 1e-6);
			t = 0; while (C.m == M_RUN && t < 60000) { fx_run(10); t += 10; }
			CHECK(C.m == M_IDLE && !C.spindle);
		}
		act(C_LOAD, &ld, SRC_PANEL);

		/* --- the dead-man released (owner 2026-12-19): the wheel jog brakes at once on its ramp,
		 * whatever is still queued is dropped --- */
		{
			double x0 = C.mo.pos[AX_X];
			SIM.pendant_held = true; SIM.pendant_axis = AX_X; SIM.pendant_mult = 100;
			fx_run(30);
			for (int i = 0; i < 20; i++) { arg_t w = { .axis = AX_X, .dir = 1, .kind = 1, .dist = 3.0 }; act(C_JOG, &w, SRC_PANEL); fx_run(10); }
			double xr = C.mo.pos[AX_X], vr = fabs(C.mo.jv[AX_X]);
			CHECK(vr > 1e-6 && xr - x0 < 59);                    /* moving, far from the 60 mm asked */
			SIM.pendant_held = false;
			fx_run(20);
			CHECK(fabs(C.mo.nudge[AX_X]) < 1e-9);                /* the rest is dropped */
			double vmax = 0, vprev = fabs(C.mo.jv[AX_X]); bool rising = false;
			for (int i = 0; i < 500 && !motion_idle(&C.mo); i++) {
				fx_run(10);
				double vn = fabs(C.mo.jv[AX_X]);
				if (vn > vprev + 1e-9 && i > 2) rising = true;
				if (vn > vmax) vmax = vn;
				vprev = vn;
			}
			double A = SET.ax[AX_X].accel, stop = C.mo.pos[AX_X] - xr;
			printf("  dead-man released at %.2f mm/s: stopped after %.2f mm (v*v/2a = %.2f), of %.1f mm still asked\n", vr, stop, vr * vr / (2 * A), 60 - (xr - x0));
			CHECK(motion_idle(&C.mo) && !rising);
			CHECK(stop > 0 && stop < 60 - (xr - x0) - 5);        /* well short of what the wheel asked */
			SIM.pendant_axis = -1;
		}

		/* --- multi-part job per tool: G54 + G55, two tools -> T1 on both, ONE change, T2 on both --- */
		memcpy(WD.wcs[1].off, WD.wcs[0].off, sizeof WD.wcs[1].off);
		WD.wcs[1].off[AX_X] += 40;    /* inside the 400 mm X travel */
		WD.wcs[0].job = WD.wcs[1].job = true;
		WD.loaded_tool = 1;
		C.resume_line = -1; C.work_done = -1;
		act(C_START, NULL, SRC_PANEL);
		int changes = 0;
		double x_at_change = 0, max_x1 = -1e9;
		t = 0;
		while ((C.m == M_RUN || C.m == M_TOOL) && t < 120000) {
			max_x1 = fmax(max_x1, C.mo.pos[AX_X] - WD.wcs[1].off[AX_X]);
			if (C.m == M_TOOL) {
				changes++;
				x_at_change = C.mo.pos[AX_X] - WD.wcs[1].off[AX_X];
				CHECK(C.job_idx == 0 && C.job_seg == 2 && C.tc_tool == 2);   /* segments: header, T1, T2 */
				act(C_START, NULL, SRC_PANEL); act(C_START, NULL, SRC_PANEL);
			}
			fx_run(10); t += 10;
		}
		CHECK(C.m == M_IDLE && changes == 1);
		CHECK_NEAR(x_at_change, 10, 1e-6);         /* T1 had finished on the SECOND part before the change */
		CHECK_NEAR(max_x1, 25, 1e-6);

		/* the same job, one part at a time: all tools on G54, then all on G55 -> 3 changes */
		SET.job_order = 1; WD.loaded_tool = 1; C.resume_line = -1; C.work_done = -1;
		act(C_START, NULL, SRC_PANEL);
		int ch2 = 0, order2[4], n2 = 0;
		t = 0;
		while ((C.m == M_RUN || C.m == M_TOOL) && t < 160000) {
			if (C.m == M_TOOL) {
				if (n2 < 4) order2[n2++] = C.job_idx * 10 + C.tc_tool;
				ch2++; act(C_START, NULL, SRC_PANEL); act(C_START, NULL, SRC_PANEL);
			}
			fx_run(10); t += 10;
		}
		CHECK(C.m == M_IDLE && ch2 == 3);
		CHECK(n2 == 3 && order2[0] == 2 && order2[1] == 11 && order2[2] == 12);   /* G54 T2, G55 T1, G55 T2 */
		SET.job_order = 0;
		CHECK_NEAR(C.mo.pos[AX_X] - WD.wcs[1].off[AX_X], 25, 1e-6);      /* T2 finished on the second part */

		/* --- tool change by macro: toolchange.nc in the macro folder, {tool} filled in --- */
		snprintf(macro_dir_user, sizeof macro_dir_user, "%s", ".");
		FILE *mf = fopen("toolchange.nc", "w");
		if (mf) { fputs("(tool {tool} was {tool.prev})\nG91 G0 Z1\nG90\n", mf); fclose(mf); }
		SET.tc_mode = 1; WD.loaded_tool = 1;
		WD.wcs[1].job = false;
		act(C_START, NULL, SRC_PANEL);
		t = 0; bool tool_state = false;
		while (C.m == M_RUN && t < 60000) { fx_run(10); t += 10; tool_state |= C.m == M_TOOL; }
		CHECK(C.m == M_IDLE && !tool_state && WD.loaded_tool == 2);
		CHECK_NEAR(ctl_work(AX_X), 25, 1e-6);
		remove("toolchange.nc"); macro_dir_user[0] = 0;
		SET.tc_mode = 0;
	}

	/* --- remote start: off by default (user 2026-10-24: whatever can hurt someone at the
	 * machine is an explicit choice), allowed once switched on, refused again when off --- */
	{
		settings_t d;
		settings_defaults(&d);
		CHECK(!d.remote_start && !d.api_jog && !d.api_moves && !d.api_spindle && !d.api_coolant && !d.api_keys && !d.api_drives);
		CHECK(d.api && d.api_programs && d.api_offsets && d.api_tools && d.api_settings && d.api_overrides && d.api_panel);
	}
	CHECK(can(C_START, NULL, SRC_API) != NULL);
	SET.remote_start = true;
	CHECK(can(C_START, NULL, SRC_API) == NULL);
	SET.remote_start = false;
	CHECK(!act(C_START, NULL, SRC_API) && C.m == M_IDLE);
	SET.remote_start = true;
	SET.api = false;
	CHECK(can(C_START, NULL, SRC_API) != NULL);
	SET.api = true;

	/* --- program errors are reported with the line --- */
	arg_t bad = { .path = "bad.nc", .text = "G0 X1\nG84 X2\n", .len = 13 };
	char before[128]; snprintf(before, sizeof before, "%s", C.prog.name);
	bool was = C.prog.loaded; int rl = C.resume_line = 7;
	act(C_LOAD, &bad, SRC_PANEL);
	CHECK(!C.load_ok && C.load_err_line == 1 && strstr(C.load_err, "G84"));
	/* ... and the program before it stays loaded, with its resume point */
	CHECK(C.prog.loaded == was && !strcmp(C.prog.name, before) && C.resume_line == rl);
}
