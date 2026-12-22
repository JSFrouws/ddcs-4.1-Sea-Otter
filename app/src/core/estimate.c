#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "estimate.h"
#include "machine.h"
#include "motion.h"
#include "settings.h"

static const double LV[EST_NLV] = { 1.0, 2.0 };

/* Segments are planned in windows: like the real queue, a window ends in a stop. When it
 * fills up, all but its last KEEP segments are finished and the rest carried over, so a
 * long chain of moves is never cut into stops (only a window this long, rarely, would).
 * Speeds are kept SQUARED in the passes: the unit has no FPU and a square root is the most
 * expensive step - one per segment and level is left (for its time). */
#define WIN 192                     /* small: one window's planning must fit in a tick's budget (~1 ms on the unit) */
#define KEEP 64

typedef struct { struct plan p; int line; double vj2, vr2[EST_NLV], vb2[EST_NLV], ve2[EST_NLV]; } seg_t;

typedef struct {
	int nlines;
	/* the result, filled as the time is booked (lines come in order): cum[i * EST_COLS + k] =
	 * seconds before line i at level k - so finishing costs nothing (a prefix sum over 64 000
	 * lines at the end took 40-50 ms in one tick on the unit) */
	float *cum; int filled[EST_COLS]; double run[EST_COLS];
	seg_t *w; int n;
	double pos[NAXES];
	bool prev_line;                   /* the move before this one was a line (no stop in between) */
	struct plan prev;                 /* ... that line (corner limit) */
	double prev_vr2[EST_NLV], last_ve2[EST_NLV];   /* its speed and its entry speed, squared */
} est_t;

static void book(est_t *e, int k, int line, double t)
{
	while (e->filled[k] < line) e->cum[(size_t)++e->filled[k] * EST_COLS + k] = (float)e->run[k];
	e->run[k] += t;
}

/* the planner's speed for a segment at override level k: rapids at most 100 % */
static double vrun(const struct plan *p, int k) { return fmin(p->vnom * (p->rapid ? 1.0 : LV[k]), p->vcap); }

/* trapezoid: from v0 up to vc, cruise, down to v1, over L at acceleration a */
static double seg_time(double v0, double v1, double vc, double a, double L)
{
	if (vc < 1e-9 || a < 1e-9) return 0;
	v0 = fmin(v0, vc); v1 = fmin(v1, vc);
	double da = (vc * vc - v0 * v0) / (2 * a), dd = (vc * vc - v1 * v1) / (2 * a);
	if (da + dd <= L) return (2 * vc - v0 - v1) / a + (L - da - dd) / vc;
	double vp = sqrt((2 * a * L + v0 * v0 + v1 * v1) / 2);
	vp = fmax(vp, fmax(v0, v1));
	return (2 * vp - v0 - v1) / a;
}

