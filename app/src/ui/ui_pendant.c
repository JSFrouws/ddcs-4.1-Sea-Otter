/* Pendant (optional - every action also has a panel key):
 *   wheel, hold released ........ MOVE: cursor / list focus / turn the view, never changes values
 *   wheel, hold, axis OFF ........ CHANGE: digit, field value, tilt, program scrub (X1/X10/X100);
 *                                  while running: X1 feed %, X10 spindle %, X100 nothing;
 *                                  Run's Program pane while it browses (Enter there, or on
 *                                  Hold): the wheel scrolls the listing, no override
 *   wheel, hold, axis X/Y/Z/4 .... JOG 0.001 / 0.010 / 0.100 mm per detent (state machine permitting);
 *                                  while running or on hold: X feed %, Y spindle %, Z rapid %, 2 % per detent
 *   quick press of hold (< quick_ms, no turning, axis OFF) = Enter on the focused item
 * Positions 5 and 6 of the axis switch have no wires: they read exactly like OFF.
 * Jog screen (user 2026-10-22): holding with an axis picked marks that axis (diamond) and
 * focuses the jog pane - only then does the wheel jog; holding with the switch on OFF focuses
 * the jog setup pane. The wheel never acts on the jog keys themselves (a wheel-made Y key
 * once started a continuous jog that never stopped). */
#include "ui.h"

/* a key made by the wheel: U.synth tells the jog screen it is not a finger on a jog key */
/* An edit dialog is up (digit editor, inline setting edit, the tool-change question): the
 * axis switch is ignored and the wheel works as with the switch on OFF - so turning it
 * edits the value and never jogs (user 2026-10-25: X was picked, the wheel jogged). */
bool ui_edit_modal(void)
{
	extern bool set_inline_active(void);
	return U.ed.on || set_inline_active() || (C.m == M_TOOL && C.tc_confirm);
}

int ui_pend_axis(void) { return SET.pendant && C.pend.held && !ui_edit_modal() ? C.pend.axis : -1; }

/* While a program runs or is on hold nothing can be jogged, so the axis switch picks an
 * override instead: X feed, Y spindle, Z rapid (owner 2026-12-19). */
bool ui_ov_mode(void) { return C.m == M_RUN || C.m == M_HOLD; }
bool ui_jog_free(void) { return C.m == M_IDLE || C.m == M_TOOL || C.m == M_LIMIT; }
int ui_pend_ov(void) { int a = ui_pend_axis(); return ui_ov_mode() && a >= 0 && a <= 2 ? a : -1; }

/* one override, `n` detents of 2 %; kind 0 feed, 1 spindle, 2 rapid */
static void ov_turn(int kind, int n)
{
	bool was_free = C.mo.rapid_free;
	arg_t a = { .kind = kind, .delta = n * 2 };
	act(C_OVERRIDE, &a, SRC_PANEL);
	int rp = motion_rapid_ov(&C.mo);
	if (kind == 1) ctl_toast(false, "Spindle %d%%", C.mo.spin_ov);
	else if (kind == 2 && C.mo.rapid_free) ctl_toast(false, "Rapid %d%%  ·  on its own; back at %d%% it follows the feed again", rp, rapid_override(C.mo.feed_ov));
	else if (kind == 2) ctl_toast(false, was_free ? "Rapid %d%%  ·  follows the feed again" : "Rapid %d%%  ·  follows the feed", rp);
	else if (C.mo.rapid_free) ctl_toast(false, "Feed %d%%  ·  rapid stays %d%% (set on its own)", C.mo.feed_ov, rp);
	else ctl_toast(false, "Feed %d%%  ·  rapid %d%%", C.mo.feed_ov, rp);
}

static void synth_key(pkey_t k) { U.synth = true; ui_key(k); U.synth = false; }
static void nav_key(int n, pkey_t up, pkey_t down) { synth_key(n > 0 ? down : up); }

void ui_pendant_nav(int n)
{
	if (U.ed.on) { ui_editor_key(n > 0 ? K_XP : K_XM, false); U.dirty = true; return; }
	extern bool set_inline_active(void);
	if (set_inline_active()) { ctl_toast(false, "Hold and turn to change, quick press to accept"); return; }
	int p = ui_pane();
	if (U.screen == SCR_JOG && p == 0) { ctl_toast(false, "To jog: pick X Y Z 4, hold the dead-man"); return; }
	if ((U.screen == SCR_RUN && p == 0) || (U.screen == SCR_FILES && p == 1)) { ui_view_key(n > 0 ? K_XP : K_XM); U.dirty = true; return; }
	nav_key(n, K_YP, K_YM);
}

