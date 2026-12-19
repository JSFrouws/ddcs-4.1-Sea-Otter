/* Controller periodic work: inputs (E-stop, limits), program feeding (incl. TryCut
 * and multi-part jobs), motion events, outputs, remote-start countdown, agent card. */
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "machine.h"
#include "macro.h"
#include "estimate.h"
#include "../perf.h"

static bool level_active(int port, bool active_high)
{
	if (port <= 0 || port > 18) return false;
	bool high = (C.inputs >> (port - 1)) & 1u;
	return high == active_high;
}

/* the home switch (homing's callback) and the limit switch: one input unless home.separate_inputs */
static bool switch_active(int axis) { return level_active(axis_home_port(axis), axis_home_level_high(axis)); }
static bool limit_active(int axis) { return level_active(SET.ax[axis].limit_port, axis_level_high(axis)); }
bool ctl_probe_active(void) { return level_active(SET.probe_port, SET.probe_level_high); }

/* the level gate under every block (motion.c emit_block): E-stop and drives off stop everything, a
 * tripped switch its own direction. Edges alone missed a move that never reached the switch
 * edge, and the FPGA's own limit function can't be used with NC switches (fpga-motion.md) */
static bool axis_blocked(int axis, int dir)
{
	if (C.m == M_ESTOP || C.m == M_OFF) return true;
	return C.lim_active[axis] && C.lim_dir[axis] == dir;
}

/* Motion trace (user 2026-10-31: "a log of the move, does it keep to jerk and accel"):
 * every heartbeat (20 ms) the commanded steps and the FPGA counters, while anything moves and
 * one second after. GET /api/v1/trace returns it as CSV; the HTTP poller was far too coarse. */
#define TRACE_N 4096
/* mpg/blocks/held (2026-10-31): the wheel latency split - raw wheel count changes -> first
 * block out (blocks counter) -> FPGA counter moves. Recorded while the pendant is held too,
 * so a click at rest is in the trace. */
static struct { uint32_t t; int64_t cmd[NAXES]; int32_t fpga[NAXES]; uint16_t mpg; uint32_t blocks; uint8_t held, busy, queue; uint16_t tick_us; } trace[TRACE_N];
static int trace_head, trace_len;
static uint64_t trace_t0, trace_busy_ms;

static void trace_add(void)
{
	uint64_t now = now_ms();
	if (!motion_idle(&C.mo) || C.pend.held) trace_busy_ms = now;
	if (now - trace_busy_ms > 1000 || !trace_busy_ms) return;
	if (!trace_len) trace_t0 = now;
	int i = (trace_head + trace_len) % TRACE_N;
	if (trace_len < TRACE_N) trace_len++; else trace_head = (trace_head + 1) % TRACE_N;
	trace[i].t = (uint32_t)(now - trace_t0);
	for (int a = 0; a < NAXES; a++) { trace[i].cmd[a] = C.mo.steps[a]; trace[i].fpga[a] = C.fpos[a]; }
	trace[i].mpg = C.fp.last_mpg; trace[i].blocks = C.mo.blocks; trace[i].held = C.pend.held;   /* blocks sent */
	trace[i].busy = C.mo.hw_busy;                        /* FPGA axes still stepping at this slice (2026-11-01: jog ripple) */
	trace[i].queue = (uint8_t)(C.mo.q_est > 255 ? 255 : C.mo.q_est);   /* blocks queued in the FPGA */
	trace[i].tick_us = (uint16_t)(PERF.tick_us_last > 65535 ? 65535 : PERF.tick_us_last);   /* the previous tick's cost */
}

size_t ctl_trace_csv(char **out, bool clear)
{
	char *buf = NULL; size_t len = 0;
	FILE *f = open_memstream(&buf, &len);
	if (!f) { *out = NULL; return 0; }
	fprintf(f, "t_ms,x_cmd,x_fpga,y_cmd,y_fpga,z_cmd,z_fpga,a_cmd,a_fpga,x_spm,y_spm,z_spm,a_spm,mpg,blocks,held,busy,tick_us,queue\n");
	for (int k = 0; k < trace_len; k++) {
		int i = (trace_head + k) % TRACE_N;
		fprintf(f, "%u", trace[i].t);
		for (int a = 0; a < NAXES; a++) fprintf(f, ",%lld,%d", (long long)trace[i].cmd[a], trace[i].fpga[a]);
		for (int a = 0; a < NAXES; a++) fprintf(f, ",%g", SET.ax[a].steps_per_mm);
		fprintf(f, ",%u,%u,%u,%u,%u,%u\n", trace[i].mpg, trace[i].blocks, trace[i].held, trace[i].busy, trace[i].tick_us, trace[i].queue);
	}
	fclose(f);
	if (clear) trace_len = trace_head = 0;
	*out = buf;
	return len;
}

void ctl_apply_axis_config(void)
{
	fpga_axis_cfg_t cfg[NAXES];
	for (int a = 0; a < NAXES; a++) {
		const axis_set_t *s = &SET.ax[a];
		/* Limit and home switches are NOT handed to the FPGA (found on the machine 2026-10-31):
		 * its own limit function treats a closed input as active and blocks every move, so
		 * NC switches (closed at rest) froze all three axes. It also cannot brake along the
		 * path, and with one shared switch per axis it would block moving off it again.
		 * Limits and homing are entirely in software (switch_active, limits.level_high). */
		cfg[a] = (fpga_axis_cfg_t){ .limit_port_pos = 0, .limit_port_neg = 0,
			.home_port = 0, .alarm_port = (uint8_t)s->alarm_port,
			.dir_invert = s->dir_invert, .pulse_high = s->pulse_high, .out = (int8_t)(s->output ? s->output : -1) };
	}
	int8_t was[NAXES];
	memcpy(was, C.fp.chan, sizeof was);
	fpga_init(&C.fp, cfg);
	C.mo.fpga_mode = -1;                                  /* block mode is set again on the next tick */
	/* an axis moved to another connector: that channel's counter takes over the axis'
	 * position (counters are per channel), so the position check sees no jump and nothing moves */
	for (int a = 0; a < NAXES && C.mo.f; a++)             /* C.mo.f: not at start-up, motion owns the position */
		if (C.fp.chan[a] != was[a]) fpga_preset(&C.fp, a, (int32_t)C.mo.steps[a]);
}

/* The position file "<work>.pos": x y z a rest homed. It is rewritten 2 s after the machine
 * comes to rest (rest = 1) and marked rest = 0 once when it starts moving, so after a power
 * cut it is either the exact position at rest, or known to be stale.
 * Never fsync'd from the tick: on this ext3/eMMC an fsync blocks the loop 520-570 ms, and
 * the moving-marker write runs on EVERY wheel click from standstill - that was the "half a
 * second late" pendant (trace 2026-11-01: 73 stalls in one session). The kernel flushes
 * within its commit interval (5 s); only ctl_save (idle, 30 s) and exit sync. */
