/* Custom moves: the steps -> G-code, repeats that keep pointing at their step, tool
 * compensation, save/load, a run on the simulated machine, and the screen's keys. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <sys/stat.h>
#include "t.h"
#include "core/machine.h"
#include "core/cmoves.h"
#include "ui/ui.h"
#include "sim/fpga_sim.h"

static char buf[200000];

/* the end point (work = machine here, offsets 0) of the program, and its lowest Z */
static int run_gc(const char *src, int n, double end[NAXES], double *zmin, double *maxslope)
{
	gc_t *g = calloc(1, sizeof *g);
	double p0[NAXES] = { 0, 0, 0, 0 };
	gc_begin(g, src, (size_t)n, p0);
	gc_op_t op; int r;
	double prev[NAXES] = { 0, 0, 0, 0 };
	*zmin = 1e9; if (maxslope) *maxslope = 0;
	bool first = true;
	while ((r = gc_next(g, &op)) == 1) {
		if (op.kind != OP_LINE) continue;
		if (!first && maxslope && !op.rapid) {
			double dxy = hypot(op.end[0] - prev[0], op.end[1] - prev[1]), dz = prev[2] - op.end[2];
			if (dz > 1e-9 && dxy > 1e-9) *maxslope = fmax(*maxslope, dz / dxy);
		}
		first = false;
		memcpy(prev, op.end, sizeof prev);
		*zmin = fmin(*zmin, op.end[2]);
	}
	memcpy(end, prev, sizeof prev);
	if (r < 0) printf("  gcode error line %d: %s\n", g->err_line + 1, g->err);
	free(g);
	return r;
}