/* plan the window (a stop after its last segment) and book the time of the finished part */
static void flush(est_t *e, bool stop)
{
	int n = e->n;
	if (!n) return;
	int done = stop ? n : n - KEEP;
	for (int k = 0; k < EST_NLV; k++) {
		/* backward: corner, own and previous speed, and braking for everything after */
		double next2 = 0;
		for (int i = n - 1; i >= 0; i--) {
			seg_t *s = &e->w[i];
			double lim2 = fmin(s->vj2, s->vr2[k]);
			if (i) lim2 = fmin(lim2, e->w[i - 1].vr2[k]);
			else lim2 = e->prev_line ? fmin(lim2, e->prev_vr2[k]) : 0;
			s->vb2[k] = fmin(lim2, next2 + 2 * s->p.aplan * s->p.len);
			next2 = s->vb2[k];
		}
		/* forward: what acceleration can reach from the speed before */
		for (int i = 0; i < n; i++) {
			seg_t *s = &e->w[i];
			double v2 = s->vb2[k];
			if (i) v2 = fmin(v2, e->w[i - 1].ve2[k] + 2 * e->w[i - 1].p.aplan * e->w[i - 1].p.len);
			else v2 = e->prev_line ? fmin(v2, e->last_ve2[k] + 2 * e->prev.aplan * e->prev.len) : 0;
			s->ve2[k] = v2;
		}
		double v0 = sqrt(e->w[0].ve2[k]);
		for (int i = 0; i < done; i++) {
			const seg_t *s = &e->w[i];
			double v1 = i + 1 < n ? sqrt(e->w[i + 1].ve2[k]) : 0;
			double t = seg_time(v0, v1, sqrt(s->vr2[k]), s->p.aplan, s->p.len);
			book(e, k, s->line, t);
			if (!k && s->p.rapid) book(e, EST_RAPID, s->line, t);   /* the rapids' share: their own override */
			v0 = v1;
		}
	}
	if (stop) { e->n = 0; e->prev_line = false; return; }
	e->prev = e->w[done - 1].p;
	for (int k = 0; k < EST_NLV; k++) { e->last_ve2[k] = e->w[done - 1].ve2[k]; e->prev_vr2[k] = e->w[done - 1].vr2[k]; }
	e->prev_line = true;
	memmove(e->w, e->w + done, sizeof(seg_t) * (size_t)(n - done));
	e->n = n - done;
}

static void est_free(est_t *e)
{
	if (!e) return;
	free(e->cum); free(e->w); free(e);
}

static est_t *est_begin(int nlines, const double start[NAXES])
{
	est_t *e = calloc(1, sizeof *e);
	if (!e) return NULL;
	e->nlines = nlines;
	e->w = malloc(sizeof(seg_t) * WIN);
	e->cum = calloc(((size_t)nlines + 1) * EST_COLS, sizeof(float));
	if (!e->w || !e->cum) { est_free(e); return NULL; }
	memcpy(e->pos, start, sizeof e->pos);
	return e;
}

static void est_op(est_t *e, const gc_op_t *op)
{
	if (op->kind == OP_END) return;
	int line = op->line >= 0 && op->line < e->nlines ? op->line : e->nlines;
	if (op->kind == OP_LINE) {
		seg_t s = { .line = line };
		if (!motion_plan_setup(&s.p, op, e->pos)) return;   /* zero length */
		memcpy(e->pos, op->end, sizeof e->pos);
		const struct plan *pv = e->n ? &e->w[e->n - 1].p : e->prev_line ? &e->prev : NULL;
		double vj = pv ? motion_corner_limit(pv, &s.p) : 0;
		s.vj2 = vj * vj;
		if (pv && motion_is_chord(pv, &s.p)) {               /* on a curve, neither chord may exceed v²/r (as motion_push) */
			s.p.vcap = fmin(s.p.vcap, motion_curve_limit(pv, &s.p, 0.5 * (pv->len + s.p.len)));
			if (e->n) { seg_t *w = &e->w[e->n - 1]; w->p.vcap = fmin(w->p.vcap, motion_curve_limit(&w->p, &s.p, 0.5 * (w->p.len + s.p.len))); for (int k = 0; k < EST_NLV; k++) { double v = vrun(&w->p, k); w->vr2[k] = v * v; } }
		}
		for (int k = 0; k < EST_NLV; k++) { double v = vrun(&s.p, k); s.vr2[k] = v * v; }
		e->w[e->n++] = s;
		if (e->n == WIN) flush(e, false);
		return;
	}
	/* anything else stops the motion first (the planner treats it so), then takes its time */
	flush(e, true);
	double t = 0;
	if (op->kind == OP_DWELL) t = op->value;
	if (op->kind == OP_SPINDLE && op->ival && SET.spindle_delay > 0) t = SET.spindle_delay;
	if (t > 0) for (int k = 0; k < EST_NLV; k++) book(e, k, line, t);
}