void ui_pendant_change(int n)
{
	U.dirty = true;
	if (U.ed.on) { ui_editor_turn(n); return; }
	bool browse = U.screen == SCR_RUN && ui_pane() == 1 && !run_following();   /* the listing is the wheel's */
	if ((C.m == M_RUN || C.m == M_HOLD) && !browse) {
		int mult = C.pend.mult;
		if (mult == 100) return;                                     /* X100 changes nothing here (owner: no 10 % feed steps) */
		ov_turn(mult == 10 ? 1 : 0, n);                              /* 2 % per click: X1 feed, X10 spindle */
		return;
	}
	int p = ui_pane();
	if (U.screen == SCR_JOG && p == 0) return;                    /* no axis picked: nothing to do */
	if ((U.screen == SCR_RUN && p == 0) || (U.screen == SCR_FILES && p == 1)) { ui_view_key(n > 0 ? K_YP : K_YM); return; }
	if (U.screen == SCR_RUN && p == 1) {
		int step = C.pend.mult;
		U.prog_line = CLAMP(U.prog_line + n * step, 0, C.prog.nlines ? C.prog.nlines - 1 : 0);
		return;
	}
	if ((U.screen == SCR_JOG && p == 1) || (U.screen == SCR_SETTINGS && p == 1) || U.screen == SCR_WORK || U.screen == SCR_TOOLS) {
		if (U.screen == SCR_SETTINGS && p == 1) {
			extern bool set_inline_active(void);
			if (set_inline_active()) synth_key(n > 0 ? K_XP : K_XM);                    /* change the value */
			else for (int i = 0; i < (C.pend.mult >= 10 ? 10 : 1) && ui_pane() == 1; i++) nav_key(n, K_YP, K_YM);   /* fast scroll, stops at the edge */
			return;
		}
		synth_key(n > 0 ? K_XP : K_XM);                                                     /* field / column */
		return;
	}
	for (int i = 0; i < (C.pend.mult >= 10 ? 10 : 1); i++) nav_key(n, K_YP, K_YM);           /* fast scroll */
}

void ui_pendant_click(void)
{
	if (U.ed.on) { ui_editor_key(K_ENTER, false); U.dirty = true; return; }
	int p = ui_pane();
	if (U.screen == SCR_JOG && p == 0) return;
	U.synth = true;
	bool sel = (U.screen == SCR_RUN) || (U.screen == SCR_FILES && p == 0) || (U.screen == SCR_WORK && p == 1);
	ui_key(sel ? K_SEL : K_ENTER);
	U.synth = false;
}

void ui_pendant(const pendant_t *pd, int counts)
{
	U.wheel_total += counts;
	if (!SET.pendant) return;
	int div = SET.wheel_div > 0 ? SET.wheel_div : 4;
	/* Detents from the ABSOLUTE count, not from a running remainder: the wheel rests at
	 * multiples of `div` (trace 2026-11-01: every rest value was 0 mod 4), and a remainder
	 * left over from the other direction ate the first click after every reversal - the
	 * "ignores a step back". The boundary sits half a detent past rest, so a count of
	 * jitter at rest cannot toggle it. U.wheel_rem holds the last detent index. */
	int total = SET.wheel_reverse ? -U.wheel_total : U.wheel_total;   /* clockwise = +, everywhere */
	int t2 = total + div / 2;
	int idx = t2 >= 0 ? t2 / div : -((-t2 + div - 1) / div);
	int detents = idx - U.wheel_rem;
	U.wheel_rem = idx;
	(void)counts;
	static int held_axis = -1;                   /* the switch is only readable while held */
	if (pd->held && !U.held) { U.held = true; U.held_t = now_ms(); U.held_counts = 0; }
	int axis = ui_edit_modal() ? -1 : pd->axis;      /* see ui_edit_modal */
	if (pd->held) held_axis = axis;
	/* jog screen: the axis switch picks the pane (axis -> jog keys, OFF -> jog setup) */
	static int last_sel = -2;
	int sel = pd->held ? axis : -2;
	if (sel != last_sel && pd->held && U.screen == SCR_JOG && !U.ed.on) {
		U.pane[SCR_JOG] = axis >= 0 ? 0 : 1;
		U.dirty = true;
	}
	if (sel != last_sel) U.dirty = true;                          /* the lit axis row (Jog, Run) */
	last_sel = sel;
	if (detents) {
		if (U.held) U.held_counts += detents > 0 ? detents : -detents;
		if (!pd->held) ui_pendant_nav(detents);
		else if (axis >= 0 && ui_ov_mode()) {                         /* X feed, Y spindle, Z rapid; the 4th: nothing */
			if (axis <= 2) ov_turn(axis, detents);
		} else if (axis >= 0) {
			arg_t a = { .axis = axis, .dir = detents > 0 ? 1 : -1, .kind = 1,
				.dist = (detents > 0 ? detents : -detents) * (pd->mult == 100 ? 0.1 : pd->mult == 10 ? 0.01 : 0.001) };
			act(C_JOG, &a, SRC_PANEL);
		} else ui_pendant_change(detents);
		U.dirty = true;
	}
	if (!pd->held && U.held) {
		U.held = false;
		if (now_ms() - U.held_t < (uint64_t)SET.quick_ms && U.held_counts == 0 && held_axis < 0) ui_pendant_click();
	}
}
