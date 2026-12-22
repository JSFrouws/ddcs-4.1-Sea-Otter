/* Run (AUTO): DRO + overrides, toolpath view, program listing with resume picker. */
#include <stdio.h>
#include <math.h>
#include <string.h>
#include "ui.h"
#include "../core/estimate.h"
#include "../core/macro.h"

static const char *const ARMED[] = { "Run", "TryCut", "Simulate" };

void dro_row(fb_t *fb, int x, int y, int w, int a, const font_t *big)
{
	char b[32], m[32];
	fmt_pos(b, sizeof b, ctl_work(a));
	fmt_pos(m, sizeof m, C.mo.pos[a]);
	int ly = y + (big->height - 26) / 2 + 2;
	if (ui_jog_free()) ui_balloon(fb, x + 12 + gfx_text_w(&font_20, (char[]){ AXIS_CH[a], 0 }) / 2, ly + font_20.height / 2, 13, a, &font_20);
	else gfx_text(fb, &font_20, x + 12, ly, COL_CYAN, (char[]){ AXIS_CH[a], 0 });
	/* simulation: the coordinates are fictitious - orange, so nobody takes them for the machine */
	gfx_text_r(fb, big, x + w - 92, y, C.mo.dry ? COL_AMBER : COL_TXT, b);
	gfx_text_r(fb, &font_12, x + w - 12, y + big->ascent - 12, C.mo.dry ? COL_AMBER : COL_DIM, m);
}

void ui_balloon(fb_t *fb, int cx, int cy, int r, int axis, const font_t *fn)
{
	static const uint16_t c[NAXES] = { COL_AX_X, COL_AX_Y, COL_AX_Z, COL_AX_A };
	char s[2] = { AXIS_CH[axis], 0 };
	gfx_disc(fb, cx, cy, r, c[axis]);
	gfx_text_c(fb, fn, cx, cy - fn->height / 2, COL_BG1, s);
}

/* the pendant's picked axis (dead-man held, switch on X/Y/Z/4): a subtle amber row tint -
 * user 2026-10-23: a change of colour is noticed at once, no marker needed */
void dro_pick(fb_t *fb, int x, int y, int w, int h)
{
	gfx_hgrad(fb, x, y, w, h, gfx_mix(COL_PANE2, COL_AMBER, 5), gfx_mix(COL_PANE2, COL_AMBER, 2));
}

/* All bars share one scale: full width = 200 %, so 100 % sits at the same x on every bar. The
 * overrides go to 300 % but the bar stops at 200 % (the number shows the rest, in amber);
 * Rapid tops out at 100 % and is drawn half width. */
#define BAR_MAX 200
static int bar_lead;                 /* room in front of the names for the X / Y / Z balloons (while running) */
/* linked: two chain links; not linked: the same, dim and struck through */
static void link_mark(fb_t *fb, int x, int cy, bool linked)
{
	uint16_t c = linked ? COL_CYAN : COL_DIM2;
	gfx_circle(fb, x + 4, cy, 4, c); gfx_circle(fb, x + 10, cy, 4, c);
	if (!linked) gfx_line(fb, x + 1, cy + 5, x + 13, cy - 5, COL_AMBER, 1);
}

static void bar(fb_t *fb, int x, int y, int w, const char *name, int v, int max)
{
	char b[16];
	gfx_text(fb, &font_14, x + bar_lead, y, COL_DIM, name);
	int bx = x + 62 + bar_lead, bw = (w - 62 - 50 - bar_lead) * max / BAR_MAX;
	gfx_fill(fb, bx, y + 7, bw, 6, RGB(0x1a, 0x30, 0x50));
	int fw = bw * CLAMP(v, 0, max) / max;
	gfx_hgrad(fb, bx, y + 7, fw, 6, RGB(0x2b, 0x8f, 0xe0), COL_CYAN);
	snprintf(b, sizeof b, "%d%%", v);
	gfx_text_r(fb, &font_14, x + w, y, v > max ? COL_AMBER : COL_TXT, b);
}

/* Feed: blue up to the selected override; while cutting, the part between the speed actually
 * applied right now (corner / braking for what's ahead) and the selected one turns orange-grey */
static void feed_bar(fb_t *fb, int x, int y, int w)
{
	bar(fb, x, y, w, "Feed", C.mo.feed_ov, 200);
	double ap = C.mo.applied_pct;
	if (ap < 0 || C.m != M_RUN) return;
	int bx = x + 62 + bar_lead, bw = w - 62 - 50 - bar_lead;
	int xs = bx + bw * CLAMP(C.mo.feed_ov, 0, 200) / 200, xa = bx + (int)(bw * CLAMP(ap, 0, 200) / 200);
	if (xs - xa >= 1) gfx_fill(fb, xa, y + 7, xs - xa, 6, RGB(0xb0, 0x86, 0x5c));
	gfx_fill(fb, xa, y + 4, 2, 12, RGB(0xe0, 0xa8, 0x70));       /* applied-speed marker */
}

static void agent_card(fb_t *fb, int x, int y, int w)
{
	agent_t *g = &C.agent;
	if (!g->on || !SET.agent_msgs) return;
	int h = 30 + g->n * 19 + 6;
	gfx_fill(fb, x, y - h, w, h, RGB(0x04, 0x16, 0x2c));
	gfx_rect(fb, x, y - h, w, h, COL_TEAL);
	char t[128];
	snprintf(t, sizeof t, "AGENT · %s · %s", g->who, g->title);
	gfx_text_fit(fb, &font_12, x + 10, y - h + 6, w - 20, COL_TEAL, t);
	for (int i = 0; i < g->n; i++) {
		int yy = y - h + 26 + i * 19;
		if (g->step[i].done) { gfx_line(fb, x + 11, yy + 8, x + 14, yy + 12, COL_GREEN, 2); gfx_line(fb, x + 14, yy + 12, x + 20, yy + 4, COL_GREEN, 2); }
		else gfx_circle(fb, x + 15, yy + 8, 5, COL_DIM2);
		gfx_text_fit(fb, &font_14, x + 28, yy, w - 38, g->step[i].done ? COL_DIM : COL_TXT, g->step[i].text);
	}
}