static char resume_path[256]; static int resume_at;   /* the program line from the position file */
static double resume_start[NAXES]; static int resume_start_wcs = -1;   /* ... and where it started */

static int load_pos(double p[NAXES], int *homed)
{
	const double photo[NAXES] = { 464.207, 274.491, -91.201, -1.0 };   /* last known (vendor screen) */
	memcpy(p, photo, sizeof photo);
	*homed = 0;
	char path[300];
	snprintf(path, sizeof path, "%s.pos", C.wd_path);
	FILE *f = fopen(path, "r");
	if (!f) return 0;
	int rest = 0;
	int n = fscanf(f, "%lf %lf %lf %lf %d %d", &p[0], &p[1], &p[2], &p[3], &rest, homed);
	resume_path[0] = 0; resume_at = 0;
	if (n == 6 && fscanf(f, " prog %d %255[^\n]", &resume_at, resume_path) != 2) resume_path[0] = 0;
	resume_start_wcs = -1;
	if (resume_path[0] && fscanf(f, " start %lf %lf %lf %lf %d", &resume_start[0], &resume_start[1], &resume_start[2], &resume_start[3], &resume_start_wcs) != 5)
		resume_start_wcs = -1;
	fclose(f);
	if (n < 4) { memcpy(p, photo, sizeof photo); return 0; }
	if (n < 6) { *homed = 0; rest = 1; }                 /* an older file: position only */
	return rest;
}

static void pos_write(bool rest, bool sync)
{
	char path[300], tmp[310];
	snprintf(path, sizeof path, "%s.pos", C.wd_path);
	snprintf(tmp, sizeof tmp, "%s.new", path);
	FILE *f = fopen(tmp, "w");
	if (!f) return;
	fprintf(f, "%.4f %.4f %.4f %.4f %d %d\n", C.mo.pos[0], C.mo.pos[1], C.mo.pos[2], C.mo.pos[3], rest, rest && C.homed);
	/* and roughly where the program was (user 2026-10-24: after a power cut, come back there):
	 * the line running, or the resume point; 0 = just the program */
	const program_t *pg = C.macro_on ? &C.saved_prog : &C.prog;
	if (pg->loaded && pg->path[0] == '/') {
		int line = C.macro_on ? C.saved_resume : (C.m == M_RUN || C.m == M_HOLD || C.m == M_TOOL) ? C.mo.line : C.resume_line;
		fprintf(f, "prog %d %s\n", line > 0 ? line : 0, pg->path);
		if (!C.macro_on) fprintf(f, "start %.4f %.4f %.4f %.4f %d\n", C.run_start[0], C.run_start[1], C.run_start[2], C.run_start[3], C.run_start_wcs);
	}
	fflush(f); if (sync) fsync(fileno(f)); fclose(f);
	rename(tmp, path);                                   /* never a half-written file */
}

static void pos_track(void)
{
	static int written = -1, homed_w = -1, resume_w = -2;   /* 1 rest written, 0 moving written */
	static const char *text_w;
	static uint64_t rest_since;
	bool rest = motion_idle(&C.mo) && !C.mo.dry && C.m != M_HOMING && C.m != M_ESTOP;
	static uint64_t run_w;                               /* while a program runs: its line once a minute */
	if (C.m == M_RUN && now_ms() - run_w > 60000) { run_w = now_ms(); pos_write(false, false); written = 0; }
	if (!rest) {
		rest_since = 0;
		if (written != 0) { pos_write(false, false); written = 0; }
		return;
	}
	if (!rest_since) rest_since = now_ms();
	if ((written != 1 || homed_w != C.homed || resume_w != C.resume_line || text_w != C.prog.text) && now_ms() - rest_since > 2000) {
		pos_write(true, false); written = 1; homed_w = C.homed; resume_w = C.resume_line; text_w = C.prog.text;
	}
}

void ctl_save(void)
{
	settings_save(C.cfg_path);
	workdata_save(C.wd_path);
	pos_write(motion_idle(&C.mo) && !C.mo.dry, true);
}

void ctl_init(bus_t *bus, bool sim, const char *cfg_path, const char *wd_path)
{
	memset(&C, 0, sizeof C);
	C.sim = sim; C.cfg_path = cfg_path; C.wd_path = wd_path;
	C.probe_block.axis = -1;
	macro_keys_load();
	settings_defaults(&SET);
	settings_load(cfg_path);
	workdata_defaults(&WD);
	workdata_load(wd_path);
	fpga_attach(&C.fp, bus);
	ctl_apply_axis_config();
	/* machine position: the FPGA's own counters if it has any (they survive app restarts while
	 * the unit is powered - the vendor app restores them at boot too), else our saved file */
	double p[NAXES];
	int was_homed, rest = load_pos(p, &was_homed);
	fpga_heartbeat(&C.fp);
	fpga_positions(&C.fp, C.fpos);
	bool have = false;
	for (int a = 0; a < NAXES; a++) have |= C.fpos[a] != 0;
	for (int a = 0; a < NAXES; a++) {
		if (have) p[a] = C.fpos[a] / SET.ax[a].steps_per_mm;
		else fpga_preset(&C.fp, a, (int32_t)llround(p[a] * SET.ax[a].steps_per_mm));
	}
	motion_init(&C.mo, &C.fp, p);
	C.mo.switch_active = switch_active;
	C.mo.probe_active = ctl_probe_active;
	C.mo.axis_blocked = axis_blocked;
	C.mo.range = ctl_axis_range;
	C.resume_line = C.work_done = -1; C.touch_axis = -1; C.limit_axis = -1;
	C.rpm = SET.spindle_default;
	C.m = M_IDLE;
	/* user 2026-10-23: optionally keep "homed" over a restart. The drives were reset too (a
	 * small clunk): expect ~1/100-1/50 turn, 0.05-0.1 mm on a 5 mm screw - re-home for precision */
	if (SET.retain_homed && was_homed && rest) {
		C.homed = true;
		ctl_toast(false, "Homed state kept from before restart - re-home for accuracy");
	} else if (SET.retain_homed && was_homed) ctl_toast(true, "Not homed: power lost while moving");
	/* the program it was on, and roughly where (never started by itself) */
	if (resume_path[0] && program_load(&C.prog, resume_path) == 0) {
		ctl_run_start_assumed();
		if (resume_start_wcs >= 0 && resume_start_wcs < NWCS) { memcpy(C.run_start, resume_start, sizeof C.run_start); C.run_start_wcs = resume_start_wcs; }
		if (resume_at > 0 && resume_at < C.prog.nlines) {
			C.resume_line = resume_at; C.work_done = resume_at - 1;
			ctl_toast(false, "Restarted: %s, Start continues near line %d - check first", C.prog.name, resume_at + 1);
		} else ctl_toast(false, "Back after a restart: %s loaded", C.prog.name);
	}
	C.inputs = fpga_inputs(&C.fp);
	for (int a = 0; a < NAXES; a++) {
		C.lim_active[a] = limit_active(a);
		C.lim_dir[a] = C.lim_active[a] ? 2 : 0;
		if (C.lim_active[a] && C.m == M_IDLE) {          /* active since power-up: direction unknown */
			C.m = M_LIMIT; C.limit_axis = a; C.limit_dir = 0;
			ctl_toast(true, "%c limit input active at start-up - check switch or level", AXIS_CH[a]);
		}
	}
}

