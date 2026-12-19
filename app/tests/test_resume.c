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

void test_resume(void)
{
	test_first_rapid_after_spindle();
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