int ui_pick_line(void)
{
	if (!C.prog.loaded || C.m == M_RUN || C.m == M_HOLD || C.m == M_TOOL || C.macro_on) return -1;
	if (U.screen == SCR_RUN && ui_pane() == 1) return CLAMP(U.prog_line, 0, C.prog.nlines - 1);
	return C.resume_line;
}

/* the Program pane while a program runs: it follows the running line until Enter makes it
 * browse (U.run_nav); Cancel follows again. On Hold and when stopped it always browses. */
bool run_following(void) { return C.m == M_RUN && !U.run_nav; }

/* the line the next Start begins from: the resume point (where the last run stopped, or the
 * line picked), else line 1 */
static int run_start_line(void) { return C.prog.loaded && C.resume_line > 0 ? CLAMP(C.resume_line, 0, C.prog.nlines - 1) : 0; }

void run_render(fb_t *fb)
{
	int top = BODY_Y + ui_banner_h() + 8, bot = SCR_H - SK_H - 8, h = bot - top;
	/* DRO + overrides */
	int x = 8, w = 290;
	bool jp = ui_pane() == 2;                              /* the jog pane: the arrows jog / zero / probe */
	gfx_panel(fb, x, top, w, h, jp);
	char b[160];
	if (!jp) snprintf(b, sizeof b, "G%d WORK  ·  MACHINE", 54 + WD.active);
	else if (U.rjmode == 1) snprintf(b, sizeof b, "ZERO: A DIRECTION = 0, AGAIN = TOOL R");
	else if (U.rjmode == 2) snprintf(b, sizeof b, "PROBE: A DIRECTION · F-KEYS: MACROS");
	else if (U.rjmode == 3) snprintf(b, sizeof b, "OUTPUTS: F1-F4 · SPINDLE F6 · JOG");
	else if (JOG_STEPS[U.step] > 0) snprintf(b, sizeof b, "JOG  ·  STEP %g mm  ·  HELD: SLOW START", JOG_STEPS[U.step]);   /* the step: Jog page F4 */
	else snprintf(b, sizeof b, "JOG  ·  CONTINUOUS, SLOW START");
	gfx_text_fit(fb, &font_12, x + 10, top + 6, w - 20, jp ? (U.rjmode ? COL_AMBER : COL_CYAN) : COL_DIM, b);
	int pick = ui_ov_mode() ? -1 : ui_pend_axis();        /* running: the switch picks an override, below */
	for (int a = 0; a < NAXES; a++) {
		if (a == pick) dro_pick(fb, x + 2, top + 24 + a * 42, w - 4, 40);
		dro_row(fb, x, top + 26 + a * 42, w, a, &font_28);
	}
	int y = top + 26 + 4 * 42 + 6;
	/* while a program runs the pendant's X / Y / Z pick these three: a balloon in front of each,
	 * the picked one lit like a picked axis (owner 2026-12-19) */
	bool ovm = ui_ov_mode() && SET.pendant;
	int ovp = ui_pend_ov();
	gfx_text(fb, &font_12, x + 10, y, COL_DIM, ovm ? "OVERRIDES  ·  HOLD + X / Y / Z, TURN" : "OVERRIDES");
	bar_lead = ovm ? 22 : 0;
	if (ovp >= 0) dro_pick(fb, x + 2, y + 18 + ovp * 22, w - 4, 21);
	if (ovm) for (int k = 0; k < 3; k++) ui_balloon(fb, x + 12 + 8, y + 28 + k * 22, 8, k, &font_12);
	feed_bar(fb, x + 12, y + 20, w - 24);
	bar(fb, x + 12, y + 42, w - 24, "Spindle", C.mo.spin_ov, 200);
	bar(fb, x + 12, y + 64, w - 24, "Rapid", motion_rapid_ov(&C.mo), 100);
	/* the rapid follows the feed: a chain on both; set on its own: struck through on the rapid */
	if (!C.mo.rapid_free) link_mark(fb, x + 12 + bar_lead + gfx_text_w(&font_14, "Feed") + 5, y + 29, true);
	link_mark(fb, x + 12 + bar_lead + gfx_text_w(&font_14, "Rapid") + 5, y + 73, !C.mo.rapid_free);
	y += 92;
	double f = C.m == M_RUN ? C.mo.v * 60 : 0;
	snprintf(b, sizeof b, "%.0f mm/min", f);
	gfx_text(fb, &font_14, x + 12, y, COL_DIM, "F"); gfx_text_r(fb, &font_14, x + w - 12, y, COL_TXT, b);
	snprintf(b, sizeof b, "%.0f rpm", C.spindle ? C.rpm * C.mo.spin_ov / 100.0 : 0);
	gfx_text(fb, &font_14, x + 12, y + 20, COL_DIM, "S"); gfx_text_r(fb, &font_14, x + w - 12, y + 20, COL_TXT, b);
	char d[24]; fmt_tool(d, sizeof d, WD.loaded_tool ? WD.tool[WD.loaded_tool - 1].dia : 0);
	snprintf(b, sizeof b, "T%d  ·  Ø%s", WD.loaded_tool, d);
	if (C.prog.ntc) {                                      /* tools in this program */
		char tl[48] = "";
		for (int i = 0; i < C.prog.ntc && i < 6; i++) snprintf(tl + strlen(tl), sizeof tl - strlen(tl), "%sT%d", i ? " " : "", C.prog.tc_tool[i]);
		gfx_text(fb, &font_12, x + 12, y + 60, COL_DIM2, "Program tools");
		gfx_text_r(fb, &font_12, x + w - 12, y + 60, COL_DIM, tl);
	}
	gfx_text(fb, &font_14, x + 12, y + 40, COL_DIM, "Tool"); gfx_text_r(fb, &font_14, x + w - 12, y + 40, COL_TXT, b);
	{                                                      /* the active work offset, bottom of the panel */
		int wy = top + h - 58, nj = ctl_job_parts();
		gfx_fill(fb, x + 8, wy - 6, w - 16, 1, COL_EDGE);
		gfx_text(fb, &font_12, x + 12, wy, COL_DIM, "WORK OFFSET  ·  A+ / SHIFT+F2 PICKS");
		snprintf(b, sizeof b, "G%d", 54 + WD.active);
		gfx_text(fb, &font_28, x + 12, wy + 16, COL_CYAN, b);
		if (nj >= 2) snprintf(b, sizeof b, ctl_wcs_in_job(WD.active) ? "in the job (%d parts)" : "not in the job (%d parts)", nj);
		else if (C.prog.multi_wcs) snprintf(b, sizeof b, "the program picks G54-G59 itself");
		else snprintf(b, sizeof b, "no multi-part job");
		gfx_text_r(fb, &font_14, x + w - 12, wy + 26, COL_DIM, b);
	}

	/* toolpath view */
	/* G-code view (user 2026-10-25, replaces the CPU saver): no wireframe at all, one tall
	 * listing; the strip above keeps the arming, progress and time */
	bool gv = U.view.saver;
	int vx = x + w + 8, vw = CONTENT_W - vx - 8, ph = gv ? h - 80 : 168, vh = h - ph - 8;
	gfx_panel(fb, vx, top, vw, vh, ui_pane() == 0);
	if (!gv) ui_view_render(fb, vx + 2, top + 2, vw - 4, vh - 4, false);
	else gfx_text_fit(fb, &font_12, vx + 16, top + 40, vw - 260, U.view.auto_saver ? COL_AMBER : COL_DIM2, U.view.auto_saver
		? "Switched here: the wireframe took time from motion (CPU)"
		: "G-code view: no wireframe - best for heavy programs");
	if (!gv && U.view.throttle) gfx_text_fit(fb, &font_12, vx + 16, top + 34, vw - 260, COL_AMBER, "Heavy wireframe: redraws slowed down - F4 to the G-code view saves CPU");
	snprintf(b, sizeof b, "ARMED · %s", ARMED[C.armed]);
	gfx_fill(fb, vx + 8, top + 8, gfx_text_w(&font_12, b) + 16, 20, RGB(0x3a, 0x2c, 0x10));
	gfx_text(fb, &font_12, vx + 16, top + 10, COL_AMBER, b);
	int cl = ctl_cur_line(), pct = C.prog.nlines ? (cl + 1) * 100 / C.prog.nlines : 0;
	if (C.prog.loaded) {                                  /* no program: no progress to show */
		snprintf(b, sizeof b, "%d%%", pct);
		gfx_text_r(fb, &font_28, vx + vw - 10, top + 4, COL_TXT, b);
		bool left;                                        /* live: the feed override and the line count */
		double et = est_now(&left);
		if (et < 0) snprintf(b, sizeof b, et < -1.5 ? "%s …" : "%s —", left ? "remaining" : "estimate");   /* … = still being worked out */
		else {
			int e = (int)ceil(et);
			snprintf(b, sizeof b, "%s %d:%02d:%02d", left ? "remaining" : "estimate", e / 3600, e / 60 % 60, e % 60);
		}
		if (C.mo.feed_ov != 100) snprintf(b + strlen(b), sizeof b - strlen(b), " at %d %%", C.mo.feed_ov);
		gfx_text_r(fb, &font_12, vx + vw - 10, top + 38, left ? COL_TXT : COL_DIM, b);
		int ty = top + 54, tt = 0;
		double tn = est_to_tool(&tt);                     /* until the next stop for another tool */
		if (tn >= 0) {
			int e = (int)ceil(tn);
			snprintf(b, sizeof b, "T%d change in %d:%02d:%02d", tt, e / 3600, e / 60 % 60, e % 60);
			gfx_text_r(fb, &font_12, vx + vw - 10, ty, left ? COL_TXT : COL_DIM, b);
			ty += 16;
		}
		if (C.prog.ntc && SET.tc_mode == 0) {             /* the operator's tool changes aren't in it */
			snprintf(b, sizeof b, "+ %d tool change%s", C.prog.ntc, C.prog.ntc > 1 ? "s" : "");
			gfx_text_r(fb, &font_12, vx + vw - 10, ty, COL_DIM2, b);
		}
	}
	if (!gv) gfx_text_r(fb, &font_12, vx + vw - 10, top + 88, COL_DIM2, "A+ / Shift+F2: work offset");
	agent_card(fb, vx + vw - 330, top + vh - 24, 320);

	/* program listing */
	int py = top + vh + 8;
	gfx_panel(fb, vx, py, vw, ph, ui_pane() == 1);
	if (!C.prog.loaded) {                                 /* user 2026-10-23: no file - say so, nothing to pick */
		const char *what = C.m == M_MOVE || (C.m == M_HOLD && C.hold_move) ? C.move_name : "";
		gfx_text(fb, &font_16, vx + 16, py + 14, COL_DIM, "No program loaded");
		gfx_text(fb, &font_12, vx + 16, py + 40, COL_DIM2, "Page R, F4 Files: pick a file, F1 Load  ·  or Page R, F2 Macros");
		if (what[0]) {
			char m[160]; snprintf(m, sizeof m, "%s %s", what, C.m == M_HOLD ? "on hold  ·  F1 Start continues  ·  F3 Reset stops" : "running  ·  F2 Pause  ·  F3 Reset");
			gfx_text(fb, &font_16, vx + 16, py + 70, COL_CYAN, m);
		}
		return;
	}
	bool nav = ui_pane() == 1 && !run_following();          /* the picked line, not the running one */
	int anchor = nav ? U.prog_line : cl;
	int rows = (ph - 40) / 20;
	int first = CLAMP(anchor - (gv ? rows / 3 : 2), 0, C.prog.nlines > rows ? C.prog.nlines - rows : 0);
	int pk = ui_pick_line(), from = C.m == M_RUN || C.m == M_HOLD || C.m == M_TOOL ? C.run_from : 0;
	for (int i = 0; i < rows && first + i < C.prog.nlines; i++) {
		int n = first + i, ly = py + 6 + i * 20;
		bool cur = n == cl && (C.m == M_RUN || C.m == M_HOLD), done = n < cl || (C.work_done >= 0 && n <= C.work_done && !cur);
		if (cur) gfx_fill(fb, vx + 2, ly - 1, vw - 4, 20, RGB(0x17, 0x4a, 0x78));
		if (nav && n == U.prog_line) { gfx_fill(fb, vx + 2, ly - 1, vw - 4, 20, RGB(0x4a, 0x3a, 0x1c)); gfx_fill(fb, vx + 2, ly - 1, 3, 20, COL_AMBER); }
		if (n == C.resume_line) gfx_fill(fb, vx + 2, ly - 1, 3, 20, COL_AMBER);
		char ln[16], t[200];
		snprintf(ln, sizeof ln, "%d", n + 1);
		gfx_text_r(fb, &font_mono, vx + 52, ly, COL_DIM2, ln);
		program_line(&C.prog, n, t, sizeof t);
		uint16_t tc = n < pk ? COL_PICK : n < from ? COL_SKIP : t[0] == '(' ? COL_TEAL : done ? COL_DIM : COL_TXT;
		gfx_text_fit(fb, &font_mono, vx + 62, ly, vw - 72, tc, t);
	}
	gfx_fill(fb, vx + 1, py + ph - 30, vw - 2, 1, COL_EDGE);
	int rp = ctl_resume_part();
	bool runhint = ui_pane() == 1 && C.m == M_RUN;         /* how to switch following / browsing */
	bool stophint = ui_pane() == 1 && !ctl_busy() && C.m != M_TOOL;   /* stopped, in the pane: what Cancel does */
	if (runhint) snprintf(b, sizeof b, U.run_nav ? "Browsing  ·  Cancel = back to the running line" : "Following the run  ·  Enter = browse the G-code");
	else if (stophint && U.prog_line != run_start_line())
		snprintf(b, sizeof b, C.resume_line > 0 ? "Cancel = to line %d, where Start resumes  ·  Select = resume here  ·  Y± line  ·  X± 10" : "Cancel = to line %d, where Start begins  ·  Select = resume here  ·  Y± line  ·  X± 10", run_start_line() + 1);
	else if (stophint && C.resume_line >= 0 && rp >= 0) snprintf(b, sizeof b, "Resume @ line %d on G%d  ·  Cancel = clear the resume point  ·  Modify / A+ = other part", C.resume_line + 1, 54 + rp);
	else if (stophint && C.resume_line >= 0) snprintf(b, sizeof b, "Resume @ line %d  ·  Cancel = clear the resume point  ·  Start approaches at safe Z", C.resume_line + 1);
	else if (C.resume_line >= 0 && rp >= 0) snprintf(b, sizeof b, "Resume @ line %d on G%d  ·  Modify / A+ = other part  ·  Start restores the state, approach at safe Z", C.resume_line + 1, 54 + rp);
	else if (C.resume_line >= 0) snprintf(b, sizeof b, "Resume @ line %d  ·  Start restores the modal state and approaches at safe Z", C.resume_line + 1);
	else if (C.work_done >= 0 && C.m != M_RUN) snprintf(b, sizeof b, "Work done up to line %d  ·  Tab → Program, Select on a line resumes there", C.work_done + 1);
	else snprintf(b, sizeof b, "Tab → Program:  Y± line  ·  X± 10 lines  ·  Select = resume here");
	gfx_text_fit(fb, &font_12, vx + 10, py + ph - 24, vw - 20, runhint ? (U.run_nav ? COL_AMBER : COL_CYAN) : C.resume_line >= 0 ? COL_AMBER : COL_DIM, b);
}

