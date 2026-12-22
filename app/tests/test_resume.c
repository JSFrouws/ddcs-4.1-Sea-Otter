/* Stop, then Start, in programs written in G91 (test manager 2026-11-07, also on the oldest
 * build): the resume rebuilt the program state from where the STOP left the axes, so every
 * incremental move after it was off by the run-on of the interrupted move (0.5-0.9 mm). The
 * programs here are net zero: whatever the stop hits, the machine must end where it started. */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "t.h"
#include "core/machine.h"
#include "sim/fpga_sim.h"

static char lines20[2048];

static void load_text(const char *name, const char *src)
{
	arg_t a = { .path = name, .text = src, .len = strlen(src) };
	CHECK(act(C_LOAD, &a, SRC_PANEL) && C.prog.loaded);
}

/* run, stop after ms, Start again, to the end: the error to the start position (mm) */
static double stop_and_resume(const char *src, int ms)
{
	fx_reset();
	load_text("g91.nc", src);
	double p0[NAXES];
	memcpy(p0, C.mo.pos, sizeof p0);
	if (!act(C_START, NULL, SRC_PANEL)) return 1e9;
	fx_run(ms);
	act(C_STOP, NULL, SRC_PANEL);
	fx_until_idle(20000);
	if (C.resume_line <= 0) { printf("  no resume line after the stop\n"); return 1e9; }
	if (!act(C_START, NULL, SRC_PANEL)) return 1e9;
	fx_until_idle(300000);
	double e = 0;
	for (int a = 0; a < 3; a++) e = fmax(e, fabs(C.mo.pos[a] - p0[a]));
	return e;
}


/* 2026-12-19, on the machine (owner: "the Z-axis just ran in the material"): Start, Stop
 * during the first rapid, Z jogged up, Start again - the rapid went off in the direction
 * "machine zero -> its target" instead of towards its target, Z going down into the stock.
 * The resume queues the spindle-on in front of the program's first move; path smoothing then
 * rebuilt that move from the "end point" of the spindle-on, which has none (all zeros).
 * Here: how far the tool gets from the straight line start -> target of the first rapid. */
static char spiral[8192];

static double seg_dist(const double *x, const double *a, const double *b)
{
	double l2 = 0, t = 0, d2 = 0;
	for (int k = 0; k < 3; k++) { l2 += (b[k] - a[k]) * (b[k] - a[k]); t += (b[k] - a[k]) * (x[k] - a[k]); }
	t = l2 > 0 ? fmax(0, fmin(1, t / l2)) : 0;
	for (int k = 0; k < 3; k++) { double d = x[k] - a[k] - t * (b[k] - a[k]); d2 += d * d; }
	return sqrt(d2);
}

