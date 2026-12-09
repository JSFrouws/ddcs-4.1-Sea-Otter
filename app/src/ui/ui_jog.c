/* Jog (MANUAL): arrows jog, Shift + the key you approached with = touch-off
 * (with an edge Ø the axis becomes -dir*Ø/2; the same key again sets 0). */
#include <stdio.h>
#include <string.h>
#include "ui.h"

void dro_row(fb_t *fb, int x, int y, int w, int a, const font_t *big);
void dro_pick(fb_t *fb, int x, int y, int w, int h);

static const pkey_t JOGK[] = { K_XM, K_XP, K_YP, K_YM, K_CANCEL, K_ENTER, K_SEL, K_MOD };
static const int JOGA[] = { AX_X, AX_X, AX_Y, AX_Y, AX_Z, AX_Z, AX_A, AX_A };
static const int JOGD[] = { -1, 1, 1, -1, 1, -1, 1, -1 };
static int jog_index(pkey_t k) { for (int i = 0; i < 8; i++) if (JOGK[i] == k) return i; return -1; }

static double touch_value(int a, int dir)
{
	bool edge = (a == AX_X || a == AX_Y) && SET.edge_dia > 0;
	bool again = C.touch_axis == a && C.touch_dir == dir;
	return (!edge || again) ? 0 : -dir * SET.edge_dia / 2;
}

static void chip(fb_t *fb, int x, int y, const char *t, uint16_t c)
{
	int w = gfx_text_w(&font_12, t) + 14;
	gfx_fill(fb, x - w, y, w, 19, gfx_mix(COL_BG1, c, 4));
	gfx_text(fb, &font_12, x - w + 7, y + 2, c, t);
}