/* ---- program feeding ---- */
static void move_if(const double p[NAXES], double feed, bool rapid)
{
	double q[NAXES], d = 0;
	motion_queued_end(&C.mo, q);
	for (int a = 0; a < NAXES; a++) d = fmax(d, fabs(p[a] - q[a]));
	if (d > 1e-9) motion_move_to(&C.mo, p, feed, rapid);
}

/* to a program position (machine) the safe way: Z up to the safe level of both work
 * offsets, across, then down - used between parts and after a skipped / macro tool change */
static void approach(const double to[NAXES], int wcs_from, int wcs_to)
{
	double p[NAXES];
	motion_queued_end(&C.mo, p);
	double t[NAXES];
	memcpy(t, to, sizeof t);
	if (C.run_mode == ARM_TRYCUT) t[AX_Z] = ctl_trycut_z();
	p[AX_Z] = fmax(p[AX_Z], fmax(WD.wcs[wcs_from].off[AX_Z], WD.wcs[wcs_to].off[AX_Z]) + SET.safe_z);
	move_if(p, 0, true);
	p[AX_X] = t[AX_X]; p[AX_Y] = t[AX_Y]; p[AX_A] = t[AX_A];
	move_if(p, 0, true);
	bool above = t[AX_Z] >= WD.wcs[wcs_to].off[AX_Z];  /* above the work zero: rapid, below: feed */
	move_if(t, above ? 0 : fmax(C.gc.feed, 1), above);
}

/* multi-part job: the program's tool segments (program_t.tc_line) */
static int seg_first_line(int s) { return s > 0 ? C.prog.tc_line[s - 1] : 0; }
static int seg_end_line(int s) { return s < C.prog.ntc ? C.prog.tc_line[s] : INT_MAX; }
static int job_after(int i) { for (int k = i + 1; k < NWCS; k++) if (ctl_wcs_in_job(k)) return k; return -1; }

/* part n, tool segment s: safe Z, rebuild the program state at the segment's first line,
 * go there. The first part of a new segment starts AT its M6 line, so the tool change runs
 * once (and returns to this part); the other parts start just after it. */
static void start_part(int s, int n)
{
	bool new_tool = s != C.job_seg;
	int from = C.job_idx;
	double p[NAXES];
	motion_queued_end(&C.mo, p);
	p[AX_Z] = fmax(p[AX_Z], fmax(WD.wcs[from].off[AX_Z], WD.wcs[n].off[AX_Z]) + SET.safe_z);
	move_if(p, 0, true);
	/* a program with G91 starts on every part where it started on the first one (relative to
	 * that part's zero); a G90 one from here, as before */
	double st[NAXES];
	if (C.prog.incremental) ctl_run_start_at(n, st); else memcpy(st, p, sizeof st);
	gc_begin(&C.gc, C.prog.text, C.prog.len, st);
	C.gc.force_wcs = n; C.gc.apply_g10 = C.run_mode == ARM_RUN;
	int line = seg_first_line(s) + (s > 0 && !new_tool ? 1 : 0);
	if (line > 0) {
		gc_seek(&C.gc, line);
		if (!new_tool || SET.tc_mode == 2) approach(C.gc.pos, from, n);   /* else the tool change goes there */
	} else if (C.prog.incremental) approach(st, from, n);
	C.job_idx = n; C.job_seg = s;
	if (new_tool) ctl_toast(false, "Next tool (T%d): parts again from G%d", C.prog.tc_tool[s - 1], 54 + n);
	else ctl_toast(false, "Next part: G%d%s", 54 + n, C.prog.ntc ? " (same tool)" : "");
}

static void next_part_or_end(void)
{
	if (C.job_idx >= 0) {
		int n = job_after(C.job_idx), s = C.job_seg;
		if (n < 0 && s < C.prog.ntc && SET.job_order == 0) { n = job_after(-1); s++; }   /* every part has had this tool */
		if (n >= 0) { start_part(s, n); return; }
	}
	gc_op_t e = { .kind = OP_END, .line = C.prog.nlines - 1 };
	if (motion_push(&C.mo, &e)) C.feeding = false;
}

/* ---- tool change at an M6 (reached by the motion, not the feeder: positions are real) ---- */
static bool tc_macro_path(int t, char *out, size_t n)
{
	const char *dirs[2] = { macro_dir_user, macro_dir_sys };
	for (int k = 0; k < 2; k++) {                       /* per tool first, then the general one */
		if (!dirs[k][0]) continue;
		snprintf(out, n, "%.200s/toolchange-T%d.nc", dirs[k], t);
		if (!access(out, R_OK)) return true;
	}
	for (int k = 0; k < 2; k++) {
		if (!dirs[k][0]) continue;
		snprintf(out, n, "%.200s/toolchange.nc", dirs[k]);
		if (!access(out, R_OK)) return true;
	}
	return false;
}

static void tc_by_hand(int t, int w);

