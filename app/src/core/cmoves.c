/* Custom moves: the step list and its G-code (see cmoves.h). */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cmoves.h"
#include "settings.h"

const char *const CM_NAMES[CM__N] = { "Start", "Tool", "First cut", "Line", "Angled line", "Arc", "Drill", "Repeat" };
const char *const CM_DIRS[4] = { "X+", "Y+", "X-", "Y-" };
static const double DX[4] = { 1, 0, -1, 0 }, DY[4] = { 0, 1, 0, -1 };

void cm_init(cm_prog_t *p)
{
	memset(p, 0, sizeof *p);
	p->next_id = 1;
	p->s[0] = cm_new(p, CM_START);
	p->s[1] = cm_new(p, CM_TOOL);
	p->s[2] = cm_new(p, CM_DEPTH);
	p->n = CM_FIXED;
}

cm_step_t cm_new(cm_prog_t *p, int kind)
{
	cm_step_t s;
	memset(&s, 0, sizeof s);
	s.kind = (uint8_t)kind; s.id = p->next_id++;
	s.dir = CM_XP; s.turn = 1;
	s.len = 10; s.ang = 45; s.r = 10; s.sweep = 90;
	s.ramp = 5; s.zstep = 1; s.final = -5;
	s.depth = -5; s.peck = 0; s.rz = 1; s.feed = 100;
	s.tool = 1;
	switch (kind) {
	case CM_START: s.z = 5; s.feed = 600; break;
	case CM_DEPTH: s.z = -1; break;
	case CM_REPEAT:                                   /* from the first cut's ramp, a few passes down */
		if (p->n > 2) { s.ramp = p->s[2].ramp; s.final = p->s[2].z - 4; }
		break;
	case CM_TOOL: if (p->n > 1) s.tool = p->s[1].tool; break;
	}
	return s;
}

int cm_index(const cm_prog_t *p, uint16_t id)
{
	for (int i = 0; i < p->n; i++) if (p->s[i].id == id) return i;
	return -1;
}

bool cm_insert(cm_prog_t *p, int at, const cm_step_t *s)
{
	if (p->n >= CM_MAX || at < CM_FIXED || at > p->n || s->kind < CM_TOOL || s->kind == CM_DEPTH) return false;
	memmove(&p->s[at + 1], &p->s[at], (size_t)(p->n - at) * sizeof p->s[0]);
	p->s[at] = *s; p->n++;
	return true;
}

void cm_remove(cm_prog_t *p, int i)
{
	if (i < CM_FIXED || i >= p->n) return;
	uint16_t id = p->s[i].id;
	memmove(&p->s[i], &p->s[i + 1], (size_t)(p->n - i - 1) * sizeof p->s[0]);
	p->n--;
	for (int k = p->n - 1; k >= CM_FIXED; k--)            /* a repeat of the removed step has nothing to repeat */
		if (p->s[k].kind == CM_REPEAT && p->s[k].target == id) cm_remove(p, k);
}

static void fmt_ramp(char *o, size_t n, double a)
{
	if (a >= 90 - 1e-9) snprintf(o, n, "straight down");
	else snprintf(o, n, "ramp %g°", a);
}

void cm_describe(const cm_prog_t *p, int i, char *o, size_t n)
{
	const cm_step_t *s = &p->s[i];
	char ra[32];
	switch (s->kind) {
	case CM_START: snprintf(o, n, "Start X%g Y%g, safe Z%g  F%.0f%s", s->x, s->y, s->z, s->feed, s->rpm > 0 ? "  spindle" : ""); break;
	case CM_TOOL: {
		double d = s->tool >= 1 && s->tool <= NTOOLS ? WD.tool[s->tool - 1].dia : 0;
		if (d > 0) snprintf(o, n, "Tool T%d  Ø%g", s->tool, d);
		else snprintf(o, n, "Tool T%d  (no diameter)", s->tool);
		break;
	}
	case CM_DEPTH: fmt_ramp(ra, sizeof ra, s->ramp); snprintf(o, n, "First cut Z%g, %s", s->z, ra); break;
	case CM_LINE: snprintf(o, n, "Line %s %g%s", CM_DIRS[s->dir & 3], s->len, s->rapid ? "  rapid" : ""); break;
	case CM_ANGLE:
		if (s->mode == CM_BY_ANGLE) snprintf(o, n, "Angled %g°  %g%s", s->ang, s->len, s->rapid ? "  rapid" : "");
		else snprintf(o, n, "To %s X%g Y%g%s", s->mode == CM_TO_ABS ? "abs" : "rel", s->x, s->y, s->rapid ? "  rapid" : "");
		break;
	case CM_ARC: snprintf(o, n, "Arc %s %s R%g %g°", CM_DIRS[s->dir & 3], s->turn > 0 ? "left" : "right", s->r, s->sweep); break;
	case CM_DRILL: {
		char at[48], pk[32] = "";
		if (s->mode) snprintf(at, sizeof at, "at X%g Y%g", s->x, s->y); else snprintf(at, sizeof at, "here");
		if (s->peck > 0) snprintf(pk, sizeof pk, ", peck %g", s->peck);
		snprintf(o, n, "Drill %s to Z%g%s", at, s->depth, pk);
		break;
	}
	case CM_REPEAT: {
		int t = cm_index(p, s->target);
		fmt_ramp(ra, sizeof ra, s->ramp);
		snprintf(o, n, "Steps %d-%d: to Z%g in %g mm passes, %s%s", t + 1, i, s->final, s->zstep, ra,
			s->ramp < 90 - 1e-9 ? " along path" : "");
		if (s->lift && strlen(o) + 18 < n) strcat(o, ", lift + return");
		break;
	}
	default: snprintf(o, n, "?");
	}
}