static void test_first_rapid_after_spindle(void)
{
	SUITE("the first rapid after the spindle-on goes straight to its target (fresh, and after Stop + jog + Start)");
	size_t k = (size_t)snprintf(spiral, sizeof spiral, "G21 G90 G94 G54\nS12000 M3\nG0 X60 Y30 Z10\nZ2\n");
	for (int i = 1; i <= 120; i++)
		k += (size_t)snprintf(spiral + k, sizeof spiral - k, "G1 X%.3f Y%.3f Z%.3f F400\n",
			57 + 3 * cos(i * 0.1), 30 + 3 * sin(i * 0.1), 2 - i * 0.018);
	snprintf(spiral + k, sizeof spiral - k, "G0 Z10\nM5\nM30\n");
	for (int delay = 0; delay <= 1; delay++) {
		fx_reset();
		SET.spindle_delay = delay ? 0.5 : 0;
		SET.path_tol = 0.04;
		CHECK(act(C_HOME, NULL, SRC_PANEL));
		fx_until_idle(120000);
		WD.active = 0;
		for (int a = 0; a < 3; a++) WD.wcs[0].off[a] = C.mo.pos[a] + (a == AX_Z ? -40 : 30);
		load_text("spiral.nc", spiral);
		double from[NAXES], to[NAXES];
		memcpy(from, C.mo.pos, sizeof from);
		memcpy(to, C.mo.pos, sizeof to);
		to[AX_X] = WD.wcs[0].off[AX_X] + 60; to[AX_Y] = WD.wcs[0].off[AX_Y] + 30; to[AX_Z] = WD.wcs[0].off[AX_Z] + 10;
		C.armed = ARM_RUN;
		CHECK(act(C_START, NULL, SRC_PANEL));
		/* a fresh start, stopped part-way through the rapid */
		double off = 0;
		for (int t = 0; t < 1500 + delay * 500; t += 10) { fx_run(10); off = fmax(off, seg_dist(C.mo.pos, from, to)); }
		printf("  spindle delay %.1f s: fresh start, %.4f mm off the line", SET.spindle_delay, off);
		CHECK(off < 0.01);
		CHECK(act(C_STOP, NULL, SRC_PANEL));
		fx_until_idle(20000);
		CHECK(C.resume_line > 0);
		arg_t up = { .axis = AX_Z, .dir = 1, .dist = 15 };
		CHECK(act(C_JOG, &up, SRC_PANEL));
		fx_until_idle(20000);
		memcpy(from, C.mo.pos, sizeof from);
		double zmin = fmin(from[AX_Z], to[AX_Z]);
		CHECK(act(C_START, NULL, SRC_PANEL));
		bool arrived;
		double zlow = 1e9;
		off = 0;
		/* while the rapid (line 3 of the program) runs; a tick can end just past its corner */
		for (int t = 0; t < 60000 && C.m == M_RUN && C.mo.line <= 2; t += 10) {
			fx_run(10);
			if (C.mo.line > 2) break;
			off = fmax(off, seg_dist(C.mo.pos, from, to));
			zlow = fmin(zlow, C.mo.pos[AX_Z]);
		}
		arrived = C.m == M_RUN && C.mo.line > 2 && seg_dist(C.mo.pos, to, to) < 0.5;
		printf("; after Stop + Z up + Start %.4f mm off, lowest Z %.3f below the rapid's own %s\n", off, zmin - zlow, arrived ? "(arrived)" : "(NEVER ARRIVED)");
		CHECK(arrived);
		CHECK(off < 0.01);
		CHECK(zlow > zmin - 0.01);                   /* never below both its start and its target */
		act(C_STOP, NULL, SRC_PANEL);
		fx_until_idle(20000);
	}
}


/* ---- the tool never leaves the programmed path (owner 2026-12-19: "this is basic
 * functionality that should have been caught") ----
 * A program with everything a CAM job has - spindle-on, an approach rapid, a helix of short
 * G1s that smoothing merges and moves, M8 and a dwell in the middle, retracts - is started
 * with the tool beside the stock and BELOW its top, then stopped, paused, jogged and started
 * again at many moments. Every 10 ms the tool must be
 *   - on the programmed path (within the smoothing tolerance), or
 *   - at / above the start height (program max Z + 10 mm), or
 *   - straight above a point of the path it is going down to, or
 *   - going straight up from where Start found it. */
enum { PC_MAX = 400 };
static double pc_pt[PC_MAX][3];
static int pc_n;
static char pc_src[16384];
static size_t pc_len;

static void pc_add(double x, double y, double z, const char *fmt)
{
	pc_len += (size_t)snprintf(pc_src + pc_len, sizeof pc_src - pc_len, fmt, x, y, z);
	pc_pt[pc_n][0] = x; pc_pt[pc_n][1] = y; pc_pt[pc_n][2] = z; pc_n++;
}

static void pc_text(const char *s) { pc_len += (size_t)snprintf(pc_src + pc_len, sizeof pc_src - pc_len, "%s", s); }