static void est_end(est_t *e, program_t *p)
{
	flush(e, true);
	int n = e->nlines;
	for (int k = 0; k < EST_COLS; k++) {                   /* the lines after the last move */
		while (e->filled[k] < n) e->cum[(size_t)++e->filled[k] * EST_COLS + k] = (float)e->run[k];
		e->cum[(size_t)n * EST_COLS + k] = (float)e->run[k];
	}
	free(p->est_cum);
	p->est_cum = e->cum; e->cum = NULL;                    /* handed over: visible from now on */
	p->est_s = p->est_cum[(size_t)n * EST_COLS] * EST_MARGIN + EST_MARGIN_S;
	est_free(e);
}

/* ---- the exact pass: the program replayed through the real motion executor ---------------
 * A second motion_t in dry mode (no FPGA, as Simulate runs) gets the program's ops exactly as
 * ctl_tick feeds them, and is ticked in 10 ms steps; the line it executes at each tick gives
 * the time before every line. Pauses (M0/M1/M6) continue at once; everything else - corners,
 * S-curves, stops at M-codes, spindle spin-up, dwells, the tick an event takes - is the real
 * code. Measured in the simulator: the model above is off by -0.1..+0.3 s on small programs
 * (tests/test_estimate.c); this is exact to the tick. */
#define REPLAY_DT 0.010
typedef struct {
	motion_t m; gc_t g;
	float *cum; int filled, nlines;
	long ticks; bool feeding;
} replay_t;

static replay_t *replay_begin(const program_t *p, const double start[NAXES])
{
	replay_t *r = calloc(1, sizeof *r);
	if (!r) return NULL;
	r->cum = calloc((size_t)p->nlines + 1, sizeof(float));
	if (!r->cum) { free(r); return NULL; }
	motion_init(&r->m, NULL, start);
	r->m.dry = true;
	gc_begin(&r->g, p->text, p->len, start);
	r->nlines = p->nlines; r->feeding = true;
	return r;
}

static void replay_free(replay_t *r) { if (r) { free(r->cum); free(r); } }

/* one controller tick: feed (as feed_program does), run the executor, take its events.
 * Returns true at the end of the program. */
static bool replay_tick(replay_t *r)
{
	int budget = 200;
	while (r->feeding && motion_space(&r->m) > 4 && motion_wants_more(&r->m) && budget-- > 0) {
		gc_op_t op;
		int k = gc_next(&r->g, &op);
		if (k <= 0 || op.kind == OP_END) {
			gc_op_t e = { .kind = OP_END, .line = r->nlines - 1 };
			if (motion_push(&r->m, &e)) r->feeding = false;
			break;
		}
		motion_push(&r->m, &op);
	}
	motion_tick(&r->m, REPLAY_DT);
	r->ticks++;
	float t = (float)((r->ticks - 1) * REPLAY_DT);            /* the line started during this tick */
	int ln = r->m.line;
	if (ln >= 0 && ln < r->nlines) while (r->filled < ln) r->cum[++r->filled] = t;
	mev_t ev = r->m.ev;
	if (ev == MEV_END) return true;
	if (ev != MEV_NONE) { r->m.ev = MEV_NONE; if (ev == MEV_PAUSE) r->m.hold = false; }
	return r->ticks > 48L * 3600 * 100;                       /* never more than 48 h */
}

static void replay_end(replay_t *r, program_t *p)
{
	float t = (float)(r->ticks * REPLAY_DT);
	while (r->filled < r->nlines) r->cum[++r->filled] = t;
	free(p->exact_cum);
	p->exact_cum = r->cum; r->cum = NULL;
	p->est_s = p->exact_cum[r->nlines] * EST_XMARGIN + EST_XMARGIN_S;
	replay_free(r);
}

/* ---- the background job: the program's ops again, a few ms per tick ---- */
static struct { bool on; uint32_t gen; gc_t g; est_t *e; replay_t *r; } J;

static void job_stop(void) { est_free(J.e); J.e = NULL; replay_free(J.r); J.r = NULL; J.on = false; }