/* ---- G-code ----
 * Three passes. The steps first become a list of records: text lines, step marks, moves in
 * work coordinates as programmed, and "down" marks (the tool goes down to a new Z on the
 * cut that follows). With tool compensation the cutting moves (feed lines and arcs in XY)
 * are then offset by the radius of the tool in use (owner, local-78: "a square becomes an
 * offset square, 0,0 itself is not a point the tool reaches"):
 *   - each line moves sideways, each arc gets a radius R larger or smaller;
 *   - where two moves meet at a corner they are lengthened or shortened to their
 *     intersection (a mitre); an outside corner too sharp for that is rounded around it;
 *   - a closed shape (it ends where it began) is offset all round, its start included; an
 *     open one is shifted sideways, start and end included; run backwards (the passes of an
 *     open repeat) it stays on the same side;
 *   - the moves between cuts (going to the start, going down, the returns of a repeat)
 *     follow: they end on the offset start of the cut that comes next.
 * Last the text: a "down" mark becomes a ramp along the cut moves after it, as they are
 * finally run (offset, with their rounded corners): a closed chain is followed round (more
 * than once if the ramp is longer than it), an open one forward and back over its first
 * part; at 90° it is a straight G1 Z. No G41/G42 is used, so nothing depends on
 * Settings > G-code. */
enum { RT_TEXT, RT_MARK, RT_MOVE, RT_DOWN };
enum { F_XYZ, F_XY, F_Z };
typedef struct {
	uint8_t t, g, fmt; bool cut, pre, post, fixed;   /* pre / post: a rounded corner before / after it; fixed: never shifted */
	int8_t side;                             /* comp: +1 left, -1 right, 0 none (as run) */
	int step;
	double R;                                /* comp: the radius of the tool in use */
	double x0, y0, x, y, z, cx, cy;          /* as programmed: start, end, arc centre */
	double ox0, oy0, ox, oy;                 /* offset start / end (cut moves, with comp) */
	double zb, ramp; bool last;              /* down: to Z, angle, the last time down here (closed: one more round) */
	char txt[96];
} rec_t;

typedef struct {
	const cm_prog_t *p;
	rec_t *r; int n, cap; bool oom;
	int cur, depth;              /* the step being generated (errors name it); inside a repeat */
	double x, y, z;              /* where the tool is (as programmed) */
	bool up;                     /* at the safe height (nothing to cut between here and there) */
	double clear, feed, rpm;     /* step 1 */
	double base, level, top;     /* the first cut's Z, the Z cuts run at now, the Z cleared above it */
	double ramp; bool last;      /* the ramp angle now; repeat: the last pass */
	bool rev;                    /* repeat: running the range backwards */
	int side; double R; int tool;
	double sx[CM_MAX], sy[CM_MAX], lv[CM_MAX];   /* where each step began, and at what level (first time) */
	int rs[CM_MAX];              /* its first record */
	char *err; size_t errn;
} gen_t;

static rec_t *rec(gen_t *g, int t)
{
	if (g->n == g->cap) {
		int nc = g->cap ? g->cap * 2 : 256;
		if (nc > 400000) { g->oom = true; return NULL; }
		rec_t *nr = realloc(g->r, (size_t)nc * sizeof *nr);
		if (!nr) { g->oom = true; return NULL; }
		g->r = nr; g->cap = nc;
	}
	rec_t *r = &g->r[g->n++];
	memset(r, 0, sizeof *r);
	r->t = (uint8_t)t; r->step = g->cur;
	return r;
}

static void text(gen_t *g, const char *fmt, ...)
{
	rec_t *r = rec(g, RT_TEXT);
	if (!r) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(r->txt, sizeof r->txt, fmt, ap);
	va_end(ap);
}

/* a move from the current point; fmt: what the line names */
static rec_t *move(gen_t *g, int gc, int fmt, double x, double y, double z, double cx, double cy)
{
	rec_t *r = rec(g, RT_MOVE);
	if (!r) return NULL;
	r->g = (uint8_t)gc; r->fmt = (uint8_t)fmt;
	r->x0 = g->x; r->y0 = g->y; r->x = x; r->y = y; r->z = z; r->cx = cx; r->cy = cy;
	r->cut = fmt != F_Z && gc >= 1 && (gc >= 2 || hypot(x - g->x, y - g->y) > 1e-9);
	r->side = (int8_t)(g->rev ? -g->side : g->side); r->R = g->R;
	g->x = x; g->y = y; g->z = z;
	return r;
}

static int bad(gen_t *g, int i, const char *fmt, ...)
{
	if (g->err && g->errn) {
		int k = snprintf(g->err, g->errn, "Step %d: ", i + 1);
		va_list ap;
		va_start(ap, fmt);
		if (k > 0 && (size_t)k < g->errn) vsnprintf(g->err + k, g->errn - (size_t)k, fmt, ap);
		va_end(ap);
	}
	return -1;
}

static void lift(gen_t *g)
{
	if (g->up) return;
	move(g, 0, F_Z, g->x, g->y, g->clear, 0, 0);
	g->up = true;
}

static void rapid(gen_t *g, double x, double y)
{
	lift(g);
	move(g, 0, F_XY, x, y, g->clear, 0, 0);
}

/* is step i in the range of a repeat that comes after it (then its passes go down further) */
static bool repeated(const gen_t *g, int i)
{
	for (int j = i + 1; j < g->p->n; j++) {
		if (g->p->s[j].kind != CM_REPEAT) continue;
		int t = cm_index(g->p, g->p->s[j].target);
		if (t >= CM_FIXED && t <= i) return true;
	}
	return false;
}

/* a cutting move (feed, XY): first down to the level it runs at, if not there */
static int cut(gen_t *g, int gc, double x, double y, double cx, double cy)
{
	if (g->side && g->R <= 0) return bad(g, g->cur, "tool compensation: T%d has no diameter (Tools)", g->tool);
	if (g->up) {                                          /* rapid down to just above what is cleared */
		double near = fmax(g->level, fmin(g->clear, g->top + 0.5));
		if (near < g->z - 1e-9) move(g, 0, F_Z, g->x, g->y, near, 0, 0);
		g->up = false;
	}
	if (fabs(g->z - g->level) > 1e-9) {
		rec_t *d = rec(g, RT_DOWN);
		if (d) { d->zb = g->level; d->ramp = g->ramp; d->last = g->depth ? g->last : !repeated(g, g->cur); }
	}
	move(g, gc, F_XYZ, x, y, g->level, cx, cy);
	return 0;
}