/* going back to line 1 always takes a second Reset (user 2026-10-24): the first one asks */
static bool rewind_asking(void) { return C.rewind_ask && now_ms() - C.rewind_ask < 5000; }
bool run_rewind_asking(void) { return rewind_asking(); }
/* the panel's Reset and a program (not a macro, not a Goto move): running, it does nothing;
 * paused, it asks for line 1 at once and the second press ends the run there (owner 2026-12-09) */
bool run_reset_locked(void) { return C.m == M_RUN && !C.macro_on; }
bool run_reset_rewinds(void) { return C.m == M_HOLD && !C.hold_move && !C.macro_on; }
static void rewind_press(void)
{
	bool hold = run_reset_rewinds();
	if ((ctl_busy() && !hold) || C.m == M_TOOL) return;
	if (rewind_asking()) {
		if (hold && !act(C_STOP, NULL, SRC_PANEL)) return;   /* the paused run ends here */
		C.resume_line = -1; C.work_done = -1; U.prog_line = 0; C.rewind_ask = 0;
		ctl_toast(false, "Back to the beginning: Start begins at line 1");
		return;
	}
	C.rewind_ask = now_ms();
	ctl_toast(true, hold ? "End the run and go back to line 1? Press Reset again" : "Back to line 1? Press Reset again to confirm");
}
void run_rewind_press(void) { rewind_press(); }