/* the Z the estimate begins at: where a real run begins after its lift (ctl_start_z), so the
 * times are those of the run; a G91 program starts where it stands - the load's safe Z */
static double est_start_z(const program_t *p, const double *off)
{
	return p->incremental || p->probe_first ? off[AX_Z] + SET.safe_z : ctl_start_z(WD.active);
}

static bool job_start(program_t *p)
{
	job_stop();
	/* the same start as the load's dry run (program_load_text): work zero, Z at safe height */
	const double *off = WD.wcs[WD.active].off;
	double start[NAXES];
	for (int a = 0; a < NAXES; a++) start[a] = off[a];
	start[AX_Z] = est_start_z(p, off);
	gc_begin(&J.g, p->text, p->len, start);
	J.e = est_begin(p->nlines, start);
	J.r = replay_begin(p, start);
	J.gen = p->gen; J.on = J.e != NULL;
	return J.on;
}

/* first the model (quick), then the exact replay; true = all finished; budget_ms < 0: no limit */
static bool job_run(program_t *p, int budget_ms)
{
	uint64_t t0 = now_ms();
	int n = 0;
	if (J.e) {
		gc_op_t op;
		int r;
		while ((r = gc_next(&J.g, &op)) > 0) {
			est_op(J.e, &op);
			if (budget_ms >= 0 && (++n & 7) == 0 && now_ms() - t0 >= (uint64_t)budget_ms) return false;
		}
		est_end(J.e, p);                                    /* also after an error: up to there */
		J.e = NULL;
	}
	if (J.r) {
		/* the budget is checked after every replay tick (it was every fourth): one costs far
		 * more with path smoothing in the replayed planner, and four in a row made every
		 * control tick 17-20 ms on the unit while a program ran (trace 2026-12-09) */
		while (!replay_tick(J.r))
			if (budget_ms >= 0 && now_ms() - t0 >= (uint64_t)budget_ms) return false;
		replay_end(J.r, p);
		J.r = NULL;
	}
	J.on = false;
	return true;
}

static bool prefix_run(const program_t *p, int budget_ms);
static bool pfx_force;                                      /* est_settle: compute now, whatever moves */

bool est_background(int budget_ms)
{
	program_t *p = &C.prog;
	if (!p->loaded || !p->text || p->exact_cum || (p->est_cum && !J.on)) {
		if (J.on && (!p->loaded || J.gen != p->gen)) job_stop();
		return prefix_run(p, budget_ms);                    /* the start correction, same budget */
	}
	if (!J.on || J.gen != p->gen) if (!job_start(p)) return true;
	return job_run(p, budget_ms);
}

static void prefix_update(const program_t *p);

void est_compute(program_t *p)
{
	if (!p->loaded || !p->text) return;
	if (job_start(p)) job_run(p, -1);
	prefix_update(p); prefix_run(p, -1);                    /* the start correction too, in one go */
}

void est_settle(void)
{
	program_t *p = &C.prog;
	if (!p->loaded || !p->text) return;
	pfx_force = true; prefix_update(p); pfx_force = false;
	prefix_run(p, -1);
}

/* the rapid override that goes with feed override ov: the one set on its own, else linked */
static int rapid_for(int ov) { return C.mo.rapid_free ? C.mo.rapid_ov : rapid_override(ov); }

/* the model's time for lines [a, b) at feed override ov % and rapid override rov %: the
 * rapids' share is scaled by the rapid override, the rest by the feed override */
