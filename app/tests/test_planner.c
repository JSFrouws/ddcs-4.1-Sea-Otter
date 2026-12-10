/* Lookahead planner: corner speeds from the per-axis corner jump, braking in time for what
 * is coming, runs of tiny segments at full speed, S-curve limits, exact end points. */
#include <stdlib.h>
#include <string.h>
#include "t.h"
#include "core/machine.h"
#include "sim/fpga_sim.h"

typedef struct { double vmin_mid, vmax, amax, jmax; int ticks; } run_t;

/* run until idle; record speed, acceleration and jerk while `mid` says we're in the window */
static run_t run_path(bool (*mid)(const double *pos))
{
	run_t r = { 1e9, 0, 0, 0, 0 };
	double a_prev = C.mo.a;
	for (int i = 0; i < 20000; i++) {
		fx_run(10);
		r.ticks++;
		double v = C.mo.v, a = C.mo.a;
		if (mid && C.mo.qn == 0 && C.mo.active && r.vmin_mid > 1e8) r.vmin_mid = v;   /* speed entering the last segment */
		r.vmax = fmax(r.vmax, v);
		r.amax = fmax(r.amax, fabs(a));
		static double v_prev;
		/* jerk while moving; at a standstill (end of a move, turning point of a reversal) the
		 * leftover deceleration is dropped, which moves nothing */
		if (v > 0.5 && v_prev > 0.5) r.jmax = fmax(r.jmax, fabs(a - a_prev) / 0.010);
		v_prev = v;
		a_prev = a;
		if (motion_idle(&C.mo)) break;
	}
	return r;
}

static double X0, Y0;
static bool mid_corner(const double *p) { return p[0] > X0 + 25 && p[0] < X0 + 35; }

static run_t corner(double deg, double feed)
{
	double t[NAXES];
	memcpy(t, C.mo.pos, sizeof t);
	X0 = t[0]; Y0 = t[1];
	t[0] += 30; motion_move_to(&C.mo, t, feed, false);
	t[0] += 30 * cos(deg * M_PI / 180); t[1] += 30 * sin(deg * M_PI / 180);
	motion_move_to(&C.mo, t, feed, false);
	run_t r = run_path(mid_corner);
	CHECK_NEAR(C.mo.pos[0], t[0], 1e-9); CHECK_NEAR(C.mo.pos[1], t[1], 1e-9);
	return r;
}