void jog_render(fb_t *fb)
{
	int top = BODY_Y + ui_banner_h() + 8, bot = SCR_H - SK_H - 8, h = bot - top;
	int x = 8, w = 604;
	bool sh = U.shift && ui_pane() == 0;
	gfx_panel(fb, x, top, w, h, ui_pane() == 0);
	char b[128];
	int pick = ui_pend_axis();                               /* the pendant's axis, while held */
	snprintf(b, sizeof b, "JOG  ·  G%d WORK / MACHINE  ·  %s", 54 + WD.active, sh ? "ALT: TOUCH-OFF VALUES" : pick >= 0 ? "PENDANT: THE WHEEL JOGS THE LIT AXIS" : "PER-DIRECTION STATUS");
	gfx_text(fb, &font_12, x + 10, top + 6, sh ? COL_AMBER : COL_DIM, b);
	int rh = (h - 30) / 4;
	for (int a = 0; a < NAXES; a++) {
		int y = top + 26 + a * rh;
		if (a == pick) dro_pick(fb, x + 2, y - 4, w - 4, rh - 2);   /* this axis is on the wheel */
		int cy = y + (rh - 4 - font_40.height) / 2 - 2;          /* centred in its row */
		dro_row(fb, x, cy, w - 150, a, &font_40);
		int cx = x + w - 12;
		for (int d = 1; d >= -1; d -= 2) {
			char t[48], v[24];
			snprintf(t, sizeof t, "%c%s", AXIS_CH[a], d > 0 ? "+" : "−");
			if (sh) {
				fmt_pos(v, sizeof v, touch_value(a, d));
				snprintf(t, sizeof t, "ALT %c%s → %s", AXIS_CH[a], d > 0 ? "+" : "−", v);
				chip(fb, cx, y + (rh - 4 - 41) / 2 - 2 + (d > 0 ? 0 : 22), t, COL_AMBER);
				continue;
			}
			arg_t j = { .axis = a, .dir = d, .dist = 0.001 };
			bool lim = C.lim_dir[a] == d;
			if (lim) snprintf(t, sizeof t, "%c%s LIMIT", AXIS_CH[a], d > 0 ? "+" : "−");
			chip(fb, cx, y + (rh - 4 - 41) / 2 - 2 + (d > 0 ? 0 : 22), t, can(C_JOG, &j, SRC_PANEL) ? COL_RED : COL_GREEN);
		}
		if (a < 3) gfx_fill(fb, x + 8, y + rh - 4, w - 16, 1, COL_EDGE);
	}
	/* setup pane */
	int sx = x + w + 8, sw = CONTENT_W - sx - 8;
	const int SETUP_H = 120;
	gfx_panel(fb, sx, top, sw, SETUP_H, ui_pane() == 1);
	gfx_text(fb, &font_12, sx + 10, top + 6, COL_DIM, "JOG SETUP  ·  Y± FIELD  ·  X± / ENTER");
	char v[3][48], d[24];
	if (SET.edge_dia > 0) { fmt_tool(d, sizeof d, SET.edge_dia); snprintf(v[0], sizeof v[0], "%s mm", d); }
	else snprintf(v[0], sizeof v[0], "none (= 0)");
	if (JOG_STEPS[U.step] > 0) snprintf(v[1], sizeof v[1], "%g mm", JOG_STEPS[U.step]); else snprintf(v[1], sizeof v[1], "continuous");
	snprintf(v[2], sizeof v[2], "%.1f mm/s", SET.jog_speed);
	/* the work offset a touch-off sets is not a field here any more: F5 picks it, and the
	 * matrix below shows it (owner 2026-12-10) */
	const char *lab[3] = { "Edge / tool Ø", "Step", "Jog speed" };
	for (int i = 0; i < 3; i++) {
		int y = top + 26 + i * 30;
		if (ui_pane() == 1 && U.jog_field == i) { gfx_hgrad(fb, sx + 2, y - 3, sw - 4, 26, RGB(0x1f, 0x5a, 0x86), COL_PANE2); gfx_fill(fb, sx + 2, y - 3, 3, 26, COL_CYAN); }
		gfx_text(fb, &font_14, sx + 12, y, COL_TXT, lab[i]);
		gfx_text_r(fb, &font_16, sx + sw - 12, y - 1, COL_TXT, v[i]);
	}
	int hy = top + SETUP_H + 8;
	gfx_panel(fb, sx, hy, sw, bot - hy, false);
	/* three topics: the first line of each bright, the rest dim - a wrapped line that changed
	 * colour mid-sentence read as a different message (user 2026-11-01) */
	const char *hint[] = {
		"Jog: X−  X+  Y+  Y−  ·  Cancel Z+  ·  Enter Z−", "Select A+  ·  Modify A−",
		"Touch-off: Shift + the key you approached with",
		SET.edge_dia > 0 ? "With an edge Ø: axis = −dir·Ø/2," : "No Ø set: the axis becomes 0.",
		SET.edge_dia > 0 ? "the same key again = 0 (centre)." : "", "Z touch-off always sets 0.",
		"Pendant: hold + X Y Z 4 lights it, wheel jogs." };
	for (size_t i = 0; i < ARRAY_LEN(hint); i++) gfx_text(fb, &font_12, sx + 12, hy + 8 + (int)i * 19, i == 0 || i == 2 || i == 6 ? COL_TXT : COL_DIM, hint[i]);
	/* the work offsets, all of them: the active one bright, F5 walks through them */
	int my = hy + 8 + (int)ARRAY_LEN(hint) * 19 + 8;
	gfx_fill(fb, sx + 8, my, sw - 16, 1, COL_EDGE);
	gfx_text(fb, &font_12, sx + 12, my + 6, COL_DIM, "WORK OFFSET  ·  F5 = NEXT  ·  TOUCH-OFF SETS IT");
	const int cols = 3, rows = (NWCS + cols - 1) / cols, gap = 6;
	int gy = my + 26, cw = (sw - 16 - (cols - 1) * gap) / cols, ch = (bot - 8 - gy - (rows - 1) * gap) / rows;
	for (int i = 0; i < NWCS; i++) {
		int cx = sx + 8 + (i % cols) * (cw + gap), cy = gy + (i / cols) * (ch + gap);
		bool on = i == WD.active;
		char g[8];
		snprintf(g, sizeof g, "G%d", 54 + i);
		if (on) { gfx_fill(fb, cx, cy, cw, ch, RGB(0x17, 0x4a, 0x78)); gfx_rect(fb, cx, cy, cw, ch, COL_CYAN); gfx_rect(fb, cx + 1, cy + 1, cw - 2, ch - 2, COL_CYAN); }
		else gfx_rect(fb, cx, cy, cw, ch, COL_EDGE);
		uint16_t c = on ? COL_CYAN : gfx_mix(COL_BG1, COL_TXT, 7);
		const char *tag = ctl_wcs_fixed(i) ? "in G-code" : ctl_wcs_in_job(i) ? "in job" : "";
		int ty = cy + (ch - font_28.height - (tag[0] ? 16 : 0)) / 2;
		gfx_text_c(fb, &font_28, cx + cw / 2, ty, c, g);
		gfx_text_c(fb, &font_28, cx + cw / 2 + 1, ty, c, g);   /* twice, a pixel apart: bold */
		if (tag[0]) gfx_text_c(fb, &font_12, cx + cw / 2, ty + font_28.height + 1, on ? COL_TXT : COL_DIM2, tag);
	}
}