static void pc_build(void)
{
	pc_n = 1; pc_len = 0;                               /* point 0: where the run begins (filled in per run) */
	pc_text("G21 G90 G94 G54\nS12000 M3\n");
	pc_add(60, 30, 10, "G0 X%.3f Y%.3f Z%.3f\n");
	pc_add(60, 30, 2, "G0 X%.3f Y%.3f Z%.3f\n");
	for (int i = 1; i <= 120; i++) {
		pc_add(57 + 3 * cos(i * 0.1), 30 + 3 * sin(i * 0.1), 2 - i * 0.018, "G1 X%.3f Y%.3f Z%.3f F600\n");
		if (i == 40) pc_text("M8\n");
		if (i == 80) pc_text("G4 P0.2\n");
	}
	double lx = pc_pt[pc_n - 1][0], ly = pc_pt[pc_n - 1][1];
	pc_add(lx, ly, 10, "G0 X%.3f Y%.3f Z%.3f\n");
	pc_add(20, 10, 10, "G0 X%.3f Y%.3f Z%.3f\n");
	pc_add(20, 10, -1, "G1 X%.3f Y%.3f Z%.3f F300\n");
	pc_add(40, 10, -1, "G1 X%.3f Y%.3f Z%.3f\n");
	pc_add(40, 10, 10, "G0 X%.3f Y%.3f Z%.3f\n");
	pc_text("M5\nM9\nM30\n");
}

/* how far work point w is from being allowed; 0 = fine */
static double pc_off(const double *w, double top, const double *at_start)
{
	if (w[2] >= top - 0.01) return 0;
	if (fabs(w[0] - at_start[0]) < 1e-6 && fabs(w[1] - at_start[1]) < 1e-6 && w[2] >= at_start[2] - 1e-6) return 0;
	double best = 1e9;
	for (int i = 0; i + 1 < pc_n; i++) {
		const double *a = pc_pt[i], *b = pc_pt[i + 1];
		best = fmin(best, seg_dist(w, a, b));
		/* straight above the path: the nearest point in XY, the tool not below it */
		double l2 = (b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]);
		double t = l2 > 0 ? ((w[0] - a[0]) * (b[0] - a[0]) + (w[1] - a[1]) * (b[1] - a[1])) / l2 : 0;
		t = fmax(0, fmin(1, t));
		double dx = w[0] - a[0] - t * (b[0] - a[0]), dy = w[1] - a[1] - t * (b[1] - a[1]), zp = a[2] + t * (b[2] - a[2]);
		if (l2 <= 0) zp = fmin(a[2], b[2]);
		double dxy = sqrt(dx * dx + dy * dy);
		if (w[2] >= zp - 0.06) best = fmin(best, dxy);
	}
	return best <= 0.06 ? 0 : best;
}

static double pc_worst, pc_top;
static double pc_at[3];
static int pc_bad_line;
static double pc_bad[3];

static void pc_mark(void)
{
	for (int a = 0; a < 3; a++) pc_at[a] = C.mo.pos[a] - WD.wcs[0].off[a];
	/* a Start at or before the first rapid (line 3): the program begins from here, lifted */
	if (C.m == M_IDLE && C.resume_line <= 2) { pc_pt[0][0] = pc_at[0]; pc_pt[0][1] = pc_at[1]; pc_pt[0][2] = fmax(pc_at[2], pc_top); }
}

static void pc_run(int ms)
{
	for (int t = 0; t < ms && (C.m == M_RUN || C.m == M_HOLD || !motion_idle(&C.mo)); t += 10) {
		fx_run(10);
		double w[3];
		for (int a = 0; a < 3; a++) w[a] = C.mo.pos[a] - WD.wcs[0].off[a];
		double d = pc_off(w, pc_top, pc_at);
		if (d > pc_worst) { pc_worst = d; pc_bad_line = C.mo.line + 1; memcpy(pc_bad, w, sizeof pc_bad); }
	}
}

/* one job: stopped / paused at `ms`, then `what` (0 Start again, 1 Z jogged up, 2 jogged
 * aside, 3 feed hold + Start, 4 Z jogged DOWN beside the stock), twice, then run to the end */