/* Shift + F5: go to a line - the digit editor, with the program's sections (or its retracts
 * to the usual safe height) listed beside it as likely places to continue from */
static void goto_set(double v, int ctx)
{
	(void)ctx;
	int n = (int)v;
	if (n < 1 || n > C.prog.nlines) { ctl_toast(true, "Line %d is not in this program (1 - %d)", n, C.prog.nlines); return; }
	if (ctl_busy() || C.m == M_TOOL) { ctl_toast(true, "Stop the program before choosing a line"); return; }
	C.resume_line = n > 1 ? n - 1 : -1; C.work_done = n - 2;
	U.prog_line = n - 1; U.pane[SCR_RUN] = 1;
	ctl_toast(false, n > 1 ? "Start continues from line %d, approaching at safe Z" : "Start begins at line %d", n);
}

void run_goto_list(fb_t *fb)
{
	if (!U.goto_list || !U.ed.on) { U.goto_list = false; return; }
	int top = BODY_Y + 8, bot = SCR_H - SK_H - 8, x = 8, w = 210;
	gfx_fill(fb, x, top, w, bot - top, RGB(0x06, 0x14, 0x2a));
	gfx_rect(fb, x, top, w, bot - top, COL_EDGE2);
	char b[64];
	if (C.prog.goto_sections) snprintf(b, sizeof b, "SECTIONS");
	else if (C.prog.ngoto) snprintf(b, sizeof b, "RETRACTS TO Z%.2f", C.prog.goto_z);
	else snprintf(b, sizeof b, "NO SECTIONS FOUND");
	gfx_text(fb, &font_12, x + 10, top + 6, COL_CYAN, b);
	int rows = (bot - top - 34) / 19, n = C.prog.ngoto < rows ? C.prog.ngoto : rows;
	for (int i = 0; i < n; i++) {
		int y = top + 26 + i * 19, ln = C.prog.goto_line[i];
		char num[16], t[160];
		snprintf(num, sizeof num, "%d", ln + 1);
		gfx_text_r(fb, &font_12, x + 52, y + 1, COL_AMBER, num);
		program_line(&C.prog, ln, t, sizeof t);
		gfx_text_fit(fb, &font_12, x + 60, y + 1, w - 68, COL_TXT, t);
	}
	if (C.prog.ngoto > n) { snprintf(b, sizeof b, "… %d more", C.prog.ngoto - n); gfx_text(fb, &font_12, x + 10, bot - 22, COL_DIM2, b); }
}

