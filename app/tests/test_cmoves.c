/* Custom moves: the steps -> G-code, repeats that keep pointing at their step, tool
 * compensation, drill, tool change, save/load, a run on the simulated machine, and the screen's keys. */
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

static int count(const char *h, const char *n)
{
	int k = 0;
	for (const char *q = h; (q = strstr(q, n)); q++) k++;
	return k;
}

/* the three fixed steps: start X Y, safe Z 5, tool, first cut Z, ramp */
static void base(cm_prog_t *P, double x, double y, int tool, double z1, double ramp)
{
	cm_init(P);
	P->s[0].x = x; P->s[0].y = y; P->s[0].z = 5; P->s[0].feed = 600;
	P->s[1].tool = tool;
	P->s[2].z = z1; P->s[2].ramp = ramp;
}

static void add(cm_prog_t *P, cm_step_t s) { cm_insert(P, P->n, &s); }

/* the device tests' lists and the G-code they must give (build/<name>.moves, .nc) */
static void keep(const char *name, const cm_prog_t *P)
{
	static char g[200000];
	char p[96], err[160];
	snprintf(p, sizeof p, "%s.moves", name);
	cm_save(P, p);
	int n = cm_gcode(P, g, sizeof g, NULL, err, sizeof err);
	snprintf(p, sizeof p, "%s.nc", name);
	FILE *f = fopen(p, "w");
	if (f) { if (n > 0) fwrite(g, 1, (size_t)n, f); fclose(f); }
}

static cm_step_t line(cm_prog_t *P, int dir, double len) { cm_step_t s = cm_new(P, CM_LINE); s.dir = (int8_t)dir; s.len = len; return s; }

static cm_step_t rep(cm_prog_t *P, int from, double dz, double fin, double ramp)
{
	cm_step_t s = cm_new(P, CM_REPEAT);
	s.target = P->s[from].id; s.zstep = dz; s.final = fin; s.ramp = ramp;
	return s;
}

