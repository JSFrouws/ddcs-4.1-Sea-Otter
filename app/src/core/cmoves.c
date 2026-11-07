/* Custom moves: the step list and its G-code (see cmoves.h). */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cmoves.h"
#include "settings.h"

const char *const CM_NAMES[CM__N] = { "Start", "Line", "Angled line", "Arc", "Ramp in", "Repeat" };
const char *const CM_DIRS[4] = { "X+", "Y+", "X-", "Y-" };
static const double DX[4] = { 1, 0, -1, 0 }, DY[4] = { 0, 1, 0, -1 };

void cm_init(cm_prog_t *p)
{
	memset(p, 0, sizeof *p);
	p->next_id = 1;
	cm_step_t s = cm_new(p, CM_START);
	p->s[0] = s; p->n = 1;
}

cm_step_t cm_new(cm_prog_t *p, int kind)
{
	cm_step_t s;
	memset(&s, 0, sizeof s);
	s.kind = (uint8_t)kind; s.id = p->next_id++;
	s.dir = CM_XP; s.turn = 1;
	s.len = 10; s.ang = 45; s.r = 10; s.sweep = 90;
	s.depth = 1; s.width = 10; s.ramp = 5;
	s.count = 1; s.zstep = -1;
	if (kind == CM_START) { s.z = 0; s.feed = 600; s.rpm = 0; s.tool = 1; }
	return s;
}

int cm_index(const cm_prog_t *p, uint16_t id)
{
	for (int i = 0; i < p->n; i++) if (p->s[i].id == id) return i;
	return -1;
}

bool cm_insert(cm_prog_t *p, int at, const cm_step_t *s)
{
	if (p->n >= CM_MAX || at < 1 || at > p->n || s->kind == CM_START) return false;
	memmove(&p->s[at + 1], &p->s[at], (size_t)(p->n - at) * sizeof p->s[0]);
	p->s[at] = *s; p->n++;
	return true;
}

void cm_remove(cm_prog_t *p, int i)
{
	if (i < 1 || i >= p->n) return;
	uint16_t id = p->s[i].id;
	memmove(&p->s[i], &p->s[i + 1], (size_t)(p->n - i - 1) * sizeof p->s[0]);
	p->n--;
	for (int k = p->n - 1; k >= 1; k--)                  /* a repeat of the removed step has nothing to repeat */
		if (p->s[k].kind == CM_REPEAT && p->s[k].target == id) cm_remove(p, k);
}

void cm_describe(const cm_prog_t *p, int i, char *o, size_t n)
{
	const cm_step_t *s = &p->s[i];
	switch (s->kind) {
	case CM_START: snprintf(o, n, "Start X%.3f Y%.3f Z%.3f  F%.0f%s", s->x, s->y, s->z, s->feed, s->rpm > 0 ? "  spindle" : ""); break;
	case CM_LINE: snprintf(o, n, "Line %s %.3f%s", CM_DIRS[s->dir & 3], s->len, s->rapid ? "  rapid" : ""); break;
	case CM_ANGLE:
		if (s->mode == CM_BY_ANGLE) snprintf(o, n, "Angled %.1f deg  %.3f%s", s->ang, s->len, s->rapid ? "  rapid" : "");
		else snprintf(o, n, "To %s X%.3f Y%.3f%s", s->mode == CM_TO_ABS ? "abs" : "rel", s->x, s->y, s->rapid ? "  rapid" : "");
		break;
	case CM_ARC: snprintf(o, n, "Arc %s %s R%.3f %.0f deg%s", CM_DIRS[s->dir & 3], s->turn > 0 ? "left" : "right", s->r, s->sweep, s->z != 0 ? "  +Z" : ""); break;
	case CM_RAMP: snprintf(o, n, "Ramp in %.3f along %s, %.1f wide, max %.1f deg", s->depth, CM_DIRS[s->dir & 3], s->width, s->ramp); break;
	case CM_REPEAT: {
		int t = cm_index(p, s->target);
		snprintf(o, n, "Repeat %d-%d  x%d  Z %+.3f/pass", t, i - 1, s->count, s->zstep);
		break;
	}
	default: snprintf(o, n, "?");
	}
}