void test_planner(void)
{
	SUITE("lookahead planner");
	fx_reset();
	double F = 1200, vF = F / 60;                          /* 20 mm/s */

	/* a 10 degree bend: Y starts from 0 but only needs v*sin(10) - no stop at the corner */
	run_t r = corner(10, F);
	printf("  10 deg corner: min speed %.1f of %.1f mm/s\n", r.vmin_mid, vF);
	CHECK(r.vmin_mid > 0.8 * vF);

	/* 90 degrees: X must drop to ~its corner jump (300 mm/min = 5 mm/s) */
	r = corner(90, F);
	printf("  90 deg corner: min speed %.1f mm/s\n", r.vmin_mid);
	CHECK(r.vmin_mid < 5.5 && r.vmin_mid > 1.0);

	/* reversal: X needs 2v -> slows to about half the corner jump, not to a dead stop */
	r = corner(180, F);
	printf("  reversal: min speed %.1f mm/s\n", r.vmin_mid);
	CHECK(r.vmin_mid < 3.0);

	/* acceleration and jerk never exceed the per-axis limits (300 mm/s², 3000 mm/s³) */
	printf("  peak accel %.0f mm/s², peak jerk %.0f mm/s³\n", r.amax, r.jmax);
	CHECK(r.amax <= SET.ax[0].accel * 1.001);
	CHECK(r.jmax <= SET.ax[0].jerk * 1.05);
	CHECK(r.vmax <= vF * 1.0001);

	/* 3000 tiny collinear segments (0.01 mm, engraving-style): the planner looks far enough
	 * ahead by distance, so the feed is reached instead of crawling segment by segment */
	double t[NAXES];
	memcpy(t, C.mo.pos, sizeof t);
	double x0 = t[0];
	int pushed = 0;
	double vpeak = 0;
	while (pushed < 3000 || !motion_idle(&C.mo)) {
		while (pushed < 3000 && motion_wants_more(&C.mo)) { t[0] += 0.01; motion_move_to(&C.mo, t, F, false); pushed++; }
		fx_run(10);
		vpeak = fmax(vpeak, C.mo.v);
		if (motion_idle(&C.mo) && pushed >= 3000) break;
	}
	fx_run(50);
	printf("  3000 x 0.01 mm segments: peak %.1f of %.1f mm/s\n", vpeak, vF);
	double vcap = CAP_SPS / SET.ax[0].steps_per_mm;              /* the FPGA cap: 20 mm/s */
	CHECK(vpeak > 0.95 * vcap);
	CHECK_NEAR(C.mo.pos[0], x0 + 30, 1e-6);

	/* a small circle at full feed (2026-11-03): the chords are so short that the corner rules
	 * alone would let v²/r reach 625 mm/s²; the centripetal limit holds the speed to
	 * sqrt(accel x r) = 12.2 mm/s at r = 0.5, and the per-axis acceleration seen on the
	 * positions stays near the axis' own limit */
	{
		double c[NAXES]; memcpy(c, C.mo.pos, sizeof c);
		double rr = 0.5, cx = c[0] - rr, cy = c[1];
		double sag = 0.005, step = 2 * acos(1 - sag / rr);
		int nch = (int)ceil(2 * M_PI / step);
		double amax_ax = 0, vstep = 0, vmid = 0, pp[2] = { c[0], c[1] }, vp[2] = { 0, 0 };
		int pushed = 0, ticks = 0;
		while (pushed < nch || !motion_idle(&C.mo)) {
			while (pushed < nch && motion_wants_more(&C.mo)) {
				pushed++;
				double ang = 2 * M_PI * pushed / nch;
				memcpy(t, C.mo.plan_end, sizeof t);
				t[0] = cx + rr * cos(ang); t[1] = cy + rr * sin(ang);
				motion_move_to(&C.mo, t, F, false);
			}
			fx_run(10); ticks++;
			double vx = (C.mo.pos[0] - pp[0]) / 0.01, vy = (C.mo.pos[1] - pp[1]) / 0.01;
			/* the block that lands the stop at the end is left out: it steps the last ~2 mm/s
			 * to rest (a landing ends at its deceleration, within the corner speed jump) */
			bool landed = !C.mo.active && !C.mo.qn;
			if (ticks > 2 && !landed) amax_ax = fmax(amax_ax, fmax(fabs(vx - vp[0]), fabs(vy - vp[1])) / 0.01);
			if (landed) vstep = fmax(vstep, fmax(fabs(vx), fabs(vy)));
			if (pushed >= nch / 2 && C.mo.qn > 4) vmid = fmax(vmid, C.mo.v);
			vp[0] = vx; vp[1] = vy; pp[0] = C.mo.pos[0]; pp[1] = C.mo.pos[1];
			if (ticks > 5000) break;
		}
		printf("  r = 0.5 mm circle at %.0f mm/s: %d chords, speed %.1f (limit %.1f), per-axis accel %.0f\n",
			vF, nch, vmid, sqrt(SET.ax[0].accel * rr), amax_ax);
		CHECK(vmid <= sqrt(SET.ax[0].accel * rr) * 1.05);
		CHECK(vmid >= sqrt(SET.ax[0].accel * rr) * 0.8);
		CHECK(amax_ax <= SET.ax[0].accel * 1.3);               /* 10 ms sampling smears the chord steps */
		CHECK(vstep <= SET.ax[0].corner_speed);                /* the landing's last step */
		CHECK_NEAR(C.mo.pos[0], c[0], 1e-9); CHECK_NEAR(C.mo.pos[1], c[1], 1e-9);
	}

	/* a long rapid after a short Z move at a right angle is NOT a curve: it must reach full
	 * speed (the curve cap throttled such a rapid to 3.6 mm/s on the machine, 2026-11-03) */
	memcpy(t, C.mo.pos, sizeof t);
	t[2] += 0.4; motion_move_to(&C.mo, t, 0, true);
	t[0] += 44; motion_move_to(&C.mo, t, 0, true);
	r = run_path(NULL);
	printf("  0.4 mm Z then 44 mm X rapid: peak %.1f of %.1f mm/s\n", r.vmax, vcap);
	CHECK(r.vmax > 0.95 * vcap);
	CHECK_NEAR(C.mo.pos[0], t[0], 1e-9);

	/* nor is a long rapid after a 0.006 mm stub at a gentle angle (TryCut flattens the last
	 * cutting move to such a stub): sized by the stub, the rapid crawled at 1.1 mm/s on the
	 * machine (2026-11-03) */
	memcpy(t, C.mo.pos, sizeof t);
	t[0] += 0.006 * cos(0.3); t[1] += 0.006 * sin(0.3); motion_move_to(&C.mo, t, F, false);
	t[0] += 60; motion_move_to(&C.mo, t, 0, true);
	r = run_path(NULL);
	printf("  0.006 mm stub then 60 mm rapid at 17 deg: peak %.1f of %.1f mm/s\n", r.vmax, vcap);
	CHECK(r.vmax > 0.95 * vcap);
	CHECK_NEAR(C.mo.pos[0], t[0], 1e-9);

	/* braking ahead: a long move into a reversal brakes in time, within the acceleration limit */
	memcpy(t, C.mo.pos, sizeof t);
	double xr = t[0] + 40;
	t[0] = xr; motion_move_to(&C.mo, t, F, false);
	t[0] = xr - 10; motion_move_to(&C.mo, t, F, false);
	double amax = 0;
	for (int i = 0; i < 2000; i++) {
		fx_run(10);
		amax = fmax(amax, fabs(C.mo.a));
		if (motion_idle(&C.mo)) break;
	}
	CHECK(amax <= SET.ax[0].accel * 1.001);
	CHECK_NEAR(C.mo.pos[0], xr - 10, 1e-9);

	/* feed override lowered mid-move: speed follows down smoothly, applied % reported */
	memcpy(t, C.mo.pos, sizeof t);
	t[1] += 60; motion_move_to(&C.mo, t, F, false);
	fx_run(1500);
	CHECK_NEAR(C.mo.applied_pct, 100, 1);
	C.mo.feed_ov = 50;
	fx_run(1500);
	CHECK_NEAR(C.mo.applied_pct, 50, 1);
	C.mo.feed_ov = 100;
	run_path(NULL);
	CHECK_NEAR(C.mo.pos[1], t[1], 1e-9);
	CHECK(SIM.ignored_cmds == 0);

	/* a full-speed move keeps the backlog of planned-but-unsent steps small, and stops
	 * overshoot little */
	bool gs = SET.graceful_stop;
	for (int mode = 0; mode < 2; mode++) {
		SET.graceful_stop = mode == 1;
		memcpy(t, C.mo.pos, sizeof t);
		t[0] += 60; motion_move_to(&C.mo, t, 3000, false);    /* asks more than the cap: capped */
		int64_t backlog = 0;
		for (int k = 0; k < 150; k++) {
			fx_run(10);
			int64_t b = llabs(llround(C.mo.pos[0] * SET.ax[0].steps_per_mm) - C.mo.steps[0]);
			if (k > 50 && b > backlog) backlog = b;
		}
		double v_at = C.mo.v, at = sim_pos_mm(0);
		motion_stop(&C.mo, mode == 0);
		for (int k = 0; k < 300 && !motion_idle(&C.mo); k++) fx_run(10);
		fx_run(50);
		double over = sim_pos_mm(0) - at;
		printf("  %s stop at %.1f mm/s: overshoot %.2f mm, backlog %lld steps\n", mode ? "graceful" : "abrupt", v_at, over, (long long)backlog);
		CHECK(backlog <= (int64_t)(FPGA_MAX_SPS * 0.030) + 1);
		CHECK(v_at <= CAP_SPS / SET.ax[0].steps_per_mm + 1e-6);
		CHECK(over < (mode ? 1.5 : 0.8));
		CHECK_NEAR(sim_pos_mm(0), C.mo.pos[0], 0.002);
	}
	SET.graceful_stop = gs;

	/* Feed hold on a chain of short segments (owner, on the machine 2026-12-09): the braking
	 * runs on into the next segments at the axis limit. Before, it ended with the segment it
	 * was in and the rest of the speed was dropped in one block. */
	{
		double a0 = SET.ax[0].accel, a1 = SET.ax[1].accel;
		SET.ax[0].accel = SET.ax[1].accel = 100;
		for (int at = 0; at < 6; at++) {                     /* six places along the chain */
			memcpy(t, C.mo.pos, sizeof t);
			double x0 = t[0];
			int pushed = 0, n = 400;
			double prev = C.mo.pos[0], vprev = 0, drop = 0, vhold = 0, xs = 0;
			bool held = false, rest = false;
			for (int k = 0; k < 3000; k++) {
				while (pushed < n && motion_wants_more(&C.mo)) {
					gc_op_t op = { .kind = OP_LINE, .feed = 800, .line = pushed };
					memcpy(op.end, t, sizeof t); op.end[0] = x0 + 0.3 * (pushed + 1);   /* 0.3 mm each */
					motion_push(&C.mo, &op); pushed++;
				}
				if (!held && C.mo.pos[0] - x0 > 20 + 0.05 * at) { motion_hold(&C.mo, true); held = true; vhold = vprev; }
				fx_run(10);
				double v = (C.mo.pos[0] - prev) / 0.010; prev = C.mo.pos[0];
				if (held && !rest) { drop = fmax(drop, vprev - v); if (v < 1e-9) { rest = true; xs = C.mo.pos[0]; } }
				vprev = v;
				if (rest) break;
			}
			if (!at) printf("  hold on 0.3 mm segments from %.1f mm/s: largest speed drop per 10 ms %.2f mm/s (A dt = 1.00)\n", vhold, drop);
			CHECK(held && rest && vhold > 13);
			CHECK(drop < 1.5);                               /* 100 mm/s2 over 10 ms, and a little for the block edges */
			fx_run(300);
			CHECK_NEAR(C.mo.pos[0], xs, 1e-9);                /* and it stays there */
			motion_hold(&C.mo, false);                       /* Start: the rest of the chain, to its end */
			for (int k = 0; k < 6000 && !(pushed >= n && motion_idle(&C.mo)); k++) {
				while (pushed < n && motion_wants_more(&C.mo)) {
					gc_op_t op = { .kind = OP_LINE, .feed = 800, .line = pushed };
					memcpy(op.end, t, sizeof t); op.end[0] = x0 + 0.3 * (pushed + 1);
					motion_push(&C.mo, &op); pushed++;
				}
				fx_run(10);
			}
			CHECK_NEAR(C.mo.pos[0], x0 + 0.3 * n, 1e-6);
		}
		SET.ax[0].accel = a0; SET.ax[1].accel = a1;
	}

	/* a CAM contour (2026-11-28): long chords with 0.02 mm stubs between them, turning a few
	 * degrees each way. The curve cap once took each chord's OWN length as the radius length,
	 * so a stub at a 7 degree turn read as a 0.16 mm radius and the feed dropped to a third at
	 * every stub. Judged over both chords the feed holds, with or without smoothing. */
	{
		double tl = SET.path_tol;
		SET.path_tol = 0;
		memcpy(t, C.mo.pos, sizeof t);
		double ang = 0;
		for (int i = 0; i < 40; i++) {
			double len = i % 2 ? 0.02 : 2.0;
			ang += (i % 4 < 2 ? 1 : -1) * 7 * M_PI / 180;
			t[0] += len * cos(ang); t[1] += len * sin(ang);
			gc_op_t op = { .kind = OP_LINE, .feed = F, .line = i, .tol = -1 };
			memcpy(op.end, t, sizeof op.end);
			motion_push(&C.mo, &op);
		}
		double vmin = 1e9;
		for (int i = 0; i < 2000 && !motion_idle(&C.mo); i++) {
			fx_run(10);
			if (C.mo.line >= 6 && C.mo.line <= 32) vmin = fmin(vmin, C.mo.v);
		}
		printf("  long chord / 0.02 mm stub at +-7 deg: min speed %.1f of %.1f mm/s\n", vmin, vF);
		CHECK(vmin > 0.9 * vF);
		CHECK_NEAR(C.mo.pos[0], t[0], 1e-9); CHECK_NEAR(C.mo.pos[1], t[1], 1e-9);
		SET.path_tol = tl;
	}

	/* path smoothing (planner.path_tol, owner 2026-11-28): a contour that zig-zags +-0.03 mm
	 * around a gentle curve, with a stub after every other point and one real 90 degree
	 * corner. Within tol 0.04 the zig-zag is taken out: every programmed point stays within
	 * tol of the driven path, the per-axis speed steps at the vertices shrink, the stubs are
	 * merged, the corner stays exactly where it was, and the path ends on the last point. */
	{
		enum { NP = 120, NC = 60 };
		static double P[NP + 4][NAXES];
		double res[2][2];                                    /* [tol 0 / 0.04] = { max point deviation, max axis step } */
		for (int pass = 0; pass < 2; pass++) {
			double tol = pass ? 0.04 : 0;
			memcpy(t, C.mo.pos, sizeof t);
			double x0 = t[0], y0 = t[1];
			int n = 0;
			for (int i = 1; i <= NP / 2; i++) {
				double x = x0 + 1.5 * i, y, dx = 1.5 * i;
				if (i <= NC / 2) y = y0 + 0.002 * dx * dx + (i % 2 ? 0.03 : -0.03);
				else {                                       /* after the corner: up in +Y */
					double xc = x0 + 1.5 * NC / 2, yc = y0 + 0.002 * (1.5 * NC / 2) * (1.5 * NC / 2);
					x = xc + (i % 2 ? 0.03 : -0.03); y = yc + 1.5 * (i - NC / 2);
				}
				memcpy(P[n], t, sizeof t); P[n][0] = x; P[n][1] = y; n++;
				if (i % 2 == 0 && i != NC / 2) {               /* a stub: 0.02 mm on in the same direction */
					double ux = P[n - 1][0] - (n > 1 ? P[n - 2][0] : x0), uy = P[n - 1][1] - (n > 1 ? P[n - 2][1] : y0), l = hypot(ux, uy);
					memcpy(P[n], P[n - 1], sizeof P[n]); P[n][0] += 0.02 * ux / l; P[n][1] += 0.02 * uy / l; n++;
				}
			}
			int corner = -1;
			for (int i = 0; i < n; i++) if (fabs(P[i][0] - (x0 + 1.5 * NC / 2)) < 1e-9) corner = i;
			C.mo.merged = C.mo.smoothed = 0;
			int pushed = 0;
			double dev[NP + 4], prev[NAXES], vprev[2] = { 0, 0 }, dvmax = 0;
			bool corner_exact = false;
			for (int i = 0; i < n; i++) dev[i] = 1e9;
			memcpy(prev, C.mo.pos, sizeof prev);
			for (int k = 0; k < 4000; k++) {
				while (pushed < n && motion_wants_more(&C.mo)) {
					gc_op_t op = { .kind = OP_LINE, .feed = F, .line = pushed, .tol = (float)tol };
					memcpy(op.end, P[pushed], sizeof op.end);
					motion_push(&C.mo, &op);
					pushed++;
				}
				/* the corner's queue entry must still end exactly on the programmed corner */
				for (int q = 0; q < C.mo.qn; q++) {
					const gc_op_t *o = &C.mo.q[(C.mo.qh + q) % MQ_LEN];
					if (o->line == corner && o->end[0] == P[corner][0] && o->end[1] == P[corner][1]) corner_exact = true;
				}
				fx_run(10);
				/* distance of each programmed point to this tick's piece of the path */
				for (int i = 0; i < n; i++) {
					double ax = C.mo.pos[0] - prev[0], ay = C.mo.pos[1] - prev[1], l2 = ax * ax + ay * ay;
					double s = l2 > 0 ? CLAMP(((P[i][0] - prev[0]) * ax + (P[i][1] - prev[1]) * ay) / l2, 0.0, 1.0) : 0;
					dev[i] = fmin(dev[i], hypot(prev[0] + s * ax - P[i][0], prev[1] + s * ay - P[i][1]));
				}
				double v[2] = { (C.mo.pos[0] - prev[0]) / 0.010, (C.mo.pos[1] - prev[1]) / 0.010 };
				if (C.mo.line > 4 && C.mo.line < n - 4 && abs(C.mo.line - corner) > 3)
					for (int a = 0; a < 2; a++) dvmax = fmax(dvmax, fabs(v[a] - vprev[a]));
				memcpy(vprev, v, sizeof vprev);
				memcpy(prev, C.mo.pos, sizeof prev);
				if (pushed >= n && motion_idle(&C.mo)) break;
			}
			double dmax = 0;
			for (int i = 0; i < n; i++) dmax = fmax(dmax, dev[i]);
			res[pass][0] = dmax; res[pass][1] = dvmax;
			printf("  zig-zag contour, tol %.2f: %u merged, %u vertex moves, max point deviation %.4f mm, largest axis step %.2f mm/s per tick\n",
				tol, C.mo.merged, C.mo.smoothed, dmax, dvmax);
			CHECK_NEAR(C.mo.pos[0], P[n - 1][0], 1e-9); CHECK_NEAR(C.mo.pos[1], P[n - 1][1], 1e-9);
			CHECK(corner_exact);
			if (pass) { CHECK(C.mo.merged > 10); CHECK(C.mo.smoothed > 0); }
			else { CHECK(C.mo.merged == 0); CHECK(C.mo.smoothed == 0); }
		}
		CHECK(res[1][0] <= 0.04 + 0.002);                    /* the tolerance holds (10 ms sampling adds a little) */
		CHECK(res[1][1] < 0.5 * res[0][1]);                  /* the zig-zag's speed steps are mostly gone */
	}

	/* 300 % feed override never plans above the cap */
	memcpy(t, C.mo.pos, sizeof t);
	t[1] += 30; C.mo.feed_ov = 300;
	motion_move_to(&C.mo, t, 1000, false);
	run_t r3 = run_path(NULL);
	CHECK(r3.vmax <= CAP_SPS / SET.ax[1].steps_per_mm + 1e-6);
	C.mo.feed_ov = 100;
}
