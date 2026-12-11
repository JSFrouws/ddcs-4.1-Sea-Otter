/* Work zero & probe (G54-G59 table, multi-part job flags) and the Tools table. */
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "ui.h"
#include "../core/macro.h"

/* the probe routines are the macros whose name starts with "Probe" (macro-probe-*.nc in the
 * package; add your own in the macros folder): select arms one, Start runs it */
static macro_t probes[MACRO_MAX];
static int nprobes = -1;

void probes_scan(void)
{
	static macro_t all[MACRO_MAX];
	int n = macro_scan(all, MACRO_MAX);
	nprobes = 0;
	for (int i = 0; i < n; i++) if (!strncasecmp(all[i].name, "probe", 5)) probes[nprobes++] = all[i];
	if (U.probe > nprobes) U.probe = nprobes;             /* one past the macros: Tool length */
}

void work_render(fb_t *fb)
{
	int top = BODY_Y + ui_banner_h() + 8, bot = SCR_H - SK_H - 8;
	int x = 8, w = CONTENT_W - 16, th = 36 + NWCS * 30 + 8;
	gfx_panel(fb, x, top, w, th, ui_pane() == 0);
	gfx_text(fb, &font_12, x + 10, top + 6, COL_DIM, "WORK OFFSETS = MACHINE POSITION OF EACH PART'S ZERO  ·  Y± ROW  ·  X± COLUMN  ·  ENTER EDITS");
	const char *hd[] = { "WCS", "X", "Y", "Z", "A" };
	int cx[] = { x + 14, x + 250, x + 400, x + 550, x + 680 };
	for (int i = 0; i < 5; i++) {
		if (i) gfx_text_r(fb, &font_12, cx[i], top + 24, COL_DIM2, hd[i]); else gfx_text(fb, &font_12, cx[i], top + 24, COL_DIM2, hd[i]);
	}
	for (int r = 0; r < NWCS; r++) {
		int y = top + 42 + r * 30;
		bool f = ui_pane() == 0 && r == U.wcs_row;
		if (f) gfx_fill(fb, x + 2, y - 4, w - 4, 28, RGB(0x17, 0x4a, 0x78));
		char b[32];
		snprintf(b, sizeof b, "G%d", 54 + r);
		gfx_text(fb, &font_16, cx[0], y, COL_TXT, b);
		if (ctl_wcs_fixed(r)) gfx_text(fb, &font_12, cx[0] + 42, y + 3, COL_CYAN, "In G-code");   /* the program writes it: fixed in the job (user 2026-11-02) */
		for (int a = 0; a < NAXES; a++) {
			fmt_pos(b, sizeof b, WD.wcs[r].off[a]);
			bool cell = f && U.wcs_col == a;
			if (cell) gfx_rect(fb, cx[a + 1] - 130, y - 3, 134, 26, COL_AMBER);
			gfx_text_r(fb, &font_16, cx[a + 1], y, cell ? COL_AMBER : COL_TXT, b);
		}
		if (r == WD.active) gfx_text(fb, &font_12, x + 720, y + 3, COL_GREEN, "ACTIVE");
		if (ctl_wcs_in_job(r)) gfx_text(fb, &font_12, x + 790, y + 3, COL_AMBER, "JOB");
		if (r < NWCS - 1) gfx_fill(fb, x + 8, y + 25, w - 16, 1, COL_EDGE);
	}
	int py = top + th + 8, ph = bot - py;
	gfx_panel(fb, x, py, 360, ph, ui_pane() == 1);
	if (nprobes < 0) probes_scan();
	gfx_text(fb, &font_12, x + 10, py + 6, COL_DIM, "PROBE ROUTINES  ·  SELECT ARMS, START RUNS");
	int rows = (ph - 34) / 22, first = U.probe >= rows ? U.probe - rows + 1 : 0;
	for (int i = first; i <= nprobes && i - first < rows; i++) {
		int y = py + 26 + (i - first) * 22;
		if (ui_pane() == 1 && i == U.probe) gfx_fill(fb, x + 2, y - 2, 356, 22, RGB(0x17, 0x4a, 0x78));
		gfx_text(fb, &font_14, x + 12, y, i < nprobes || SET.setter ? COL_TXT : COL_DIM, i < nprobes ? probes[i].name : "Tool length (fixed setter)");
	}
	gfx_panel(fb, x + 368, py, w - 368, ph, false);
	const char *t[] = { "Several workpieces: give each its own WCS, touch each off in",
		"Jog, mark them JOB (F4). Start cuts every part with one tool,",
		"changes it once, does all parts again. Safe Z between parts.",
		"In G-code = the program writes that G54-G59 itself: it is in",
		"the job and stays there. Shift + F4 clears the other marks.",
		"" };
	char pr[120];
	bool touched = ctl_probe_active();
	if (!SET.probe_port) snprintf(pr, sizeof pr, "Probe input: not set (Settings > Probe).");
	else if (ui_pane() == 1 && U.probe == nprobes) snprintf(pr, sizeof pr, !SET.setter ? "Tool length: the tool setter is off (Settings > Tool change)."
		: ctl_setter_ref_ok() ? "Tool length: the tool in now is measured on the setter." : "Tool length: measures the tool in now on the setter (homed).");
	else if (ui_pane() == 1 && U.probe < nprobes && probes[U.probe].info[0]) snprintf(pr, sizeof pr, "%.110s", probes[U.probe].info);
	else if (C.probe_last.valid) {
		const double *o = WD.wcs[WD.active].off, *p = C.probe_last.at;
		snprintf(pr, sizeof pr, "Probe IN%02d: %s · last %s X%.3f Y%.3f Z%.3f", SET.probe_port, touched ? "TOUCHING" : "free",
			C.probe_last.hit ? "touch" : "no contact", p[0] - o[0], p[1] - o[1], p[2] - o[2]);
	} else snprintf(pr, sizeof pr, "Probe on IN%02d: %s", SET.probe_port, touched ? "TOUCHING" : "free");
	t[5] = pr;
	for (int i = 0; i < 6; i++) gfx_text(fb, &font_14, x + 380, py + 10 + i * 21, i == 5 ? (SET.probe_port && !touched ? COL_DIM : COL_AMBER) : COL_DIM, t[i]);
}