static bool pc_job(int ms, int what, double delay)
{
	fx_reset();
	SET.spindle_delay = delay; SET.path_tol = 0.04; SET.safe_z = 8;
	if (!act(C_HOME, NULL, SRC_PANEL)) return false;
	fx_until_idle(120000);
	arg_t dn = { .axis = AX_Z, .dir = -1, .dist = 70 };
	act(C_JOG, &dn, SRC_PANEL);
	fx_until_idle(30000);
	WD.active = 0;
	/* the tool beside the stock at work X-10 Y-8 Z-20: 30 mm below the program's highest Z */
	WD.wcs[0].off[AX_X] = C.mo.pos[AX_X] + 10; WD.wcs[0].off[AX_Y] = C.mo.pos[AX_Y] + 8; WD.wcs[0].off[AX_Z] = C.mo.pos[AX_Z] + 20;
	load_text("job.nc", pc_src);
	pc_top = 20;                                         /* program max Z 10 + 10 mm */
	pc_pt[0][0] = -10; pc_pt[0][1] = -8; pc_pt[0][2] = pc_top;
	C.armed = ARM_RUN;
	pc_mark();
	if (!act(C_START, NULL, SRC_PANEL)) return false;
	pc_run(ms);
	for (int round = 0; round < 2 && C.m == M_RUN; round++) {
		if (what == 3) {
			act(C_PAUSE, NULL, SRC_PANEL);
			pc_run(3000);
			if (C.m != M_HOLD) return false;
		} else {
			act(C_STOP, NULL, SRC_PANEL);
			pc_run(5000);
			fx_until_idle(20000);
			if (C.m != M_IDLE) return false;
			arg_t j = { .axis = what == 2 ? AX_X : AX_Z, .dir = what == 4 ? -1 : 1, .dist = what == 2 ? 7 : what == 4 ? 6 : 15 };
			if (what) { act(C_JOG, &j, SRC_PANEL); fx_until_idle(20000); }
		}
		pc_mark();
		if (!act(C_START, NULL, SRC_PANEL)) return false;
		pc_run(700 + 900 * round);
	}
	pc_run(600000);
	fx_until_idle(20000);
	double e = 0;
	for (int a = 0; a < 3; a++) e = fmax(e, fabs(C.mo.pos[a] - WD.wcs[0].off[a] - pc_pt[pc_n - 1][a]));
	return C.m == M_IDLE && e < 1e-3;
}

static void test_path_conformance(void)
{
	SUITE("a job stopped, paused, jogged and started again: the tool never leaves the programmed path");
	pc_build();
	static const int at[] = { 200, 1200, 2600, 3300, 4200, 5600, 7000, 8300, 9900, 12500, 15000 };
	static const char *name[] = { "Stop + Start", "Stop, Z up, Start", "Stop, X aside, Start", "Pause + Start", "Stop, Z down, Start" };
	for (int what = 0; what < 5; what++) {
		double worst = 0, wx = 0, wy = 0, wz = 0; int line = 0, at_ms = 0, done = 0;
		for (size_t i = 0; i < ARRAY_LEN(at); i++) {
			pc_worst = 0; pc_bad_line = 0;
			bool ok = pc_job(at[i], what, i & 1 ? 0.5 : 0);
			done += ok;
			if (pc_worst > worst) { worst = pc_worst; line = pc_bad_line; at_ms = at[i]; wx = pc_bad[0]; wy = pc_bad[1]; wz = pc_bad[2]; }
		}
		printf("  %-22s %d of %d jobs finished on the last point, worst %.4f mm off the allowed path", name[what], done, (int)ARRAY_LEN(at), worst);
		if (worst > 0) printf(" (line %d, first stop at %d ms, at X%.3f Y%.3f Z%.3f)", line, at_ms, wx, wy, wz);
		printf("\n");
		CHECK(done == (int)ARRAY_LEN(at));
		CHECK(worst == 0);
	}
}


/* the first hit on the machine (2026-12-19): the tool beside the stock at work Z-37.66, the
 * resume point on the program's first move (kept over a restart). Start went up to the safe
 * height and straight back down to Z-37.66, then across - through the stock. Fresh or
 * resumed: Z goes up clear of the program, never comes back down there, then goes across. */