static int emit(gen_t *g, int from, int to);

/* the range's first run again, backwards (an open repeat, back and forth) */
static int backwards(gen_t *g, int rs, int re)
{
	for (int j = re - 1; j >= rs; j--) {
		if (g->r[j].t != RT_MOVE || !g->r[j].cut) continue;
		rec_t c = g->r[j];                                 /* (the array can move) */
		g->cur = c.step;
		if (cut(g, c.g == 1 ? 1 : c.g == 2 ? 3 : 2, c.x0, c.y0, c.cx, c.cy) < 0) return -1;
	}
	return 0;
}

static int repeat(gen_t *g, int i)
{
	const cm_step_t *s = &g->p->s[i];
	if (g->depth) return bad(g, i, "a repeat inside a repeated range is not supported");
	int t = cm_index(g->p, s->target);
	if (t < CM_FIXED || t >= i) return bad(g, i, "repeat from step %d - %d", CM_FIXED + 1, i);
	bool rapids = false;
	for (int k = t; k < i; k++) {
		int kd = g->p->s[k].kind;
		if (kd == CM_DRILL || kd == CM_TOOL) return bad(g, i, "a %s can't be in the repeated steps (step %d)", kd == CM_DRILL ? "drill" : "tool change", k + 1);
		if ((kd == CM_LINE || kd == CM_ANGLE) && g->p->s[k].rapid) rapids = true;
	}
	if (s->zstep <= 0) return bad(g, i, "the step down per pass must be more than 0");
	if (s->ramp <= 0 || s->ramp > 90) return bad(g, i, "the ramp angle must be 0.1 - 90°");
	double l0 = g->lv[t];
	if (s->final > l0 - 1e-6) return bad(g, i, "the final Z must be below the first pass (Z%g)", l0);
	int np = (int)ceil((l0 - s->final) / s->zstep - 1e-9);
	if (np > 500) return bad(g, i, "more than 500 passes");
	bool closed = hypot(g->x - g->sx[t], g->y - g->sy[t]) < 1e-6;
	if (!closed && !s->lift && rapids) return bad(g, i, "back and forth needs steps without rapids (or: lift and return)");
	int rs = g->rs[t], re = g->n;
	double ramp0 = g->ramp;
	g->depth = 1; g->ramp = s->ramp;
	for (int k = 1; k <= np; k++) {
		g->level = k == np ? s->final : l0 - k * s->zstep;
		g->top = l0 - (k - 1) * s->zstep;
		g->last = k == np;
		g->cur = i;
		int r;
		if (closed) r = emit(g, t, i);                    /* no lift: down along the shape */
		else if (s->lift) { rapid(g, g->sx[t], g->sy[t]); r = emit(g, t, i); }
		else {                                            /* back and forth */
			g->rev = !g->rev;
			r = g->rev ? backwards(g, rs, re) : emit(g, t, i);
		}
		if (r < 0) return -1;
		if (g->oom) return bad(g, i, "the program is too long (fewer passes)");
	}
	g->depth = 0; g->rev = false; g->ramp = ramp0; g->last = false;
	g->level = g->base; g->top = 0;                       /* steps after it start at the first cut again */
	return 0;
}

static int step(gen_t *g, int i)
{
	const cm_step_t *s = &g->p->s[i];
	g->cur = i;
	if (!g->depth) {
		g->sx[i] = g->x; g->sy[i] = g->y; g->lv[i] = g->level; g->rs[i] = g->n;
		rec_t *m = rec(g, RT_MARK); if (m) m->step = i;
	}
	int d = s->dir & 3;
	switch (s->kind) {
	case CM_START:
		g->x = s->x; g->y = s->y;
		move(g, 0, F_Z, g->x, g->y, g->clear, 0, 0);
		g->up = true;
		return 0;
	case CM_TOOL:
		if (s->tool < 1 || s->tool > NTOOLS) return bad(g, i, "the tool must be T1 - T%d", NTOOLS);
		lift(g);
		if (i >= CM_FIXED && g->rpm > 0) text(g, "M5");
		text(g, "T%d M6", s->tool);
		if (g->rpm > 0) text(g, "S%.0f M3", g->rpm);
		g->tool = s->tool; g->R = WD.tool[s->tool - 1].dia / 2;
		move(g, 0, F_XY, g->x, g->y, g->clear, 0, 0);       /* (back) to where it was */
		return 0;
	case CM_DEPTH:
		if (s->z > g->clear - 1e-6) return bad(g, i, "the first cut must be below the safe Z (step 1)");
		if (s->ramp <= 0 || s->ramp > 90) return bad(g, i, "the ramp angle must be 0.1 - 90°");
		g->base = g->level = s->z; g->ramp = s->ramp; g->top = 0;
		return 0;
	case CM_LINE: {
		if (s->len <= 0) return bad(g, i, "length must be more than 0");
		double x = g->x + DX[d] * s->len, y = g->y + DY[d] * s->len;
		if (s->rapid) { rapid(g, x, y); return 0; }
		return cut(g, 1, x, y, 0, 0);
	}
	case CM_ANGLE: {
		double x = s->x, y = s->y;
		if (s->mode == CM_BY_ANGLE) {
			if (s->len <= 0) return bad(g, i, "length must be more than 0");
			x = g->x + s->len * cos(s->ang * M_PI / 180); y = g->y + s->len * sin(s->ang * M_PI / 180);
		} else if (s->mode == CM_TO_REL) { x = g->x + s->x; y = g->y + s->y; }
		if (hypot(x - g->x, y - g->y) < 1e-6) return bad(g, i, "ends where it starts");
		if (s->rapid) { rapid(g, x, y); return 0; }
		return cut(g, 1, x, y, 0, 0);
	}
	case CM_ARC: {
		if (s->r <= 0) return bad(g, i, "radius must be more than 0");
		if (s->sweep <= 0 || s->sweep > 360) return bad(g, i, "arc angle must be 1 - 360°");
		int t = s->turn > 0 ? 1 : -1;
		double cx = g->x - t * DY[d] * s->r, cy = g->y + t * DX[d] * s->r;   /* the centre: left or right of the start direction */
		double a = t * s->sweep * M_PI / 180, vx = g->x - cx, vy = g->y - cy;
		double ex = cx + vx * cos(a) - vy * sin(a), ey = cy + vx * sin(a) + vy * cos(a);
		if (s->sweep >= 360) { ex = g->x; ey = g->y; }
		return cut(g, t > 0 ? 3 : 2, ex, ey, cx, cy);
	}
	case CM_DRILL: {
		if (s->rz >= g->clear) return bad(g, i, "the retract Z must be below the safe Z (step 1)");
		if (s->depth >= s->rz) return bad(g, i, "the bottom must be below the retract Z");
		if (s->peck < 0 || s->feed <= 0) return bad(g, i, "peck 0 or more, feed more than 0");
		double x = s->mode ? s->x : g->x, y = s->mode ? s->y : g->y;
		lift(g);
		if (hypot(x - g->x, y - g->y) > 1e-9) { rec_t *m = move(g, 0, F_XY, x, y, g->clear, 0, 0); if (m) m->fixed = true; }
		if (s->peck > 0) text(g, "G98 G83 X%.4f Y%.4f Z%.4f R%.4f Q%.4f F%.0f", x, y, s->depth, s->rz, s->peck, s->feed);
		else text(g, "G98 G81 X%.4f Y%.4f Z%.4f R%.4f F%.0f", x, y, s->depth, s->rz, s->feed);
		text(g, "G80");
		text(g, "F%.0f", g->feed);
		return 0;                                         /* back at the safe Z (G98) */
	}
	case CM_REPEAT:
		return repeat(g, i);
	}
	return 0;
}