void work_sk(sk_t sk[7])
{
	/* in the probe list F1-F5 do nothing; in the table they are refused where the table is locked */
	bool list = ui_pane() == 1;
	uint8_t e = list ? SK_OFF : ui_sk_can(C_EDIT_TABLE, NULL);
	if (U.shift) {
		/* the two keys that overwrite an offset: here, not on the plain layer (F2 is Pause
		 * elsewhere), and they ask first (owner 2026-12-10) */
		sk[1] = (sk_t){ "From pos", "cell = here (asks)", 0, e };
		sk[3] = (sk_t){ "Job", "none (all off)", 0, list || ctl_busy() || C.m == M_TOOL ? SK_OFF : 0 };
		sk[4] = (sk_t){ "Clear", "row (asks)", 0, e };
		return;
	}
	const wcs_t *r = &WD.wcs[U.wcs_row];
	sk[0] = (sk_t){ "Activate", "this WCS", 0, e };
	sk[2] = (sk_t){ "Edit", "cell", 0, e };
	sk[3] = (sk_t){ "In job", "toggle", 0, e || ctl_wcs_fixed(U.wcs_row) || (!r->job && C.prog.multi_wcs) ? SK_OFF : 0 };
	sk[5] = (sk_t){ "Probe", "routine" };
	if (list) {                                          /* F6 arms the routine under the cursor */
		static const arg_t setter = { .kind = 1 };
		sk[5].on = nprobes >= 0 && U.probe >= nprobes ? ui_sk_can(C_PROBE, &setter) : !SET.probe_port ? SK_OFF : ui_sk_macro();
	}
}

static void set_cell(double v, int ctx) { WD.wcs[ctx / 10].off[ctx % 10] = v; workdata_save(C.wd_path); }

/* the answers to "overwrite?" (ctx = row * 10 + column); the table may have locked meanwhile */
static void from_pos_yes(int ctx)
{
	const char *w = can(C_EDIT_TABLE, NULL, SRC_PANEL);
	if (w) { ctl_toast(true, "%s", w); return; }
	int row = ctx / 10, col = ctx % 10;
	WD.wcs[row].off[col] = C.mo.pos[col];
	workdata_save(C.wd_path);
	ctl_toast(false, "G%d %c = current position (work %c is now 0)", 54 + row, AXIS_CH[col], AXIS_CH[col]);
}

static void clear_yes(int ctx)
{
	const char *w = can(C_EDIT_TABLE, NULL, SRC_PANEL);
	if (w) { ctl_toast(true, "%s", w); return; }
	memset(WD.wcs[ctx / 10].off, 0, sizeof WD.wcs[0].off);
	workdata_save(C.wd_path);
	ctl_toast(false, "G%d cleared", 54 + ctx / 10);
}