/* ---- G-code ----
 * Two passes. The steps first become a list of records: text lines, step marks, and moves
 * in work coordinates as programmed. With tool compensation the cutting moves (feed lines
 * and arcs in XY) are then offset by the tool radius (owner, local-78: "a square becomes an
 * offset square, 0,0 itself is not a point the tool reaches"):
 *   - each line moves sideways, each arc gets a radius R larger or smaller;
 *   - where two moves meet at a corner they are lengthened or shortened to their
 *     intersection (a mitre); an outside corner too sharp for that is rounded around it;
 *   - a closed shape (it ends where it began) is offset all round, its start included; an
 *     open one is shifted sideways, start and end included;
 *   - the moves between cuts (going to the start, plunges, ramps, the returns of a repeat)
 *     follow: they end on the offset start of the cut that comes next.
 * No G41/G42 is used, so nothing depends on Settings > G-code. */
enum { RT_TEXT, RT_MARK, RT_MOVE };
enum { F_XYZ, F_XY, F_Z };
typedef struct {
	uint8_t t, g, fmt; bool cut, pre, post;   /* pre / post: a rounded corner before / after it */
	int step;
	double x0, y0, x, y, z, cx, cy;          /* as programmed: start, end, arc centre */
	double ox0, oy0, ox, oy;                 /* offset start / end (cut moves, with comp) */
	char txt[48];
} rec_t;

typedef struct {
	const cm_prog_t *p;
	rec_t *r; int n, cap; bool oom;
	int cur;                     /* the step being generated (errors name it) */
	double x, y, z, feed;
	double sx[CM_MAX], sy[CM_MAX], sz[CM_MAX];   /* where each step began (first time) */
	char *err; size_t errn;
} gen_t;