/* ---- the jog pane (Tab, third pane: the DRO), only while no program runs (user 2026-11-08):
 * the arrows jog (step as on the Jog page); F4 Zero axis, F5 Probe + macros, F6 Outputs */
bool run_jog_allowed(void) { return !ctl_busy() && C.m != M_TOOL; }
bool run_jog_pane(void) { return U.screen == SCR_RUN && ui_pane() == 2; }

/* Run / TryCut / Simulate is chosen before the start, never under a program or a countdown */
const char *run_arm_why(void)
{
	if (ctl_busy() || C.m == M_TOOL) return "Arming can only change while idle";
	if (C.countdown) return "Remote start is counting down - Reset cancels it";
	return NULL;
}

/* a key that only opens a mode of the jog pane: why every key in that mode would be refused */
static const char *mode_why(cmd_t c)
{
	static const arg_t any = { .text = "" };
	const char *w = can(c, &any, SRC_PANEL);
	return w && motion_idle(&C.mo) ? w : NULL;
}

/* the outputs a key can switch: OUT1..3 without the spindle's (that is F6) */
enum { OR_FREE, OR_FLOOD, OR_AUX, OR_ENABLE };
static int out_keys(int pin[3], int role[3])
{
	int n = 0;
	for (int o = 1; o <= 3; o++) {
		if (o == SET.out_spindle) continue;
		pin[n] = o;
		role[n] = o == SET.out_flood ? OR_FLOOD : o == SET.out_aux ? OR_AUX : o == SET.out_enable ? OR_ENABLE : OR_FREE;
		n++;
	}
	return n;
}

static bool out_on(int pin, int role)
{
	switch (role) {
	case OR_FLOOD: return C.coolant & 1;
	case OR_AUX: return C.coolant & 4;
	case OR_ENABLE: return C.m != M_OFF;
	default: return C.out_manual >> (pin - 1) & 1;
	}
}

static void out_toggle(int pin, int role)
{
	switch (role) {
	case OR_FLOOD: act(C_COOLANT, NULL, SRC_PANEL); break;
	case OR_AUX: C.coolant ^= 4; ctl_toast(false, "Aux (M10) %s", C.coolant & 4 ? "ON" : "OFF"); break;
	case OR_ENABLE: ctl_toast(true, "OUT%d is the drive enable: F3 Drives on the Jog page", pin); break;
	default: C.out_manual ^= (uint8_t)(1u << (pin - 1)); ctl_toast(false, "OUT%d %s", pin, C.out_manual >> (pin - 1) & 1 ? "ON" : "OFF"); break;
	}
}

/* the value of the touch point, after a directional probe */
static void dp_set(double v, int ctx)
{
	int ax = ctx / 2, dir = ctx % 2 ? 1 : -1;
	if (can(C_EDIT_TABLE, NULL, SRC_PANEL)) { ctl_toast(true, "%s", can(C_EDIT_TABLE, NULL, SRC_PANEL)); return; }
	WD.wcs[WD.active].off[ax] = C.probe_last.at[ax] - v;
	C.touched[ax] = true;
	workdata_save(C.wd_path);
	if (ax != AX_Z) {                                     /* on the side it came from: the tool radius, offered again */
		SET.probe_dir_r = v * dir < 0 ? fabs(v) : 0;
		settings_save(C.cfg_path);
	}
	ctl_toast(false, "G%d %c = %.*f at the touch", 54 + WD.active, AXIS_CH[ax], SET.pos_dec, v);
}