void work_key(pkey_t k, bool sh)
{
	if (ui_pane() == 1) {
		/* the list: the probe macros, then the one built-in routine - tool length on the fixed setter */
		if (nprobes < 0) probes_scan();
		if (k == K_YP) U.probe = CLAMP(U.probe - 1, 0, nprobes);
		if (k == K_YM) U.probe = CLAMP(U.probe + 1, 0, nprobes);
		if ((k == K_SEL || k == K_F6 || k == K_ENTER) && U.probe < nprobes) {
			arg_t a = { .path = probes[U.probe].path };
			if (act(C_PROBE, &a, SRC_PANEL)) ctl_toast(false, "%s armed - Start runs it, Reset cancels", probes[U.probe].name);
		} else if (k == K_SEL || k == K_F6 || k == K_ENTER) { arg_t a = { .kind = 1 }; act(C_PROBE, &a, SRC_PANEL); }
		return;
	}
	if (k == K_YP) { U.wcs_row = CLAMP(U.wcs_row - 1, 0, NWCS - 1); return; }
	if (k == K_YM) { U.wcs_row = CLAMP(U.wcs_row + 1, 0, NWCS - 1); return; }
	if (k == K_XP) { U.wcs_col = CLAMP(U.wcs_col + 1, 0, NAXES - 1); return; }
	if (k == K_XM) { U.wcs_col = CLAMP(U.wcs_col - 1, 0, NAXES - 1); return; }
	if (k == K_F6) { U.pane[SCR_WORK] = 1; return; }
	if (sh && k == K_F4) {
		if (ctl_busy() || C.m == M_TOOL) { ctl_toast(true, "Change the job when idle"); return; }
		for (int i = 0; i < NWCS; i++) WD.wcs[i].job = false;
		workdata_save(C.wd_path);
		if (ctl_job_parts() || C.prog.multi_wcs) ctl_toast(false, "Job marks cleared - WCS set by the G-code stay");
		else ctl_toast(false, "Job cleared - Start runs on the active WCS only");
		return;
	}
	if (!sh && (k == K_F2 || k == K_F5)) return;       /* nothing on the plain layer */
	if (k != K_F1 && k != K_SEL && k != K_F2 && k != K_F3 && k != K_ENTER && k != K_MOD && k != K_F4 && k != K_F5) return;
	const char *w = can(C_EDIT_TABLE, NULL, SRC_PANEL);
	if (w) { ctl_toast(true, "%s", w); return; }
	wcs_t *r = &WD.wcs[U.wcs_row];
	if (k == K_F2 || k == K_F5) {                      /* Shift + F2 / F5: ask, naming old and new */
		char t[80], l1[120], a[24], b[24];
		int ax = U.wcs_col;
		if (k == K_F2) {
			fmt_pos(a, sizeof a, r->off[ax]); fmt_pos(b, sizeof b, C.mo.pos[ax]);
			snprintf(t, sizeof t, "Set G%d %c from the position the machine is at?", 54 + U.wcs_row, AXIS_CH[ax]);
			snprintf(l1, sizeof l1, "G%d %c offset:  %s  →  %s", 54 + U.wcs_row, AXIS_CH[ax], a, b);
			ui_ask(t, l1, "Work zero of that axis moves to where the tool is now. The old value is gone.", from_pos_yes, U.wcs_row * 10 + ax);
		} else {
			int n = 0;
			n += snprintf(l1 + n, sizeof l1 - (size_t)n, "now ");
			for (int i = 0; i < NAXES && n < (int)sizeof l1 - 30; i++) { fmt_pos(a, sizeof a, r->off[i]); n += snprintf(l1 + n, sizeof l1 - (size_t)n, "%c %s  ", AXIS_CH[i], a); }
			snprintf(l1 + n, sizeof l1 - (size_t)n, "→  all 0");
			snprintf(t, sizeof t, "Clear the whole row G%d?", 54 + U.wcs_row);
			ui_ask(t, l1, "Every axis of this work offset becomes 0 (the machine zero). The old values are gone.", clear_yes, U.wcs_row * 10);
		}
		return;
	}
	if (k == K_F1 || k == K_SEL) { WD.active = U.wcs_row; ctl_toast(false, "G%d active", 54 + U.wcs_row); }
	else if (k == K_F4 && ctl_wcs_fixed(U.wcs_row)) ctl_toast(true, "G%d is set by the G-code - stays in the job", 54 + U.wcs_row);
	else if (k == K_F4 && !r->job && C.prog.multi_wcs) ctl_toast(true, "Program sets G54-G59 itself - no multi-part job");
	else if (k == K_F4) { r->job = !r->job; ctl_toast(false, "G%d %s the multi-part job", 54 + U.wcs_row, r->job ? "added to" : "removed from"); }
	else {
		char l[48];
		snprintf(l, sizeof l, "G%d %c  (machine position of zero)", 54 + U.wcs_row, AXIS_CH[U.wcs_col]);
		ui_editor_open(l, r->off[U.wcs_col], SET.pos_dec, "mm", 3, 99999, true, true, set_cell, U.wcs_row * 10 + U.wcs_col);
		return;
	}
	workdata_save(C.wd_path);
}