void jog_sk(sk_t sk[7])
{
	if (U.shift) {                                       /* ALT: the second functions */
		static char a4[24], a5[24];
		int ps = (U.step + NJOG_STEPS - 1) % NJOG_STEPS;
		if (JOG_STEPS[ps] > 0) snprintf(a4, sizeof a4, "← %g mm", JOG_STEPS[ps]); else snprintf(a4, sizeof a4, "← continuous");
		/* the keys show the STATE, not the next value (user 2026-11-02): "> G59 <" is the active
		 * WCS (the key cycles it), Drives "On" in green / "Off" in red */
		snprintf(a5, sizeof a5, "> G%d <", 54 + WD.active);
		static const arg_t up = { .kind = 1 };
		sk[0] = (sk_t){ "Home", "all / one axis", 0, ui_sk_can(C_HOME, NULL) };
		sk[1] = (sk_t){ "Safe Z", "Z up only", 0, ui_sk_can(C_GOTOZERO, &up) };
		sk[2] = (sk_t){ "Drives", C.m == M_OFF ? "Off" : "On", C.m == M_OFF ? COL_RED : COL_GREEN, ui_sk_can(C.m == M_OFF ? C_DRIVES_ON : C_DRIVES_OFF, NULL) };
		sk[3] = (sk_t){ "Step", a4 };
		sk[4] = (sk_t){ "WCS", a5, 0, ui_wcs_why() ? SK_OFF : 0 };   /* the same key in both layers: the next one */
		sk[5] = ui_coolant_sk();
		return;
	}
	static char s4[16], s5[24];
	if (JOG_STEPS[U.step] > 0) snprintf(s4, sizeof s4, "%g mm", JOG_STEPS[U.step]); else snprintf(s4, sizeof s4, "continuous");
	snprintf(s5, sizeof s5, "> G%d <", 54 + WD.active);
	static char s2[16]; snprintf(s2, sizeof s2, "G%d XY", 54 + WD.active);
	/* greyed out where the press is refused: the same can() the key asks */
	sk[0] = (sk_t){ "Home", "all / one axis", 0, ui_sk_can(C_HOME, NULL) };
	sk[1] = (sk_t){ "Goto 0", s2, 0, ui_sk_can(C_GOTOZERO, NULL) };
	sk[2] = (sk_t){ "Drives", C.m == M_OFF ? "Off" : "On", C.m == M_OFF ? COL_RED : COL_GREEN, ui_sk_can(C.m == M_OFF ? C_DRIVES_ON : C_DRIVES_OFF, NULL) };
	sk[3] = (sk_t){ "Step", s4 };
	sk[4] = (sk_t){ "WCS", s5, 0, ui_wcs_why() ? SK_OFF : 0 };
	sk[5] = ui_spindle_sk();
}