static rec_t *rec(gen_t *g, int t)
{
	if (g->n == g->cap) {
		int nc = g->cap ? g->cap * 2 : 256;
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
static void move(gen_t *g, int gc, int fmt, double x, double y, double z, double cx, double cy)
{
	rec_t *r = rec(g, RT_MOVE);
	if (!r) return;
	r->g = (uint8_t)gc; r->fmt = (uint8_t)fmt;
	r->x0 = g->x; r->y0 = g->y; r->x = x; r->y = y; r->z = z; r->cx = cx; r->cy = cy;
	r->cut = fmt != F_Z && gc >= 1 && (gc >= 2 || hypot(x - g->x, y - g->y) > 1e-9);
	g->x = x; g->y = y; g->z = z;
}

static int bad(gen_t *g, int i, const char *why)
{
	if (g->err && g->errn) snprintf(g->err, g->errn, "Step %d: %s", i, why);
	return -1;
}

static double safe(void) { return SET.safe_z; }

static int emit(gen_t *g, int from, int to, int depth);

/* a ramp's zig-zag is not a cut: it is the way down, and it follows the cut after it */
static void ramp_move(gen_t *g, double x, double y, double z, int fmt)
{
	move(g, 1, fmt, x, y, z, 0, 0);
	g->r[g->n - 1].cut = false;
}

static int step(gen_t *g, int i, int depth)
{
	const cm_step_t *s = &g->p->s[i];
	g->cur = i;
	if (depth == 0) { g->sx[i] = g->x; g->sy[i] = g->y; g->sz[i] = g->z; rec_t *m = rec(g, RT_MARK); if (m) m->step = i; }
	int d = s->dir & 3;
	switch (s->kind) {
	case CM_LINE:
		if (s->len <= 0) return bad(g, i, "length must be more than 0");
		move(g, s->rapid ? 0 : 1, F_XYZ, g->x + DX[d] * s->len, g->y + DY[d] * s->len, g->z, 0, 0);
		return 0;
	case CM_ANGLE: {
		double x = s->x, y = s->y;
		if (s->mode == CM_BY_ANGLE) {
			if (s->len <= 0) return bad(g, i, "length must be more than 0");
			x = g->x + s->len * cos(s->ang * M_PI / 180); y = g->y + s->len * sin(s->ang * M_PI / 180);
		} else if (s->mode == CM_TO_REL) { x = g->x + s->x; y = g->y + s->y; }
		if (hypot(x - g->x, y - g->y) < 1e-6) return bad(g, i, "ends where it starts");
		move(g, s->rapid ? 0 : 1, F_XYZ, x, y, g->z, 0, 0);
		return 0;
	}
	case CM_ARC: {
		if (s->r <= 0) return bad(g, i, "radius must be more than 0");
		if (s->sweep <= 0 || s->sweep > 360) return bad(g, i, "arc angle must be 1 - 360 degrees");
		int t = s->turn > 0 ? 1 : -1;
		double cx = g->x - t * DY[d] * s->r, cy = g->y + t * DX[d] * s->r;   /* the centre: left or right of the start direction */
		double a = t * s->sweep * M_PI / 180, vx = g->x - cx, vy = g->y - cy;
		double ex = cx + vx * cos(a) - vy * sin(a), ey = cy + vx * sin(a) + vy * cos(a);
		if (s->sweep >= 360) { ex = g->x; ey = g->y; }
		move(g, t > 0 ? 3 : 2, F_XYZ, ex, ey, g->z + s->z, cx, cy);
		return 0;
	}
	case CM_RAMP: {
		if (s->depth <= 0 || s->width <= 0) return bad(g, i, "depth and width must be more than 0");
		if (s->ramp <= 0 || s->ramp > 45) return bad(g, i, "the ramp angle must be 0.1 - 45 degrees");
		int n = (int)ceil(s->depth / (s->width * tan(s->ramp * M_PI / 180)) - 1e-9);
		if (n > 2000) return bad(g, i, "too many zig-zags: wider, steeper or less deep");
		double x0 = g->x, y0 = g->y, z0 = g->z;
		for (int k = 1; k <= n; k++) {
			double f = k % 2 ? s->width : 0;
			ramp_move(g, x0 + DX[d] * f, y0 + DY[d] * f, z0 - s->depth * k / n, F_XYZ);
		}
		if (n % 2) ramp_move(g, x0, y0, g->z, F_XY);     /* back to where it began, at the depth */
		return 0;
	}
	case CM_REPEAT: {
		if (depth > 0) return bad(g, i, "a repeat inside a repeated range is not supported");
		int t = cm_index(g->p, s->target);
		if (t < 1 || t >= i) return bad(g, i, "repeat: the first step must be before it");
		if (s->count < 1 || s->count > 500) return bad(g, i, "repeat 1 - 500 times");
		for (int k = 1; k <= s->count; k++) {
			double zt = g->sz[t] + k * s->zstep;
			g->cur = i;
			if (hypot(g->x - g->sx[t], g->y - g->sy[t]) < 1e-6) {
				move(g, 1, F_Z, g->x, g->y, zt, 0, 0);          /* closed: straight down at the same point */
			} else {                                          /* open: up, across, down */
				double up = fmax(fmax(g->z, safe()), zt);
				move(g, 0, F_Z, g->x, g->y, up, 0, 0);
				move(g, 0, F_XY, g->sx[t], g->sy[t], up, 0, 0);
				double near = fmin(fmax(g->sz[t] + (k - 1) * s->zstep, zt) + 0.5, up);
				if (near > zt + 1e-9) move(g, 0, F_Z, g->x, g->y, near, 0, 0);
				move(g, 1, F_Z, g->x, g->y, zt, 0, 0);
			}
			if (emit(g, t, i, depth + 1) < 0) return -1;
		}
		return 0;
	}
	}
	return 0;
}

static int emit(gen_t *g, int from, int to, int depth)
{
	for (int i = from; i < to; i++) if (step(g, i, depth) < 0) return -1;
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
static int join(gen_t *g, rec_t *a, rec_t *b, int side, double R)
{
	double ex = a->ox, ey = a->oy, sx = b->ox0, sy = b->oy0;
	if (hypot(ex - sx, ey - sy) < 1e-7) { b->ox0 = ex; b->oy0 = ey; return 0; }   /* tangent */
	double vx = a->x, vy = a->y, px[2], py[2];
	int n = meet(a, b, px, py), best = -1;
	double bd = 1e18;
	for (int k = 0; k < n; k++) { double dd = hypot(px[k] - vx, py[k] - vy); if (dd < bd) { bd = dd; best = k; } }
	double ax, ay, bx, by;
	tangent(a, true, &ax, &ay); tangent(b, false, &bx, &by);
	bool outside = cross2(ax, ay, bx, by) * side < 0;      /* turning away from the tool's side */
	if (best >= 0 && bd <= 4 * R + 1e-9) {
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

static int offset_all(gen_t *g, double R, int side)
{
	for (int i = 0; i < g->n; i++) {
		rec_t *m = &g->r[i];
		if (m->t != RT_MOVE || !m->cut) continue;
		if (m->g == 1) {
			double ux = m->x - m->x0, uy = m->y - m->y0, l = hypot(ux, uy);
			double nx = -uy / l * side * R, ny = ux / l * side * R;
			m->ox0 = m->x0 + nx; m->oy0 = m->y0 + ny; m->ox = m->x + nx; m->oy = m->y + ny;
		} else {
			double t = m->g == 3 ? 1 : -1, r = hypot(m->x0 - m->cx, m->y0 - m->cy), r2 = r - side * t * R;
			if (r2 <= 1e-6) return bad(g, m->step, "the arc radius is not more than the tool radius");
			double k = r2 / r, re = hypot(m->x - m->cx, m->y - m->cy);
			m->ox0 = m->cx + (m->x0 - m->cx) * k; m->oy0 = m->cy + (m->y0 - m->cy) * k;
			m->ox = m->cx + (m->x - m->cx) * (r2 / re); m->oy = m->cy + (m->y - m->cy) * (r2 / re);
		}
	}
	/* chains: cut moves in a row (step marks between them don't break one) */
	for (int i = 0; i < g->n; ) {
		if (g->r[i].t != RT_MOVE || !g->r[i].cut) { i++; continue; }
		int first = i, last = i, prev = i;
		for (int j = i + 1; j < g->n; j++) {
			if (g->r[j].t == RT_MARK) continue;
			if (g->r[j].t != RT_MOVE || !g->r[j].cut) break;
			if (join(g, &g->r[prev], &g->r[j], side, R) < 0) return -1;
			prev = last = j;
		}
		rec_t *f = &g->r[first], *l = &g->r[last];
		if (hypot(l->x - f->x0, l->y - f->y0) < 1e-6 && (first != last || f->g != 1)) {   /* closed: the corner where it began too */
			if (first == last) { /* one full circle: nothing to join */ }
			else {
				if (join(g, l, f, side, R) < 0) return -1;
				if (f->pre) { f->pre = false; l->post = true; }   /* the closing corner is rounded at the end, not before the start */
			}
		}
		for (int j = first; j <= last; j++) if (g->r[j].t == RT_MOVE && !still_valid(&g->r[j])) return bad(g, g->r[j].step, "too short for the tool radius");
		i = last + 1;
	}
	return 0;
}

/* ---- the text ---- */
typedef struct { char *o; size_t cap, n; int line; bool over; } out_t;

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

static void write_all(gen_t *g, out_t *w, int *line_of, bool comp, double R)
{
	/* for the moves between cuts: the chain before (A) and after (B) each record */
	int *A = malloc(sizeof(int) * (size_t)g->n), *B = malloc(sizeof(int) * (size_t)g->n);
	if (!A || !B) { free(A); free(B); w->over = true; return; }
	int last = -1;
	for (int i = 0; i < g->n; i++) { A[i] = last; if (g->r[i].t == RT_MOVE && g->r[i].cut) last = i; }
	int next = -1;
	for (int i = g->n - 1; i >= 0; i--) {
		if (g->r[i].t == RT_MOVE && g->r[i].cut) {           /* the first cut of the chain this one is in */
			int k = i;
			for (int j = i - 1; j >= 0; j--) { if (g->r[j].t == RT_MARK) continue; if (g->r[j].t == RT_MOVE && g->r[j].cut) k = j; else break; }
			next = k;
		}
		B[i] = next;
	}
	double cx = 0, cy = 0;
	for (int i = 0; i < g->n; i++) {
		rec_t *m = &g->r[i];
		if (m->t == RT_TEXT) { out(w, "%s\n", m->txt); continue; }
		if (m->t == RT_MARK) { if (line_of && line_of[m->step] < 0) line_of[m->step] = w->line; continue; }
		if (m->fmt == F_Z) { out(w, "G%d Z%.4f\n", m->g, m->z); continue; }
		double x = m->x, y = m->y;
		if (comp && m->cut) {
			if (m->pre) {                                    /* round an outside corner too sharp to mitre */
				double tx, ty, ux, uy;
				tangent(&g->r[A[i]], true, &tx, &ty); tangent(m, false, &ux, &uy);
				out(w, "G%d X%.4f Y%.4f Z%.4f I%.4f J%.4f\n", cross2(tx, ty, ux, uy) > 0 ? 3 : 2, m->ox0, m->oy0, g->r[A[i]].z, m->x0 - cx, m->y0 - cy);
				cx = m->ox0; cy = m->oy0;
			}
			if (m->g == 1) out(w, "G1 X%.4f Y%.4f Z%.4f\n", m->ox, m->oy, m->z);
			else out(w, "G%d X%.4f Y%.4f Z%.4f I%.4f J%.4f\n", m->g, m->ox, m->oy, m->z, m->cx - cx, m->cy - cy);
			cx = m->ox; cy = m->oy;
			if (m->post) {                                   /* the closing corner of a closed shape */
				int f = i;                                   /* its first cut */
				for (int j = i - 1; j >= 0; j--) { if (g->r[j].t == RT_MARK) continue; if (g->r[j].t == RT_MOVE && g->r[j].cut) f = j; else break; }
				double tx, ty, ux, uy;
				tangent(m, true, &tx, &ty); tangent(&g->r[f], false, &ux, &uy);
				out(w, "G%d X%.4f Y%.4f Z%.4f I%.4f J%.4f\n", cross2(tx, ty, ux, uy) > 0 ? 3 : 2, g->r[f].ox0, g->r[f].oy0, m->z, m->x - cx, m->y - cy);
				cx = g->r[f].ox0; cy = g->r[f].oy0;
			}
			continue;
		}
		if (comp) {                                          /* between cuts: follow the offset */
			const rec_t *a = A[i] >= 0 ? &g->r[A[i]] : NULL, *b = B[i] >= 0 ? &g->r[B[i]] : NULL;
			if (b) { x += b->ox0 - b->x0; y += b->oy0 - b->y0; }   /* they lead into the next cut */
			else if (a) { x += a->ox - a->x; y += a->oy - a->y; }
		}
		if (m->g >= 2) out(w, "G%d X%.4f Y%.4f Z%.4f I%.4f J%.4f\n", m->g, x, y, m->z, m->cx - cx, m->cy - cy);
		else if (m->fmt == F_XY) out(w, "G%d X%.4f Y%.4f\n", m->g, x, y);
		else out(w, "G%d X%.4f Y%.4f Z%.4f\n", m->g, x, y, m->z);
		cx = x; cy = y;
	}
	(void)R;
	free(A); free(B);
}

int cm_gcode(const cm_prog_t *p, char *o, size_t cap, int *line_of, char *err, size_t errn)
{
	gen_t g;
	memset(&g, 0, sizeof g);
	g.p = p; g.err = err; g.errn = errn;
	if (err && errn) err[0] = 0;
	if (line_of) for (int i = 0; i < CM_MAX; i++) line_of[i] = -1;
	const cm_step_t *s0 = &p->s[0];
	if (p->n < 1 || s0->kind != CM_START) return bad(&g, 0, "no start");
	if (s0->feed <= 0) return bad(&g, 0, "feed must be more than 0");
	double R = 0;
	if (p->comp) {
		if (s0->tool < 1 || s0->tool > NTOOLS) return bad(&g, 0, "tool compensation needs the tool (T1 - T12)");
		R = WD.tool[s0->tool - 1].dia / 2;
		if (R <= 0) return bad(&g, 0, "tool compensation: the tool has no diameter (Tools)");
	}
	rec_t *m0 = rec(&g, RT_MARK); if (m0) m0->step = 0;
	text(&g, "(custom moves)");
	if (p->comp) text(&g, "(tool comp: %s of the path, R%.3f)", p->comp == 1 ? "left" : "right", R);
	text(&g, "G21 G90 G94 G17 G40 G49 G80 F%.0f", s0->feed);
	if (s0->rpm > 0) text(&g, "S%.0f M3", s0->rpm);
	g.x = s0->x; g.y = s0->y; g.z = fmax(safe(), s0->z);
	move(&g, 0, F_Z, g.x, g.y, g.z, 0, 0);
	move(&g, 0, F_XY, s0->x, s0->y, g.z, 0, 0);
	if (s0->z < safe()) {
		if (s0->z < 0) { move(&g, 0, F_Z, g.x, g.y, fmin(0.5, safe()), 0, 0); move(&g, 1, F_Z, g.x, g.y, s0->z, 0, 0); }
		else move(&g, 0, F_Z, g.x, g.y, s0->z, 0, 0);
	}
	g.feed = s0->feed;
	g.sx[0] = g.x; g.sy[0] = g.y; g.sz[0] = g.z;
	int r = emit(&g, 1, p->n, 0);
	if (r == 0) {
		g.cur = p->n - 1;
		move(&g, 0, F_Z, g.x, g.y, fmax(safe(), g.z), 0, 0);
		if (s0->rpm > 0) text(&g, "M5");
		text(&g, "M30");
	}
	if (r == 0 && g.oom) { snprintf(err, errn, "the program is too long (fewer repeats)"); r = -1; }
	if (r == 0 && p->comp) r = offset_all(&g, R, p->comp == 1 ? 1 : -1);
	if (r < 0) { free(g.r); return -1; }
	out_t w = { .o = o, .cap = cap };
	write_all(&g, &w, line_of, p->comp != 0, R);
	free(g.r);
	if (w.over) { snprintf(err, errn, "the program is too long (fewer repeats)"); return -1; }
	return (int)w.n;
}

/* ---- kept between runs: one line per step ---- */
int cm_save(const cm_prog_t *p, const char *path)
{
	char tmp[300];
	snprintf(tmp, sizeof tmp, "%s.new", path);
	FILE *f = fopen(tmp, "w");
	if (!f) return -1;
	fprintf(f, "cmoves 1 %d %u\n", p->comp, p->next_id);
	for (int i = 0; i < p->n; i++) {
		const cm_step_t *s = &p->s[i];
		fprintf(f, "%d %u %d %d %d %d %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %u %d %.6f %.6f %.6f %d\n",
			s->kind, s->id, s->dir, s->turn, s->rapid, s->mode, s->len, s->ang, s->x, s->y, s->z, s->r, s->sweep,
			s->depth, s->width, s->ramp, s->target, s->count, s->zstep, s->feed, s->rpm, s->tool);
	}
	fclose(f);
	return rename(tmp, path);
}

int cm_load(cm_prog_t *p, const char *path)
{
	FILE *f = fopen(path, "r");
	if (!f) return -1;
	cm_prog_t q;
	memset(&q, 0, sizeof q);
	unsigned nid;
	if (fscanf(f, "cmoves 1 %d %u", &q.comp, &nid) != 2) { fclose(f); return -1; }
	q.next_id = (uint16_t)nid;
	while (q.n < CM_MAX) {
		cm_step_t *s = &q.s[q.n];
		int kind, dir, turn, rapid, mode, count, tool; unsigned id, target;
		if (fscanf(f, "%d %u %d %d %d %d %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %u %d %lf %lf %lf %d", &kind, &id, &dir, &turn, &rapid, &mode,
			&s->len, &s->ang, &s->x, &s->y, &s->z, &s->r, &s->sweep, &s->depth, &s->width, &s->ramp, &target, &count, &s->zstep,
			&s->feed, &s->rpm, &tool) != 22) break;
		if (kind < 0 || kind >= CM__N || (q.n == 0) != (kind == CM_START)) break;
		s->kind = (uint8_t)kind; s->id = (uint16_t)id; s->dir = (int8_t)(dir & 3); s->turn = turn > 0 ? 1 : -1;
		s->rapid = rapid; s->mode = (uint8_t)(mode < 0 || mode > 2 ? 0 : mode); s->target = (uint16_t)target; s->count = count; s->tool = tool;
		if (s->id >= q.next_id) q.next_id = (uint16_t)(s->id + 1);
		q.n++;
	}
	fclose(f);
	if (q.n < 1) return -1;
	if (q.comp < 0 || q.comp > 2) q.comp = 0;
	*p = q;
	return 0;
}