static int emit(gen_t *g, int from, int to)
{
	for (int i = from; i < to; i++) if (step(g, i) < 0) return -1;
	return 0;
}

/* ---- the offset ---- */
static double cross2(double ax, double ay, double bx, double by) { return ax * by - ay * bx; }

/* intersections of the two (extended) offset paths a and b: 0..2 points */
static int meet(const rec_t *a, const rec_t *b, double px[2], double py[2])
{
	bool la = a->g == 1, lb = b->g == 1;
	if (la && lb) {
		double ux = a->x - a->x0, uy = a->y - a->y0, vx = b->x - b->x0, vy = b->y - b->y0;
		double den = cross2(ux, uy, vx, vy);
		if (fabs(den) < 1e-12 * hypot(ux, uy) * hypot(vx, vy)) return 0;
		double t = cross2(b->ox0 - a->ox0, b->oy0 - a->oy0, vx, vy) / den;
		px[0] = a->ox0 + t * ux; py[0] = a->oy0 + t * uy;
		return 1;
	}
	if (!la && !lb) {                                         /* circle - circle */
		double r1 = hypot(a->ox0 - a->cx, a->oy0 - a->cy), r2 = hypot(b->ox0 - b->cx, b->oy0 - b->cy);
		double dx = b->cx - a->cx, dy = b->cy - a->cy, d = hypot(dx, dy);
		if (d < 1e-12 || d > r1 + r2 + 1e-9 || d < fabs(r1 - r2) - 1e-9) return 0;
		double l = (r1 * r1 - r2 * r2 + d * d) / (2 * d), h = sqrt(fmax(r1 * r1 - l * l, 0));
		double mx = a->cx + l * dx / d, my = a->cy + l * dy / d;
		px[0] = mx - h * dy / d; py[0] = my + h * dx / d;
		px[1] = mx + h * dy / d; py[1] = my - h * dx / d;
		return 2;
	}
	const rec_t *L = la ? a : b, *Cc = la ? b : a;            /* line - circle */
	double ux = L->x - L->x0, uy = L->y - L->y0, ul = hypot(ux, uy);
	ux /= ul; uy /= ul;
	double r = hypot(Cc->ox0 - Cc->cx, Cc->oy0 - Cc->cy);
	double dx = L->ox0 - Cc->cx, dy = L->oy0 - Cc->cy;
	double bb = ux * dx + uy * dy, cc = dx * dx + dy * dy - r * r, disc = bb * bb - cc;
	if (disc < 0) return 0;
	double q = sqrt(disc);
	px[0] = L->ox0 + (-bb - q) * ux; py[0] = L->oy0 + (-bb - q) * uy;
	px[1] = L->ox0 + (-bb + q) * ux; py[1] = L->oy0 + (-bb + q) * uy;
	return 2;
}

/* travel direction at the end (end = true) or the start of a move */
static void tangent(const rec_t *m, bool end, double *tx, double *ty)
{
	if (m->g == 1) { *tx = m->x - m->x0; *ty = m->y - m->y0; return; }
	double px = end ? m->x : m->x0, py = end ? m->y : m->y0, t = m->g == 3 ? 1 : -1;
	*tx = -t * (py - m->cy); *ty = t * (px - m->cx);
}

/* the corner where a ends and b begins (V, as programmed) */
static int join(gen_t *g, rec_t *a, rec_t *b)
{
	double ex = a->ox, ey = a->oy, sx = b->ox0, sy = b->oy0;
	if (hypot(ex - sx, ey - sy) < 1e-7) { b->ox0 = ex; b->oy0 = ey; return 0; }   /* tangent */
	double vx = a->x, vy = a->y, px[2], py[2];
	int n = meet(a, b, px, py), best = -1;
	double bd = 1e18;
	for (int k = 0; k < n; k++) { double dd = hypot(px[k] - vx, py[k] - vy); if (dd < bd) { bd = dd; best = k; } }
	double ax, ay, bx, by;
	tangent(a, true, &ax, &ay); tangent(b, false, &bx, &by);
	bool outside = cross2(ax, ay, bx, by) * b->side < 0;   /* turning away from the tool's side */
	if (best >= 0 && bd <= 4 * b->R + 1e-9) {
		a->ox = b->ox0 = px[best]; a->oy = b->oy0 = py[best];
		return 0;
	}
	if (!outside) return bad(g, b->step, "too small for the tool radius (inside corner)");
	b->pre = true;                                         /* too sharp to mitre: round it */
	return 0;
}