static double model_span(const program_t *p, int a, int b, int ov, int rov)
{
	int n = p->nlines;
	a = a < 0 ? 0 : a > n ? n : a;
	b = b < a ? a : b > n ? n : b;
	double T[EST_NLV];
	double R = (double)p->est_cum[(size_t)b * EST_COLS + EST_RAPID] - p->est_cum[(size_t)a * EST_COLS + EST_RAPID];
	for (int k = 0; k < EST_NLV; k++) {                   /* the feed part at each level */
		T[k] = (double)p->est_cum[(size_t)b * EST_COLS + k] - p->est_cum[(size_t)a * EST_COLS + k] - R;
		if (T[k] < 0) T[k] = 0;
	}
	double rt = R * 100.0 / (rov < 1 ? 1 : rov > 100 ? 100 : rov);   /* rapids: 1 / their override */
	double f = ov / 100.0;
	if (f <= LV[0]) return T[0] / f + rt;                /* the feed moves slower */
	if (f >= LV[EST_NLV - 1]) return T[EST_NLV - 1] + rt; /* above the top level: that level's time (over) */
	int i = 0;
	while (f > LV[i + 1]) i++;
	double x = 1 / f, x0 = 1 / LV[i], x1 = 1 / LV[i + 1];
	double w = (x - x1) / (x0 - x1);
	return w * T[i] + (1 - w) * T[i + 1] + rt;
}

/* exact at 100 % once the replay is done, the model's override factor on top of it */
double est_span(const program_t *p, int a, int b, int ov)
{
	if (!p->est_cum || ov <= 0) return -1;
	int n = p->nlines;
	a = a < 0 ? 0 : a > n ? n : a;
	b = b < a ? a : b > n ? n : b;
	int rov = rapid_for(ov);
	double m = model_span(p, a, b, ov, rov);
	if (!p->exact_cum) return m;
	double x = (double)p->exact_cum[b] - p->exact_cum[a];
	if (ov == 100 && rov == 100) return x;
	double m100 = model_span(p, a, b, 100, 100);
	return m100 > 1e-9 ? x * m / m100 : m;
}

/* ---- the start: the estimate assumes work zero at safe Z, a run starts where the machine is.
 * Every move keeps the axes it doesn't name (e.g. Z far below while the first G0 X Y travels,
 * then a slow G1 Z up), so the program's ops are generated from both starts until they end
 * in the same place; both beginnings are replayed, and the difference is the correction.
 * Found on the unit: 29 s estimated, 37 s run, from Z 55 mm below work zero. */
#define PFX_OPS 2000
#define PFX_LINES 256
static struct {
	bool valid; uint32_t gen; int wcs; double pos[NAXES], off[NAXES];
	int end_line;                         /* the paths are the same from this line on */
	double tS, tP;                        /* the beginning, from the assumed / the real start */
	float cumP[PFX_LINES + 1];            /* from the real start: seconds before each line */
} PFX;
static gc_op_t pfx_a[PFX_OPS], pfx_b[PFX_OPS];
static motion_t pfx_m;

/* The correction is computed as a background job (a few ms per tick from est_background),
 * never inline: the scan plus two replays took 535-920 ms on the unit (4928 lines,
 * 2026-11-01), and the wheel moves the start on every click, so it ran between clicks from
 * the run screen's redraw and from every /status poll and stalled the pendant for half a
 * second each time. The old correction serves until the new one is in. */
static struct {
	int stage;                            /* 0 idle, 1 scanning ops, 2 replaying from S, 3 from P */
	uint32_t gen; int wcs; double pos[NAXES], off[NAXES], s[NAXES], lift[NAXES];   /* the start it is for */
	gc_t ga, gb; int n, met_line, end;
	int i, filled; long ticks; bool fed; double tS;
	float cumP[PFX_LINES + 1];
} PW;

static bool pfx_for(uint32_t gen, int wcs, const double pos[NAXES], const double off[NAXES], const double *p0, const double *o0)
{
	if (gen != PW.gen || wcs != PW.wcs || memcmp(off, o0, NAXES * sizeof *off)) return false;
	for (int a = 0; a < NAXES; a++) if (fabs(pos[a] - p0[a]) >= 0.01) return false;
	return true;
}

static void pw_replay_begin(const double start[NAXES])
{
	motion_init(&pfx_m, NULL, start);
	pfx_m.dry = true;
	PW.i = 0; PW.filled = 0; PW.ticks = 0; PW.fed = false;
}

