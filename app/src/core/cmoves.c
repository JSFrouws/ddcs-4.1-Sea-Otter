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

/* ---- G-code ---- */
typedef struct {
	const cm_prog_t *p;
	char *o; size_t cap, n; int line; bool over;
	double x, y, z, feed;
	double sx[CM_MAX], sy[CM_MAX], sz[CM_MAX];   /* where each step began (first time) */
	int *line_of;
	bool comp_on, comp_wait;     /* G41/G42 active; or waiting for the first line to enter */
	char *err; size_t errn;
} gen_t;

static void out(gen_t *g, const char *fmt, ...)
{
	if (g->over) return;
	va_list ap;
	va_start(ap, fmt);
	int k = vsnprintf(g->o + g->n, g->cap - g->n, fmt, ap);
	va_end(ap);
	if (k < 0 || (size_t)k >= g->cap - g->n) { g->over = true; return; }
	g->n += (size_t)k; g->line++;
}

static int bad(gen_t *g, int i, const char *why)
{
	snprintf(g->err, g->errn, "Step %d: %s", i, why);
	return -1;
}

static double safe(void) { return SET.safe_z; }

/* comp: G40 before a ramp or a lift, entered again on the next cutting line */
static void comp_off(gen_t *g) { if (g->comp_on) { out(g, "G40\n"); g->comp_on = false; g->comp_wait = true; } }

static int comp_enter(gen_t *g, int i, bool arc)
{
	if (!g->comp_wait) return 0;
	if (arc) return bad(g, i, "with tool compensation the cut must start with a line (to lead in)");
	out(g, "G%d D%d\n", g->p->comp == 1 ? 41 : 42, g->p->s[0].tool);
	g->comp_wait = false; g->comp_on = true;
	return 0;
}

static int line(gen_t *g, int i, double x, double y, double z, bool rapid)
{
	if (!rapid && (fabs(x - g->x) > 1e-9 || fabs(y - g->y) > 1e-9) && comp_enter(g, i, false) < 0) return -1;
	out(g, "%s X%.4f Y%.4f Z%.4f\n", rapid ? "G0" : "G1", x, y, z);
	g->x = x; g->y = y; g->z = z;
	return 0;
}

static int emit(gen_t *g, int from, int to, int depth);