static void tool_change(int t)
{
	motion_hold(&C.mo, false);                          /* the motion stops itself at a pause op */
	C.tc_tool = t;
	for (int k = 0; k < NWCS; k++) memcpy(C.tc_off[k], WD.wcs[k].off, sizeof C.tc_off[k]);
	int w = ctl_prog_wcs();
	if (SET.tc_mode == 2 || t == WD.loaded_tool || C.run_mode == ARM_SIM) {
		ctl_toast(false, C.run_mode == ARM_SIM ? "M6 T%d: simulated, no stop" : t == WD.loaded_tool ? "M6 T%d: already in" : "M6 T%d ignored (Settings > Tool change)", t);
		if (C.run_mode != ARM_SIM && t >= 1 && t <= NTOOLS) WD.loaded_tool = t;
		approach(C.gc.pos, w, w);                        /* a multi-part job may continue on another part */
		C.feed_wait = false;
		return;
	}
	C.spindle = false; C.coolant = 0;
	if (SET.tc_mode == 1) {
		char path[256], err[160];
		size_t len;
		if (!tc_macro_path(t, path, sizeof path)) ctl_toast(true, "No toolchange-T%d.nc or toolchange.nc macro - change by hand", t);
		else {
			char *text = macro_expand_file(path, &len, err, sizeof err);
			int mc = -1;
			if (text && !C.homed) {                       /* machine coordinates before homing: not run */
				gc_t chk;
				gc_begin(&chk, text, len, C.mo.pos);
				gc_seek(&chk, 1 << 30);
				mc = chk.mc_line;
			}
			if (!text) ctl_toast(true, "Tool-change macro: %s - change by hand", err);
			else if (mc >= 0) {
				ctl_toast(true, "Tool-change macro line %d uses machine coordinates (G53/G28) - not homed, change by hand", mc + 1);
				free(text);
			} else {
				free(C.tc_text);
				C.tc_text = text;
				double p[NAXES];
				motion_queued_end(&C.mo, p);
				gc_begin(&C.tc_gc, text, len, p);
				C.tc_gc.force_wcs = w;
				C.tc_state = TC_MACRO;
				const char *b = strrchr(path, '/');
				ctl_toast(false, "M6 T%d: running %s", t, b ? b + 1 : path);
				return;
			}
		}
	}
	/* by hand, with the tool setter: first the tool that is in, unless it is measured already */
	C.tc_setter = false; C.tc_measured = false;
	if (SET.setter) {
		const char *why = ctl_setter_why_not();
		if (why) ctl_toast(true, "Tool setter not used: %s - change by hand and touch off Z", why);
		else {
			C.tc_setter = true;
			if (!ctl_setter_ref_ok()) {
				snprintf(C.pause_msg, sizeof C.pause_msg, "M6: measuring the tool in now on the tool setter");
				C.tc_state = TC_MEASURE;
				ctl_setter_start(TS_OLD);
				return;
			}
		}
	}
	tc_by_hand(t, w);
}

/* by hand: Z up to the tool-change Z (the safe height when not homed), optionally to the
 * tool-change position, then M_TOOL */
static void tc_by_hand(int t, int w)
{
	double p[NAXES];
	memcpy(p, C.mo.pos, sizeof p);
	p[AX_Z] = fmax(p[AX_Z], ctl_tc_z(w));               /* never down */
	if (SET.tc_where == 1 && C.homed) {
		p[AX_Z] = fmax(p[AX_Z], SET.tc[2]);
		move_if(p, 0, true);
		p[AX_X] = SET.tc[0]; p[AX_Y] = SET.tc[1];
		move_if(p, 0, true);
		p[AX_Z] = SET.tc[2];
	} else if (SET.tc_where == 1) ctl_toast(true, "Not homed - changing tool here, not at the set position");
	move_if(p, 0, true);
	snprintf(C.pause_msg, sizeof C.pause_msg, "M6: going to change to T%d%s", t, C.tc_setter ? " (measured on the tool setter after)" : "");
	C.tc_state = TC_GOING;
}

/* ---- tool setter: up to the start height, across, probe down, back up ---- */
const char *ctl_setter_why_not(void)
{
	if (!SET.probe_port) return "no probe input set (Settings > Homing & limits)";
	if (!C.homed) return "not homed (the setter is in machine coordinates)";
	if (SET.gc_tlo) return "G43 applies the Tools table length (Settings > G-code) - use one or the other";
	double lo, hi;                                      /* the setter and its probing travel inside the box */
	for (int a = 0; a < 2; a++)
		if (ctl_axis_range(a, &lo, &hi) && (SET.setter_pos[a] < lo - 1e-6 || SET.setter_pos[a] > hi + 1e-6))
			return a == AX_X ? "setter X outside the limits (Settings > Tool change)" : "setter Y outside the limits (Settings > Tool change)";
	if (ctl_axis_range(AX_Z, &lo, &hi) && (SET.setter_pos[2] > hi + 1e-6 || SET.setter_pos[2] - SET.setter_travel < lo - 1e-6))
		return "setter start Z or its probing travel outside the Z limits (Settings > Tool change)";
	return NULL;
}

bool ctl_setter_ref_ok(void)
{
	if (!C.ts_ref_ok || !C.homed) return false;
	for (int k = 0; k < NWCS; k++) if (fabs(WD.wcs[k].off[AX_Z] - C.ts_ref_z[k]) > 1e-9) return false;   /* a work Z set again */
	return true;
}

static void setter_ref(double trig)
{
	C.ts_ref = trig; C.ts_ref_ok = true;
	for (int k = 0; k < NWCS; k++) C.ts_ref_z[k] = WD.wcs[k].off[AX_Z];
}

void ctl_setter_start(int why)
{
	C.ts.why = why;
	if (ctl_probe_active()) {                               /* pressed before it is reached: wiring, level, or a crash */
		C.ts.phase = 0;
		C.mo.probe.fail = 3; C.mo.ev = MEV_PROBE_FAIL;   /* handled like a failed probe, next tick */
		return;
	}
	double p[NAXES], lo, hi;
	motion_queued_end(&C.mo, p);
	/* across at the safe height of the work (never through the stock or the clamps) and at
	 * least the setter's start height; never down, never past the Z limit */
	int w = why == TS_REF ? WD.active : ctl_prog_wcs();
	double lift = fmax(p[AX_Z], fmax(SET.setter_pos[2], WD.wcs[w].off[AX_Z] + SET.safe_z));
	if (ctl_axis_range(AX_Z, &lo, &hi)) lift = fmax(fmin(lift, hi), p[AX_Z]);
	C.ts.lift = lift; C.ts.t0 = now_ms();
	p[AX_Z] = lift;
	move_if(p, 0, true);
	p[AX_X] = SET.setter_pos[0]; p[AX_Y] = SET.setter_pos[1];
	move_if(p, 0, true);
	p[AX_Z] = SET.setter_pos[2];
	move_if(p, 0, true);
	C.ts.phase = 1;
}