/* a cut still runs the way it was programmed after its ends moved (else it is too short) */
static bool still_valid(const rec_t *m)
{
	if (m->g == 1) return (m->ox - m->ox0) * (m->x - m->x0) + (m->oy - m->oy0) * (m->y - m->y0) > 1e-12;
	double t = m->g == 3 ? 1 : -1;
	double a0 = atan2(m->y0 - m->cy, m->x0 - m->cx), a1 = atan2(m->y - m->cy, m->x - m->cx);
	double b0 = atan2(m->oy0 - m->cy, m->ox0 - m->cx), b1 = atan2(m->oy - m->cy, m->ox - m->cx);
	double sw = fmod(t * (a1 - a0) + 4 * M_PI, 2 * M_PI), nw = fmod(t * (b1 - b0) + 4 * M_PI, 2 * M_PI);
	if (sw < 1e-9) return true;                            /* a full circle */
	return nw > 1e-9 && nw <= sw + M_PI / 2;
}

static bool comp_cut(const rec_t *m) { return m->t == RT_MOVE && m->cut && m->side; }

static int offset_all(gen_t *g)
{
	for (int i = 0; i < g->n; i++) {
		rec_t *m = &g->r[i];
		if (!comp_cut(m)) continue;
		double R = m->R;
		if (m->g == 1) {
			double ux = m->x - m->x0, uy = m->y - m->y0, l = hypot(ux, uy);
			double nx = -uy / l * m->side * R, ny = ux / l * m->side * R;
			m->ox0 = m->x0 + nx; m->oy0 = m->y0 + ny; m->ox = m->x + nx; m->oy = m->y + ny;
		} else {
			double t = m->g == 3 ? 1 : -1, r = hypot(m->x0 - m->cx, m->y0 - m->cy), r2 = r - m->side * t * R;
			if (r2 <= 1e-6) return bad(g, m->step, "the arc radius is not more than the tool radius");
			double k = r2 / r, re = hypot(m->x - m->cx, m->y - m->cy);
			m->ox0 = m->cx + (m->x0 - m->cx) * k; m->oy0 = m->cy + (m->y0 - m->cy) * k;
			m->ox = m->cx + (m->x - m->cx) * (r2 / re); m->oy = m->cy + (m->y - m->cy) * (r2 / re);
		}
	}
	/* chains: cut moves in a row (step marks between them don't break one, a "down" does) */
	for (int i = 0; i < g->n; ) {
		if (!comp_cut(&g->r[i])) { i++; continue; }
		int first = i, last = i, prev = i;
		for (int j = i + 1; j < g->n; j++) {
			if (g->r[j].t == RT_MARK) continue;
			if (!comp_cut(&g->r[j])) break;
			if (join(g, &g->r[prev], &g->r[j]) < 0) return -1;
			prev = last = j;
		}
		rec_t *f = &g->r[first], *l = &g->r[last];
		if (hypot(l->x - f->x0, l->y - f->y0) < 1e-6 && (first != last || f->g != 1)) {   /* closed: the corner where it began too */
			if (first != last) {
				if (join(g, l, f) < 0) return -1;
				if (f->pre) { f->pre = false; l->post = true; }   /* the closing corner is rounded at the end, not before the start */
			}
		}
		for (int j = first; j <= last; j++) if (comp_cut(&g->r[j]) && !still_valid(&g->r[j])) return bad(g, g->r[j].step, "too short for the tool radius");
		i = last + 1;
	}
	return 0;
}

/* ---- the moves as run: records -> items (offset, rounded corners added) ---- */
enum { IT_TEXT, IT_MARK, IT_SEG, IT_DOWN };
typedef struct {
	uint8_t t, g, fmt; bool cut;
	int step;
	double x, y, z, cx, cy;      /* end; arc centre (absolute) */
	const rec_t *r;              /* text, down */
} it_t;

static int build(gen_t *g, it_t **itp)
{
	int cap = g->n * 3 + 8, n = 0;
	it_t *it = malloc(sizeof *it * (size_t)cap);
	int *A = malloc(sizeof(int) * (size_t)(g->n + 1)), *B = malloc(sizeof(int) * (size_t)(g->n + 1));
	if (!it || !A || !B) { free(it); free(A); free(B); return -1; }
	/* for the moves between cuts: the chain before (A) and after (B), unless a text line
	 * (a tool change, a drill) is between them */
	int last = -1;
	for (int i = 0; i < g->n; i++) { if (g->r[i].t == RT_TEXT) last = -1; A[i] = last; if (comp_cut(&g->r[i])) last = i; }
	int next = -1;
	for (int i = g->n - 1; i >= 0; i--) {
		if (g->r[i].t == RT_TEXT) next = -1;
		if (comp_cut(&g->r[i])) {                          /* the first cut of the chain this one is in */
			int k = i;
			for (int j = i - 1; j >= 0; j--) { if (g->r[j].t == RT_MARK) continue; if (comp_cut(&g->r[j])) k = j; else break; }
			next = k;
		}
		B[i] = next;
	}
#define ADD(...) (it[n++] = (it_t){ __VA_ARGS__ })
	for (int i = 0; i < g->n; i++) {
		rec_t *m = &g->r[i];
		if (m->t == RT_TEXT) { ADD(.t = IT_TEXT, .r = m); continue; }
		if (m->t == RT_DOWN) { ADD(.t = IT_DOWN, .r = m); continue; }
		if (m->t == RT_MARK) { ADD(.t = IT_MARK, .step = m->step); continue; }
		if (m->fmt == F_Z) { ADD(.t = IT_SEG, .g = m->g, .fmt = F_Z, .z = m->z); continue; }
		if (comp_cut(m)) {
			if (m->pre) {                                    /* round an outside corner too sharp to mitre */
				double tx, ty, ux, uy;
				tangent(&g->r[A[i]], true, &tx, &ty); tangent(m, false, &ux, &uy);
				ADD(.t = IT_SEG, .g = (uint8_t)(cross2(tx, ty, ux, uy) > 0 ? 3 : 2), .fmt = F_XYZ, .cut = true, .x = m->ox0, .y = m->oy0, .z = m->z, .cx = m->x0, .cy = m->y0);
			}
			ADD(.t = IT_SEG, .g = m->g, .fmt = F_XYZ, .cut = true, .x = m->ox, .y = m->oy, .z = m->z, .cx = m->cx, .cy = m->cy);
			if (m->post) {                                   /* the closing corner of a closed shape */
				int f = i;
				for (int j = i - 1; j >= 0; j--) { if (g->r[j].t == RT_MARK) continue; if (comp_cut(&g->r[j])) f = j; else break; }
				double tx, ty, ux, uy;
				tangent(m, true, &tx, &ty); tangent(&g->r[f], false, &ux, &uy);
				ADD(.t = IT_SEG, .g = (uint8_t)(cross2(tx, ty, ux, uy) > 0 ? 3 : 2), .fmt = F_XYZ, .cut = true, .x = g->r[f].ox0, .y = g->r[f].oy0, .z = m->z, .cx = m->x, .cy = m->y);
			}
			continue;
		}
		double x = m->x, y = m->y;
		if (!m->fixed && !m->cut) {                          /* between cuts: follow the offset */
			const rec_t *a = A[i] >= 0 ? &g->r[A[i]] : NULL, *b = B[i] >= 0 ? &g->r[B[i]] : NULL;
			if (b) { x += b->ox0 - b->x0; y += b->oy0 - b->y0; }   /* they lead into the next cut */
			else if (a) { x += a->ox - a->x; y += a->oy - a->y; }
		}
		ADD(.t = IT_SEG, .g = m->g, .fmt = m->fmt, .cut = m->cut, .x = x, .y = y, .z = m->z, .cx = m->cx, .cy = m->cy);
	}
#undef ADD
	free(A); free(B);
	*itp = it;
	return n;
}

