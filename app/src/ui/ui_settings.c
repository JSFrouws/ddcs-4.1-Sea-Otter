/* Settings: groups on the left, values on the right, all from the SETTINGS[] table.
 * "I/O & diagnostics" shows the live inputs, pendant bits, outputs and FPGA version. */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <math.h>
#include <dirent.h>
#include <sys/stat.h>
#include "ui.h"

/* Inline edit (on/off, choice lists, integers < 100): same flow as the digit editor -
 * one quick press / Modify / Enter starts it, Y± X± (or hold + wheel) change the value,
 * Enter / quick press accepts, Cancel discards. Nothing changes until it is started. */
static struct { bool on; const setting_desc_t *d; double v; } inl;
bool set_inline_active(void) { return inl.on && U.screen == SCR_SETTINGS; }
static bool is_inline(const setting_desc_t *d) { return d->type == ST_BOOL || d->type == ST_ENUM || d->type == ST_PORT || (d->type == ST_INT && d->max < 100); }
static void inline_step(int n)
{
	const setting_desc_t *d = inl.d;
	if (d->type == ST_BOOL) { inl.v = !inl.v; return; }
	inl.v += n;
	if (d->type == ST_ENUM || d->type == ST_PORT) { if (inl.v > d->max) inl.v = d->min; if (inl.v < d->min) inl.v = d->max; }
	else inl.v = CLAMP(inl.v, d->min, d->max);
}

/* A setting that does nothing because of another one is shown greyed and can't be edited
 * (user: "disable the options that are not applicable"). Returns why, or NULL. */
static const char *inapplicable(const setting_desc_t *d)
{
	const char *k = d->key;
	if (!strncmp(k, "api.", 4) && strcmp(k, "api.on") && !SET.api) return "API is off";
	if (!strcmp(k, "api.start_delay") && !SET.remote_start) return "START is off";
	if (!strncmp(k, "pendant.", 8) && strcmp(k, "pendant.on") && !SET.pendant) return "no pendant fitted";
	if (!strcmp(k, "estop.level_high") && !SET.estop_port) return "no E-stop input";
	if (!strcmp(k, "limits.level_high") && SET.limit_level_per_axis) return "the level is set per axis";
	if (!strncmp(k, "axis.", 5) && strstr(k, "level_high")) {   /* per axis: one row for a shared switch, two when split */
		if (!SET.limit_level_per_axis) return "one level for all axes";
		bool shared = strstr(k, ".level_high") != NULL;      /* ".level_high" is only the shared row's suffix */
		if (shared != SET.home_combined) return SET.home_combined ? "the switch is shared" : "limit and home have their own";
	}
	if (!strncmp(k, "axis.", 5) && strstr(k, ".home_port") && SET.home_combined) return "home shares the limit input";
	if (!strcmp(k, "drives.enable_on") && !SET.out_enable) return "no enable output";
	if (!strncmp(k, "axis.", 5) && strstr(k, ".soft_m") && !SET.soft_limits) return "soft limits are off";
	if (!strcmp(k, "macro.warm_s") && SET.warm_rpm <= 0) return "warm-up speed is 0";
	return NULL;
}

static bool show_hint;                             /* F5: the hint for the focused setting */

/* ---- factory defaults ----
 * Owner 2026-12-10: F2 here was "Defaults" and reset EVERY setting on one press, on the key
 * that is Pause everywhere else (steps/mm, outputs, limits, E-stop input: all gone, homing
 * then stalled an axis). Now three deliberate presses of three different keys, only while
 * the machine is idle: Shift + F4 asks "Are you sure?", Enter there asks "Are you really
 * sure?", Modify there resets. Each box takes every key and anything else is "no". The
 * second box ignores all keys for its first second, so a bouncing or hammered key neither
 * confirms nor has to be pressed again. The settings as they were go into a dated file next
 * to the settings file first. */
static uint64_t def_ask;                           /* the box is up since (0 = none) */
static int def_step;                               /* 1 "Are you sure?", 2 "Are you really sure?" */
#define DEF_ASK_MS 30000
#define DEF_LOCK_MS 1000                           /* the second box: no key counts before this */

/* the restore list (further down) */
#define RST_MAX 12
static struct {
	bool on;
	int n, cur;
	struct { char path[400]; time_t t; int diff; bool axis, usb; } e[RST_MAX];
} rst;

static const char *defaults_why(void)
{
	if (can(C_EDIT_SETTING, NULL, SRC_PANEL) || !motion_idle(&C.mo) || C.macro_on || C.countdown)
		return "Settings are reset or restored only while the machine is idle";
	return NULL;
}