static void setter_done(bool ok, double trig, const char *fail)
{
	int why = C.ts.why;
	C.ts.phase = 0; C.ts.why = 0;
	if (why == TS_REF) {
		if (ok) {
			setter_ref(trig);
			ctl_toast(false, "Tool length measured (setter at machine Z%.3f) - the next M6 measures only the new tool", trig);
		} else ctl_toast(true, "Tool setter: %s", fail);
		if (C.m == M_PROBING) act(C_DONE, NULL, SRC_MACHINE);
		return;
	}
	if (why == TS_OLD) {                                /* during an M6: then the change itself */
		if (ok) setter_ref(trig);
		else {
			C.tc_setter = false;
			ctl_toast(true, "Tool setter: %s - change by hand and touch off Z", fail);
		}
		tc_by_hand(C.tc_tool, ctl_prog_wcs());
		return;
	}
	if (why == TS_NEW) {                                /* the new tool, back in M_TOOL */
		if (!ok) {
			C.tc_confirm = false;
			ctl_toast(true, "Tool setter: %s - try Start again, or touch off Z by hand and Start", fail);
			return;
		}
		double dz = trig - C.ts_ref;                    /* longer tool: it touches higher, the work Z is higher */
		for (int k = 0; k < NWCS; k++) WD.wcs[k].off[AX_Z] += dz;
		setter_ref(trig);
		workdata_save(C.wd_path);
		C.tc_measured = true;
		const char *no = can(C_START, NULL, SRC_MACHINE);
		if (no) { ctl_toast(true, "T%d measured (%+.3f mm, work Z shifted) - but: %s", C.tc_tool, dz, no); return; }
		act(C_START, NULL, SRC_MACHINE);                /* confirmed already: back to the program */
		ctl_toast(false, "T%d measured: %+.3f mm against the last tool, every work Z shifted - back to the program", C.tc_tool, dz);
	}
}

static void setter_tick(void)
{
	if (C.ts.phase == 1 && motion_idle(&C.mo) && C.mo.ev == MEV_NONE) {
		/* something stopped the approach (a runaway, a stuck FPGA, a limit): never probe from
		 * anywhere else than above the setter */
		const char *bad = !C.homed ? "the machine is no longer homed"
			: (fabs(C.mo.pos[AX_X] - SET.setter_pos[0]) > 0.01 || fabs(C.mo.pos[AX_Y] - SET.setter_pos[1]) > 0.01
			   || fabs(C.mo.pos[AX_Z] - SET.setter_pos[2]) > 0.01) ? "did not get to the setter position" : NULL;
		if (bad) { setter_done(false, 0, bad); return; }
		/* at an M6 the spindle was just switched off: give it the spindle wait to run down */
		if (C.ts.why == TS_OLD && now_ms() - C.ts.t0 < (uint64_t)(SET.spindle_delay * 1000)) return;
		motion_probe(&C.mo, AX_Z, -1, SET.setter_travel, SET.setter_seek, SET.setter_latch);
		C.ts.phase = 2;
	} else if (C.ts.phase == 2 && !C.mo.probe.on && C.mo.ev == MEV_NONE) {
		setter_done(false, 0, "the probe move was stopped");    /* motion_stop from elsewhere: no event comes */
	} else if (C.ts.phase == 3 && motion_idle(&C.mo) && C.mo.ev == MEV_NONE) {
		if (C.mo.pos[AX_Z] < C.ts.lift - 0.01) setter_done(false, 0, "stopped before it was back up");
		else setter_done(true, C.mo.probe.trig, NULL);
	}
}

static void setter_event(bool ok)
{
	if (!C.ts.why) return;
	if (!ok) {
		static const char *const FAILS[] = { "", "not reached within the probing travel", "did not release (stuck or wired wrong)",
			"the probe input is active before probing (wiring, level, or something on the setter)" };
		int f = C.mo.probe.fail;
		setter_done(false, 0, FAILS[f >= 1 && f <= 3 ? f : 1]);
		return;
	}
	double p[NAXES];                                    /* back up to the travel height, then report */
	memcpy(p, C.mo.pos, sizeof p);
	p[AX_Z] = fmax(p[AX_Z], C.ts.lift);
	move_if(p, 0, true);
	C.ts.phase = 3;
}

/* the tool-change macro runs as part of the program; afterwards back to the program */
static void feed_tc_macro(void)
{
	gc_op_t op;
	int budget = 200;
	while (motion_space(&C.mo) > 8 && motion_wants_more(&C.mo) && budget-- > 0) {
		int r = gc_next(&C.tc_gc, &op);
		if (r < 0) {
			act(C_STOP, NULL, SRC_MACHINE);
			ctl_toast(true, "Tool-change macro line %d: %s", C.tc_gc.err_line + 1, C.tc_gc.err);
			return;
		}
		if (r == 0 || op.kind == OP_END) {
			if (C.tc_tool >= 1 && C.tc_tool <= NTOOLS) WD.loaded_tool = C.tc_tool;
			workdata_save(C.wd_path);
			free(C.tc_text); C.tc_text = NULL;
			C.tc_state = TC_NONE;
			int w = ctl_prog_wcs();
			if (C.gc.spindle && C.run_mode == ARM_RUN) {
				gc_op_t s = { .kind = OP_SPINDLE, .ival = C.gc.spindle, .value = C.gc.rpm, .line = C.mo.line };
				motion_push(&C.mo, &s);
			}
			/* back to the program: from where the macro left the tool, never up to a Z the
			 * program had retracted to (see ctl_tc_cap_z) - the program goes on from there */
			double q[NAXES], via;
			motion_queued_end(&C.mo, q);
			if (C.run_mode != ARM_TRYCUT) ctl_tc_cap_z(C.gc.pos, q[AX_Z], w, &via);
			approach(C.gc.pos, w, w);
			C.feed_wait = false;
			return;
		}
		if (op.kind == OP_PAUSE && op.ival == PAUSE_TOOL) continue;   /* no M6 inside the M6 */
		op.line = C.mo.line >= 0 ? C.mo.line : op.line;   /* the listing stays on the program's M6 */
		motion_push(&C.mo, &op);
	}
}

static void feed_program(void)
{
	gc_op_t op;
	int budget = 200;                                   /* ops per tick: a deep refill never stalls a slice */
	if (C.tc_state == TC_MACRO) { feed_tc_macro(); return; }
	while (C.feeding && !C.feed_wait && motion_space(&C.mo) > 4 && motion_wants_more(&C.mo) && budget-- > 0) {
		int r = gc_next(&C.gc, &op);
		if (r < 0) {
			act(C_STOP, NULL, SRC_MACHINE);                /* first: its own "Stopped at line" toast must not hide the error */
			ctl_toast(true, "Line %d: %s", C.gc.err_line + 1, C.gc.err);
			return;
		}
		if (r == 0 || op.kind == OP_END) { next_part_or_end(); continue; }
		if (C.job_idx >= 0 && SET.job_order == 0 && op.line >= seg_end_line(C.job_seg)) { next_part_or_end(); continue; }   /* next tool: other parts first */
		if (C.run_mode == ARM_TRYCUT) {                     /* dry run: spindle off, Z fixed */
			if (op.kind == OP_SPINDLE) continue;
			/* user: TryCut stays at the clearance level above the work plane and never changes Z */
			if (op.kind == OP_LINE) op.end[AX_Z] = ctl_trycut_z();
		}
		if (op.kind == OP_PAUSE && op.ival == PAUSE_TOOL && SET.tc_mode != 2) {
			if (motion_push(&C.mo, &op)) C.feed_wait = true;   /* wait: dealt with when the motion gets there */
			return;
		}
		if (op.kind == OP_LINE && op.probe) {
			/* probing: nothing after it may be planned before the result is known - the next
			 * lines read it (#5061...) and continue from where the probe stopped */
			C.probe.kind = op.probe; C.probe.line = op.line; C.probe.queued = C.probe.hit = false;
			C.probe.op = op;                               /* queued by probe_start once at rest */
			C.feed_wait = true;
			return;
		}
		motion_push(&C.mo, &op);
	}
}