/* ---- the text ---- */
typedef struct {
	char *o; size_t cap, n; int line; bool over;
	double x, y, z;              /* where the last line left the tool */
	int *line_of; const it_t *it; int marks;   /* marks up to it[marks] are placed */
} out_t;

static void out(out_t *w, const char *fmt, ...)
{
	if (w->over) return;
	va_list ap;
	va_start(ap, fmt);
	int k = vsnprintf(w->o + w->n, w->cap - w->n, fmt, ap);
	va_end(ap);
	if (k < 0 || (size_t)k >= w->cap - w->n) { w->over = true; return; }
	w->n += (size_t)k; w->line++;
}

static double c0(double v) { return fabs(v) < 5e-5 ? 0 : v; }   /* no "-0.0000" */

static void seg(out_t *w, int gc, int fmt, double x, double y, double z, double cx, double cy)
{
	if (fmt == F_Z) { out(w, "G%d Z%.4f\n", gc, c0(z)); w->z = z; return; }
	if (gc >= 2) out(w, "G%d X%.4f Y%.4f Z%.4f I%.4f J%.4f\n", gc, c0(x), c0(y), c0(z), c0(cx - w->x), c0(cy - w->y));
	else if (fmt == F_XY) { out(w, "G%d X%.4f Y%.4f\n", gc, c0(x), c0(y)); w->x = x; w->y = y; return; }
	else out(w, "G%d X%.4f Y%.4f Z%.4f\n", gc, c0(x), c0(y), c0(z));
	w->x = x; w->y = y; w->z = z;
}

static void marks_to(out_t *w, int upto)
{
	for (; w->marks < upto; w->marks++)
		if (w->it[w->marks].t == IT_MARK && w->line_of && w->line_of[w->it[w->marks].step] < 0) w->line_of[w->it[w->marks].step] = w->line;
}

/* a chain of cut moves, measured along the way */
typedef struct { int g, item; double sx, sy, ex, ey, cx, cy, r, a0, len, s0; } cs_t;

static void pt(const cs_t *c, double d, double *x, double *y)
{
	if (d <= 1e-12) { *x = c->sx; *y = c->sy; return; }
	if (d >= c->len - 1e-12) { *x = c->ex; *y = c->ey; return; }
	if (c->g == 1) { double f = d / c->len; *x = c->sx + (c->ex - c->sx) * f; *y = c->sy + (c->ey - c->sy) * f; return; }
	double a = c->a0 + (c->g == 3 ? 1 : -1) * d / c->r;
	*x = c->cx + c->r * cos(a); *y = c->cy + c->r * sin(a);
}

/* the chain from distance a to b (either way), Z going from za to zb along it */
static void span(out_t *w, const cs_t *ch, int nc, double a, double b, double za, double zb)
{
	double T = fabs(b - a), walked = 0;
	if (T < 1e-9) return;
	bool fwd = b > a;
	for (int q = 0; q < nc; q++) {
		int k = fwd ? q : nc - 1 - q;
		const cs_t *c = &ch[k];
		double lo = fmax(fmin(a, b), c->s0), hi = fmin(fmax(a, b), c->s0 + c->len);
		if (hi - lo < 1e-9) continue;
		walked += hi - lo;
		double z = za + (zb - za) * fmin(walked / T, 1), x, y;
		marks_to(w, c->item);
		double d1 = (fwd ? hi : lo) - c->s0;
		pt(c, d1, &x, &y);
		if (c->g == 1) seg(w, 1, F_XYZ, x, y, z, 0, 0);
		else seg(w, fwd ? c->g : 5 - c->g, F_XYZ, x, y, z, c->cx, c->cy);
	}
}