void test_cmoves(void)
{
	SUITE("custom moves: steps -> G-code, repeats, drill, tool change, comp, run");
	fx_reset();
	memset(WD.wcs[0].off, 0, sizeof WD.wcs[0].off); WD.active = 0;
	SET.safe_z = 5;
	static cm_prog_t P;
	char err[160]; double e[NAXES], zmin, slope;
	int n;
	cm_step_t s;
	int dirs[4] = { CM_XP, CM_YP, CM_XM, CM_YM };

	/* the fixed three: always there, can't be removed, nothing goes before them */
	cm_init(&P);
	CHECK(P.n == 3 && P.s[0].kind == CM_START && P.s[1].kind == CM_TOOL && P.s[2].kind == CM_DEPTH);
	CHECK(P.s[0].x == 0 && P.s[0].y == 0 && P.s[0].z == 5 && P.s[1].tool == 1 && P.s[2].z == -1);
	s = line(&P, CM_XP, 10);
	CHECK(!cm_insert(&P, 2, &s) && cm_insert(&P, 3, &s));
	cm_remove(&P, 1); cm_remove(&P, 2);
	CHECK(P.n == 4);
	s = cm_new(&P, CM_DEPTH); CHECK(!cm_insert(&P, 4, &s));

	/* line, angled (angle + length, relative end, absolute end), arc right and left; straight down */
	base(&P, 0, 0, 2, -1, 90);
	add(&P, line(&P, CM_XP, 50));
	s = cm_new(&P, CM_ANGLE); s.mode = CM_BY_ANGLE; s.ang = 90; s.len = 10; add(&P, s);          /* (50, 10) */
	s = cm_new(&P, CM_ANGLE); s.mode = CM_TO_REL; s.x = -5; s.y = 5; s.rapid = true; add(&P, s); /* (45, 15) rapid: up, across */
	s = cm_new(&P, CM_ARC); s.dir = CM_XP; s.turn = -1; s.r = 10; s.sweep = 90; add(&P, s);    /* CW: (55, 5) */
	s = cm_new(&P, CM_ARC); s.dir = CM_YM; s.turn = 1; s.r = 5; s.sweep = 180; add(&P, s);     /* CCW half circle to (65, 5) */
	s = cm_new(&P, CM_ANGLE); s.mode = CM_TO_ABS; s.x = 0; s.y = 0; add(&P, s);                /* back to (0, 0) */
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0);
	CHECK(strstr(buf, "G0 Z5.0000\nT2 M6\nG0 X0.0000 Y0.0000\nG0 Z0.5000\nG1 Z-1.0000\nG1 X50.0000 Y0.0000 Z-1.0000\n") != NULL);
	CHECK(strstr(buf, "G1 X50.0000 Y10.0000") && strstr(buf, "G0 Z5.0000\nG0 X45.0000 Y15.0000\nG0 Z0.5000\nG1 Z-1.0000\n"));
	CHECK(strstr(buf, "G2 X55.0000 Y5.0000 Z-1.0000 I0.0000 J-10.0000") != NULL);
	CHECK(strstr(buf, "G3 X65.0000 Y5.0000 Z-1.0000 I5.0000 J0.0000") != NULL);
	CHECK(run_gc(buf, n, e, &zmin, NULL) == 0);
	CHECK_NEAR(e[0], 0, 1e-6); CHECK_NEAR(e[1], 0, 1e-6); CHECK_NEAR(e[2], 5, 1e-6);   /* ends up at safe Z */
	{ char d[100]; cm_describe(&P, 7, d, sizeof d); CHECK(strstr(d, "Arc Y- left R5 180") != NULL);
	  cm_describe(&P, 2, d, sizeof d); CHECK(strstr(d, "First cut Z-1") && strstr(d, "straight down")); }
	/* steps are named 1-based */
	P.s[3].len = 0;
	CHECK(cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err) < 0 && strstr(err, "Step 4:"));
	P.s[3].len = 50;
	P.s[2].z = 6;                                            /* the first cut above the safe Z */
	CHECK(cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err) < 0 && strstr(err, "Step 3:"));
	P.s[2].z = -1; P.s[0].z = 0;
	CHECK(cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err) < 0 && strstr(err, "Step 1:") && strstr(err, "Z0"));

	/* the owner's square: 20 x 20, T1 6 mm, comp outside, first cut Z-1, repeat 1 mm to Z-4 at
	 * 5 deg: 4 passes down along the contour, one more round at Z-4, no lift in between */
	WD.tool[0].dia = 6;
	base(&P, 0, 0, 1, -1, 5); P.comp = 2;
	for (int i = 0; i < 4; i++) add(&P, line(&P, dirs[i], 20));
	add(&P, rep(&P, 3, 1, -4, 5));
	{ char d[100]; cm_describe(&P, 7, d, sizeof d); CHECK(!strcmp(d, "Steps 4-7: to Z-4 in 1 mm passes, ramp 5° along path")); printf("  %s\n", d); }
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	if (n < 0) printf("  %s\n", err);
	CHECK(n > 0 && run_gc(buf, n, e, &zmin, &slope) == 0);
	CHECK_NEAR(zmin, -4, 1e-9);
	printf("  square: steepest %.3f deg\n", atan(slope) * 180 / M_PI);
	CHECK(slope <= tan(5 * M_PI / 180) + 5e-5);
	CHECK(count(buf, "G0 Z5.0000") == 2 && !strstr(buf, "G1 Z-"));      /* no lift, no plunge: ramps only */
	CHECK(strstr(buf, "G0 X-3.0000 Y-3.0000\nG0 Z0.5000\n") != NULL);   /* down just above the stock, at the offset start */
	CHECK(!strstr(buf, "X0.0000 Y0.0000"));
	for (int k = 1; k <= 4; k++) {                           /* each pass reaches its Z on the contour */
		char z[40]; snprintf(z, sizeof z, "Y23.0000 Z-%d.0000", k);
		CHECK(strstr(buf, z) != NULL);
	}
	CHECK(count(buf, "G1 X-3.0000 Y-3.0000 Z-4.0000") == 2);   /* the last pass and the flat round end at the start */
	CHECK(count(buf, "G1 X23.0000 Y23.0000 Z-4.0000") == 2);
	/* the same at 90 deg: straight down at the corner, no extra round */
	keep("ho1_square", &P);
	P.s[2].ramp = 90; P.s[7].ramp = 90;
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0 && strstr(buf, "G1 X-3.0000 Y-3.0000 Z-1.0000\nG1 Z-2.0000\nG1 X23.0000 Y-3.0000 Z-2.0000") != NULL);
	CHECK(count(buf, "G1 X23.0000 Y23.0000 Z-4.0000") == 1);
	{ char d[100]; cm_describe(&P, 7, d, sizeof d); CHECK(!strcmp(d, "Steps 4-7: to Z-4 in 1 mm passes, straight down")); }
	/* the last pass lands exactly on the final Z, also when dZ doesn't divide it */
	P.s[7].final = -3.5;
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0 && strstr(buf, "G1 Z-3.5000\n") && run_gc(buf, n, e, &zmin, NULL) == 0 && fabs(zmin + 3.5) < 1e-9);
	P.s[7].final = -1;                                       /* not below the first pass */
	CHECK(cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err) < 0 && strstr(err, "Step 8") && strstr(err, "final Z"));
	/* a ramp longer than the shape goes round more than once */
	base(&P, 0, 0, 1, -1, 2); P.comp = 0;
	for (int i = 0; i < 4; i++) add(&P, line(&P, dirs[i], 5));
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0 && run_gc(buf, n, e, &zmin, &slope) == 0 && fabs(zmin + 1) < 1e-9 && slope <= tan(2 * M_PI / 180) + 5e-5);
	CHECK(count(buf, "G1 X5.0000 Y0.0000") >= 3);

	/* open: the owner's line Y0 -> Y100, repeat to Z-3: back and forth, no lift */
	base(&P, 0, 0, 1, -1, 5);
	add(&P, line(&P, CM_YP, 100));
	add(&P, rep(&P, 3, 1, -3, 5));
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0 && run_gc(buf, n, e, &zmin, &slope) == 0);
	CHECK_NEAR(zmin, -3, 1e-9);
	CHECK(slope <= tan(5 * M_PI / 180) + 5e-5);
	CHECK(count(buf, "G0 Z5.0000") == 2);
	CHECK(strstr(buf, "G1 X0.0000 Y0.0000 Z-2.0000\n") && strstr(buf, "G1 X0.0000 Y100.0000 Z-3.0000\n"));   /* back at -2, forward at -3 */
	CHECK_NEAR(e[1], 100, 1e-6);
	/* lift and return: always forward */
	keep("ho2_open_line", &P);
	P.s[4].lift = true;
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0 && run_gc(buf, n, e, &zmin, &slope) == 0 && fabs(zmin + 3) < 1e-9);
	CHECK(count(buf, "G0 Z5.0000") == 4 && count(buf, "G1 X0.0000 Y100.0000 Z-") == 3 && strstr(buf, "G0 Z-0.5000\n"));   /* down to just above the last pass */
	/* comp on an open path run backwards: still on the same side */
	WD.tool[0].dia = 10; P.comp = 1; P.s[4].lift = false;
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0 && strstr(buf, "G1 X-5.0000 Y0.0000 Z-2.0000\n") && strstr(buf, "G1 X-5.0000 Y100.0000 Z-3.0000\n") && !strstr(buf, "X5.0000"));
	P.comp = 0;

	/* drill: 3 pecks of 2 mm to Z-6, at X10 Y10; not stepped down by a repeat */
	base(&P, 0, 0, 3, -1, 5);
	s = cm_new(&P, CM_DRILL); s.mode = 1; s.x = 10; s.y = 10; s.depth = -6; s.peck = 2; s.rz = 1; s.feed = 100; add(&P, s);
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0 && strstr(buf, "G0 X10.0000 Y10.0000\nG98 G83 X10.0000 Y10.0000 Z-6.0000 R1.0000 Q2.0000 F100\nG80\nF600\n") != NULL);
	CHECK(run_gc(buf, n, e, &zmin, NULL) == 0 && fabs(zmin + 6) < 1e-9 && fabs(e[2] - 5) < 1e-9);
	{ char d[100]; cm_describe(&P, 3, d, sizeof d); CHECK(!strcmp(d, "Drill at X10 Y10 to Z-6, peck 2")); }
	keep("ho3_drill", &P);
	P.s[3].peck = 0;
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0 && strstr(buf, "G98 G81 X10.0000 Y10.0000 Z-6.0000 R1.0000 F100\n"));
	add(&P, line(&P, CM_XP, 10));
	add(&P, rep(&P, 3, 1, -3, 5));                           /* a repeat over the drill: refused */
	CHECK(cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err) < 0 && strstr(err, "drill"));

	/* a tool change later on: drill with T3, then mill with T2, comp by T2's diameter */
	WD.tool[1].dia = 6; WD.tool[2].dia = 0;
	base(&P, 0, 0, 3, -1, 90); P.comp = 1;
	s = cm_new(&P, CM_DRILL); s.depth = -4; add(&P, s);
	s = cm_new(&P, CM_TOOL); s.tool = 2; add(&P, s);
	add(&P, line(&P, CM_YP, 30));
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	if (n < 0) printf("  %s\n", err);
	CHECK(n > 0 && strstr(buf, "T3 M6") && strstr(buf, "G83") == NULL && strstr(buf, "G81 X0.0000 Y0.0000 Z-4.0000"));
	CHECK(strstr(buf, "T2 M6\nG0 X-3.0000 Y0.0000\nG0 Z0.5000\nG1 Z-1.0000\nG1 X-3.0000 Y30.0000 Z-1.0000") != NULL);
	CHECK(strstr(buf, "T3 M6") < strstr(buf, "G81") && strstr(buf, "G81") < strstr(buf, "T2 M6"));
	CHECK(run_gc(buf, n, e, &zmin, NULL) == 0);
	keep("ho4_toolchange", &P);
	P.s[0].rpm = 9000;                                       /* the spindle stops for the change, starts after */
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0 && strstr(buf, "T3 M6\nS9000 M3\n") && strstr(buf, "M5\nT2 M6\nS9000 M3\n") && strstr(buf, "M5\nM30"));
	P.s[0].rpm = 0;
	P.s[4].tool = 3;                                         /* milling with a tool without a diameter */
	CHECK(cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err) < 0 && strstr(err, "Step 6") && strstr(err, "T3 has no diameter"));
	P.comp = 0;
	CHECK(cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err) > 0);

	/* tool compensation (owner, local-78): the path itself is offset by the tool radius, no
	 * G41/G42. Closed: the whole contour, corners meeting; open: shifted sideways, start too */
	SET.gc_cutcomp = 0;
	WD.tool[1].dia = 6;                                     /* R 3 */
	base(&P, 0, 0, 2, -1, 90); P.comp = 2;                  /* right of a CCW square = outside */
	for (int i = 0; i < 4; i++) add(&P, line(&P, dirs[i], 20));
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
	/* an arc in the contour: a slot end (line, half circle, line back): offset radius 5 + 3 */
	base(&P, 0, 0, 2, -1, 90); P.comp = 2;
	add(&P, line(&P, CM_XP, 20));
	s = cm_new(&P, CM_ARC); s.dir = CM_XP; s.turn = 1; s.r = 5; s.sweep = 180; add(&P, s);
	add(&P, line(&P, CM_XM, 20));
	s = cm_new(&P, CM_ARC); s.dir = CM_XM; s.turn = 1; s.r = 5; s.sweep = 180; add(&P, s);
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0 && strstr(buf, "G1 X20.0000 Y-3.0000") && strstr(buf, "G3 X20.0000 Y13.0000 Z-1.0000 I0.0000 J8.0000"));
	CHECK(run_gc(buf, n, e, &zmin, NULL) == 0);
	/* the same slot ramped in along its arcs: the ramp follows them (helix pieces) */
	P.s[2].ramp = 3;
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0 && run_gc(buf, n, e, &zmin, &slope) == 0 && slope <= tan(3 * M_PI / 180) + 5e-5 && fabs(zmin + 1) < 1e-9);
	P.s[2].ramp = 90;
	P.comp = 1;                                             /* inside: R 5 - 3 = 2 */
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0 && strstr(buf, "G3 X20.0000 Y7.0000 Z-1.0000 I0.0000 J2.0000") && run_gc(buf, n, e, &zmin, NULL) == 0);
	WD.tool[1].dia = 12;                                    /* R 6 > the arc's 5 on the inside */
	CHECK(cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err) < 0 && strstr(err, "Step 5") && strstr(err, "tool radius"));
	/* a spike too sharp to mitre (10 degrees): rounded around its tip */
	WD.tool[1].dia = 6;
	base(&P, 0, 0, 2, -1, 90); P.comp = 2;
	add(&P, line(&P, CM_XP, 30));
	s = cm_new(&P, CM_ANGLE); s.mode = CM_BY_ANGLE; s.ang = 170; s.len = 30; add(&P, s);   /* back at 10 degrees: a left turn, right side = outside */
	n = cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err);
	CHECK(n > 0 && strstr(buf, "G3 ") && run_gc(buf, n, e, &zmin, NULL) == 0);
	P.comp = 1;                                             /* the same spike on the inside: no room for the tool */
	CHECK(cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err) < 0 && strstr(err, "tool radius"));
	WD.tool[1].dia = 0;                                     /* comp needs a tool with a diameter */
	CHECK(cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err) < 0 && strstr(err, "diameter"));
	WD.tool[1].dia = 6;
	base(&P, 0, 0, 2, -1, 5); P.comp = 2;                   /* an arc first is fine */
	s = cm_new(&P, CM_ARC); add(&P, s);
	CHECK(cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err) > 0);
	P.comp = 0;
	CHECK(cm_gcode(&P, buf, sizeof buf, NULL, err, sizeof err) > 0);

	/* kept between runs */
	s = cm_new(&P, CM_DRILL); s.mode = 1; s.x = 7; s.peck = 1.5; add(&P, s);
	add(&P, rep(&P, 3, 0.5, -2.5, 4)); P.s[P.n - 1].lift = true;
	cm_save(&P, "t_moves.txt");
	static cm_prog_t Q;
	CHECK(cm_load(&Q, "t_moves.txt") == 0 && Q.n == P.n && Q.next_id == P.next_id);
	CHECK(Q.n == 6 && Q.s[1].tool == 2 && Q.s[3].kind == CM_ARC && Q.s[4].kind == CM_DRILL && Q.s[4].mode == 1 && Q.s[4].x == 7 && Q.s[4].peck == 1.5
		&& Q.s[5].kind == CM_REPEAT && Q.s[5].lift && Q.s[5].final == -2.5 && Q.s[5].zstep == 0.5 && Q.s[5].ramp == 4 && Q.s[5].target == P.s[3].id);
	/* a list saved before the redesign: the start becomes the three, ramps go, count -> final Z */
	{
		FILE *f = fopen("t_moves.txt", "w");
		fprintf(f, "cmoves 1 0 5\n");
		fprintf(f, "0 1 0 1 0 0 10 45 4 5 -2 10 90 1 10 5 0 1 -1 800 0 3\n");
		fprintf(f, "4 2 0 1 0 0 10 45 0 0 0 10 90 1 10 5 0 1 -1 0 0 0\n");
		fprintf(f, "1 3 1 1 0 0 25 45 0 0 0 10 90 1 10 5 0 1 -1 0 0 0\n");
		fprintf(f, "5 4 0 1 0 0 10 45 0 0 0 10 90 1 10 5 3 3 -0.5 0 0 0\n");
		fclose(f);
		CHECK(cm_load(&Q, "t_moves.txt") == 0);
		CHECK(Q.n == 5 && Q.s[0].x == 4 && Q.s[0].y == 5 && Q.s[0].feed == 800 && Q.s[1].tool == 3 && Q.s[2].z == -2
			&& Q.s[3].kind == CM_LINE && Q.s[3].len == 25 && Q.s[4].kind == CM_REPEAT && Q.s[4].target == Q.s[3].id && fabs(Q.s[4].final + 3.5) < 1e-9);
		CHECK(cm_gcode(&Q, buf, sizeof buf, NULL, err, sizeof err) > 0);
	}
	remove("t_moves.txt");

	/* a run on the machine: armed like a macro, Start runs it, the loaded program comes back */
	WD.wcs[0].off[AX_Z] = -30;                  /* the test machine has its Z switch at machine 0: safe Z must stay below */
	int tcm = SET.tc_mode; SET.tc_mode = 2;     /* (M6: nothing to change on the test machine) */
	{
		arg_t a = { .path = "keep.nc", .text = "G21 G90\nG0 X1\nM30\n", .len = 19 };
		act(C_LOAD, &a, SRC_PANEL);
	}
	base(&P, 20, 20, 1, -1, 5); P.s[0].feed = 1200;
	add(&P, line(&P, CM_XP, 30));
	s = cm_new(&P, CM_ARC); s.dir = CM_XP; s.turn = 1; s.r = 5; s.sweep = 180; add(&P, s);
	add(&P, line(&P, CM_XM, 30));
	add(&P, rep(&P, 3, 0.5, -1.5, 5));                       /* open: back once, at -1.5 */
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
	CHECK_NEAR(C.mo.pos[AX_X], 20, 1e-6); CHECK_NEAR(C.mo.pos[AX_Y], 20, 1e-6); CHECK_NEAR(C.mo.pos[AX_Z], -25, 1e-6);
	CHECK(SIM.crashes == 0);
	SET.tc_mode = tcm;

	/* the screen: Page R, Mode opens it; Select adds a line (arrow = direction), F1 accepts */
	{
		char p[300];
		snprintf(p, sizeof p, "%s.moves", C.wd_path); remove(p);
		ui_init();
		ui_key(K_F7); ui_key(K_MODE);
		CHECK(U.screen == SCR_CUSTOM);
		ui_key(K_F3);                                    /* the first cut: stays */
		ui_key(K_SEL);                                   /* Line: waits for the direction */
		ui_key(K_YP);                                    /* Y+ */
		ui_key(K_YM); ui_key(K_ENTER);                   /* the Length row: the editor */
		CHECK(U.ed.on);
		U.ed.on = false; U.ed.ok(25, U.ed.ctx);          /* (as if typed 25) */
		ui_key(K_F1);
		ui_key(K_SHIFT);                                 /* Arc: direction X+, turn Y+ (left) */
		ui_key(K_XP); ui_key(K_YP);
		ui_key(K_F1);
		ui_key(K_MODE);                                  /* Repeat (from step 4) */
		snap("40_custom_moves_dialog");
		ui_key(K_F1);
		ui_key(K_CANCEL);                                /* Drill */
		ui_key(K_F1);
		ui_key(K_TAB);                                   /* Tool change */
		ui_key(K_F1);
		CHECK(U.screen == SCR_CUSTOM);
		ui_key(K_YP); ui_key(K_YP);                      /* the repeat */
		snap("41_custom_moves");
		ui_key(K_F1);                                    /* armed: to the Run page */
		if (U.screen != SCR_RUN) printf("  arm: %s\n", C.msg);
		CHECK(U.screen == SCR_RUN && C.macro_on && !strcmp(C.macro_name, "Custom moves"));
		act(C_STOP, NULL, SRC_PANEL);
		CHECK(!C.macro_on);
		cm_prog_t *R = &Q;
		CHECK(cm_load(R, p) == 0 && R->n == 8 && R->s[3].kind == CM_LINE && R->s[3].dir == CM_YP && fabs(R->s[3].len - 25) < 1e-9
			&& R->s[4].kind == CM_ARC && R->s[4].turn == 1 && R->s[5].kind == CM_REPEAT && R->s[5].target == R->s[3].id
			&& R->s[6].kind == CM_DRILL && R->s[7].kind == CM_TOOL);
		/* the owner's square, for the picture */
		ui_key(K_F7); ui_key(K_MODE);
		CHECK(U.screen == SCR_CUSTOM);
		/* F3 Delete asks first: F3 again (or any key but Enter) is "no", Enter deletes */
		for (int i = 0; i < 10; i++) ui_key(K_YM);
		ui_key(K_F3); CHECK(ui_asking());
		snap("42_custom_delete_ask");
		ui_key(K_F3); CHECK(!ui_asking() && strstr(C.msg, "Nothing changed"));
		CHECK(cm_load(R, p) == 0 && R->n == 8);
		ui_key(K_F3); ui_key(K_CANCEL); CHECK(!ui_asking() && cm_load(R, p) == 0 && R->n == 8);
		ui_key(K_F3); ui_key(K_ENTER);
		CHECK(!ui_asking() && cm_load(R, p) == 0 && R->n == 7 && R->s[6].kind == CM_DRILL);
		ui_key(K_F5); ui_key(K_F5);                      /* clear: the three stay */
		static const pkey_t AR[4] = { K_XP, K_YP, K_XM, K_YM };
		for (int i = 0; i < 4; i++) {
			ui_key(K_SEL); ui_key(AR[i]);
			ui_key(K_YM); ui_key(K_ENTER); U.ed.on = false; U.ed.ok(20, U.ed.ctx); ui_key(K_F1);
		}
		ui_key(K_MODE); ui_key(K_F1);
		snap("42_custom_moves_square");
		CHECK(cm_load(R, p) == 0 && R->n == 8 && R->s[7].kind == CM_REPEAT);
		U.screen = SCR_RUN;
	}
	free(fb.px); fb.px = NULL;
}
