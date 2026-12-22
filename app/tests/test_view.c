/* The toolpath picture of a large program is built in slices, off screen (ui_view.c): a frame
 * draws at most ui_view_slice path vertices, the old picture stays meanwhile, and the result
 * is, pixel for pixel, what one draw of the whole path gives. */
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "t.h"
#include "ui/ui.h"
#include "sim/fpga_sim.h"

static fb_t fb;
static uint16_t *ref, *got;
#define FB_BYTES ((size_t)SCR_W * SCR_H * 2)

static double wall_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

/* frames until the picture is complete */
static int settle(void)
{
	int n = 0;
	do { ui_render(&fb); n++; } while (ui_view_building() && n < 2000);
	return n;
}

static int differ(const uint16_t *a, const uint16_t *b)
{
	int n = 0;
	for (int i = 0; i < SCR_W * SCR_H; i++) n += a[i] != b[i];
	return n;
}

/* the state as it is, drawn in slices from nothing and drawn in one go: the same frame?
 * Returns the frames the sliced build took */
static int both(const char *what)
{
	int s = ui_view_slice;
	ui_view_invalidate();
	int n = settle();
	memcpy(got, fb.px, FB_BYTES);
	ui_view_slice = 1 << 30;
	ui_view_invalidate();
	ui_render(&fb);
	CHECK(!ui_view_building());
	ui_view_slice = s;
	int d = differ(got, fb.px);
	if (d) printf("  %s: %d pixels differ from the one-shot draw\n", what, d);
	CHECK(d == 0);
	return n;
}