void run_probe_poll(void)
{
	if (!U.dp.on || C.macro_on || ctl_busy()) return;     /* still armed or running */
	U.dp.on = false;
	if (U.screen == SCR_RUN) { U.pane[SCR_RUN] = 2; U.rjmode = 2; }   /* back in the jog pane */
	if (C.probe_seq == U.dp.seq || !C.probe_last.hit) return;   /* no touch (stopped, or nothing there) */
	int ax = U.dp.axis, dir = U.dp.dir;
	double def = ax == AX_Z ? 0 : -dir * SET.probe_dir_r;
	char l[64];
	snprintf(l, sizeof l, "Probe %c%c: %c of the touch point (G%d)", AXIS_CH[ax], dir > 0 ? '+' : '-', AXIS_CH[ax], 54 + WD.active);
	ui_editor_open(l, def, SET.pos_dec, "mm", 4, 9999, true, false, dp_set, ax * 2 + (dir > 0));
}

static void dir_probe(int ax, int dir)
{
	const char *path = macro_builtin_probe(ax, dir);
	if (!path) { ctl_toast(true, ax == AX_Z ? "Z+ doesn't probe - Z- (Enter) does" : "No probing on the A axis"); return; }
	arg_t a = { .path = path };
	const char *w = can(C_PROBE, &a, SRC_PANEL);
	if (w) { ctl_toast(true, "%s", w); return; }
	if (!act(C_MACRO, &a, SRC_PANEL) || !C.macro_on) return;
	U.dp.on = true; U.dp.axis = ax; U.dp.dir = dir; U.dp.seq = C.probe_seq;
	if (!act(C_START, NULL, SRC_PANEL)) { U.dp.on = false; act(C_STOP, NULL, SRC_PANEL); }
}

static void key_macro(int slot)
{
	if (!macro_keys[slot][0]) { ctl_toast(true, "Nothing on %s - Macros page: F5 Key puts a macro on a key", macro_key_name(slot)); return; }
	arg_t a = { .path = macro_keys[slot] };
	if (!act(C_MACRO, &a, SRC_PANEL) || !C.macro_on) return;
	act(C_START, NULL, SRC_PANEL);                        /* the key is the start: a quick way to run it */
}

/* true: the key was the jog pane's */
static bool jog_pane_key(pkey_t k)
{
	int ax, dir;
	bool jk = jog_key_axis(k, &ax, &dir);
	int mode = U.rjmode;
	/* F5 mode: F1-F4 and F6 are the macro keys (F5 again closes it) */
	if (mode == 2 && ((k >= K_F1 && k <= K_F4) || k == K_F6)) { key_macro(k == K_F6 ? 4 : k - K_F1); return true; }
	const char *w;
	if (k == K_F4 && mode == 0 && (w = mode_why(C_TOUCHOFF))) { ctl_toast(true, "%s", w); return true; }
	if (k == K_F5 && mode < 2 && (w = mode_why(C_MACRO))) { ctl_toast(true, "%s", w); return true; }
	if (k == K_F4 && mode != 3) { U.rjmode = mode == 1 ? 0 : 1; C.touch_axis = -1; return true; }
	if (k == K_F5) { U.rjmode = mode == 2 || mode == 3 ? 0 : 2; return true; }
	if (k == K_F6 && mode != 3) { U.rjmode = 3; return true; }
	if (mode == 3) {
		if (k == K_F6) { act(C_SPINDLE, NULL, SRC_PANEL); return true; }
		int pin[3], role[3], n = out_keys(pin, role);
		if (k >= K_F1 && k <= K_F4) { if ((int)(k - K_F1) < n) out_toggle(pin[k - K_F1], role[k - K_F1]); return true; }
	}
	if (!jk) return false;
	if (mode == 1) {
		/* the same key twice sets the tool radius, and that ends zero mode (owner 2026-11-08) */
		bool rad = (ax == AX_X || ax == AX_Y) && C.touch_axis == ax && C.touch_dir == dir;
		arg_t a = { .axis = ax, .dir = dir, .kind = 1 };
		if (act(C_TOUCHOFF, &a, SRC_PANEL) && rad) U.rjmode = 0;
		return true;
	}
	if (mode == 2) { dir_probe(ax, dir); return true; }
	if (U.synth) return true;                             /* the pendant wheel never presses a jog key */
	arg_t a = { .axis = ax, .dir = dir };
	a.dist = JOG_STEPS[U.step]; a.kind = 2;
	act(C_JOG, &a, SRC_PANEL);
	return true;
}

static void jog_pane_sk(sk_t sk[7])
{
	static char sub[5][24];
	switch (U.rjmode) {
	case 2:
		for (int s = 0; s < MACRO_KEYS; s++) {
			int i = s == 4 ? 5 : s;
			snprintf(sub[s], sizeof sub[s], "%s", macro_keys[s][0] ? "macro" : "Macros: F5");
			sk[i] = (sk_t){ macro_keys[s][0] ? macro_keys[s] : "—", sub[s], macro_keys[s][0] ? 0 : COL_DIM2, macro_keys[s][0] ? ui_sk_macro() : SK_OFF };
		}
		sk[4] = (sk_t){ "Probe·Macro", "F5 = done", 0, 1 };
		return;
	case 3: {
		static const char *const RN[] = { "", "Coolant", "Aux M10", "Drives" };
		static char lab[3][12];
		int pin[3], role[3], n = out_keys(pin, role);
		for (int i = 0; i < 4; i++) sk[i] = (sk_t){ "—", "", 0, SK_OFF };
		for (int i = 0; i < n; i++) {
			if (role[i] == OR_FREE) snprintf(lab[i], sizeof lab[i], "OUT%d", pin[i]); else snprintf(lab[i], sizeof lab[i], "%s", RN[role[i]]);
			bool on = out_on(pin[i], role[i]);
			sk[i] = (sk_t){ lab[i], role[i] == OR_ENABLE ? "drive enable" : on ? "on" : "off", role[i] == OR_ENABLE ? COL_DIM2 : on ? COL_GREEN : 0,
				role[i] == OR_ENABLE ? SK_OFF : role[i] == OR_FLOOD ? ui_sk_can(C_COOLANT, NULL) : 0 };   /* the enable is F3 Drives on the Jog page */
		}
		sk[4] = (sk_t){ "Outputs", "F5 = done", 0, 1 };
		sk[5] = ui_spindle_sk();
		if (C.spindle && sk[5].on != SK_OFF) sk[5].subc = COL_GREEN;
		return;
	}
	default:
		sk[3] = (sk_t){ "Zero axis", U.rjmode == 1 ? "F4 = done" : "then a direction", 0, U.rjmode == 1 ? 1 : mode_why(C_TOUCHOFF) ? SK_OFF : 0 };
		sk[4] = (sk_t){ "Probe·Macro", "then a key", 0, mode_why(C_MACRO) ? SK_OFF : 0 };
		sk[5] = (sk_t){ "Outputs", "F1-F3, spindle" };
	}
}