/* ---- tools ---- */
void tools_render(fb_t *fb)
{
	int top = BODY_Y + ui_banner_h() + 8, bot = SCR_H - SK_H - 8, x = 8, w = CONTENT_W - 16;
	gfx_panel(fb, x, top, w, bot - top, true);
	char b[96];
	snprintf(b, sizeof b, "TOOL TABLE  ·  Y± TOOL  ·  X± Ø / LENGTH  ·  ENTER EDITS  ·  SIZES SHOWN AS 0.%.*s", SET.tool_dec, "000");
	gfx_text(fb, &font_12, x + 10, top + 6, COL_DIM, b);
	gfx_text(fb, &font_12, x + 14, top + 24, COL_DIM2, "TOOL");
	gfx_text_r(fb, &font_12, x + 240, top + 24, COL_DIM2, "DIAMETER");
	gfx_text_r(fb, &font_12, x + 390, top + 24, COL_DIM2, "LENGTH");
	gfx_text(fb, &font_12, x + 430, top + 24, COL_DIM2, "NOTE");
	for (int i = 0; i < NTOOLS; i++) {
		int y = top + 42 + i * 28;
		if (y > bot - 50) break;
		tool_t *t = &WD.tool[i];
		bool f = i == U.tool_row;
		if (f) gfx_fill(fb, x + 2, y - 4, w - 4, 26, RGB(0x17, 0x4a, 0x78));
		snprintf(b, sizeof b, "T%d", i + 1);
		gfx_text(fb, &font_16, x + 14, y, COL_TXT, b);
		for (int c = 0; c < 2; c++) {
			double v = c ? t->len : t->dia;
			if (v > 0) fmt_tool(b, sizeof b, v); else snprintf(b, sizeof b, "—");
			int cx = x + (c ? 390 : 240);
			if (f && U.tool_col == c) gfx_rect(fb, cx - 120, y - 3, 124, 24, COL_AMBER);
			gfx_text_r(fb, &font_16, cx, y, f && U.tool_col == c ? COL_AMBER : COL_TXT, b);
		}
		gfx_text(fb, &font_14, x + 430, y + 1, COL_DIM, t->note);
		if (i + 1 == WD.loaded_tool) gfx_text(fb, &font_12, x + 700, y + 3, COL_GREEN, "LOADED");
	}
	gfx_text(fb, &font_12, x + 12, bot - 22, COL_DIM, "F3 copies this tool's Ø to Jog › edge Ø, so a touch-off with the cutter itself lands on the edge.");
}

void tools_sk(sk_t sk[7])
{
	static char s[16];
	snprintf(s, sizeof s, "T%d", U.tool_row + 1);
	sk[0] = (sk_t){ "Load tool", s, 0, ui_sk_can(C_EDIT_TABLE, NULL) };
	sk[1] = (sk_t){ "Edit", "cell", 0, ui_sk_can(C_EDIT_TABLE, NULL) };
	sk[2] = (sk_t){ "Edge Ø", "= this Ø" };
}

static void set_tool(double v, int ctx) { if (ctx % 2) WD.tool[ctx / 2].len = v; else WD.tool[ctx / 2].dia = v; workdata_save(C.wd_path); }

void tools_key(pkey_t k, bool sh)
{
	tool_t *t = &WD.tool[U.tool_row];
	if (k == K_YP) U.tool_row = CLAMP(U.tool_row - 1, 0, NTOOLS - 1);
	else if (k == K_YM) U.tool_row = CLAMP(U.tool_row + 1, 0, NTOOLS - 1);
	else if (k == K_XP) U.tool_col = 1;
	else if (k == K_XM) U.tool_col = 0;
	else if (k == K_F3) { SET.edge_dia = t->dia; settings_save(C.cfg_path); char d[24]; fmt_tool(d, sizeof d, t->dia); ctl_toast(false, "Jog edge Ø = %s (T%d)", d, U.tool_row + 1); }
	else if (k == K_F1 || k == K_SEL || k == K_F2 || k == K_ENTER || k == K_MOD) {
		const char *w = can(C_EDIT_TABLE, NULL, SRC_PANEL);
		if (w) { ctl_toast(true, "%s", w); return; }
		if (k == K_F1 || k == K_SEL) { WD.loaded_tool = U.tool_row + 1; workdata_save(C.wd_path); ctl_toast(false, "T%d is the loaded tool", U.tool_row + 1); return; }
		char l[32];
		snprintf(l, sizeof l, "T%d %s", U.tool_row + 1, U.tool_col ? "length" : "diameter");
		ui_editor_open(l, U.tool_col ? t->len : t->dia, SET.tool_dec, "mm", 2, 999, false, true, set_tool, U.tool_row * 2 + U.tool_col);
	}
}