static void test_start_lifts_clear(void)
{
	SUITE("Start with the tool low beside the stock: Z up clear of the program first, fresh and on a resume at the first move");
	pc_build();
	for (int resumed = 0; resumed <= 1; resumed++) {
		fx_reset();
		SET.spindle_delay = 0; SET.path_tol = 0.04; SET.safe_z = 8;
		CHECK(act(C_HOME, NULL, SRC_PANEL));
		fx_until_idle(120000);
		arg_t dn = { .axis = AX_Z, .dir = -1, .dist = 80 };
		CHECK(act(C_JOG, &dn, SRC_PANEL));
		fx_until_idle(30000);
		WD.active = 0;
		WD.wcs[0].off[AX_X] = C.mo.pos[AX_X] - 28.9; WD.wcs[0].off[AX_Y] = C.mo.pos[AX_Y] + 21.3; WD.wcs[0].off[AX_Z] = C.mo.pos[AX_Z] + 37.66;
		load_text("job.nc", pc_src);
		CHECK_NEAR(ctl_start_z(0) - WD.wcs[0].off[AX_Z], 20, 1e-6);   /* program max Z 10, + 10 mm */
		if (resumed) { C.resume_line = 2; C.work_done = 1; }
		C.armed = ARM_RUN;
		double x0 = C.mo.pos[AX_X], y0 = C.mo.pos[AX_Y], zprev = C.mo.pos[AX_Z], z_across = -1e9, drop = 0;
		CHECK(act(C_START, NULL, SRC_PANEL));
		for (int t = 0; t < 30000 && C.m == M_RUN; t += 10) {
			fx_run(10);
			if (fabs(C.mo.pos[AX_X] - x0) > 1e-6 || fabs(C.mo.pos[AX_Y] - y0) > 1e-6) { z_across = C.mo.pos[AX_Z] - WD.wcs[0].off[AX_Z]; break; }
			drop = fmax(drop, zprev - C.mo.pos[AX_Z]);
			zprev = C.mo.pos[AX_Z];
		}
		printf("  %s: Z came down %.3f mm before moving across, went across from work Z%+.2f\n", resumed ? "resume at the first move" : "fresh start", drop, z_across);
		CHECK(drop < 1e-6);
		CHECK(z_across > 20 - 0.05);
		act(C_STOP, NULL, SRC_PANEL);
		fx_until_idle(20000);
	}
	/* capped 1 mm under the top of the Z travel: never onto the Z switch */
	fx_reset();
	CHECK(act(C_HOME, NULL, SRC_PANEL));
	fx_until_idle(120000);
	WD.active = 0;
	WD.wcs[0].off[AX_Z] = SET.ax[AX_Z].soft_max - 5;
	load_text("job.nc", pc_src);
	CHECK_NEAR(ctl_start_z(0), SET.ax[AX_Z].soft_max - 1, 1e-9);
	/* a G53 retract to the top of the machine is not a height of the program: the lift stays
	 * 10 mm above its own highest Z (found on the machine 2026-12-19: the lift went to the top) */
	WD.wcs[0].off[AX_Z] = SET.ax[AX_Z].soft_max - 120;
	load_text("job.nc", "G90 G54\nG0 X5 Y5 Z10\nG1 Z-1 F300\nG0 Z10\nG53 G0 Z-6\nT2 M6\nG0 X8 Y5 Z10\nG1 Z-1\nG0 Z10\nG53 G0 Z-6\nM30\n");
	CHECK_NEAR(ctl_start_z(0) - WD.wcs[0].off[AX_Z], 20, 1e-6);
	CHECK(C.prog.mhi[2] > 100);                         /* the limit check still sees the G53 move */

	/* --- back from a tool change (owner 2026-12-19: the program had retracted with G53 G0 Z0
	 * before its M6, the return went up to machine Z0 and onto the Z switch). The return goes
	 * up to the travel height only, across at it, and never up to the program's Z --- */
	extern char macro_dir_user[256];
	double top = SET.ax[AX_Z].soft_max, off = WD.wcs[0].off[AX_Z];
	char src[256];
	snprintf(src, sizeof src, "G90 G54\nG0 X5 Y5 Z10\nG1 Z-1 F300\nG0 Z10\nG53 G0 Z%.3f\nT2 M6\nG0 X8 Y5 Z10\nG1 Z-1\nG0 Z10\nM30\n", top - 0.5);
	SET.tc_where = 0; SET.tc_return_pct = 100; SET.tc[2] = top - 20;
	for (int v = 0; v < 4; v++) {                           /* by hand: jogged down 40 / 110 mm; 2: no retract in the program; 3: a macro */
		if (v == 2) load_text("job.nc", "G90 G54\nG0 X5 Y5 Z10\nG1 Z-1 F300\nT2 M6\nG1 X8\nG0 Z10\nM30\n");
		else load_text("job.nc", src);
		SET.tc_mode = v == 3 ? 1 : 0;
		if (v == 3) {
			snprintf(macro_dir_user, 8, "%s", ".");
			FILE *mf = fopen("toolchange.nc", "w");
			if (mf) { fprintf(mf, "G90\nG53 G0 Z%.3f\nG53 G0 X40 Y30\n", top - 5); fclose(mf); }
		}
		WD.loaded_tool = 1; C.armed = ARM_RUN; C.resume_line = -1;
		CHECK(act(C_START, NULL, SRC_PANEL));
		double zmax = -1e9, travel = off + 20;                 /* 10 mm above the program's own Z10 */
		int t = 0;
		if (v < 3) {
			while (C.m == M_RUN && t < 120000) { fx_run(10); t += 10; }
			CHECK(C.m == M_TOOL);
			if (v == 2) CHECK_NEAR(C.mo.pos[AX_Z], top - 20, 1e-6);    /* the tool-change Z (G53) */
			else CHECK_NEAR(C.mo.pos[AX_Z], top - 0.5, 1e-6);           /* never down: stays where the program put it */
			arg_t jx = { .axis = AX_X, .dir = 1, .dist = 30 }, jz = { .axis = AX_Z, .dir = -1, .dist = v == 1 ? 110 : 40 };
			CHECK(act(C_JOG, &jx, SRC_PANEL)); fx_until_idle(20000);
			CHECK(act(C_JOG, &jz, SRC_PANEL)); fx_until_idle(20000);
			CHECK(C.m == M_TOOL);
			double zj = C.mo.pos[AX_Z], lim = fmax(zj, travel);
			act(C_START, NULL, SRC_PANEL);
			CHECK(act(C_START, NULL, SRC_PANEL) && C.m == M_RUN);
			bool across_low = false;
			double x0 = C.mo.pos[AX_X];
			while (C.m == M_RUN && t < 240000) {
				fx_run(10); t += 10;
				zmax = fmax(zmax, C.mo.pos[AX_Z]);
				if (fabs(C.mo.pos[AX_X] - x0) > 0.01 && fabs(C.mo.pos[AX_X] - (WD.wcs[0].off[AX_X] + 5)) > 0.01 && C.mo.pos[AX_Z] < lim - 0.01 && C.mo.line <= (v == 2 ? 3 : 5)) across_low = true;
			}
			printf("  tool change by hand, jogged to Z%.1f: back at Z%.1f at most (travel height %.1f, top %.1f)\n", zj, zmax, travel, top);
			CHECK(zmax <= lim + 1e-6 && !across_low);
		} else {
			bool in_macro = false, ran = false;
			while (C.m == M_RUN && t < 240000) { fx_run(10); t += 10; if (C.tc_state == TC_MACRO) ran = true; if (ran && C.mo.pos[AX_Z] <= top - 5 + 1e-6) in_macro = true; if (in_macro) zmax = fmax(zmax, C.mo.pos[AX_Z]); }
			printf("  tool change by macro (parks at Z%.1f): the program went on at Z%.1f at most\n", top - 5, zmax);
			CHECK(ran && in_macro && zmax <= top - 5 + 1e-6);
			remove("toolchange.nc"); macro_dir_user[0] = 0;
		}
		CHECK(C.m == M_IDLE && WD.loaded_tool == 2);
		CHECK_NEAR(C.mo.pos[AX_Z], off + 10, 1e-6);
		CHECK_NEAR(C.mo.pos[AX_X], WD.wcs[0].off[AX_X] + 8, 1e-6);
	}
	SET.tc_mode = 0;
}