void run_sk(sk_t sk[7])
{
	if (U.shift) {                                       /* ALT: the second functions (amber) */
		static char a1[24];
		snprintf(a1, sizeof a1, "from line %d", U.prog_line + 1);
		sk[0] = (sk_t){ "Start", a1, 0, ui_sk_can(C_START, NULL) };
		sk[1] = (sk_t){ "WCS", "pick G54-G59", 0, ui_wcs_why() ? SK_OFF : 0 };
		sk[2] = (sk_t){ "Rewind", rewind_asking() ? "again = line 1" : "to line 1 (asks)" };
		sk[3] = (sk_t){ "View", "fit / reset" };
		/* greyed out where the press is refused (it still says why) */
		sk[4] = (sk_t){ "Goto line", "sections", 0, !C.prog.loaded || ctl_busy() || C.m == M_TOOL ? SK_OFF : 0 };
		sk[5] = ui_coolant_sk();
		return;
	}
	static char s1[24], s5[24];
	if (C.m == M_HOLD) snprintf(s1, sizeof s1, "resume");
	else if (C.m == M_TOOL) snprintf(s1, sizeof s1, C.tc_confirm ? "go back" : "back (asks)");
	else if (C.resume_line >= 0) snprintf(s1, sizeof s1, "from %d", C.resume_line + 1);
	else if (C.macro_on) snprintf(s1, sizeof s1, "macro");
	else snprintf(s1, sizeof s1, "%s", C.armed == ARM_RUN ? "run" : C.armed == ARM_TRYCUT ? "dry run" : "simulate");
	snprintf(s5, sizeof s5, "armed: %s", ARMED[C.armed]);
	sk[0] = (sk_t){ "Start", s1, 0, ui_sk_can(C_START, NULL) };   /* no program, not homed, outside the limits ... */
	sk[1] = (sk_t){ "Pause", "feed hold", 0, can(C_PAUSE, NULL, SRC_PANEL) ? SK_OFF : 0 };   /* nothing to pause: greyed out */
	/* F3 by what it does: back to line 1 = Reset; the agent card = Close; else C_STOP = Stop */
	if (rewind_asking() || C.resume_line >= 0 || C.work_done >= 0) sk[2] = (sk_t){ "Reset", rewind_asking() ? "again = line 1" : "to line 1 (asks)" };
	else if (C.agent.on && motion_idle(&C.mo)) sk[2] = (sk_t){ "Close", "agent card" };
	else sk[2] = (sk_t){ "Stop", "all off" };
	/* the state it is in, not the next one (user 2026-11-02); F4 cycles 2D -> ISO -> G-code */
	sk[3] = (sk_t){ "View", U.view.saver ? "G-code" : U.view.iso ? "ISO" : "2D plan" };
	sk[4] = (sk_t){ "TryCut", s5, 0, run_arm_why() ? SK_OFF : 0 };
	sk[5] = ui_spindle_sk();
	if (ui_pane() == 2) jog_pane_sk(sk);
}