static int step(gen_t *g, int i, int depth)
{
	const cm_step_t *s = &g->p->s[i];
	if (depth == 0) { g->sx[i] = g->x; g->sy[i] = g->y; g->sz[i] = g->z; if (g->line_of) g->line_of[i] = g->line; }
	int d = s->dir & 3;
	switch (s->kind) {
	case CM_LINE:
		if (s->len <= 0) return bad(g, i, "length must be more than 0");
		return line(g, i, g->x + DX[d] * s->len, g->y + DY[d] * s->len, g->z, s->rapid);
	case CM_ANGLE: {
		double x = s->x, y = s->y;
		if (s->mode == CM_BY_ANGLE) {
			if (s->len <= 0) return bad(g, i, "length must be more than 0");
			x = g->x + s->len * cos(s->ang * M_PI / 180); y = g->y + s->len * sin(s->ang * M_PI / 180);
		} else if (s->mode == CM_TO_REL) { x = g->x + s->x; y = g->y + s->y; }
		if (hypot(x - g->x, y - g->y) < 1e-6) return bad(g, i, "ends where it starts");
		return line(g, i, x, y, g->z, s->rapid);
	}
	case CM_ARC: {
		if (s->r <= 0) return bad(g, i, "radius must be more than 0");
		if (s->sweep <= 0 || s->sweep > 360) return bad(g, i, "arc angle must be 1 - 360 degrees");
		if (comp_enter(g, i, true) < 0) return -1;
		int t = s->turn > 0 ? 1 : -1;
		double cx = g->x - t * DY[d] * s->r, cy = g->y + t * DX[d] * s->r;   /* the centre: left or right of the start direction */
		double a = t * s->sweep * M_PI / 180, vx = g->x - cx, vy = g->y - cy;
		double ex = cx + vx * cos(a) - vy * sin(a), ey = cy + vx * sin(a) + vy * cos(a);
		if (s->sweep >= 360) { ex = g->x; ey = g->y; }
		out(g, "G%d X%.4f Y%.4f Z%.4f I%.4f J%.4f\n", t > 0 ? 3 : 2, ex, ey, g->z + s->z, cx - g->x, cy - g->y);
		g->x = ex; g->y = ey; g->z += s->z;
		return 0;
	}
	case CM_RAMP: {
		if (s->depth <= 0 || s->width <= 0) return bad(g, i, "depth and width must be more than 0");
		if (s->ramp <= 0 || s->ramp > 45) return bad(g, i, "the ramp angle must be 0.1 - 45 degrees");
		comp_off(g);
		int n = (int)ceil(s->depth / (s->width * tan(s->ramp * M_PI / 180)) - 1e-9);
		if (n > 2000) return bad(g, i, "too many zig-zags: wider, steeper or less deep");
		double x0 = g->x, y0 = g->y, z0 = g->z;
		for (int k = 1; k <= n; k++) {
			double f = k % 2 ? s->width : 0;
			out(g, "G1 X%.4f Y%.4f Z%.4f\n", x0 + DX[d] * f, y0 + DY[d] * f, z0 - s->depth * k / n);
		}
		if (n % 2) out(g, "G1 X%.4f Y%.4f\n", x0, y0);     /* back to where it began, at the depth */
		g->x = x0; g->y = y0; g->z = z0 - s->depth;
		return 0;
	}
	case CM_REPEAT: {
		if (depth > 0) return bad(g, i, "a repeat inside a repeated range is not supported");
		int t = cm_index(g->p, s->target);
		if (t < 1 || t >= i) return bad(g, i, "repeat: the first step must be before it");
		if (s->count < 1 || s->count > 500) return bad(g, i, "repeat 1 - 500 times");
		for (int k = 1; k <= s->count; k++) {
			double zt = g->sz[t] + k * s->zstep;
			if (hypot(g->x - g->sx[t], g->y - g->sy[t]) < 1e-6) {
				out(g, "G1 Z%.4f\n", zt);                    /* closed: straight down at the same point */
			} else {                                          /* open: up, across, down */
				comp_off(g);
				double up = fmax(fmax(g->z, safe()), zt);
				out(g, "G0 Z%.4f\n", up);
				out(g, "G0 X%.4f Y%.4f\n", g->sx[t], g->sy[t]);
				double near = fmin(fmax(g->sz[t] + (k - 1) * s->zstep, zt) + 0.5, up);
				if (near > zt + 1e-9) out(g, "G0 Z%.4f\n", near);
				out(g, "G1 Z%.4f\n", zt);
			}
			g->x = g->sx[t]; g->y = g->sy[t]; g->z = zt;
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

int cm_gcode(const cm_prog_t *p, char *o, size_t cap, int *line_of, char *err, size_t errn)
{
	static gen_t g;
	memset(&g, 0, sizeof g);
	g.p = p; g.o = o; g.cap = cap; g.line_of = line_of; g.err = err; g.errn = errn;
	if (err && errn) err[0] = 0;
	if (line_of) for (int i = 0; i < CM_MAX; i++) line_of[i] = -1;
	const cm_step_t *s0 = &p->s[0];
	if (p->n < 1 || s0->kind != CM_START) return bad(&g, 0, "no start");
	if (s0->feed <= 0) return bad(&g, 0, "feed must be more than 0");
	if (p->comp && (s0->tool < 1 || s0->tool > NTOOLS)) return bad(&g, 0, "tool compensation needs the tool (T1 - T12)");
	if (line_of) line_of[0] = 0;
	out(&g, "(custom moves)\n");
	if (p->comp) out(&g, "(cutter comp: compensate)\n");
	out(&g, "G21 G90 G94 G17 G40 G49 G80 F%.0f\n", s0->feed);
	if (s0->rpm > 0) out(&g, "S%.0f M3\n", s0->rpm);
	out(&g, "G0 Z%.4f\n", fmax(safe(), s0->z));
	out(&g, "G0 X%.4f Y%.4f\n", s0->x, s0->y);
	if (s0->z < safe()) {
		if (s0->z < 0) { out(&g, "G0 Z%.4f\n", fmin(0.5, safe())); out(&g, "G1 Z%.4f\n", s0->z); }
		else out(&g, "G0 Z%.4f\n", s0->z);
	}
	g.x = s0->x; g.y = s0->y; g.z = s0->z; g.feed = s0->feed;
	g.comp_wait = p->comp != 0;
	g.sx[0] = g.x; g.sy[0] = g.y; g.sz[0] = g.z;
	if (emit(&g, 1, p->n, 0) < 0) return -1;
	out(&g, "G0 Z%.4f\n", fmax(safe(), g.z));
	if (g.comp_on) out(&g, "G40\n");
	if (s0->rpm > 0) out(&g, "M5\n");
	out(&g, "M30\n");
	if (g.over) { snprintf(err, errn, "the program is too long (fewer repeats)"); return -1; }
	return (int)g.n;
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