/* While the probing move runs: the touch (or its loss) stops it, and the position is the
 * FPGA counter at that moment - latched fresh, not the commanded position, which runs the
 * queue (30 ms while probing) ahead. The input is read once a tick (10 ms): the result is
 * within feed x 10 ms of the touch, plus the input's own filter. */
static void probe_watch(void)
{
	if (!C.probe.kind || C.probe.hit || (C.m != M_RUN && C.m != M_HOLD)) return;
	const motion_t *m = &C.mo;
	if (!(m->active && m->op.kind == OP_LINE && m->op.probe)) return;
	if (m->dry || C.run_mode == ARM_TRYCUT) return;     /* nothing real to touch: it runs to its end */
	bool on = ctl_probe_active();
	bool touch = C.probe.kind == PROBE_TOUCH || C.probe.kind == PROBE_TOUCH_ERR;
	bool want = touch ? on : !on;
	if (!want) return;
	if (!m->dry) {
		int32_t cnt[NAXES];
		fpga_heartbeat(&C.fp);                           /* each heartbeat write latches the counters */
		fpga_positions(&C.fp, cnt);
		for (int a = 0; a < NAXES; a++) C.probe.at[a] = cnt[a] / SET.ax[a].steps_per_mm;
	} else memcpy(C.probe.at, m->pos, sizeof C.probe.at);
	C.probe.hit = true;
	motion_brake(&C.mo);                                 /* brakes on the path; what is queued (<= 30 ms) plays, nothing flushed */
}

/* Everything before the probing move has played and the machine is at rest: check the
 * input now - touched already (or, G38.4/.5, not touching) stops the program without a
 * single step of the probing move - then queue it */
#define PROBE_SETTLE_MS 30
static double probe_from[NAXES];

static void probe_start(void)
{
	bool real = !C.mo.dry && C.run_mode != ARM_TRYCUT;
	bool touch = C.probe.kind == PROBE_TOUCH || C.probe.kind == PROBE_TOUCH_ERR;
	/* a bouncing contact (a loose wire, a real probe lifting off) settles before it is judged:
	 * a bounce never reads as "already touching" */
	if (real && now_ms() - C.probe_chg_ms < PROBE_SETTLE_MS) return;
	if (real && (touch ? ctl_probe_active() : !ctl_probe_active())) {
		act(C_STOP, NULL, SRC_MACHINE);
		ctl_toast(true, touch ? "Probe already touching - nothing moved" : "G38.4/5: probe not touching - nothing moved");
		return;
	}
	memcpy(probe_from, C.mo.pos, sizeof probe_from);
	if (motion_push(&C.mo, &C.probe.op)) C.probe.queued = true;
}

/* "Z-44.387" for the axes the probing move travelled (work coordinates) */
static void probe_where(char *b, size_t n, const double at[NAXES])
{
	const double *o = WD.wcs[ctl_prog_wcs()].off;
	size_t k = 0; b[0] = 0;
	for (int a = 0; a < NAXES && k < n; a++)
		if (fabs(C.probe.op.end[a] - probe_from[a]) > 1e-6)
			k += (size_t)snprintf(b + k, n - k, "%s%c%.3f", k ? " " : "", AXIS_CH[a], at[a] - o[a]);
}

/* the probing move has stopped and everything has played: the program goes on from here */
static void probe_finish(void)
{
	int kind = C.probe.kind, line = C.probe.line;
	bool hit = C.probe.hit;
	C.probe.kind = 0;
	C.feed_wait = false;
	if (C.mo.dry || C.run_mode == ARM_TRYCUT) return;  /* simulated: as the program was read (touched at the end) */
	double at[NAXES];
	memcpy(at, hit ? C.probe.at : C.mo.pos, sizeof at);
	gc_probe_done(&C.gc, at, hit);
	memcpy(C.gc.pos, C.mo.pos, sizeof C.gc.pos);        /* the next move starts where it really is */
	C.probe_last.valid = true; C.probe_last.hit = hit; C.probe_seq++;
	memcpy(C.probe_last.at, at, sizeof at);
	char where[48];
	probe_where(where, sizeof where, at);
	if (hit) snprintf(C.probe_note, sizeof C.probe_note, "probe %s", where);
	else snprintf(C.probe_note, sizeof C.probe_note, "probe: no contact");
	if (!hit && (kind == PROBE_TOUCH_ERR || kind == PROBE_LOSE_ERR)) {
		act(C_STOP, NULL, SRC_MACHINE);
		ctl_toast(true, kind == PROBE_TOUCH_ERR ? "G38.2: no contact (line %d)" : "G38.4: contact not lost (line %d)", line + 1);
		return;
	}
	if (hit) { ctl_toast(false, "Probe %s %s (G%d)", kind <= PROBE_TOUCH_ERR ? "touched" : "released", where, 54 + ctl_prog_wcs()); C.msg_ms = 8000; }
}

/* A touch while jogging (keys, wheel, any axis) or during a Goto move stops it (owner,
 * local-69). Only a touch after the input was free for PROBE_SETTLE_MS counts: a contact
 * bouncing as it lifts off never stops the jog that moves it away. */