bool set_asking(void)
{
	if (def_ask && (U.screen != SCR_SETTINGS || now_ms() - def_ask > DEF_ASK_MS || defaults_why())) def_ask = 0;
	if (!def_ask) def_step = 0;
	if (rst.on && (U.screen != SCR_SETTINGS || defaults_why())) rst.on = false;   /* the restore list goes the same way */
	return def_ask != 0;
}

int set_ask_step(void) { return set_asking() ? def_step : 0; }

/* the settings as they are, into <settings file>.before-<why>-<date>-<time>; 0 = written */
static int backup_now(const char *why, char *bak, size_t n)
{
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	snprintf(bak, n, "%.300s.before-%s-%04d%02d%02d-%02d%02d%02d", C.cfg_path, why,
		tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
	return settings_save(bak);
}

static void defaults_now(void)
{
	char bak[400];
	if (backup_now("defaults", bak, sizeof bak)) { ctl_toast(true, "Could not write the backup file - the settings stay as they are"); return; }
	settings_defaults(&SET); ctl_apply_axis_config(); settings_save(C.cfg_path);
	const char *base = strrchr(bak, '/');
	ctl_toast(false, "ALL settings are factory defaults now. The old ones are kept in %.90s", base ? base + 1 : bak);
	C.msg_ms = 20000;
}

/* true: the key was the question's. Not while the machine does something: then the keys are
 * the machine's (Pause, Reset) and the question is gone */
bool set_ask_key(pkey_t k)
{
	if (!set_asking()) return false;
	U.shift = false; U.dirty = true;
	if (def_step == 2 && now_ms() - def_ask < DEF_LOCK_MS) return true;   /* too soon to be meant */
	if (def_step == 1 && k == K_ENTER) { def_step = 2; def_ask = now_ms(); return true; }
	bool yes = def_step == 2 && k == K_MOD;
	def_ask = 0; def_step = 0;
	if (yes) defaults_now();
	else ctl_toast(false, "Nothing reset - the settings stay as they are");
	return true;
}

/* F1 Save writes the settings, the work offsets / tools and the position file as they are in
 * memory: safe on hold, refused while anything moves */
static const char *save_why(void)
{
	if (C.m == M_RUN) return "Saving is not possible while a program runs - Pause first";
	if (ctl_busy() && C.m != M_HOLD) return "Saving is not possible while the machine moves";
	return NULL;
}

/* text wrapped into lines of at most w pixels; returns the number of lines drawn */
static int wrap(fb_t *fb, const font_t *f, int x, int y, int w, int lh, uint16_t c, const char *s, int maxl)
{
	char line[200];
	int n = 0;
	while (*s && n < maxl) {
		size_t len = 0, best = 0;
		while (s[len]) {
			size_t e = len;
			while (s[e] && s[e] != ' ') e++;
			if (e >= sizeof line) break;
			memcpy(line, s, e); line[e] = 0;
			if (gfx_text_w(f, line) > w && best) break;
			best = e;
			if (!s[e]) break;
			len = e + 1;
		}
		if (!best) best = strlen(s) < sizeof line - 1 ? strlen(s) : sizeof line - 1;
		memcpy(line, s, best); line[best] = 0;
		if (fb) gfx_text(fb, f, x, y + n * lh, c, line);
		n++;
		s += best;
		while (*s == ' ') s++;
	}
	return n;
}

/* top right; at the bottom right instead when the focused row (fy) would be under it */
static void hint_box(fb_t *fb, int vx, int vw, int top, int low, int fy, const setting_desc_t *d)
{
	const char *h = d ? setting_hint(d->key) : "Pick a setting on the right: F5 shows what it does.";
	if (!h) return;
	int w = 380, x = vx + vw - w - 8, y = top + 24;
	int n = wrap(NULL, &font_14, 0, 0, w - 24, 18, 0, h, 8);
	int bh = 34 + n * 18 + 8;
	if (fy >= 0 && fy + 26 > y && fy < y + bh) y = low - bh - 4;
	gfx_fill(fb, x, y, w, bh, RGB(0x05, 0x14, 0x2b));
	gfx_rect(fb, x, y, w, bh, COL_CYAN);
	gfx_text_fit(fb, &font_12, x + 12, y + 8, w - 24, COL_CYAN, d ? d->label : "Hints");
	wrap(fb, &font_14, x + 12, y + 30, w - 24, 18, COL_TXT, h, 8);
}

static int ngroups(void) { int n = 0; while (SETTING_GROUPS[n]) n++; return n; }

/* settings of the current group, by index */
static int group_items(const setting_desc_t **out, int max)
{
	int n = 0;
	/* Homing & limits hides what its flags make inapplicable instead of greying it (user
	 * 2026-11-02: one shared switch, one level and no soft limits are there to keep the page
	 * simple, so the rows they replace must go) */
	bool hide = !strcmp(SETTING_GROUPS[U.grp], "Homing & limits");
	for (int i = 0; i < NSETTINGS && n < max; i++)
		if (!strcmp(SETTINGS[i].group, SETTING_GROUPS[U.grp]) && !(hide && inapplicable(&SETTINGS[i]))) out[n++] = &SETTINGS[i];
	return n;
}

/* the two boxes. They list what the reset touches, group by group as the settings table has
 * them, what it leaves alone (the work data file, the program, the macro files and keys), and
 * where the old settings go */
static void ask_box(fb_t *fb, int top, int h)
{
	bool two = def_step == 2;
	int bw = two ? 800 : 760, bh = two ? 300 : 356, bx = (CONTENT_W - bw) / 2, by = top + (h - bh) / 2;
	uint16_t edge = two ? COL_RED : COL_AMBER;
	gfx_fill(fb, bx, by, bw, bh, two ? RGB(0x4a, 0x10, 0x14) : RGB(0x3a, 0x2c, 0x10));
	for (int i = 0; i < (two ? 5 : 2); i++) gfx_rect(fb, bx + i, by + i, bw - 2 * i, bh - 2 * i, edge);
	const char *base = strrchr(C.cfg_path, '/');
	base = base ? base + 1 : C.cfg_path;
	char bk[160];
	int x = bx + 24, w = bw - 48, y = by + 16;
	if (!two) {
		gfx_text_c(fb, &font_28, bx + bw / 2, y, COL_AMBER, "Are you sure?");
		y += 46;
		gfx_text(fb, &font_16, x, y, COL_TXT, "This resets ALL settings to the factory defaults:");
		y += 28;
		static const char *const WHAT[] = {
			"·  Axes: steps per mm, speeds, accelerations, jerk, drive outputs and directions of X Y Z A",
			"·  Homing & limits: limit, home and E-stop inputs and their levels, soft limits and travel, homing",
			"·  Spindle & outputs, Tool change and tool setter, Probe (input, feeds), Macro positions",
			"·  G-code and path options, API switches and port, Pendant, Display and Jog preferences" };
		for (size_t i = 0; i < ARRAY_LEN(WHAT); i++, y += 22) gfx_text_fit(fb, &font_14, x, y, w, COL_TXT, WHAT[i]);
		y += 10;
		gfx_text_fit(fb, &font_14, x, y, w, COL_GREEN, "Not touched: work offsets G54-G59, the tool table, the loaded program, the macros and their keys.");
		y += 26;
		snprintf(bk, sizeof bk, "The settings as they are now are saved first, as  %.60s.before-defaults-<date>-<time>", base);
		gfx_text_fit(fb, &font_14, x, y, w, COL_DIM, bk);
		gfx_text_c(fb, &font_16, bx + bw / 2, by + bh - 40, COL_TXT, "ENTER = go on (it asks once more)   ·   any other key = no");
		return;
	}
	gfx_text_c(fb, &font_28, bx + bw / 2, y, COL_RED, "Are you really sure?");
	y += 50;
	gfx_text_c(fb, &font_20, bx + bw / 2, y, COL_TXT, "The machine will move WRONGLY until it is set up again.");
	y += 40;
	static const char *const WHY[] = {
		"Steps per mm, directions, drive outputs and the limit, home, probe and E-stop inputs go back to",
		"built-in values that are not this machine's: an axis can move the wrong distance or the wrong way,",
		"and a limit switch or the E-stop may not be seen. Set up every group again, then home, before any move." };
	for (size_t i = 0; i < ARRAY_LEN(WHY); i++, y += 22) gfx_text_c(fb, &font_14, bx + bw / 2, y, COL_TXT, WHY[i]);
	y += 12;
	snprintf(bk, sizeof bk, "Kept: work offsets, tools, program, macros. Old settings: %.50s.before-defaults-<date>-<time>", base);
	gfx_text_c(fb, &font_14, bx + bw / 2, y, COL_DIM, bk);
	gfx_text_c(fb, &font_16, bx + bw / 2, by + bh - 44, COL_TXT, "MODIFY = yes, reset EVERYTHING now   ·   any other key = no");
}


/* ---- restore ----
 * Shift + F5 lists the settings files there are to go back to: the dated backups next to the
 * settings file (written before a factory reset and before a restore) and an export on a USB
 * stick, newest first, each with how many settings differ from now. Enter on one asks once,
 * saves the settings as they are (same dated scheme), then loads it as at start-up: the
 * defaults first, then the file - a key the file does not have takes its default, a key this
 * version does not know is ignored. Idle only, as the factory reset. */

/* how many settings would change if `path` were loaded; -1: not readable. *axis: an axis one */
static int diff_count(const char *path, bool *axis)
{
	static settings_t keep;
	static double was[1024];
	int n = 0;
	if (NSETTINGS > (int)ARRAY_LEN(was)) return -1;
	memcpy(&keep, &SET, sizeof SET);
	for (int i = 0; i < NSETTINGS; i++) was[i] = setting_get(&SETTINGS[i]);
	settings_defaults(&SET);
	int r = settings_load(path);
	*axis = false;
	for (int i = 0; i < NSETTINGS; i++) {
		/* the file holds six digits (settings_save): closer than that is the same value */
		double d = fabs(setting_get(&SETTINGS[i]) - was[i]), tol = 1e-5 * fmax(1, fabs(was[i]));
		if (d > tol) { n++; if (!strncmp(SETTINGS[i].key, "axis.", 5)) *axis = true; }
	}
	memcpy(&SET, &keep, sizeof SET);
	return r ? -1 : n;
}

static void rst_add(const char *path, bool usb)
{
	struct stat st;
	bool axis;
	if (stat(path, &st)) return;
	int d = diff_count(path, &axis);
	if (d < 0) return;
	int at = rst.n;
	if (at >= RST_MAX) {                                 /* full: the oldest makes room for a newer one */
		at = 0;
		for (int i = 1; i < RST_MAX; i++) if (rst.e[i].t < rst.e[at].t) at = i;
		if (rst.e[at].t >= st.st_mtime) return;
	} else rst.n++;
	snprintf(rst.e[at].path, sizeof rst.e[at].path, "%s", path);
	rst.e[at].t = st.st_mtime; rst.e[at].diff = d; rst.e[at].axis = axis; rst.e[at].usb = usb;
}

static void rst_scan(void)
{
	rst.n = 0;
	char dir[320], p[400];
	snprintf(dir, sizeof dir, "%.300s", C.cfg_path);
	char *sl = strrchr(dir, '/');
	const char *base = sl ? sl + 1 : C.cfg_path;
	char pre[120];
	snprintf(pre, sizeof pre, "%.100s.before-", base);
	if (sl) *sl = 0; else snprintf(dir, sizeof dir, ".");
	DIR *d = opendir(dir);
	for (struct dirent *de; d && (de = readdir(d)); ) {
		if (strncmp(de->d_name, pre, strlen(pre))) continue;
		snprintf(p, sizeof p, "%.300s/%.90s", dir, de->d_name);
		rst_add(p, false);
	}
	if (d) closedir(d);
	/* the export of F4; a stick written by an earlier version has the old file name */
	static const char *const USB[] = { "/udisk-sda1/seaotter-settings.cfg", "/udisk-sda/seaotter-settings.cfg",
		"/udisk-sda1/pandora-settings.cfg", "/udisk-sda/pandora-settings.cfg" };
	for (size_t i = 0; i < ARRAY_LEN(USB); i++) rst_add(USB[i], true);
	for (int i = 1; i < rst.n; i++)                       /* newest first */
		for (int j = i; j > 0 && rst.e[j].t > rst.e[j - 1].t; j--) {
			__typeof__(rst.e[0]) t = rst.e[j]; rst.e[j] = rst.e[j - 1]; rst.e[j - 1] = t;
		}
}

static void rst_when(int i, char *b, size_t n)
{
	struct tm tm;
	localtime_r(&rst.e[i].t, &tm);
	snprintf(b, n, "%04d-%02d-%02d %02d:%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min);
}

static const char *rst_kind(int i)
{
	return rst.e[i].usb ? "export on the USB stick" : strstr(rst.e[i].path, ".before-defaults-") ? "saved before a factory reset"
		: strstr(rst.e[i].path, ".before-restore-") ? "saved before a restore" : "backup";
}

static void restore_yes(int i)
{
	if (defaults_why()) { ctl_toast(true, "%s", defaults_why()); return; }
	if (i < 0 || i >= rst.n) return;
	bool axis;
	int n = diff_count(rst.e[i].path, &axis);
	if (n < 0) { ctl_toast(true, "Could not read that file - the settings stay as they are"); return; }
	char bak[400];
	if (backup_now("restore", bak, sizeof bak)) { ctl_toast(true, "Could not write the backup file - the settings stay as they are"); return; }
	settings_defaults(&SET); settings_load(rst.e[i].path);
	ctl_apply_axis_config(); settings_save(C.cfg_path);
	U.view.iso = SET.view_iso == 1; U.view.saver = SET.view_iso == 2;
	const char *base = strrchr(bak, '/');
	ctl_toast(false, "%d settings restored%s. Before: %.70s", n, axis ? " - axis settings changed: HOME AGAIN" : "", base ? base + 1 : bak);
	C.msg_ms = 20000;
	rst.on = false;
}

static void rst_render(fb_t *fb, int vx, int top, int vw, int h)
{
	gfx_panel(fb, vx, top, vw, h, true);
	gfx_text(fb, &font_12, vx + 10, top + 6, COL_DIM, "RESTORE SETTINGS  ·  Y± PICK  ·  ENTER RESTORES IT (ASKS FIRST)  ·  CANCEL / F5 BACK");
	for (int i = 0; i < rst.n; i++) {
		int y = top + 34 + i * 30;
		char w[64], d[48];
		rst_when(i, w, sizeof w);
		if (i == rst.cur) { gfx_hgrad(fb, vx + 2, y - 5, vw - 4, 28, RGB(0x1f, 0x5a, 0x86), COL_PANE2); gfx_fill(fb, vx + 2, y - 5, 3, 28, COL_CYAN); }
		gfx_text(fb, &font_16, vx + 12, y, COL_TXT, w);
		gfx_text(fb, &font_14, vx + 190, y + 1, COL_DIM, rst_kind(i));
		if (rst.e[i].diff) snprintf(d, sizeof d, "%d setting%s differ%s", rst.e[i].diff, rst.e[i].diff == 1 ? "" : "s", rst.e[i].diff == 1 ? "s" : "");
		else snprintf(d, sizeof d, "same as now");
		gfx_text_r(fb, &font_14, vx + vw - 12, y + 1, rst.e[i].diff ? (rst.e[i].axis ? COL_AMBER : COL_TXT) : COL_DIM2, d);
	}
	gfx_text_fit(fb, &font_12, vx + 12, top + h - 44, vw - 24, COL_DIM, "Amber: axis settings differ (steps per mm, outputs, limits ...) - the machine must be homed again after that restore.");
	gfx_text_fit(fb, &font_12, vx + 12, top + h - 24, vw - 24, COL_DIM2, "The settings as they are now are saved first, next to the settings file. A setting the file does not have takes its default.");
}

static void set_body(fb_t *fb)
{
	int top = BODY_Y + ui_banner_h() + 8, bot = SCR_H - SK_H - 8, h = bot - top;
	int x = 8, w = 220;
	gfx_panel(fb, x, top, w, h, ui_pane() == 0);
	gfx_text(fb, &font_12, x + 10, top + 6, COL_DIM, "GROUP");
	const setting_desc_t *items[64];
	int nitems = group_items(items, 64);
	bool back = ui_pane() == 1 && (U.item < 0 || U.item >= nitems);   /* cursor on "back to the groups" */
	for (int i = 0; SETTING_GROUPS[i]; i++) {
		int y = top + 28 + i * 28;
		if (i == U.grp) { gfx_hgrad(fb, x + 2, y - 4, w - 4, 26, RGB(0x1f, 0x5a, 0x86), COL_PANE2); gfx_fill(fb, x + 2, y - 4, 3, 26, back ? COL_AMBER : COL_CYAN); }
		int tw = gfx_text(fb, &font_16, x + 12, y, COL_TXT, SETTING_GROUPS[i]);
		if (i == U.grp && back) {                       /* "Axes  <━━" in orange: Enter goes back here */
			int ax = x + 12 + tw + 10, ay = y + 9;
			for (int k = 0; k < 9; k++) gfx_fill(fb, ax + k, ay - k, 2, 2 * k + 1, COL_AMBER);   /* arrow head */
			gfx_fill(fb, ax + 8, ay - 3, 34, 7, COL_AMBER);                                       /* shaft */
			gfx_rect(fb, x + 2, y - 4, w - 4, 26, COL_AMBER);
		}
	}
	int vx = x + w + 8, vw = CONTENT_W - vx - 8;
	gfx_panel(fb, vx, top, vw, h, ui_pane() == 1);
	char hd[96];
	snprintf(hd, sizeof hd, inl.on ? "%s  ·  EDITING: Y± / X± / HOLD + WHEEL CHANGE  ·  ENTER OR QUICK PRESS ACCEPTS  ·  CANCEL DISCARDS"
		: "%s  ·  QUICK PRESS / MODIFY / ENTER STARTS EDITING  ·  CANCEL BACK", SETTING_GROUPS[U.grp]);
	gfx_text(fb, &font_12, vx + 10, top + 6, COL_DIM, hd);
	if (!strcmp(SETTING_GROUPS[U.grp], "I/O & diagnostics")) {
		gfx_text(fb, &font_16, vx + 12, top + 34, COL_TXT, "F6  I/O  opens the live overview of every input and output,");
		gfx_text(fb, &font_16, vx + 12, top + 58, COL_TXT, "the pendant, the panel keys and the FPGA counters.");
		if (back) gfx_text(fb, &font_16, vx + 12, bot - 50, COL_AMBER, "←  back to the groups  ·  Enter / quick press");
		return;
	}
	const setting_desc_t **it = items;
	bool note = !strcmp(SETTING_GROUPS[U.grp], "API");
	int foot = 30 + (note ? 38 : 0);                   /* the notes at the bottom keep their own room */
	int fy = -1;                                        /* y of the focused row (the hint box avoids it) */
	int n = nitems, rows = (h - 40 - foot) / 26 - 1;   /* one row kept for the "back" line */
	if (back && U.item < 0) {                           /* before the first: the back line on top */
		int y = top + 28;
		gfx_fill(fb, vx + 2, y - 4, vw - 4, 25, RGB(0x3a, 0x2c, 0x10));
		gfx_rect(fb, vx + 2, y - 4, vw - 4, 25, COL_AMBER);
		gfx_text(fb, &font_16, vx + 12, y - 1, COL_AMBER, "←  back to the groups  ·  Enter / quick press");
		top += 26;
	}
	int first = CLAMP(U.item - rows + 2, 0, n > rows ? n - rows : 0);
	for (int i = first; i < n && i < first + rows; i++) {
		int y = top + 28 + (i - first) * 26;
		bool f = ui_pane() == 1 && i == U.item;
		if (f) fy = y - 4;
		if (f) { gfx_hgrad(fb, vx + 2, y - 4, vw - 4, 25, RGB(0x1f, 0x5a, 0x86), COL_PANE2); gfx_fill(fb, vx + 2, y - 4, 3, 25, COL_CYAN); }
		char v[64];
		bool editing = f && inl.on && inl.d == it[i];
		if (editing) {                                  /* show the value being edited */
			double keep = setting_get(it[i]);
			setting_set(it[i], inl.v); setting_format(it[i], v, sizeof v); setting_set(it[i], keep);
			char w[80]; snprintf(w, sizeof w, "◀  %s  ▶", v); snprintf(v, sizeof v, "%.60s", w);
			gfx_fill(fb, vx + vw - 230, y - 4, 226, 25, RGB(0x3a, 0x2c, 0x10));
			gfx_rect(fb, vx + vw - 230, y - 4, 226, 25, COL_AMBER);
			gfx_text_r(fb, &font_16, vx + vw - 12, y - 1, COL_AMBER, v);
			gfx_text_fit(fb, &font_14, vx + 12, y, vw - 250, COL_TXT, it[i]->label);
			continue;
		}
		setting_format(it[i], v, sizeof v);
		const char *na = inapplicable(it[i]);
		bool master = !strcmp(it[i]->key, "api.on");      /* the switch everything else depends on */
		if (master) gfx_fill(fb, vx + 8, y + 22, vw - 16, 1, COL_CYAN);
		gfx_text_fit(fb, master ? &font_16 : &font_14, vx + 12, y - (master ? 1 : 0), vw - 230, na ? COL_DIM2 : master ? COL_CYAN : COL_TXT, it[i]->label);
		if (na) gfx_text_r(fb, &font_12, vx + vw - 110, y + 2, COL_DIM2, na);
		else if (it[i]->machine) gfx_text(fb, &font_12, vx + vw - 210, y + 2, COL_DIM2, "idle only");
		uint16_t vc = na ? COL_DIM2 : it[i]->type == ST_BOOL ? (setting_get(it[i]) ? COL_GREEN : COL_DIM) : COL_TXT;
		gfx_text_r(fb, &font_16, vx + vw - 12, y - 1, vc, v);
	}
	if (back && U.item >= n) {                          /* past the last: the back line below it */
		int y = top + 28 + (n - first < rows ? n - first : rows) * 26;
		gfx_fill(fb, vx + 2, y - 4, vw - 4, 25, RGB(0x3a, 0x2c, 0x10));
		gfx_rect(fb, vx + 2, y - 4, vw - 4, 25, COL_AMBER);
		gfx_text(fb, &font_16, vx + 12, y - 1, COL_AMBER, "←  back to the groups  ·  Enter / quick press");
	}
	if (show_hint) hint_box(fb, vx, vw, top, bot - foot, fy, ui_pane() == 1 && U.item >= 0 && U.item < nitems ? items[U.item] : NULL);
	if (note)
		wrap(fb, &font_12, vx + 12, bot - 60, vw - 24, 16, SET.api ? COL_DIM : COL_AMBER, SET.api
			? "Reading (status, offsets, tools, programs) and Pause / Stop are always allowed. These switches can only be changed here, never over the API."
			: "The API is OFF: nothing on the network can read or control this machine. Switch it on above, then pick what it may do.", 2);
	gfx_text_fit(fb, &font_12, vx + 12, bot - 24, vw - 24, COL_DIM2, "Changes apply at once and are saved. Shift + F4: factory defaults (asks twice). Shift + F5: restore a backup.");
}

void set_render(fb_t *fb)
{
	int top = BODY_Y + ui_banner_h() + 8, bot = SCR_H - SK_H - 8, h = bot - top;
	int vx = 8 + 220 + 8, vw = CONTENT_W - vx - 8;
	set_body(fb);
	if (rst.on) rst_render(fb, vx, top, vw, h);         /* the list of backups, over the values */
	if (set_asking()) ask_box(fb, top, h);              /* over everything, in every group */
}

void set_sk(sk_t sk[7])
{
	if (set_asking()) return;                           /* the question: no soft key does anything */
	if (rst.on) { sk[4] = (sk_t){ "Restore", "F5 = back", 0, 1 }; return; }
	sk[0] = (sk_t){ "Save", "", 0, save_why() ? SK_OFF : 0 };
	/* Edit: nothing to edit in the category list, on a value that is not used, or on a machine
	 * setting while the machine is not idle */
	uint8_t ed = 0;
	if (ui_pane() == 0) ed = SK_OFF;
	else {
		const setting_desc_t *it[64];
		int n = group_items(it, 64);
		if (U.item >= 0 && U.item < n && (inapplicable(it[U.item]) || (it[U.item]->machine && can(C_EDIT_SETTING, NULL, SRC_PANEL)))) ed = SK_OFF;
	}
	sk[2] = (sk_t){ "Edit", inl.on ? "accept" : "value", 0, inl.on ? 1 : ed };
	sk[3] = (sk_t){ "Export", "to USB" };
	if (U.shift) sk[3] = (sk_t){ "Factory", "reset ALL (asks)", 0, defaults_why() ? SK_OFF : 0 };
	sk[4] = (sk_t){ "Hint", show_hint ? "hide" : "show", 0, show_hint };
	if (U.shift) sk[4] = (sk_t){ "Restore", "a backup (asks)", 0, defaults_why() ? SK_OFF : 0 };
	sk[5] = (sk_t){ "I/O", "live overview" };
}

static void set_num(double v, int ctx)
{
	setting_set(&SETTINGS[ctx], v);
	settings_save(C.cfg_path);
	if (!strncmp(SETTINGS[ctx].key, "axis.", 5) && !ctl_busy() && motion_idle(&C.mo)) ctl_apply_axis_config();
}

static void changed(const setting_desc_t *d)
{
	settings_save(C.cfg_path);
	if (!strcmp(d->key, "display.view")) { U.view.iso = SET.view_iso == 1; U.view.saver = SET.view_iso == 2; }
	if (!strncmp(d->key, "axis.", 5) && !ctl_busy() && motion_idle(&C.mo)) ctl_apply_axis_config();
	if (!strcmp(d->key, "api.remote_start"))
		ctl_toast(false, SET.remote_start ? "Remote START on - %d s countdown, Reset cancels" : "Remote START off - only the panel starts programs", SET.start_delay);
	if (!strcmp(d->key, "api.on")) ctl_toast(!SET.api, SET.api ? "REST API on - port %d" : "REST API off - no network access to this machine", SET.api_port);
}

void set_key(pkey_t k, bool sh)
{
	if (k == K_F1) {
		if (save_why()) { ctl_toast(true, "%s", save_why()); return; }
		ctl_save(); ctl_toast(false, "Settings saved"); return;
	}
	if (k == K_F6) { inl.on = false; ui_goto(SCR_IO); return; }
	if (rst.on) {                                       /* the list of backups */
		if (k == K_YP) rst.cur = CLAMP(rst.cur - 1, 0, rst.n - 1);
		else if (k == K_YM) rst.cur = CLAMP(rst.cur + 1, 0, rst.n - 1);
		else if ((k == K_ENTER || k == K_SEL) && rst.cur < rst.n) {
			char t[120], l1[120], w[64];
			rst_when(rst.cur, w, sizeof w);
			snprintf(t, sizeof t, "Restore the settings of %s?", w);
			snprintf(l1, sizeof l1, "%d setting%s change%s%s", rst.e[rst.cur].diff, rst.e[rst.cur].diff == 1 ? "" : "s", rst.e[rst.cur].diff == 1 ? "s" : "",
				rst.e[rst.cur].axis ? " - axis settings too: home again afterwards" : "");
			ui_ask(t, l1, "The settings as they are now are saved first, in a dated file next to the settings file.", restore_yes, rst.cur);
		} else rst.on = false;
		return;
	}
	if (sh && k == K_F5) {                              /* Restore: the backups there are */
		if (defaults_why()) { ctl_toast(true, "%s", defaults_why()); return; }
		inl.on = false;
		rst_scan();
		if (!rst.n) { ctl_toast(true, "No settings backup found (none next to the settings file, none on a USB stick)"); return; }
		rst.on = true; rst.cur = 0;
		C.msg[0] = 0;                                   /* a message would lie over the list's last lines */
		return;
	}
	if (k == K_F5) { show_hint = !show_hint; return; }
	if (k == K_F2) return;                              /* nothing: it was Defaults, on the Pause key */
	if (sh && k == K_F4) {                              /* factory defaults: asks, see above */
		if (defaults_why()) { ctl_toast(true, "%s", defaults_why()); return; }
		inl.on = false;
		def_ask = now_ms(); def_step = 1;
		return;
	}
	if (k == K_F4) {
		int ok = settings_save("/udisk-sda1/seaotter-settings.cfg") == 0 || settings_save("/udisk-sda/seaotter-settings.cfg") == 0;
		ctl_toast(!ok, ok ? "Exported seaotter-settings.cfg to USB" : "No USB stick found");
		return;
	}
	if (inl.on) {                                       /* inline edit in progress */
		if (k == K_YP || k == K_XP) inline_step(1);
		else if (k == K_YM || k == K_XM) inline_step(-1);
		else if (k == K_ENTER || k == K_SEL || k == K_MOD || k == K_F3) {
			inl.on = false;
			if (inl.d->machine && can(C_EDIT_SETTING, NULL, SRC_PANEL)) { ctl_toast(true, "Machine started moving - edit discarded"); return; }
			const char *clash = setting_conflict(inl.d, inl.v);
			if (clash) { ctl_toast(true, "%s", clash); return; }
			setting_set(inl.d, inl.v); changed(inl.d);
			char v[64]; setting_format(inl.d, v, sizeof v);
			ctl_toast(false, "%s = %s", inl.d->label, v);
		} else if (k == K_CANCEL) { inl.on = false; ctl_toast(false, "Edit discarded"); }
		return;
	}
	if (ui_pane() == 0) {
		if (k == K_YP || k == K_YM) { U.grp = CLAMP(U.grp + (k == K_YM ? 1 : -1), 0, ngroups() - 1); U.item = 0; }
		if (k == K_XP || k == K_ENTER || k == K_SEL || k == K_MOD) U.pane[SCR_SETTINGS] = 1;   /* quick press opens */
		return;
	}
	if (k == K_CANCEL || k == K_XM) { U.pane[SCR_SETTINGS] = 0; return; }        /* back to the categories */
	const setting_desc_t *it[64];
	int n = group_items(it, 64);
	bool start = k == K_ENTER || k == K_MOD || k == K_F3 || k == K_SEL;     /* incl. a pendant quick press */
	if (k == K_YP || k == K_YM) {
		/* one step past either end lands on "back to the groups" (-1 before the first, n after
		 * the last) and stays there; only Enter / a quick press there leaves the group, so
		 * scrolling to the bottom never leaves the category by surprise */
		if (U.item < 0) U.item = k == K_YM ? 0 : -1;
		else if (U.item >= n) U.item = k == K_YP ? n - 1 : n;
		else U.item += k == K_YM ? 1 : -1;
		if (n == 0) U.item = k == K_YM ? 0 : -1;
		return;
	}
	if (U.item < 0 || U.item >= n) {                    /* on the back position */
		if (start) { U.pane[SCR_SETTINGS] = 0; U.item = 0; }
		return;
	}
	const setting_desc_t *d = it[U.item];
	const char *na = inapplicable(d);
	if (start && na) { ctl_toast(true, "%s: not used - %s", d->label, na); return; }
	if (d->machine) { const char *w = can(C_EDIT_SETTING, NULL, SRC_PANEL); if (w) { ctl_toast(true, "%s", w); return; } }
	if (!start) return;
	if (is_inline(d)) { inl.on = true; inl.d = d; inl.v = setting_get(d); }
	else {
		int dec = setting_decimals(d), intd = 1;
		for (double m = d->max; m >= 10 && intd < 5; m /= 10) intd++;
		ui_editor_open(d->label, setting_get(d), dec, d->unit, intd < 2 ? 2 : intd, d->max, d->min < 0, d->machine, set_num, (int)(d - SETTINGS));
	}
}