static void set_edge(double v, int ctx) { SET.edge_dia = v; settings_save(C.cfg_path); }
static void set_feed(double v, int ctx) { SET.jog_speed = v; settings_save(C.cfg_path); }

void jog_key(pkey_t k, bool sh)
{
	if (sh && k >= K_F2 && k <= K_F6 && k != K_F3 && k != K_F5) {   /* ALT functions */
		if (k == K_F2) { arg_t z = { .kind = 1 }; act(C_GOTOZERO, &z, SRC_PANEL); }
		if (k == K_F4) U.step = (U.step + NJOG_STEPS - 1) % NJOG_STEPS;
		if (k == K_F6) act(C_COOLANT, NULL, SRC_PANEL);
		return;
	}
	switch (k) {
	case K_F1: ui_home_menu(); return;                 /* the Home menu: All X Y Z A */
	case K_F2: act(C_GOTOZERO, NULL, SRC_PANEL); return;
	case K_F3: act(C.m == M_OFF ? C_DRIVES_ON : C_DRIVES_OFF, NULL, SRC_PANEL); return;
	case K_F4: U.step = (U.step + 1) % NJOG_STEPS; return;
	case K_F5:
		if (ui_wcs_why()) { ctl_toast(true, "%s", ui_wcs_why()); return; }
		WD.active = (WD.active + 1) % NWCS; workdata_save(C.wd_path);
		ctl_toast(false, "Touch-off now sets G%d", 54 + WD.active); return;
	case K_F6: act(C_SPINDLE, NULL, SRC_PANEL); return;
	default: break;
	}
	int i = jog_index(k);
	if (ui_pane() == 0 && i >= 0 && U.synth) return;      /* the pendant wheel never presses a jog key */
	if (ui_pane() == 0 && i >= 0) {
		arg_t a = { .axis = JOGA[i], .dir = JOGD[i] };
		if (sh) {
			act(C_TOUCHOFF, &a, SRC_PANEL);
			U.shift = true;                                  /* stays lit, also after the second press that zeroes (user 2026-11-02) */
			return;
		}
		a.dist = JOG_STEPS[U.step];
		a.kind = 2;                                       /* a step: presses add up, held = ramped jog; continuous: the ramp from the press */
		act(C_JOG, &a, SRC_PANEL);
		return;
	}
	if (ui_pane() != 1) return;
	if (k == K_YP || k == K_YM) { U.jog_field = CLAMP(U.jog_field + (k == K_YM ? 1 : -1), 0, 2); return; }
	int d = k == K_XP ? 1 : k == K_XM ? -1 : 0;
	if (U.jog_field == 1 && d) U.step = (U.step + d + NJOG_STEPS) % NJOG_STEPS;
	if (k == K_ENTER || k == K_MOD || k == K_SEL) {
		if (U.jog_field == 0) ui_editor_open("Edge finder / tool Ø", SET.edge_dia, SET.tool_dec, "mm", 2, 50, false, false, set_edge, 0);
		if (U.jog_field == 2) {
			const char *w = can(C_EDIT_SETTING, NULL, SRC_PANEL);
			if (w) { ctl_toast(true, "%s", w); return; }
			ui_editor_open("Jog speed", SET.jog_speed, 1, "mm/s", 3, 100, false, true, set_feed, 0);
		}
	}
}

bool jog_is_jog_key(pkey_t k) { return jog_index(k) >= 0; }

/* a continuous jog stops when its key is released; the other held keys keep their axes going */
void jog_key_release(pkey_t k)
{
	int i = jog_index(k);
	if ((U.screen == SCR_JOG || run_jog_pane()) && i >= 0 && C.mo.jog[JOGA[i]] == JOGD[i]) motion_jog_cont(&C.mo, JOGA[i], 0);
}

/* the axis and direction a jog key moves (Run's jog pane uses the same keys); false: none */
bool jog_key_axis(pkey_t k, int *axis, int *dir)
{
	int i = jog_index(k);
	if (i < 0) return false;
	*axis = JOGA[i]; *dir = JOGD[i];
	return true;
}