static void probe_jog_guard(void)
{
	if (C.probe_block.axis >= 0 && (!C.pend.held || C.pend.axis != C.probe_block.axis)) C.probe_block.axis = -1;
	if (!SET.probe_port) return;
	bool on = ctl_probe_active();
	uint64_t now = now_ms();
	/* the probe free again (for PROBE_SETTLE_MS) frees the blocked direction too (owner, R1b) */
	if (C.probe_block.axis >= 0 && !on && !C.probe_was && now - C.probe_chg_ms >= PROBE_SETTLE_MS) C.probe_block.axis = -1;
	if (on == C.probe_was) return;
	bool settled = now - C.probe_chg_ms >= PROBE_SETTLE_MS;
	C.probe_was = on; C.probe_chg_ms = now;
	if (!on || !settled || C.mo.dry || motion_idle(&C.mo) || C.mo.probe.on) return;   /* the tool setter's own probing move is meant to touch */
	int wa = -1;                                         /* a wheel move: the axis it drives */
	for (int a = 0; a < NAXES; a++) if (fabs(C.mo.nudge[a]) > 1e-9 || (fabs(C.mo.jv[a]) > 1e-12 && !C.mo.jog[a] && !C.mo.kstep[a])) wa = a;
	if (C.m == M_MOVE) act(C_STOP, NULL, SRC_MACHINE);
	else if (C.m == M_IDLE || C.m == M_TOOL) motion_stop(&C.mo, false);
	else return;
	if (wa >= 0 && C.pend.held && C.pend.axis == wa) { C.probe_block.axis = wa; C.probe_block.dir = C.mo.last_dir[wa]; }
	ctl_toast(true, "Probe touched - jog stopped");
}

static void motion_events(void)
{
	mev_t ev = C.mo.ev;
	gc_op_t op = C.mo.ev_op;
	if (ev == MEV_NONE) return;
	if (ev == MEV_END && (C.mo.hw_busy || C.mo.q_est)) return;   /* finished only when the FPGA is too (block mode: its queue played out) */
	C.mo.ev = MEV_NONE;
	arg_t a = { 0 };
	switch (ev) {
	case MEV_SPINDLE:
		if (C.run_mode == ARM_RUN) { C.spindle = op.ival != 0; if (op.value > 0) C.rpm = op.value; }
		break;
	case MEV_COOLANT: if (C.run_mode != ARM_SIM) C.coolant = op.ival; break;
	case MEV_PAUSE:
		if (op.ival == PAUSE_TOOL) {
			if (SET.tc_mode == 2) { if (op.value >= 1 && op.value <= NTOOLS) WD.loaded_tool = (int)op.value; motion_hold(&C.mo, false); break; }
			tool_change((int)op.value);
			break;
		}
		snprintf(C.pause_msg, sizeof C.pause_msg, "M%d: program pause - Start continues", op.ival == PAUSE_M1 ? 1 : 0);
		act(C_PAUSE, NULL, SRC_MACHINE);
		ctl_toast(false, "%s", C.pause_msg);
		break;
	case MEV_END: act(C_DONE, NULL, SRC_MACHINE); break;
	case MEV_HOMED: a.dir = 1; act(C_DONE, &a, SRC_MACHINE); break;
	case MEV_HOME_FAIL: a.dir = 0; act(C_DONE, &a, SRC_MACHINE); break;
	case MEV_PROBED: setter_event(true); break;
	case MEV_PROBE_FAIL: setter_event(false); break;
	default: break;
	}
}

static void inputs(void)
{
	C.inputs = fpga_inputs(&C.fp);
	bool held = C.pend.held;
	C.pend = fpga_pendant(&C.fp);
	if (held && !C.pend.held) motion_nudge_drop(&C.mo);   /* the dead-man released: the wheel jog brakes now */
	if (C.m == M_ESTOP || C.m == M_OFF) {                /* motion is not ticked here: keep its view of the FPGA fresh */
		motion_read_busy(&C.mo);
	}
	bool ext = level_active(SET.estop_port, SET.estop_level_high), pend = SET.pendant_estop && C.pend.estop;
	bool es = ext || pend;
	if (es && C.m != M_ESTOP) {
		snprintf(C.stop_cause, sizeof C.stop_cause, ext && pend ? "pendant E-stop + external E-stop (IN%02d)"
			: pend ? ((C.pend.raw & 0x3FF) == 0x3FF ? "the pendant E-stop - every pendant line reads high: unplugged, loose cable or no power?" : "the pendant E-stop")
			: "the external E-stop (IN%02d)", SET.estop_port);
		act(C_ESTOP_IN, NULL, SRC_MACHINE);
	}
	if (!es && C.m == M_ESTOP) act(C_ESTOP_OUT, NULL, SRC_MACHINE);
	/* every axis on its own: two switches at once both stop and both block their direction;
	 * LIMIT only clears when the last one is released */
	for (int a = 0; a < NAXES; a++) {
		bool on = limit_active(a);
		if (C.m != M_HOMING) {
			if (on && !C.lim_active[a]) {
				arg_t x = { .axis = a, .dir = C.mo.last_dir[a] };
				if (C.m == M_IDLE || C.m == M_MOVE || C.m == M_RUN || C.m == M_LIMIT || C.m == M_TOOL) act(C_LIMIT_HIT, &x, SRC_MACHINE);
				else C.lim_dir[a] = x.dir ? x.dir : 2;          /* HOLD / E-stop / off: remember it */
			}
			if (!on && C.lim_active[a]) {
				C.lim_dir[a] = 0;
				bool any = false;
				for (int k = 0; k < NAXES; k++) any |= C.lim_dir[k] != 0;
				if (!any && C.m == M_LIMIT) act(C_LIMIT_CLEAR, NULL, SRC_MACHINE);
			}
		}
		C.lim_active[a] = on;
	}
	probe_watch();
	probe_jog_guard();
}

static void outputs(void)
{
	uint8_t m = 0;
	if (C.spindle && SET.out_spindle) m |= (uint8_t)(1u << (SET.out_spindle - 1));
	if ((C.coolant & 1) && SET.out_flood) m |= (uint8_t)(1u << (SET.out_flood - 1));
	if ((C.coolant & 4) && SET.out_aux) m |= (uint8_t)(1u << (SET.out_aux - 1));
	m |= C.out_manual & 7;
	/* drive enable: one output for every axis. The outputs sink to COM- when on, so "low"
	 * while the drives are on = output on (docs/fpga-outputs.md: 1 = on, ~24 V COM+ -> OUT) */
	if (SET.out_enable) {
		bool drives = C.m != M_OFF;
		if (drives == (SET.enable_level == 0)) m |= (uint8_t)(1u << (SET.out_enable - 1));
	}
	fpga_set_outputs(&C.fp, m);
	static int last = -1;
	int duty = C.spindle ? (int)lround(C.rpm * C.mo.spin_ov / 100.0 / SET.spindle_max * 3000) : 0;
	duty = CLAMP(duty, 0, 3000);
	if (duty != last) { fpga_spindle_pwm(&C.fp, duty); last = duty; }
}

static void agent_checks(void)
{
	agent_t *g = &C.agent;
	for (int i = 0; i < g->n; i++) {
		const char *k = g->step[i].check;
		if (!strcmp(k, "homed")) g->step[i].done = C.homed;
		else if (!strncmp(k, "loaded:", 7)) g->step[i].done = C.prog.loaded && !strcmp(C.prog.name, k + 7);
		else if (!strncmp(k, "touched:", 8)) {
			bool all = true;
			for (const char *p = k + 8; *p; p++)
				for (int a = 0; a < NAXES; a++) if (*p == AXIS_CH[a] && !C.touched[a]) all = false;
			g->step[i].done = all;
		} else if (!strcmp(k, "running")) g->step[i].done |= C.m == M_RUN;
	}
}