void test_resume(void)
{
	test_start_lifts_clear();
	test_first_rapid_after_spindle();
	test_path_conformance();
	SUITE("stop + Start in G91 programs: back on the programmed path");
	size_t k = (size_t)snprintf(lines20, sizeof lines20, "G21 G91 G94 F300\n");
	for (int i = 0; i < 20; i++) k += (size_t)snprintf(lines20 + k, sizeof lines20 - k, "G1 X1\nG1 X-1\n");
	snprintf(lines20 + k, sizeof lines20 - k, "G90\nM30\n");
	static const char *arcs = "G21 G91 G17 F300\nG2 X10 Y0 I5 J0\nG2 X-10 Y0 I-5 J0\nG2 X10 Y0 I5 J0\nG2 X-10 Y0 I-5 J0\nG90\nM30\n";
	static const char *sub = "G21 G90\nM98 P100 L6\nM30\nO100\nG91 G1 X2 F300\nY2\nX-2\nY-2\nG90\nM99\n";
	static const int stops[] = { 1500, 2700, 4100 };
	double worst[3] = { 0, 0, 0 };
	for (size_t s = 0; s < ARRAY_LEN(stops); s++) {
		worst[0] = fmax(worst[0], stop_and_resume(lines20, stops[s]));
		worst[1] = fmax(worst[1], stop_and_resume(arcs, stops[s]));
		worst[2] = fmax(worst[2], stop_and_resume(sub, stops[s]));
	}
	printf("  end vs start after stop + Start: lines %.6f, arcs %.6f, M98 square %.6f mm\n", worst[0], worst[1], worst[2]);
	CHECK(worst[0] < 1e-6); CHECK(worst[1] < 1e-6); CHECK(worst[2] < 1e-6);

	/* resume-from a line that was never run: the program's start is the one the load assumes
	 * (work zero, safe Z - what the preview shows), not wherever the machine stands */
	fx_reset();
	load_text("g91.nc", lines20);
	C.resume_line = 7; C.work_done = 6;
	double w0[NAXES];
	for (int a = 0; a < NAXES; a++) w0[a] = WD.wcs[WD.active].off[a];
	w0[AX_Z] += SET.safe_z;
	CHECK(act(C_START, NULL, SRC_PANEL));
	fx_until_idle(300000);
	CHECK_NEAR(C.mo.pos[AX_X], w0[AX_X], 1e-6); CHECK_NEAR(C.mo.pos[AX_Y], w0[AX_Y], 1e-6); CHECK_NEAR(C.mo.pos[AX_Z], w0[AX_Z], 1e-6);

	/* a multi-part job with a G91 program: every part starts where the first did, relative to
	 * its own zero (before: from where the previous part ended) */
	fx_reset();
	for (int i = 0; i < NWCS; i++) WD.wcs[i].job = false;
	memcpy(WD.wcs[1].off, WD.wcs[0].off, sizeof WD.wcs[1].off);
	WD.wcs[1].off[AX_X] += 30;
	WD.wcs[0].job = WD.wcs[1].job = true; WD.active = 0;
	load_text("g91job.nc", "G21 G91 F600\nG1 X5\nG1 Y5\nG1 X-5\nG1 Y-5\nG1 X2\nG90\nM30\n");
	{
		double p0[NAXES];
		memcpy(p0, C.mo.pos, sizeof p0);
		CHECK(act(C_START, NULL, SRC_PANEL));
		fx_until_idle(300000);
		/* part 2 (G55, 30 mm further in X) ended 2 mm right of where part 1 started, shifted by 30 */
		CHECK_NEAR(C.mo.pos[AX_X], p0[AX_X] + 30 + 2, 1e-6);
		CHECK_NEAR(C.mo.pos[AX_Y], p0[AX_Y], 1e-6);
		CHECK_NEAR(C.mo.pos[AX_Z], p0[AX_Z], 1e-6);
	}
	WD.wcs[0].job = WD.wcs[1].job = false;

	/* G90 programs keep working as before: absolute targets don't depend on the start */
	double e90 = stop_and_resume("G21 G90 G94 F300\nG1 X10\nG1 X0\nG1 X10\nG1 X0\nG1 X10\nG1 X0\nM30\n", 2500);
	CHECK(e90 < 1e-6 || fabs(C.mo.pos[AX_X] - WD.wcs[WD.active].off[AX_X]) < 1e-6);
}