/* one tick of the replay of ops[0..n) through the executor; per-line times into cum (optional) */
static bool pw_replay_tick(const gc_op_t *ops, int n, float *cum, int nl)
{
	while (!PW.fed && motion_space(&pfx_m) > 4) {
		if (PW.i < n) motion_push(&pfx_m, &ops[PW.i++]);
		else { gc_op_t e = { .kind = OP_END, .line = -1 }; if (motion_push(&pfx_m, &e)) PW.fed = true; break; }
	}
	motion_tick(&pfx_m, REPLAY_DT);
	PW.ticks++;
	int ln = pfx_m.line;
	if (cum && ln >= 0 && ln < nl) while (PW.filled < ln) cum[++PW.filled] = (float)((PW.ticks - 1) * REPLAY_DT);
	mev_t ev = pfx_m.ev;
	if (ev == MEV_END || PW.ticks > 360000) return true;
	if (ev != MEV_NONE) { pfx_m.ev = MEV_NONE; if (ev == MEV_PAUSE) pfx_m.hold = false; }
	return false;
}

static double pw_replay_end(float *cum, int nl)
{
	double t = PW.ticks * REPLAY_DT;
	if (cum) while (PW.filled < nl) cum[++PW.filled] = (float)t;
	return t;
}

/* no correction for this start (never met, too long): remember that, so it is not retried
 * until the start moves */
static void pw_none(void)
{
	PFX.valid = false; PFX.gen = PW.gen; PFX.wcs = PW.wcs;
	memcpy(PFX.pos, PW.pos, sizeof PFX.pos); memcpy(PFX.off, PW.off, sizeof PFX.off);
	PW.stage = 0;
}

/* the prefix job, budget_ms at a time; true when nothing is pending */
static bool prefix_run(const program_t *p, int budget_ms)
{
	if (!PW.stage) return true;
	if (!p->loaded || PW.gen != p->gen) { PW.stage = 0; return true; }
	uint64_t t0 = now_ms();
	for (int k = 1;; k++) {
		if (budget_ms >= 0 && (!budget_ms || (k & 7) == 0) && k > 1 && now_ms() - t0 >= (uint64_t)budget_ms) return false;   /* budget 0: one step */
		if (PW.stage == 1) {
			if (PW.n >= PFX_OPS) { pw_none(); return true; }
			int ra = gc_next(&PW.ga, &pfx_a[PW.n]), rb = gc_next(&PW.gb, &pfx_b[PW.n]);
			if (ra <= 0 || rb <= 0) { pw_none(); return true; }   /* never met (or the end): no correction */
			if (PW.met_line >= 0 && pfx_a[PW.n].line > PW.met_line) {   /* the rest of the meeting line is in too */
				PW.end = PW.met_line + 1;                 /* the paths are the same from this line on */
				if (PW.end > PFX_LINES || PW.end > p->nlines) { pw_none(); return true; }
				pw_replay_begin(PW.s); PW.stage = 2;      /* both beginnings, whole lines up to and including the meeting line */
				continue;
			}
			if (PW.met_line < 0) {
				bool met = pfx_a[PW.n].kind == OP_LINE && pfx_b[PW.n].kind == OP_LINE;
				/* X Y Z only: an axis the program never moves (A, found on the unit at 82.4 deg) would
				 * never meet, and costs no time either */
				for (int a = 0; a < 3 && met; a++) met = fabs(pfx_a[PW.n].end[a] - pfx_b[PW.n].end[a]) < 1e-6;
				if (met) PW.met_line = pfx_a[PW.n].line;
			}
			PW.n++;
		} else if (PW.stage == 2) {
			if (pw_replay_tick(pfx_a, PW.n, NULL, 0)) { PW.tS = pw_replay_end(NULL, 0); pw_replay_begin(PW.pos); if (PW.lift[AX_Z] > PW.pos[AX_Z] + 1e-9) motion_move_to(&pfx_m, PW.lift, 0, true); PW.stage = 3; }
		} else {
			if (pw_replay_tick(pfx_b, PW.n, PW.cumP, PW.end)) {
				PFX.tP = pw_replay_end(PW.cumP, PW.end); PFX.tS = PW.tS;
				memcpy(PFX.cumP, PW.cumP, sizeof PFX.cumP);
				PFX.end_line = PW.end; PFX.gen = PW.gen; PFX.wcs = PW.wcs;
				memcpy(PFX.pos, PW.pos, sizeof PFX.pos); memcpy(PFX.off, PW.off, sizeof PFX.off);
				PFX.valid = true; PW.stage = 0;
				return true;
			}
		}
	}
}

