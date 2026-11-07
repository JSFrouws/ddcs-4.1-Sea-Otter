/* Probing: G31 / G38.2-G38.5 in the interpreter, the stop at the touch on the simulated
 * machine (a block of material: X 100-300, Y 50-150, top at Z -50; a bore for the centre
 * macro), and the package's probe macros end to end. */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "t.h"
#include "core/machine.h"
#include "core/macro.h"
#include "sim/fpga_sim.h"
#include "hal/fpga_regs.h"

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
	snprintf(b, sizeof b, "G90 G53 G0 Z%.3f\nG53 G0 X%.3f Y%.3f\nM30\n", fmax(z, -40), x, y);
	run(b);
	if (z < -40) { snprintf(b, sizeof b, "G90 G53 G1 Z%.3f F300\nM30\n", z); run(b); }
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
		CHECK(np == 10);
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
	macro_dir_sys[0] = 0;
}