/* going down at the start of a chain: a ramp along it (or straight down), then the chain */
static int down(gen_t *g, out_t *w, const it_t *d, const it_t *it, int from, int to)
{
	cs_t ch[1024]; int nc = 0;
	double x = w->x, y = w->y, C = 0;
	for (int j = from; j <= to && nc < 1024; j++) {
		if (it[j].t != IT_SEG) continue;
		cs_t *c = &ch[nc++];
		c->g = it[j].g; c->item = j; c->sx = x; c->sy = y; c->ex = it[j].x; c->ey = it[j].y; c->cx = it[j].cx; c->cy = it[j].cy;
		if (c->g == 1) c->len = hypot(c->ex - c->sx, c->ey - c->sy);
		else {
			c->r = hypot(c->sx - c->cx, c->sy - c->cy); c->a0 = atan2(c->sy - c->cy, c->sx - c->cx);
			double a1 = atan2(c->ey - c->cy, c->ex - c->cx), sw = c->g == 3 ? a1 - c->a0 : c->a0 - a1;
			sw = fmod(sw + 4 * M_PI, 2 * M_PI);
			if (sw < 1e-9) sw = 2 * M_PI;
			c->len = c->r * sw;
		}
		c->s0 = C; C += c->len;
		x = c->ex; y = c->ey;
	}
	if (nc >= 1024) return bad(g, d->r->step, "the shape has too many moves to ramp along");
	double za = w->z, zb = d->r->zb, ang = d->r->ramp;
	if (ang >= 90 - 1e-9 || za <= zb + 1e-9 || C < 1e-6) {            /* straight down (or up) */
		if (fabs(za - zb) > 1e-9) seg(w, 1, F_Z, 0, 0, zb, 0, 0);
		span(w, ch, nc, 0, C, zb, zb);
		return 0;
	}
	double L = (za - zb) / tan(ang * M_PI / 180);
	bool closed = hypot(ch[nc - 1].ex - ch[0].sx, ch[nc - 1].ey - ch[0].sy) < 1e-6;
	if (closed) {                                         /* round the shape until down, then on to its end */
		if (L / C > 200) return bad(g, d->r->step, "the shape is too short for the ramp (a steeper ramp)");
		double wk = 0;
#define ZW(v) (za + (zb - za) * (v) / L)
		while (L - wk > C + 1e-9) { span(w, ch, nc, 0, C, ZW(wk), ZW(wk + C)); wk += C; }
		span(w, ch, nc, 0, L - wk, ZW(wk), zb);
#undef ZW
		span(w, ch, nc, L - wk, C, zb, zb);
		if (d->r->last) span(w, ch, nc, 0, C, zb, zb);   /* one more round: the ramp flat */
		return 0;
	}
	/* open: forward and back over the first part (back where it began, at the depth), then the path */
	double l = fmin(L / 2, C);
	int legs = 2 * (int)ceil(L / (2 * l) - 1e-9);
	if (legs > 400) return bad(g, d->r->step, "the path is too short for the ramp (a steeper ramp)");
	double W = legs * l;
	for (int k = 0; k < legs; k++)
		span(w, ch, nc, k % 2 ? l : 0, k % 2 ? 0 : l, za + (zb - za) * k * l / W, za + (zb - za) * (k + 1) * l / W);
	span(w, ch, nc, 0, C, zb, zb);
	return 0;
}

static int write_all(gen_t *g, const it_t *it, int ni, out_t *w)
{
	w->it = it;
	for (int i = 0; i < ni; i++) {
		const it_t *m = &it[i];
		if (m->t == IT_MARK) { if (w->marks <= i) { marks_to(w, i + 1); } continue; }
		marks_to(w, i);
		if (m->t == IT_TEXT) { out(w, "%s\n", m->r->txt); continue; }
		if (m->t == IT_SEG) { seg(w, m->g, m->fmt, m->x, m->y, m->z, m->cx, m->cy); continue; }
		/* down: the cut moves after it */
		int last = -1;
		for (int j = i + 1; j < ni; j++) {
			if (it[j].t == IT_MARK) continue;
			if (it[j].t == IT_SEG && it[j].cut) { last = j; continue; }
			break;
		}
		if (last < 0) continue;
		if (down(g, w, m, it, i + 1, last) < 0) return -1;
		marks_to(w, last + 1);
		i = last;
	}
	return 0;
}

int cm_gcode(const cm_prog_t *p, char *o, size_t cap, int *line_of, char *err, size_t errn)
{
	gen_t g;
	memset(&g, 0, sizeof g);
	g.p = p; g.err = err; g.errn = errn;
	if (err && errn) err[0] = 0;
	if (line_of) for (int i = 0; i < CM_MAX; i++) line_of[i] = -1;
	if (p->n < CM_FIXED || p->s[0].kind != CM_START || p->s[1].kind != CM_TOOL || p->s[2].kind != CM_DEPTH) return bad(&g, 0, "the first three steps are missing");
	const cm_step_t *s0 = &p->s[0];
	if (s0->feed <= 0) return bad(&g, 0, "feed must be more than 0");
	if (s0->z <= 0) return bad(&g, 0, "the safe Z must be above the stock top (Z0)");
	g.clear = s0->z; g.feed = s0->feed; g.rpm = s0->rpm;
	g.side = p->comp == 1 ? 1 : p->comp == 2 ? -1 : 0;
	g.cur = 0;
	text(&g, "(custom moves)");
	if (p->comp) text(&g, "(tool comp: %s of the path, by the tool radius)", p->comp == 1 ? "left" : "right");
	text(&g, "G21 G90 G94 G17 G40 G49 G80 F%.0f", s0->feed);
	int r = emit(&g, 0, p->n);
	if (r == 0) {
		g.cur = p->n - 1;
		lift(&g);
		if (s0->rpm > 0) text(&g, "M5");
		text(&g, "M30");
	}
	if (r == 0 && g.oom) { snprintf(err, errn, "the program is too long (fewer passes)"); r = -1; }
	if (r == 0 && p->comp) r = offset_all(&g);
	it_t *it = NULL;
	int ni = r == 0 ? build(&g, &it) : -1;
	if (r == 0 && ni < 0) { snprintf(err, errn, "out of memory"); r = -1; }
	out_t w = { .o = o, .cap = cap, .line_of = line_of };
	if (r == 0) r = write_all(&g, it, ni, &w);
	free(it); free(g.r);
	if (r < 0) return -1;
	if (w.over) { snprintf(err, errn, "the program is too long (fewer passes)"); return -1; }
	return (int)w.n;
}