static uint64_t hb;

/* Inside a long seek (gc_yield, via main): the queued motion keeps streaming to the FPGA and
 * the watchdog stays fed. Nothing that could feed the program or change state runs here - the
 * caller is the program feeder itself. Measured before (2026-11-03, 3-part propeller job): the
 * switch to the next part's second tool froze the loop 1.36 s while the last part was moving
 * at 6.7 mm/s; the FPGA ran out its 50 ms queue and stopped dead, then restarted at 8 mm/s. */
void ctl_motion_only(double dt)
{
	if ((C.m != M_ESTOP && C.m != M_OFF) || C.mo.stopping) motion_tick(&C.mo, dt);
	if (now_ms() - hb >= 20) { hb = now_ms(); fpga_heartbeat(&C.fp); }
}

void ctl_tick(double dt)
{
	bool run = C.m == M_RUN;
	PERF_PART(0, run, inputs());
	if (C.mo.soft_stop) {                               /* a jog braked to a standstill at its limit */
		ctl_toast(false, "%c stopped at its limit", AXIS_CH[C.mo.soft_stop - 1]);
		C.mo.soft_stop = 0;
	}

	if (C.m == M_RUN) PERF_PART(1, run, feed_program());
	/* a held jog key: its time from the real press, not the motion's (which runs the queue ahead) */
	for (int a = 0; a < NAXES; a++) if (C.mo.jramp[a]) C.mo.held[a] = (now_ms() - C.jog_press_ms[a]) / 1000.0;
	if ((C.m != M_ESTOP && C.m != M_OFF) || C.mo.stopping) PERF_PART(2, run, motion_tick(&C.mo, dt));   /* a controlled stop brakes on in E-stop */
	if (C.mo.fpga_stuck) {                                /* block mode: the FPGA stopped playing its queue (2026-11-01) */
		C.mo.fpga_stuck = false;
		if (C.m == M_RUN || C.m == M_HOLD || C.m == M_MOVE) act(C_STOP, NULL, SRC_MACHINE);
		ctl_toast(true, "Motion queue stuck (%d blocks) - power-cycle, then home", C.mo.q_est);
	}
	if (C.mo.rescaled) {
		C.homed = false;
		ctl_toast(true, "Steps/mm changed: position re-counted, nothing moved - home again");
		C.mo.rescaled = 0;
	}
	if (C.mo.stop_cut) {
		ctl_toast(true, "Stop took too long - cut dead, home again");
		C.homed = false;
		C.mo.stop_cut = false;
	}
	if (C.mo.runaway) {
		C.homed = false;
		if (C.m == M_RUN || C.m == M_MOVE || C.m == M_HOMING) act(C_STOP, NULL, SRC_MACHINE);
		ctl_toast(true, "%c: impossible step jump refused - stopped, home again", AXIS_CH[C.mo.runaway - 1]);
		C.mo.runaway = 0;
	}
	motion_events();
	if (C.probe.kind && C.m == M_RUN && motion_idle(&C.mo) && C.mo.ev == MEV_NONE) {
		if (!C.probe.queued) probe_start(); else probe_finish();
	}
	if (C.ts.phase) setter_tick();
	else if (C.m == M_RUN && C.tc_state == TC_MEASURE && motion_idle(&C.mo) && C.mo.ev == MEV_NONE) {
		ctl_toast(true, "Tool setter stopped - change by hand and touch off Z");   /* Pause during the old tool's measurement */
		tc_by_hand(C.tc_tool, ctl_prog_wcs());
	}
	if (C.m == M_MOVE && motion_idle(&C.mo)) act(C_DONE, NULL, SRC_MACHINE);
	if (C.m == M_RUN && C.tc_state == TC_GOING && motion_idle(&C.mo) && C.mo.ev == MEV_NONE) {
		C.tc_state = TC_NONE;
		act(C_TOOL_READY, NULL, SRC_MACHINE);          /* at the change position: M_TOOL, jog allowed */
	}
	PERF_PART(3, run, outputs());
	if (C.countdown > 0 && now_ms() - C.countdown_t >= 1000) {
		C.countdown_t = now_ms();
		if (--C.countdown == 0) act(C_START, NULL, SRC_API);
	}
	agent_checks();
	pos_track();
	/* The run-time estimate, a little per tick; 3 ms made every jog slice late (2026-11-01).
	 * While something moves it gets one step in every fifth tick only (owner on the machine,
	 * 2026-12-09: short stops during a TryCut - the estimate had restarted with the app and
	 * took 17-20 ms of every tick, the FPGA queue ran dry). The estimate then takes longer to
	 * appear; the motion comes first. */
	{
		static unsigned est_n;
		bool busy = C.m == M_RUN || !motion_idle(&C.mo);
		if (!busy || ++est_n % 5 == 0) PERF_PART(4, run, est_background(busy ? 0 : 3));
	}
	/* watchdog: without it the FPGA accepts motion but never steps (measured); it also latches
	 * the position counters, which we compare with the commanded steps whenever all is at rest */
	if (now_ms() - hb >= 20) {
		hb = now_ms();
		fpga_heartbeat(&C.fp);
		fpga_positions(&C.fp, C.fpos);
		trace_add();
		/* compare only after everything has been at rest for 3 heartbeats in a row (so the
		 * latched counters are current); then the counter is the truth - it is what stepped */
		static int settle;
		bool rest = motion_idle(&C.mo) && !C.mo.dry && C.m != M_ESTOP && C.m != M_HOMING;   /* motion_idle: the FPGA too (a stale busy flag ignored) */
		settle = rest ? settle + 1 : 0;
		if (settle == 3) {
			C.pos_checks++;
			for (int a = 0; a < NAXES; a++) {
				int32_t e = (int32_t)(C.fpos[a] - (int32_t)C.mo.steps[a]);
				C.pos_err[a] = e;
				if (!e) continue;
				/* an immediate stop in block mode flushed what was queued: the counter is where
				 * the motor really stopped, adopted without a fault */
				if (!C.mo.stop_resync) {
					C.pos_faults++; C.fault_line = C.mo.line * 100 + (int)C.m;
					ctl_toast(true, "%c position check: FPGA counter differs by %d steps - re-synced", AXIS_CH[a], e);
				}
				motion_set_pos(&C.mo, a, C.fpos[a] / SET.ax[a].steps_per_mm);
			}
			C.mo.stop_resync = false;
		}
	}
}