static fb_t fb;
static void snap(const char *name)
{
	if (!fb.px) { fb.w = SCR_W; fb.h = SCR_H; fb.px = calloc((size_t)SCR_W * SCR_H, 2); }
	ui_render(&fb);
	mkdir("snapshots", 0755);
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

void test_cmoves(void)
{
	SUITE("custom moves: steps -> G-code, repeats, comp, run");
	fx_reset();
	memset(WD.wcs[0].off, 0, sizeof WD.wcs[0].off); WD.active = 0;
	SET.safe_z = 5;
	static cm_prog_t P;
	char err[160]; double e[NAXES], zmin, slope;
	int n;

	/* line, angled (angle + length, relative end, absolute end), arc right and left */
	cm_init(&P);
	P.s[0].x = 0; P.s[0].y = 0; P.s[0].z = -1; P.s[0].feed = 600;
	cm_step_t s = cm_new(&P, CM_LINE); s.dir = CM_XP; s.len = 50; cm_insert(&P, 1, &s);
	s = cm_new(&P, CM_ANGLE); s.mode = CM_BY_ANGLE; s.ang = 90; s.len = 10; cm_insert(&P, 2, &s);           /* (50, 10) */
	s = cm_new(&P, CM_ANGLE); s.mode = CM_TO_REL; s.x = -5; s.y = 5; s.rapid = true; cm_insert(&P, 3, &s);  /* (45, 15) rapid */
	s = cm_new(&P, CM_ARC); s.dir = CM_XP; s.turn = -1; s.r = 10; s.sweep = 90; cm_insert(&P, 4, &s);     /* CW: (55, 5) */
	s = cm_new(&P, CM_ARC); s.dir = CM_YM; s.turn = 1; s.r = 5; s.sweep = 180; s.z = -1; cm_insert(&P, 5, &s);   /* CCW half circle to (65, 5), Z -2 */
	s = cm_new(&P, CM_ANGLE); s.mode = CM_TO_ABS; s.x = 0; s.y = 0; cm_insert(&P, 6, &s);                 /* back to (0, 0) */
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0);
	CHECK(strstr(buf, "G1 X50.0000 Y0.0000") && strstr(buf, "G1 X50.0000 Y10.0000") && strstr(buf, "G0 X45.0000 Y15.0000"));
	CHECK(strstr(buf, "G2 X55.0000 Y5.0000 Z-1.0000 I0.0000 J-10.0000") != NULL);
	CHECK(strstr(buf, "G3 X65.0000 Y5.0000 Z-2.0000 I5.0000 J0.0000") != NULL);
	CHECK(run_gc(buf, n, e, &zmin, NULL) == 0);
	CHECK_NEAR(e[0], 0, 1e-6); CHECK_NEAR(e[1], 0, 1e-6); CHECK_NEAR(e[2], 5, 1e-6);   /* ends up at safe Z */
	{ char d[96]; cm_describe(&P, 5, d, sizeof d); CHECK(strstr(d, "Arc Y- left R5.000 180") != NULL); }

	/* ramp in: never steeper than its angle, back where it began, at the depth */
	cm_init(&P);
	P.s[0].x = 10; P.s[0].y = 10; P.s[0].z = 0;
	s = cm_new(&P, CM_RAMP); s.dir = CM_XP; s.depth = 3; s.width = 8; s.ramp = 3; cm_insert(&P, 1, &s);
	s = cm_new(&P, CM_LINE); s.dir = CM_YP; s.len = 20; cm_insert(&P, 2, &s);
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0 && run_gc(buf, n, e, &zmin, &slope) == 0);
	printf("  ramp 3 mm, 8 mm wide, max 3 deg: steepest %.3f deg\n", atan(slope) * 180 / M_PI);
	CHECK(slope <= tan(3 * M_PI / 180) + 1e-9 && slope > tan(2.5 * M_PI / 180));
	CHECK_NEAR(zmin, -3, 1e-9);
	CHECK(strstr(buf, "G1 X10.0000 Y30.0000 Z-3.0000") != NULL);   /* the line after it starts at (10,10) at -3 */

	/* repeat: a closed square, 3 more times, 1 mm deeper each: straight down at the corner */
	cm_init(&P);
	P.s[0].z = -1;
	int dirs[4] = { CM_XP, CM_YP, CM_XM, CM_YM };
	for (int i = 0; i < 4; i++) { s = cm_new(&P, CM_LINE); s.dir = (int8_t)dirs[i]; s.len = 20; cm_insert(&P, P.n, &s); }
	s = cm_new(&P, CM_REPEAT); s.target = P.s[1].id; s.count = 3; s.zstep = -1; cm_insert(&P, P.n, &s);
	int lo[CM_MAX];
	n = cm_gcode(&P, buf, sizeof buf, lo, err, sizeof err);
	CHECK(n > 0 && run_gc(buf, n, e, &zmin, NULL) == 0);
	CHECK_NEAR(zmin, -4, 1e-9);
	{ int lifts = 0; for (const char *q = buf; (q = strstr(q, "G0 Z5.0000")); q++) lifts++;
	  CHECK(strstr(buf, "G1 Z-2.0000\n") && strstr(buf, "G1 Z-4.0000\n") && lifts == 2); }   /* no lift: only at the start and the end */
	CHECK(lo[5] > lo[4] && lo[1] > 0);
	/* steps inserted before the repeated range: the repeat still points at the same step */
	s = cm_new(&P, CM_LINE); s.dir = CM_YM; s.len = 5; cm_insert(&P, 1, &s);   /* a lead-in, now step 1 */
	CHECK(cm_index(&P, P.s[6].target) == 2);
	{ char d[96]; cm_describe(&P, 6, d, sizeof d); CHECK(strstr(d, "Repeat 2-5") != NULL); }
	/* the repeated step removed: its repeat goes too */
	cm_remove(&P, 2);
	CHECK(P.n == 5 && P.s[P.n - 1].kind == CM_LINE);

	/* an open range (facing passes): up to safe Z, back, down - a step lower each time */
	cm_init(&P);
	P.s[0].x = 0; P.s[0].y = 0; P.s[0].z = -0.5;
	s = cm_new(&P, CM_LINE); s.dir = CM_XP; s.len = 40; cm_insert(&P, 1, &s);
	s = cm_new(&P, CM_REPEAT); s.target = P.s[1].id; s.count = 2; s.zstep = -0.5; cm_insert(&P, 2, &s);
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0 && run_gc(buf, n, e, &zmin, NULL) == 0);
	CHECK(strstr(buf, "G0 Z5.0000\nG0 X0.0000 Y0.0000\nG0 Z0.0000\nG1 Z-1.0000\n") != NULL);
	CHECK_NEAR(zmin, -1.5, 1e-9);
	/* a repeat of a step after it, or of nothing: refused with the step named */
	P.s[2].target = P.s[2].id;
	CHECK(cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err) < 0 && strstr(err, "Step 2"));

	/* tool compensation (owner, local-78): the path itself is offset by the tool radius, no
	 * G41/G42. Closed: the whole contour, corners meeting; open: shifted sideways, start too */
	SET.gc_cutcomp = 0;
	WD.tool[1].dia = 6;                                     /* R 3 */
	cm_init(&P);
	P.s[0].x = 0; P.s[0].y = 0; P.s[0].z = -1; P.s[0].tool = 2; P.comp = 2;   /* right of a CCW square = outside */
	for (int i = 0; i < 4; i++) { s = cm_new(&P, CM_LINE); s.dir = (int8_t)dirs[i]; s.len = 20; cm_insert(&P, P.n, &s); }
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0 && !strstr(buf, "G41") && !strstr(buf, "G42"));
	CHECK(strstr(buf, "G0 X-3.0000 Y-3.0000\n") && strstr(buf, "G1 X23.0000 Y-3.0000") && strstr(buf, "G1 X23.0000 Y23.0000")
		&& strstr(buf, "G1 X-3.0000 Y23.0000") && strstr(buf, "G1 X-3.0000 Y-3.0000"));
	CHECK(!strstr(buf, "X0.0000 Y0.0000"));                 /* 0,0 itself is never reached */
	{
		program_t pg; memset(&pg, 0, sizeof pg);
		int r = program_load_text(&pg, "cm.nc", buf, (size_t)n);
		if (r) printf("  comp load: %s\n", pg.err);
		CHECK(r == 0);
		program_free(&pg);
	}
	P.comp = 1;                                             /* left = inside */
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0 && strstr(buf, "G0 X3.0000 Y3.0000\n") && strstr(buf, "G1 X17.0000 Y3.0000") && strstr(buf, "G1 X3.0000 Y3.0000"));
	/* passes down (closed repeat): each pass the same offset square, down at its corner */
	s = cm_new(&P, CM_REPEAT); s.target = P.s[1].id; s.count = 2; s.zstep = -1; cm_insert(&P, P.n, &s);
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0 && strstr(buf, "G1 X3.0000 Y3.0000 Z-1.0000\nG1 Z-2.0000\nG1 X17.0000 Y3.0000 Z-2.0000") != NULL);
	CHECK(run_gc(buf, n, e, &zmin, NULL) == 0 && fabs(zmin + 3) < 1e-9);
	/* open: the owner's case, a line Y0 -> Y100, comp left, tool 10 mm: X-5 all the way */
	WD.tool[1].dia = 10;
	cm_init(&P);
	P.s[0].z = -1; P.s[0].tool = 2; P.comp = 1;
	s = cm_new(&P, CM_LINE); s.dir = CM_YP; s.len = 100; cm_insert(&P, 1, &s);
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0 && strstr(buf, "G0 X-5.0000 Y0.0000\n") && strstr(buf, "G1 X-5.0000 Y100.0000 Z-1.0000"));
	/* an arc in the contour: a slot end (line, half circle, line back): offset radius 5 + 3 */
	WD.tool[1].dia = 6;
	cm_init(&P);
	P.s[0].z = -1; P.s[0].tool = 2; P.comp = 2;
	s = cm_new(&P, CM_LINE); s.dir = CM_XP; s.len = 20; cm_insert(&P, 1, &s);
	s = cm_new(&P, CM_ARC); s.dir = CM_XP; s.turn = 1; s.r = 5; s.sweep = 180; cm_insert(&P, 2, &s);
	s = cm_new(&P, CM_LINE); s.dir = CM_XM; s.len = 20; cm_insert(&P, 3, &s);
	s = cm_new(&P, CM_ARC); s.dir = CM_XM; s.turn = 1; s.r = 5; s.sweep = 180; cm_insert(&P, 4, &s);
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0 && strstr(buf, "G1 X20.0000 Y-3.0000") && strstr(buf, "G3 X20.0000 Y13.0000 Z-1.0000 I0.0000 J8.0000"));
	CHECK(run_gc(buf, n, e, &zmin, NULL) == 0);
	P.comp = 1;                                             /* inside: R 5 - 3 = 2 */
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0 && strstr(buf, "G3 X20.0000 Y7.0000 Z-1.0000 I0.0000 J2.0000") && run_gc(buf, n, e, &zmin, NULL) == 0);
	WD.tool[1].dia = 12;                                    /* R 6 > the arc's 5 on the inside */
	CHECK(cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err) < 0 && strstr(err, "Step 2") && strstr(err, "tool radius"));
	/* a spike too sharp to mitre (10 degrees): rounded around its tip */
	WD.tool[1].dia = 6;
	cm_init(&P);
	P.s[0].z = -1; P.s[0].tool = 2; P.comp = 2;
	s = cm_new(&P, CM_LINE); s.dir = CM_XP; s.len = 30; cm_insert(&P, 1, &s);
	s = cm_new(&P, CM_ANGLE); s.mode = CM_BY_ANGLE; s.ang = 170; s.len = 30; cm_insert(&P, 2, &s);   /* back at 10 degrees: a left turn, right side = outside */
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0 && strstr(buf, "G3 ") && run_gc(buf, n, e, &zmin, NULL) == 0);
	/* the same spike on the inside: no room for the tool */
	P.comp = 1;
	CHECK(cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err) < 0 && strstr(err, "tool radius"));
	/* comp needs a tool with a diameter */
	WD.tool[1].dia = 0;
	CHECK(cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err) < 0 && strstr(err, "diameter"));
	WD.tool[1].dia = 6;
	/* an arc first is fine now (nothing to lead in) */
	cm_init(&P);
	P.s[0].z = -1; P.s[0].tool = 2; P.comp = 2;
	s = cm_new(&P, CM_ARC); cm_insert(&P, 1, &s);
	CHECK(cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err) > 0);
	P.comp = 0;
	CHECK(cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err) > 0);

	/* kept between runs */
	cm_save(&P, "t_moves.txt");
	static cm_prog_t Q;
	CHECK(cm_load(&Q, "t_moves.txt") == 0 && Q.n == P.n && Q.s[1].kind == CM_ARC && Q.s[0].tool == 2 && Q.next_id == P.next_id);
	remove("t_moves.txt");

	/* a run on the machine: armed like a macro, Start runs it, the loaded program comes back */
	WD.wcs[0].off[AX_Z] = -30;                  /* the test machine has its Z switch at machine 0: safe Z must stay below */
	{
		arg_t a = { .path = "keep.nc", .text = "G21 G90\nG0 X1\nM30\n", .len = 19 };
		act(C_LOAD, &a, SRC_PANEL);
	}
	cm_init(&P);
	P.s[0].x = 20; P.s[0].y = 20; P.s[0].z = -1; P.s[0].feed = 1200;
	s = cm_new(&P, CM_RAMP); s.dir = CM_YP; s.depth = 0.5; s.width = 10; s.ramp = 5; cm_insert(&P, 1, &s);
	s = cm_new(&P, CM_LINE); s.dir = CM_XP; s.len = 30; cm_insert(&P, 2, &s);
	s = cm_new(&P, CM_ARC); s.dir = CM_XP; s.turn = 1; s.r = 5; s.sweep = 180; cm_insert(&P, 3, &s);
	s = cm_new(&P, CM_LINE); s.dir = CM_XM; s.len = 30; cm_insert(&P, 4, &s);
	s = cm_new(&P, CM_REPEAT); s.target = P.s[2].id; s.count = 1; s.zstep = -0.5; cm_insert(&P, 5, &s);
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0);
	{
		arg_t a = { .path = "Custom moves", .text = buf, .len = (size_t)n };
		CHECK(act(C_MACRO, &a, SRC_PANEL) && C.macro_on);
		if (!C.macro_on) printf("  arm: %s\n", C.msg);
		if (!act(C_START, NULL, SRC_PANEL)) { CHECK(0); printf("  start: %s\n", C.msg); }
		fx_until_idle(600000);
		if (fabs(C.mo.pos[AX_X] - 20) > 1e-6) printf("  after the run: %s\n", C.msg);
	}
	CHECK(!C.macro_on && !strcmp(C.prog.name, "keep.nc"));
	CHECK_NEAR(C.mo.pos[AX_X], 20, 1e-6); CHECK_NEAR(C.mo.pos[AX_Y], 30, 1e-6); CHECK_NEAR(C.mo.pos[AX_Z], -25, 1e-6);
	CHECK(SIM.crashes == 0);

	/* the screen: Page R, Mode opens it; Select adds a line (arrow = direction), F1 accepts */
	{
		char p[300];
		snprintf(p, sizeof p, "%s.moves", C.wd_path); remove(p);
		ui_init();
		ui_key(K_F7); ui_key(K_MODE);
		CHECK(U.screen == SCR_CUSTOM);
		ui_key(K_SEL);                                   /* Line: waits for the direction */
		ui_key(K_YP);                                    /* Y+ */
		ui_key(K_YM); ui_key(K_ENTER);                   /* the Length row: the editor */
		CHECK(U.ed.on);
		U.ed.on = false; U.ed.ok(25, U.ed.ctx);          /* (as if typed 25) */
		ui_key(K_F1);
		ui_key(K_SHIFT);                                 /* Arc left: direction X+, turn Y+ (left) */
		ui_key(K_XP); ui_key(K_YP);
		ui_key(K_F1);
		ui_key(K_MODE);                                  /* Repeat (from step 1) */
		ui_key(K_F1);
		ui_key(K_CANCEL);                                /* Ramp in */
		ui_key(K_XM);
		snap("40_custom_moves_dialog");
		ui_key(K_F1);
		CHECK(U.screen == SCR_CUSTOM);
		ui_key(K_YP);                                    /* the repeat */
		snap("41_custom_moves");
		ui_key(K_F1);                                    /* armed: to the Run page */
		CHECK(U.screen == SCR_RUN && C.macro_on && !strcmp(C.macro_name, "Custom moves"));
		act(C_STOP, NULL, SRC_PANEL);
		CHECK(!C.macro_on);
		cm_prog_t *R = &Q;
		CHECK(cm_load(R, p) == 0 && R->n == 5 && R->s[1].kind == CM_LINE && R->s[1].dir == CM_YP && fabs(R->s[1].len - 25) < 1e-9
			&& R->s[2].kind == CM_ARC && R->s[2].turn == 1 && R->s[3].kind == CM_REPEAT && R->s[3].target == R->s[1].id && R->s[4].kind == CM_RAMP && R->s[4].dir == CM_XM);
		U.screen = SCR_RUN;
	}
	free(fb.px); fb.px = NULL;
}