/* ---- kept between runs: one line per step ---- */
int cm_save(const cm_prog_t *p, const char *path)
{
	char tmp[300];
	snprintf(tmp, sizeof tmp, "%s.new", path);
	FILE *f = fopen(tmp, "w");
	if (!f) return -1;
	fprintf(f, "cmoves 2 %d %u\n", p->comp, p->next_id);
	for (int i = 0; i < p->n; i++) {
		const cm_step_t *s = &p->s[i];
		fprintf(f, "%d %u %d %d %d %d %d %u %d %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f\n",
			s->kind, s->id, s->dir, s->turn, s->rapid, s->mode, s->lift, s->target, s->tool,
			s->len, s->ang, s->x, s->y, s->z, s->r, s->sweep, s->ramp, s->zstep, s->final, s->depth, s->peck, s->rz, s->feed, s->rpm);
	}
	fclose(f);
	return rename(tmp, path);
}

static void fix(cm_step_t *s, int dir, int turn, int rapid, int mode)
{
	s->dir = (int8_t)(dir & 3); s->turn = turn > 0 ? 1 : -1; s->rapid = rapid != 0; s->mode = (uint8_t)(mode < 0 || mode > 2 ? 0 : mode);
}

/* the list from before the redesign (start step with the cut Z, ramp in, repeat by count):
 * the start becomes the three fixed steps, ramps go, a repeat's count becomes its final Z */
static int load_v1(FILE *f, cm_prog_t *q)
{
	unsigned nid;
	if (fscanf(f, "%d %u", &q->comp, &nid) != 2) return -1;
	cm_init(q);
	for (int i = 0; i < CM_FIXED; i++) q->s[i].id = (uint16_t)(nid + i);   /* above the old ids */
	q->next_id = (uint16_t)(nid + CM_FIXED);
	int n = 0;
	while (q->n < CM_MAX) {
		cm_step_t o; memset(&o, 0, sizeof o);
		int kind, dir, turn, rapid, mode, count, tool; unsigned id, target;
		double depth, width;
		if (fscanf(f, "%d %u %d %d %d %d %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %u %d %lf %lf %lf %d", &kind, &id, &dir, &turn, &rapid, &mode,
			&o.len, &o.ang, &o.x, &o.y, &o.z, &o.r, &o.sweep, &depth, &width, &o.ramp, &target, &count, &o.zstep,
			&o.feed, &o.rpm, &tool) != 22) break;
		if (n++ == 0) {
			if (kind != 0) return -1;
			cm_step_t *s0 = &q->s[0], *s1 = &q->s[1], *s2 = &q->s[2];
			s0->x = o.x; s0->y = o.y; s0->feed = o.feed; s0->rpm = o.rpm;
			s1->tool = tool >= 1 && tool <= NTOOLS ? tool : 1;
			if (o.z < 0) s2->z = o.z;
			continue;
		}
		cm_step_t s = cm_new(q, CM_LINE);
		s.id = (uint16_t)id;
		fix(&s, dir, turn, rapid, mode);
		switch (kind) {
		case 1: s.kind = CM_LINE; s.len = o.len; break;
		case 2: s.kind = CM_ANGLE; s.ang = o.ang; s.len = o.len; s.x = o.x; s.y = o.y; break;
		case 3: s.kind = CM_ARC; s.r = o.r; s.sweep = o.sweep; break;
		case 5:
			s.kind = CM_REPEAT; s.target = (uint16_t)target; s.zstep = fabs(o.zstep) > 0 ? fabs(o.zstep) : 1;
			s.final = q->s[2].z - (count > 0 ? count : 1) * s.zstep; s.ramp = q->s[2].ramp;
			if (cm_index(q, s.target) < CM_FIXED) continue;   /* it repeated a ramp in: gone */
			break;
		default: continue;                                    /* ramp in */
		}
		q->s[q->n++] = s;
		if (s.id >= q->next_id) q->next_id = (uint16_t)(s.id + 1);
	}
	return 0;
}

int cm_load(cm_prog_t *p, const char *path)
{
	FILE *f = fopen(path, "r");
	if (!f) return -1;
	static cm_prog_t q;
	memset(&q, 0, sizeof q);
	int ver = 0;
	if (fscanf(f, "cmoves %d", &ver) != 1) { fclose(f); return -1; }
	if (ver == 1) {
		int r = load_v1(f, &q);
		fclose(f);
		if (r) return -1;
		if (q.comp < 0 || q.comp > 2) q.comp = 0;
		*p = q;
		return 0;
	}
	unsigned nid;
	if (ver != 2 || fscanf(f, "%d %u", &q.comp, &nid) != 2) { fclose(f); return -1; }
	q.next_id = (uint16_t)nid;
	while (q.n < CM_MAX) {
		cm_step_t *s = &q.s[q.n];
		int kind, dir, turn, rapid, mode, lift, tool; unsigned id, target;
		if (fscanf(f, "%d %u %d %d %d %d %d %u %d %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf",
			&kind, &id, &dir, &turn, &rapid, &mode, &lift, &target, &tool,
			&s->len, &s->ang, &s->x, &s->y, &s->z, &s->r, &s->sweep, &s->ramp, &s->zstep, &s->final, &s->depth, &s->peck, &s->rz, &s->feed, &s->rpm) != 24) break;
		if (kind < 0 || kind >= CM__N) break;
		if (q.n < CM_FIXED ? kind != q.n : (kind == CM_START || kind == CM_DEPTH)) break;   /* the fixed three first, and only there */
		s->kind = (uint8_t)kind; s->id = (uint16_t)id; fix(s, dir, turn, rapid, mode);
		s->lift = lift != 0; s->target = (uint16_t)target; s->tool = tool;
		if (s->id >= q.next_id) q.next_id = (uint16_t)(s->id + 1);
		q.n++;
	}
	fclose(f);
	if (q.n < CM_FIXED) return -1;
	if (q.comp < 0 || q.comp > 2) q.comp = 0;
	*p = q;
	return 0;
}