void run_key(pkey_t k, bool sh)
{
	if (sh && k >= K_F1 && k <= K_F6) {                    /* ALT: the second functions */
		switch (k) {
		case K_F1:                                         /* Start from the line picked in the listing */
			if (C.m == M_IDLE && C.prog.loaded && U.prog_line < C.prog.nlines) C.resume_line = U.prog_line > 0 ? U.prog_line : -1;
			act(C_START, NULL, SRC_PANEL);
			break;
		case K_F2:                                         /* user 2026-10-24: the coordinate system */
			ui_wcs_menu();                               /* F1-F6 become G54-G59 */
			break;
		case K_F3: rewind_press(); break;
		case K_F4: U.view.yaw = -30; U.view.pitch = 32; U.view.zoom = 1; U.view.panx = U.view.pany = 0; break;
		case K_F5: {                                       /* go to a line */
			if (!C.prog.loaded) { ctl_toast(true, "No program loaded - Page R, F4 Files"); break; }
			if (ctl_busy() || C.m == M_TOOL) { ctl_toast(true, "Stop the program before choosing a line"); break; }
			int dig = 1;
			for (int n = C.prog.nlines; n >= 10; n /= 10) dig++;
			char l[48]; snprintf(l, sizeof l, "Go to line (1 - %d)", C.prog.nlines);
			ui_editor_open(l, U.prog_line + 1, 0, "", dig, C.prog.nlines, false, true, goto_set, 0);
			U.goto_list = true;
			break;
		}
		case K_F6: act(C_COOLANT, NULL, SRC_PANEL); break;
		default: break;
		}
		return;
	}
	if (sh) {                                              /* ALT: the second printed word */
		if (k == K_XM) { act(C_GOTOZERO, NULL, SRC_PANEL); return; }
		if (k == K_ENTER) { ui_home_menu(); return; }      /* the Home menu */
		if (k == K_MOD) { ui_goto(SCR_WORK); U.pane[SCR_WORK] = 1; return; }   /* the probe routines */
		if (k == K_YM) {
			if (ctl_busy()) { ctl_toast(true, "Jog is locked while %s", STATE_NAMES[C.m]); return; }
			U.screen = SCR_JOG; U.pane[SCR_JOG] = 0; U.shift = true; return;
		}
	}
	if (ui_pane() == 2 && jog_pane_key(k)) return;
	switch (k) {
	case K_F1:
		if (C.m == M_RUN) { ctl_toast(false, "Already running - F2 Pause holds it"); return; }   /* the key is greyed out */
		act(C_START, NULL, SRC_PANEL); return;
	case K_F2: act(C_PAUSE, NULL, SRC_PANEL); return;
	case K_F3:
		if (C.resume_line >= 0 || C.work_done >= 0) rewind_press();
		else if (C.agent.on && motion_idle(&C.mo)) { C.agent.on = false; ctl_toast(false, "Agent instructions closed"); }
		else act(C_STOP, NULL, SRC_PANEL);
		return;
	case K_F4:                                         /* 2D -> ISO -> CPU saver -> 2D */
		U.view.throttle = 0; U.view.auto_saver = false;   /* the operator chose: start over */
		if (U.view.saver) U.view.saver = false;
		else if (U.view.iso) { U.view.iso = false; U.view.saver = true; }
		else U.view.iso = true;
		return;
	case K_F5:
		if (run_arm_why()) { ctl_toast(true, "%s", run_arm_why()); return; }
		C.armed = (C.armed + 1) % 3;
		ctl_toast(false, "Armed: %s", C.armed == ARM_RUN ? "Run" : C.armed == ARM_TRYCUT ? "TryCut (spindle off, Z at safe height)" : "Simulate (no motion)");
		return;
	case K_F6: act(C_SPINDLE, NULL, SRC_PANEL); return;
	default: break;
	}
	if (ui_pane() == 2) return;
	if (ui_pane() == 0) {
		if (k == K_SEL && C.agent.on) {                    /* acknowledge the agent's next operator step */
			for (int i = 0; i < C.agent.n; i++)
				if (!C.agent.step[i].done && !strcmp(C.agent.step[i].check, "operator")) { C.agent.step[i].done = true; ctl_toast(false, "Confirmed: %s", C.agent.step[i].text); return; }
		}
		if (k == K_SEL) { ui_wcs_menu(); return; }       /* A+ : the WCS menu */
		ui_view_key(k);
		return;
	}
	int n = C.prog.nlines;
	if (!C.prog.loaded) {
		if (k == K_SEL || k == K_ENTER) ctl_toast(true, "No program loaded - Page R, F4 Files to load one");
		return;
	}
	if (C.m == M_RUN) {                                    /* running: Enter browses, Cancel follows - never the resume point */
		bool enter = k == K_ENTER || k == K_SEL;
		if (!U.run_nav) { if (enter) { U.run_nav = true; U.prog_line = CLAMP(ctl_cur_line(), 0, n - 1); } return; }   /* from the running line */
		if (k == K_CANCEL) { U.run_nav = false; return; }
		if (enter) return;
	}
	if (k == K_MOD) {                                      /* multi-part job: which part to resume on */
		int j[NWCS], nj = 0, at = -1;
		int cur = ctl_resume_part();
		for (int i = 0; i < NWCS; i++) if (ctl_wcs_in_job(i)) { if (i == cur) at = nj; j[nj++] = i; }
		if (ctl_job_parts() < 2) { ctl_toast(false, C.prog.multi_wcs ? "This program switches G54-G59 itself: no multi-part job" : "One part only - mark more WCS as JOB (Work page)"); return; }
		if (ctl_busy() || C.m == M_TOOL) { ctl_toast(true, "Stop the program before choosing a part"); return; }
		C.job_idx = j[(at + 1) % nj]; WD.active = C.job_idx; workdata_save(C.wd_path);   /* the part = the active WCS */
		ctl_toast(false, SET.job_order ? "Resume on G%d: earlier parts done, later ones not started" : "Resume on G%d: earlier parts done to this tool's end, later to its start", 54 + C.job_idx);
		return;
	}
	if (k == K_YP) U.prog_line = CLAMP(U.prog_line - 1, 0, n - 1);
	else if (k == K_YM) U.prog_line = CLAMP(U.prog_line + 1, 0, n - 1);
	else if (k == K_XM) U.prog_line = CLAMP(U.prog_line - 10, 0, n - 1);
	else if (k == K_XP) U.prog_line = CLAMP(U.prog_line + 10, 0, n - 1);
	else if (k == K_SEL || k == K_ENTER) {
		if (ctl_busy()) { ctl_toast(true, "Stop the program before choosing a resume line"); return; }
		C.resume_line = U.prog_line;
		ctl_toast(false, "Resume line %d - Start restores state, approaches at safe Z", U.prog_line + 1);
	} else if (k == K_CANCEL) {
		/* stopped: Cancel first goes to the line Start begins from (the resume point, else line 1);
		 * on that line it clears the resume point, as it always did (owner 2026-12-09: no quick
		 * way back to where the run stopped). On hold and at a tool change: clears, as before */
		int at = run_start_line();
		if (!ctl_busy() && C.m != M_TOOL && U.prog_line != at) { U.prog_line = at; ctl_toast(false, "Line %d: Start begins here", at + 1); }
		else if (C.resume_line >= 0 || ctl_busy() || C.m == M_TOOL) { C.resume_line = -1; ctl_toast(false, "Resume point cleared"); }
	}
}