void test_view(void)
{
	ui_view_still = 1;                                   /* the slices as while moving; the idle factor has its own check */
	SUITE("toolpath view: built in slices");
	fx_reset();
	SET.spindle_delay = 0;
	ui_init();
	fb.w = SCR_W; fb.h = SCR_H; fb.px = calloc(SCR_W * SCR_H, 2);
	ref = malloc(FB_BYTES); got = malloc(FB_BYTES);
	/* a large program: a raster with a Z wave, two tool sections */
	enum { NL = 30000 };
	static char big[NL * 40 + 400];
	int o = snprintf(big, sizeof big, "G21 G90 G54\nT1 M6\nG0 Z5\nG0 X0 Y0\nG1 Z-1 F3000\n");
	for (int i = 0; i < NL; i++) {
		if (i == NL / 2) o += snprintf(big + o, sizeof big - o, "G0 Z5\nT2 M6\nG1 Z-1 F3000\n");
		int row = i / 100, col = i % 100;
		o += snprintf(big + o, sizeof big - o, "G1 X%d Y%.1f Z%.2f\n", row & 1 ? 99 - col : col, row * 0.3, -1 - (col % 10) * 0.1);
	}
	snprintf(big + o, sizeof big - o, "G0 Z5\nM30\n");
	arg_t ld = { .path = "big.nc", .text = big, .len = strlen(big) };
	U.screen = SCR_RUN; U.pane[SCR_RUN] = 0; U.view.iso = true; U.view.saver = false;
	ui_render(&fb);
	act(C_LOAD, &ld, SRC_PANEL);
	CHECK(C.load_ok && C.prog.npv > NL);
	int npv = C.prog.npv, need = (npv + ui_view_slice - 1) / ui_view_slice;
	CHECK(need >= 5);

	/* the first draw after a load: several frames, each asking for the next; the panel shows
	 * the picture as far as it is (no old one of this program) */
	{
		int b0 = ui_view_builds, s0 = ui_view_slices;
		ui_render(&fb);
		CHECK(ui_view_building() && U.dirty && ui_view_builds == b0 + 1 && ui_view_slices == s0 + 1);
		memcpy(got, fb.px, FB_BYTES);
		ui_render(&fb);
		CHECK(ui_view_building() && differ(got, fb.px) > 0);           /* it grows on the screen */
		int n = 2 + settle();
		CHECK(!ui_view_building() && n >= need && ui_view_builds == b0 + 1);
		ui_render(&fb);
		CHECK(!U.dirty);                                               /* complete: no more frames asked for */
		int s1 = ui_view_slices;
		ui_render(&fb); ui_render(&fb);
		CHECK(ui_view_slices == s1 && ui_view_builds == b0 + 1);       /* and nothing is drawn again */
	}

	/* nothing moves: a frame draws 8 x as much, so a big program is back much sooner */
	{
		ui_view_still = 8;
		ui_view_invalidate();
		int n = settle();
		printf("  idle: %d vertices in %d frames (%d while moving)\n", npv, n, need);
		CHECK(n <= (need + 7) / 8 + 1 && n >= 1);
		ui_view_still = 1;
	}
	/* the time to the next stop for another tool */
	{
		extern void est_compute(program_t *p);
		extern double est_to_tool(int *tool);
		extern double est_now(bool *left);
		est_compute(&C.prog);
		int lt = WD.loaded_tool, tool = 0; bool left;
		WD.loaded_tool = 1;                                            /* T1 is in: its M6 is no stop, T2's is */
		double t = est_to_tool(&tool), all = est_now(&left);
		printf("  next tool change: T%d in %.1f s of %.1f s\n", tool, t, all);
		CHECK(tool == 2 && t > all * 0.3 && t < all * 0.7);
		WD.loaded_tool = 2;                                            /* T2 is in: the first stop is for T1, at once */
		t = est_to_tool(&tool);
		CHECK(tool == 1 && t >= 0 && t < 5);
		WD.loaded_tool = lt;
	}

	/* time on this PC, for scaling to the unit: a frame with one slice, and the whole path in one go */
	{
		double worst = 0, sum = 0;
		int n = 0;
		ui_view_invalidate();
		do { double t = wall_ms(); ui_render(&fb); t = wall_ms() - t; sum += t; if (t > worst) worst = t; n++; } while (ui_view_building() && n < 2000);
		double idle = wall_ms();
		for (int i = 0; i < 20; i++) ui_render(&fb);
		idle = (wall_ms() - idle) / 20;
		int s = ui_view_slice;
		ui_view_slice = 1 << 30;
		ui_view_invalidate();
		double one = wall_ms();
		ui_render(&fb);
		one = wall_ms() - one;
		ui_view_slice = s;
		printf("  toolpath of %d vertices in slices of %d: %d frames, a frame %.2f ms on average, %.2f ms at most (a frame from the cache: %.2f ms); in one go: %.2f ms\n",
			npv, ui_view_slice, n, sum / n, worst, idle, one);
		CHECK(n >= need);
	}

	/* idle, nothing picked */
	int n_idle = both("idle");
	CHECK(n_idle >= need);
	/* the old picture stays until the new one is complete: zoom in, and the first frame still
	 * shows the old path (only the tool marker and the texts on top are the new ones) */
	{
		settle();
		memcpy(ref, fb.px, FB_BYTES);
		double z0 = U.view.zoom;
		U.view.zoom = z0 * 2;
		ui_render(&fb);
		CHECK(ui_view_building());
		int d1 = differ(ref, fb.px);
		settle();
		int d2 = differ(ref, fb.px);
		CHECK(d1 < 3000 && d2 > 10 * d1 && d2 > 20000);
		U.view.zoom = z0;
		settle();
	}

	/* a line picked in the Program pane (orange below it) */
	ui_key(K_TAB);
	CHECK(ui_pane() == 1);
	U.prog_line = NL / 3;
	CHECK(ui_pick_line() == NL / 3);
	CHECK(both("picked line") >= need);

	/* cursor down during a build: the build goes on (the lines further down are painted on
	 * after the swap, as on a complete picture) - the same frame as with a one-shot draw */
	{
		int s = ui_view_slice;
		ui_view_slice = 1 << 30;
		ui_view_invalidate(); ui_render(&fb);
		for (int i = 0; i < 3; i++) ui_key(K_YM);
		CHECK(U.prog_line == NL / 3 + 3);
		ui_render(&fb);
		memcpy(ref, fb.px, FB_BYTES);
		ui_view_slice = s;
		U.prog_line = NL / 3;
		ui_view_invalidate(); ui_render(&fb); ui_render(&fb);
		CHECK(ui_view_building());
		int b0 = ui_view_builds;
		for (int i = 0; i < 3; i++) { ui_key(K_YM); ui_render(&fb); }
		CHECK(U.prog_line == NL / 3 + 3 && ui_view_building() && ui_view_builds == b0);   /* the keys work, no restart */
		settle();
		CHECK(differ(ref, fb.px) == 0);
	}
	/* cursor up during a build: it starts again (less orange), and ends as a one-shot draw */
	{
		ui_view_invalidate(); ui_render(&fb); ui_render(&fb);
		int b0 = ui_view_builds;
		ui_key(K_YP); ui_render(&fb);
		CHECK(U.prog_line == NL / 3 + 2 && ui_view_building() && ui_view_builds == b0 + 1);
		ui_key(K_YP); ui_render(&fb);
		CHECK(U.prog_line == NL / 3 + 1 && ui_view_builds == b0 + 2);
		settle();
		memcpy(got, fb.px, FB_BYTES);
		int s = ui_view_slice;
		ui_view_slice = 1 << 30; ui_view_invalidate(); ui_render(&fb); ui_view_slice = s;
		CHECK(differ(got, fb.px) == 0);
		/* on a complete picture: up shows the old one (too much orange) while the new one is built */
		memcpy(ref, fb.px, FB_BYTES);
		b0 = ui_view_builds;
		U.prog_line -= 2000;
		ui_render(&fb);
		CHECK(ui_view_building() && ui_view_builds == b0 + 1);
		int d1 = differ(ref, fb.px);
		settle();
		CHECK(d1 < 3000 && differ(ref, fb.px) > d1);
		U.prog_line += 2000;
		settle();
	}
	/* Tab during a build: the pane changes at once; the picture ends right */
	{
		ui_view_invalidate(); ui_render(&fb); ui_render(&fb);
		CHECK(ui_view_building());
		ui_key(K_TAB);
		CHECK(ui_pane() != 1);
		ui_render(&fb);
		while (ui_pane() != 0) ui_key(K_TAB);
		settle();
		memcpy(got, fb.px, FB_BYTES);
		int s = ui_view_slice;
		ui_view_slice = 1 << 30; ui_view_invalidate(); ui_render(&fb); ui_view_slice = s;
		CHECK(differ(got, fb.px) == 0);
		/* and with the picked line set as the start line, a Tab draws nothing again (the pane
		 * border is not part of the picture) */
		ui_key(K_TAB); CHECK(ui_pane() == 1);
		ui_key(K_ENTER);
		CHECK(C.resume_line == U.prog_line);
		settle();
		int b0 = ui_view_builds;
		ui_key(K_TAB); ui_render(&fb);
		while (ui_pane() != 0) { ui_key(K_TAB); ui_render(&fb); }
		CHECK(ui_view_builds == b0 && !ui_view_building());
		ui_key(K_TAB); ui_render(&fb);
		CHECK(ui_pane() == 1 && ui_view_builds == b0);
		ui_key(K_CANCEL);                                              /* the start line off again */
		CHECK(C.resume_line < 0);
		ui_key(K_TAB);
		while (ui_pane() != 0) ui_key(K_TAB);
		settle();
	}

	/* a job of two parts: twice the path, each part in its own colours */
	{
		double off0 = WD.wcs[1].off[0];
		bool j0 = WD.wcs[0].job, j1 = WD.wcs[1].job;
		WD.wcs[0].job = WD.wcs[1].job = true;
		WD.wcs[1].off[0] = WD.wcs[0].off[0] + 120;
		int n = both("job of two parts");
		CHECK(n >= 2 * need - 1);
		WD.wcs[0].job = j0; WD.wcs[1].job = j1; WD.wcs[1].off[0] = off0;
		settle();
	}

	/* the small preview on the Files page: the same path */
	{
		ui_goto(SCR_FILES);
		int s0 = ui_view_slices;
		int n = both("files preview");
		if (ui_view_slices > s0) CHECK(n >= need);
		else printf("  (the Files page draws no preview here)\n");
		ui_goto(SCR_RUN);
		U.pane[SCR_RUN] = 0;
		settle();
	}

	/* running: the lines done are teal. A build that begins during the run goes on while the
	 * machine cuts on (no restart per line), then the picture is as a one-shot draw on Hold */
	{
		int armed0 = C.armed;
		C.armed = ARM_RUN;
		ui_key(K_F1);
		for (int i = 0; i < 3000 && C.m != M_RUN; i++) fx_run(10);
		if (C.m == M_TOOL) { act(C_START, NULL, SRC_PANEL); fx_run(200); }
		for (int i = 0; i < 20000 && (C.m == M_RUN || C.m == M_TOOL) && ctl_cur_line() < 600; i++) {
			if (C.m == M_TOOL) act(C_START, NULL, SRC_PANEL);
			fx_run(10);
		}
		CHECK(C.m == M_RUN && ctl_cur_line() >= 600);
		settle();
		ui_view_invalidate();
		int b0 = ui_view_builds, l0 = ctl_cur_line(), n = 0;
		do { ui_render(&fb); fx_run(60); n++; } while (ui_view_building() && n < 2000);
		CHECK(n >= need && ui_view_builds == b0 + 1 && ctl_cur_line() > l0 && C.m == M_RUN);
		if (ui_view_builds != b0 + 1 || ctl_cur_line() <= l0) printf("  running build: %d frames, %d builds, line %d -> %d, state %d\n", n, ui_view_builds - b0, l0, ctl_cur_line(), (int)C.m);
		act(C_PAUSE, NULL, SRC_PANEL);
		for (int i = 0; i < 1000 && C.m != M_HOLD; i++) fx_run(10);
		fx_run(500);
		CHECK(C.m == M_HOLD);
		int l1 = ctl_cur_line();
		CHECK(both("on Hold, lines done") >= need);
		CHECK(ctl_cur_line() == l1);
		/* the keys and the DRO during a build on Hold: Tab works at once */
		ui_view_invalidate(); ui_render(&fb);
		CHECK(ui_view_building());
		ui_key(K_TAB); CHECK(ui_pane() == 1);
		ui_key(K_TAB);
		while (ui_pane() != 0) ui_key(K_TAB);
		settle();
		act(C_STOP, NULL, SRC_PANEL);
		fx_until_idle(5000);
		/* stopped: the done lines stay teal (C.work_done) */
		CHECK(C.m == M_IDLE);
		both("stopped, lines done");
		C.armed = armed0;
	}
	ui_view_invalidate();
	free(fb.px); free(ref); free(got);
	fb.px = NULL;
}