/* start the correction for the machine's position now, if anything changed */
static void prefix_update(const program_t *p)
{
	const double *off = WD.wcs[WD.active].off;
	static uint64_t settled;                                /* last seen moving, or the wheel held */
	bool busy = !motion_idle(&C.mo) || C.pend.held;
	if (busy) settled = now_ms();
	if (pfx_for(p->gen, WD.active, C.mo.pos, off, PFX.pos, PFX.off) && PFX.gen == p->gen) return;   /* have it (or know there is none) */
	if (PW.stage && pfx_for(p->gen, WD.active, C.mo.pos, off, PW.pos, PW.off)) return;             /* on its way */
	if (!pfx_force && (busy || now_ms() - settled < 1000)) return;   /* not with a hand on the wheel: once it stands still */
	PW.gen = p->gen; PW.wcs = WD.active;
	memcpy(PW.off, off, sizeof PW.off); memcpy(PW.pos, C.mo.pos, sizeof PW.pos);
	for (int a = 0; a < NAXES; a++) PW.s[a] = off[a];
	PW.s[AX_Z] = est_start_z(p, off);
	gc_begin(&PW.ga, p->text, p->len, PW.s);
	/* a real run first lifts Z clear of the program (ctl_start_z): the program begins there */
	memcpy(PW.lift, PW.pos, sizeof PW.lift);
	if (!p->incremental && !p->probe_first) PW.lift[AX_Z] = fmax(PW.lift[AX_Z], ctl_start_z(WD.active));
	gc_begin(&PW.gb, p->text, p->len, PW.lift);
	PW.n = 0; PW.met_line = -1; PW.stage = 1;
}

/* the beginning is mostly travel: the rapid override if it is set on its own, else the feed's (as it was) */
static double pfx_factor(int ov)
{
	int o = C.mo.rapid_free ? (C.mo.rapid_ov < 1 ? 1 : C.mo.rapid_ov) : ov;
	return o == 100 ? 1.0 : 100.0 / o;
}

/* idle: what the start adds (or saves) */
static double start_correction(const program_t *p, int ov)
{
	prefix_update(p);
	if (!PFX.valid) return 0;
	return (PFX.tP - PFX.tS) * pfx_factor(ov);          /* the beginning is mostly travel */
}

/* running: the line in progress takes the longer of its estimate and what the move in
 * progress still has to go (an approach from far away is one long move of that line) */
static double current_line(const program_t *p, int line, int ov)
{
	double est = est_span(p, line, line + 1, ov), left = 0;
	const motion_t *m = &C.mo;
	if (m->active && m->op.kind == OP_LINE) {
		double f = ov / 100.0, v = fmin(m->cur.vnom * (m->cur.rapid ? rapid_for(ov) / 100.0 : f), m->cur.vcap);
		if (v > 1e-6) left = fmax(m->len - m->s, 0) / v + v / fmax(m->cur.aplan, 1e-6);
	} else if (m->active && m->op.kind == OP_DWELL) left = m->dwell_left;
	return fmax(est, left);
}

static double margin(const program_t *p, double t)
{
	return (p->exact_cum ? t * EST_XMARGIN + EST_XMARGIN_S : t * EST_MARGIN + EST_MARGIN_S) + EST_END_S;
}

double est_remaining(const program_t *p, int from, int ov)
{
	double t = est_span(p, from, p->nlines, ov);
	return t < 0 ? -1 : margin(p, t);
}

/* a multi-part job cuts each tool segment (core/ctl_tick.c) on every JOB part in turn */
static int seg_first(const program_t *p, int s) { return s > 0 ? p->tc_line[s - 1] : 0; }
static int seg_end(const program_t *p, int s) { return s < p->ntc ? p->tc_line[s] : p->nlines; }

double est_now(bool *left)
{
	const program_t *p = &C.prog;
	int ov = C.mo.feed_ov;
	bool run = C.m == M_RUN || C.m == M_HOLD || C.m == M_TOOL;
	*left = run;
	if (!p->loaded || ov <= 0) return -1;
	if (!p->est_cum) return -2;
	int parts = ctl_job_parts();
	int line = run && C.mo.line > 0 ? C.mo.line : 0;
	double first = run ? current_line(p, line, ov) - est_span(p, line, line + 1, ov) : start_correction(p, ov);
	/* running through the beginning that started elsewhere: its own times (frozen at Start) */
	if (run && PFX.valid && PFX.gen == p->gen && line < PFX.end_line && C.job_idx < 0) {
		double f = pfx_factor(ov);
		double rest = (PFX.tP - PFX.cumP[line]) * f + est_span(p, PFX.end_line, p->nlines, ov);
		return margin(p, fmax(rest, current_line(p, line, ov) + est_span(p, line + 1, p->nlines, ov)));
	}
	if (parts < 2 || (run && C.job_idx < 0)) return margin(p, fmax(est_span(p, line, p->nlines, ov) + first, 0));
	if (SET.job_order == 1) {                                /* one part at a time: the whole program per part */
		int after = 0;
		for (int i = run ? C.job_idx + 1 : 0; i < NWCS; i++) after += ctl_wcs_in_job(i);
		double all = est_span(p, 0, p->nlines, ov);
		return margin(p, fmax((run ? est_span(p, line, p->nlines, ov) : 0) + all * after + first, 0));
	}
	int nseg = p->ntc + 1, seg = run ? CLAMP(C.job_seg, 0, nseg - 1) : 0;   /* one tool at a time */
	double t = 0;
	if (run) {
		int after = 0;                                       /* parts still to come for this tool */
		for (int i = C.job_idx + 1; i < NWCS; i++) after += ctl_wcs_in_job(i);
		t += est_span(p, CLAMP(line, seg_first(p, seg), seg_end(p, seg)), seg_end(p, seg), ov);
		t += est_span(p, seg_first(p, seg), seg_end(p, seg), ov) * after;
		seg++;
	}
	for (int s = seg; s < nseg; s++) t += est_span(p, seg_first(p, s), seg_end(p, s), ov) * parts;
	return margin(p, fmax(t + first, 0));
}

double est_to_tool(int *tool)
{
	const program_t *p = &C.prog;
	int ov = C.mo.feed_ov;
	if (!p->loaded || !p->est_cum || ov <= 0 || !p->ntc || SET.tc_mode == 2 || ctl_job_parts() >= 2) return -1;
	bool run = C.m == M_RUN || C.m == M_HOLD || C.m == M_TOOL;
	int from = run ? C.mo.line : C.resume_line > 0 ? C.resume_line : 0;
	int in = C.m == M_TOOL ? C.tc_tool : WD.loaded_tool;
	for (int i = 0; i < p->ntc && i < PROG_MAX_TC; i++) {
		if (p->tc_line[i] < from || (run && p->tc_line[i] == from) || p->tc_tool[i] == in) continue;
		double t = est_span(p, from, p->tc_line[i], ov);
		if (t < 0) return -1;
		*tool = p->tc_tool[i];
		return p->exact_cum ? t * EST_XMARGIN : t * EST_MARGIN;
	}
	return -1;
}
