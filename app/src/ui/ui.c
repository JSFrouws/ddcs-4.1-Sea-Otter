#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <strings.h>
#include "ui.h"
#include "../perf.h"
#include "../net/api_message.h"

ui_t U;
sk_t ui_sk_shown[7];
uint8_t ui_sk_alt;
void (*ui_yield)(void);
const char *const KEY_NAMES[K__N] = { "", "F1", "F2", "F3", "F4", "F5", "F6", "F7",
	"TAB", "SEL", "SHIFT", "MOD", "MODE", "CANCEL", "YP", "ENTER", "XM", "YM", "XP" };
/* a press moves the step and a held key goes on continuously at a slow ramp; 0 = continuous
 * from the press at the full jog speed. 0.5 mm is the default (owner 2026-11-08) */
const double JOG_STEPS[] = { 0.01, 0.1, 0.5, 1, 10, 0 };
const int NJOG_STEPS = 6;
const char *UI_SRC_DIRS[3] = { "/local", "/udisk-sda1", "/udisk-sda" };
const char *const UI_SRC_NAMES[3] = { "Local", "USB", "USB (2)" };

/* user 2026-10-22: Page R turns F1-F6 into the screens; Files sits above View (F4). Jog is not
 * in the menu - Mode goes there directly. F2 / F3 stay Pause / Reset while anything moves. */
const scr_t PAGE_KEYS[6] = { SCR_RUN, SCR_MACROS, SCR_TOOLS, SCR_FILES, SCR_WORK, SCR_SETTINGS };
const char *const SCR_SHORT[SCR__N] = { "Run", "Jog", "Files", "Work", "Tools", "Settings", "Macros", "I/O", "Moves" };
static const char *const PANES[SCR__N][3] = {
	{ "Toolpath", "Program", "Jog" }, { "Jog keys", "Jog setup" }, { "File list", "Preview" },
	{ "Offsets", "Probe" }, { "Tool table", NULL }, { "Groups", "Values" }, { "Macros", NULL }, { "I/O", NULL }, { "Steps", NULL } };

pkey_t key_by_name(const char *s)
{
	for (int i = 1; i < K__N; i++) if (!strcasecmp(s, KEY_NAMES[i])) return (pkey_t)i;
	return K_NONE;
}

int ui_npanes(scr_t s) { return PANES[s][2] ? 3 : PANES[s][1] ? 2 : 1; }
const char *ui_pane_name(scr_t s, int i) { return PANES[s][i % ui_npanes(s)]; }
int ui_pane(void) { return U.pane[U.screen] % ui_npanes(U.screen); }
bool ui_pane_open(scr_t s, int i) { return !(s == SCR_RUN && i == 2 && !run_jog_allowed()); }
int ui_pane_count(void)
{
	int n = ui_npanes(U.screen), c = 0;
	for (int i = 0; i < n; i++) c += ui_pane_open(U.screen, i);
	return c;
}
int ui_pane_pos(void)
{
	int p = ui_pane(), c = 0;
	for (int i = 0; i < p; i++) c += ui_pane_open(U.screen, i);
	return c;
}
int ui_pane_step(int d)
{
	int n = ui_npanes(U.screen), p = ui_pane();
	for (int i = 0; i < n; i++) {
		p = (p + (d < 0 ? n - 1 : 1)) % n;
		if (ui_pane_open(U.screen, p)) break;
	}
	return p;
}

void fmt_pos(char *b, size_t n, double v)
{
	double r = v; int d = SET.pos_dec;
	if (fabs(r) < 0.5 * pow(10, -d)) r = 0;
	snprintf(b, n, "%s%.*f", r < 0 ? "−" : "", d, fabs(r));
}

void fmt_tool(char *b, size_t n, double v) { snprintf(b, n, "%.*f", SET.tool_dec, v); }

void ui_init(void)
{
	memset(&U, 0, sizeof U);
	U.view.iso = SET.view_iso == 1; U.view.saver = SET.view_iso == 2; U.view.yaw = -30; U.view.pitch = 32; U.view.zoom = 1;
	U.step = 2; U.tool_row = 2; U.dirty = true;
	ui_scan_files();
}

static int has_ext(const char *n)
{
	const char *e = strrchr(n, '.');
	return e && (!strcasecmp(e, ".nc") || !strcasecmp(e, ".ngc") || !strcasecmp(e, ".tap") || !strcasecmp(e, ".gcode") || !strcasecmp(e, ".txt"));
}

void ui_files_path(char *out, size_t n, const char *name)
{
	snprintf(out, n, "%s%s%.200s%s%.159s", UI_SRC_DIRS[U.src], U.files_sub[0] ? "/" : "", U.files_sub, name && name[0] ? "/" : "", name ? name : "");
}

/* folders (any) and files (G-code extensions, or all with F5); hidden ones never */
static void add_file(const char *name, void *ctx)
{
	(void)ctx;
	if (U.nfiles >= MAXFILES || name[0] == '.') return;
	char p[420];
	ui_files_path(p, sizeof p, name);
	struct stat st;
	bool dir = stat(p, &st) == 0 && S_ISDIR(st.st_mode);
	if (!dir && !U.files_all && !has_ext(name)) return;
	U.fdir[U.nfiles] = dir;
	snprintf(U.files[U.nfiles++], sizeof U.files[0], "%.159s", name);
}

/* folders first, then files, each by name; ".." first inside a sub-folder (user 2026-11-07:
 * "show the folders on top and the .nc programs below, navigate into them and back") */
static bool before(int a, int b)
{
	if (U.fdir[a] != U.fdir[b]) return U.fdir[a];
	return strcasecmp(U.files[a], U.files[b]) < 0;
}

void ui_scan_files(void)
{
	U.nfiles = 0;
	if (U.files_sub[0]) { snprintf(U.files[0], sizeof U.files[0], ".."); U.fdir[0] = true; U.nfiles = 1; }
	int from = U.nfiles;
	char d[420];
	ui_files_path(d, sizeof d, NULL);
	if (dir_list(d, add_file, NULL) < 0 && U.files_sub[0]) { U.files_sub[0] = 0; ui_scan_files(); return; }   /* the folder went away (USB out) */
	for (int i = from + 1; i < U.nfiles; i++)
		for (int j = i; j > from && before(j, j - 1); j--) {
			char t[160]; memcpy(t, U.files[j], sizeof t); memcpy(U.files[j], U.files[j - 1], sizeof t); memcpy(U.files[j - 1], t, sizeof t);
			bool b = U.fdir[j]; U.fdir[j] = U.fdir[j - 1]; U.fdir[j - 1] = b;
		}
	if (U.files_idx >= U.nfiles) U.files_idx = 0;
}

void ui_goto(scr_t s)
{
	if (s == SCR_JOG && ctl_busy()) { ctl_toast(true, "Jog is locked while %s - Pause / Reset first", STATE_NAMES[C.m]); return; }
	/* the Run page opens on the toolpath, never on the jog pane where the arrows move the machine
	 * (owner 2026-11-08, after zoom presses jogged Z and Y) */
	if (s == SCR_RUN && U.screen != SCR_RUN && U.pane[SCR_RUN] % 3 == 2) { U.pane[SCR_RUN] = 0; U.rjmode = 0; }
	if (s != U.screen) U.last_screen = U.screen;
	U.screen = s;
	if (U.screen == SCR_FILES) ui_scan_files();
	if (U.screen == SCR_MACROS) { extern void macros_scan(void); macros_scan(); }
	if (U.screen == SCR_WORK) { extern void probes_scan(void); probes_scan(); }
}

/* A start (panel, API, resume from Hold, after a tool change) puts the Run page on the
 * toolpath pane, where the listing follows the running line (owner: the listing stayed on the
 * picked resume line while the machine ran on) - unless the operator is browsing: the Program
 * pane has the focus and its cursor is on another line than the one the run starts or goes on
 * from. Then the pane, the browsing and the line stay (owner 2026-12-09: Pause, then Start,
 * took him off the line he was reading); Cancel goes back to the running line.
 * Tab may go to the Program pane during the run: it follows there too until Enter makes it
 * browse (U.run_nav). On Hold the pane browses by itself, its cursor on the line the run
 * stopped on until a key moves it. */
static void run_follow(void)
{
	static mstate_t last;
	static int held = -1;                                 /* on Hold: the line the run stands on */
	static int sync = -1;                                 /* ... and the cursor while it still follows that line */
	mstate_t m = C.m;
	int n = C.prog.loaded ? C.prog.nlines : 0;
	if (m == M_HOLD && n > 0) {
		int cl = CLAMP(ctl_cur_line(), 0, n - 1);
		if (last == M_RUN) sync = U.run_nav ? -1 : cl;    /* paused while browsing: the cursor stays */
		else if (sync < 0 || U.prog_line != sync) sync = -1;   /* the operator moved it */
		else sync = cl;                                   /* braking on into the next lines */
		if (sync >= 0) U.prog_line = sync;
		held = cl;
	}
	if (m == M_RUN && last != M_RUN) {
		/* only a Start that continues from Hold may stay browsing (the cursor on another line
		 * than the one it stands on); a fresh Start always shows the toolpath (owner 2026-12-10) */
		int from = last == M_HOLD ? held : -1;
		bool browsing = U.pane[SCR_RUN] % 3 == 1 && !C.macro_on && n > 0 && from >= 0 && U.prog_line != from;
		if (browsing) U.run_nav = true;
		else { U.pane[SCR_RUN] = 0; U.rjmode = 0; U.run_nav = false; }
		U.dirty = true;
	}
	if (m != M_RUN && m != M_HOLD) U.run_nav = false;     /* a pause while browsing keeps pane, mode and line */
	if (m != M_HOLD) { held = -1; sync = -1; }
	last = m;
}

static struct { uint64_t t; scr_t scr; char title[80], l1[120], l2[120]; void (*yes)(int); int ctx; } ASK;

void ui_ask(const char *title, const char *line1, const char *line2, void (*yes)(int ctx), int ctx)
{
	snprintf(ASK.title, sizeof ASK.title, "%s", title);
	snprintf(ASK.l1, sizeof ASK.l1, "%s", line1 ? line1 : "");
	snprintf(ASK.l2, sizeof ASK.l2, "%s", line2 ? line2 : "");
	ASK.yes = yes; ASK.ctx = ctx; ASK.scr = U.screen; ASK.t = now_ms();
	U.dirty = true;
}

bool ui_asking(void)
{
	if (ASK.t && (U.screen != ASK.scr || now_ms() - ASK.t > 30000 || ctl_busy() || U.ed.on)) ASK.t = 0;
	return ASK.t != 0;
}

static bool ask_key(pkey_t k)
{
	if (!ui_asking()) return false;
	ASK.t = 0; U.shift = false;
	if (k == K_ENTER) ASK.yes(ASK.ctx);
	else ctl_toast(false, "Nothing changed");
	return true;
}

static void ask_render(fb_t *fb)
{
	if (!ui_asking()) return;
	int bw = 700, bh = 170, bx = (CONTENT_W - bw) / 2, by = BODY_Y + (BODY_H - bh) / 2;
	gfx_fill(fb, bx, by, bw, bh, RGB(0x3a, 0x2c, 0x10));
	gfx_rect(fb, bx, by, bw, bh, COL_AMBER); gfx_rect(fb, bx + 1, by + 1, bw - 2, bh - 2, COL_AMBER);
	gfx_text_c(fb, &font_20, bx + bw / 2, by + 16, COL_AMBER, ASK.title);
	gfx_text_c(fb, &font_16, bx + bw / 2, by + 58, COL_TXT, ASK.l1);
	gfx_text_c(fb, &font_14, bx + bw / 2, by + 86, COL_DIM, ASK.l2);
	gfx_text_c(fb, &font_16, bx + bw / 2, by + bh - 40, COL_TXT, "ENTER = yes   ·   any other key = no");
}

sk_t ui_spindle_sk(void)
{
	return (sk_t){ "Spindle", C.spindle ? "on" : "off", 0, can(C_SPINDLE, NULL, SRC_PANEL) ? SK_OFF : 0 };
}

sk_t ui_coolant_sk(void)
{
	return (sk_t){ "Coolant", C.coolant & 1 ? "on" : "off", 0, !SET.out_flood || can(C_COOLANT, NULL, SRC_PANEL) ? SK_OFF : 0 };
}

/* Greyed out where can() refuses the press (owner 2026-12-09: "buttons that are disabled").
 * Not for the moment a jog is still moving ("Wait for the jog to finish"): the keys would
 * flicker with every jog step */
uint8_t ui_sk_can(cmd_t c, const arg_t *a)
{
	return can(c, a, SRC_PANEL) && (motion_idle(&C.mo) || ctl_busy()) ? SK_OFF : 0;
}

/* a macro key: what the state says. Not the macro file itself (can() reads the macro folders
 * for that, too slow for every frame): "home first" still comes at the press */
uint8_t ui_sk_macro(void)
{
	static const arg_t any = { .text = "" };
	return ui_sk_can(C_MACRO, &any);
}

const char *ui_wcs_why(void) { return ctl_busy() || C.m == M_TOOL ? "Change the WCS when idle" : NULL; }

/* the menus whose every entry would be refused do not open: the key says why instead */
void ui_home_menu(void)
{
	const char *w = can(C_HOME, NULL, SRC_PANEL);
	if (w) { ctl_toast(true, "%s", w); return; }
	U.homesel = true; U.homesel_t = now_ms();
}

void ui_wcs_menu(void)
{
	const char *w = ui_wcs_why();
	if (w) { ctl_toast(true, "%s", w); return; }
	U.wcssel = true; U.wcssel_t = now_ms();
}

/* MODE swaps Run and Jog; while a program runs it always returns to it, from any screen
 * (user 2026-11-02) */
static void toggle_mode(void)
{
	bool running = C.m == M_RUN || C.m == M_HOLD || C.m == M_TOOL;
	if (running && U.screen != SCR_RUN) { ui_goto(SCR_RUN); return; }
	ui_goto(U.screen == SCR_JOG ? SCR_RUN : SCR_JOG);
}

static void soft_keys(sk_t sk[7]);

static void key_do(pkey_t k)
{
	U.dirty = true;
	bool sh = U.shift;
	bool moving = ctl_busy() || !motion_idle(&C.mo);
	/* the HMI message box is up: Shift+F7 acknowledges it on every screen (even over the digit
	 * editor) and does nothing else - not "last screen", which would yank the page away */
	if (k == K_F7 && sh && hmsg_pending()) { U.shift = false; hmsg_ack(); ctl_toast(false, "Message acknowledged: %s", HMSG.button); return; }
	if (U.ed.on && (k == K_F2 || k == K_F3) && moving) U.ed.on = false;   /* Pause / Reset always work: the edit is dropped */
	if (U.ed.on) {
		if (k == K_SHIFT) U.shift = !U.shift;
		else { U.shift = false; ui_editor_key(k, sh); }
		return;
	}
	if (set_ask_key(k)) return;                         /* "reset ALL settings?": Enter or not */
	if (ask_key(k)) return;                             /* a question is up: Enter = yes, else no */
	if (!U.pagesel && !U.wcssel && !U.homesel && custom_owns(k)) { U.shift = false; custom_key(k, false); return; }
	if (k == K_SHIFT) { U.shift = !U.shift; C.touch_axis = -1; return; }
	U.shift = false;
	/* safety: any key that is not a jog key ends every continuous jog; a second jog key adds
	 * its axis (user 2026-11-02: X held, then Y = both move) */
	bool jogpane = (U.screen == SCR_JOG && ui_pane() == 0) || (run_jog_pane() && (U.rjmode == 0 || U.rjmode == 3));   /* the arrows jog there */
	if (motion_jogging(&C.mo) && !(jogpane && !sh && jog_is_jog_key(k))) motion_jog_cont(&C.mo, -1, 0);
	if (!(sh && U.screen == SCR_JOG) && !(run_jog_pane() && U.rjmode == 1 && jog_is_jog_key(k))) C.touch_axis = -1;   /* zero axis: the same key twice */
	/* A soft key that shows nothing does nothing (owner 2026-12-10: F1 on Settings was drawn
	 * blank while a program ran and still saved). The keys are worked out exactly as drawn */
	if (k >= K_F1 && k <= K_F7) {
		sk_t sk[7];
		memset(sk, 0, sizeof sk);
		U.shift = sh; soft_keys(sk); U.shift = false;
		if (!sk[k - K_F1].label) return;
	}
	if (k != K_F3) C.rewind_ask = 0;                   /* "back to line 1?" waits for Reset only */
	bool ps = U.pagesel, ws = U.wcssel, hs = U.homesel;
	U.pagesel = false; U.wcssel = false; U.homesel = false;   /* the menus close on any key */
	if (C.m == M_TOOL && C.tc_confirm) {               /* "back to the program?" is showing */
		if (k == K_ENTER || k == K_F1) { act(C_START, NULL, SRC_PANEL); return; }
		C.tc_confirm = false;
		if (k == K_CANCEL) { ctl_toast(false, "Staying at the tool change"); return; }
	}
	bool busy = ctl_busy() || (!motion_idle(&C.mo) && (C.m == M_IDLE || C.m == M_TOOL));   /* a jog in progress counts */
	if (k == K_F3 && C.m == M_OFF) act(C_DRIVES_ON, NULL, SRC_PANEL);          /* any screen */
	else if (k == K_F3 && C.m == M_ESTOP) ctl_toast(true, "Release the E-stop first (%s)", C.stop_cause[0] ? C.stop_cause : "E-stop input active");
	/* F2: Pause; once on hold it is Stop - the run ends, the resume point stays (owner 2026-12-09) */
	else if (k == K_F2 && busy) act(C.m == M_HOLD ? C_STOP : C_PAUSE, NULL, SRC_PANEL);
	else if (k == K_F3 && C.countdown) { C.countdown = 0; ctl_toast(false, "Remote start cancelled"); }
	/* F3 Reset does not stop a running program: Pause, then Stop, or the E-stop. On a paused
	 * program it asks "back to line 1?" straight away (owner 2026-12-09) */
	else if (k == K_F3 && run_reset_locked()) ctl_toast(true, "Pause first (F2)");
	else if (k == K_F3 && run_reset_rewinds()) run_rewind_press();
	else if (k == K_F3 && (busy || C.m == M_LIMIT || C.macro_on || C.m == M_TOOL)) act(C_STOP, NULL, SRC_PANEL);
	/* on hold: Start resumes, on any screen but Settings, where F1 is always Save */
	else if (k == K_F1 && C.m == M_HOLD && !(U.screen == SCR_SETTINGS && !ps)) act(C_START, NULL, SRC_PANEL);
	else if (ps && k >= K_F1 && k <= K_F6) ui_goto(PAGE_KEYS[k - K_F1]);
	else if (ws && k >= K_F1 && k <= K_F6) {           /* the WCS menu: F1-F6 = G54-G59 */
		if (ui_wcs_why()) ctl_toast(true, "%s", ui_wcs_why());
		else if (!ctl_wcs_selectable(k - K_F1)) ctl_toast(true, "G%d is not in the job or the G-code", 54 + k - K_F1);   /* user 2026-11-02 */
		else { WD.active = k - K_F1; workdata_save(C.wd_path); ctl_toast(false, "Active work offset: G%d%s", 54 + WD.active, ctl_wcs_fixed(WD.active) ? " (in the G-code)" : ctl_wcs_in_job(WD.active) ? " (in the job)" : ""); }
	}
	else if (ws && (k == K_F7 || k == K_CANCEL)) return;
	else if (hs && k >= K_F1 && k <= K_F5) {           /* the Home menu: F1 all, F2-F5 one axis */
		arg_t h = { .kind = k == K_F1 ? 0 : 1, .axis = k - K_F2 };
		act(C_HOME, k == K_F1 ? NULL : &h, SRC_PANEL);
	}
	else if (hs) return;                               /* F6 "-", F7 / Cancel: back */
	else if (ps && (k == K_F7 || k == K_CANCEL)) return;
	else if (ps && k == K_MODE) ui_goto(SCR_CUSTOM);    /* Page R, then Mode: Custom moves (user 2026-11-07) */
	else if (k == K_F7 && sh) ui_goto(U.last_screen);
	else if (k == K_F7) { U.pagesel = true; U.pagesel_t = now_ms(); }
	else if (k == K_MODE) toggle_mode();
	else if (k == K_TAB) {
		int p = ui_pane_step(sh ? -1 : 1);                 /* Run's jog pane only while no program runs (user 2026-11-08) */
		if (U.screen == SCR_RUN) U.run_nav = false;        /* tabbing in while it runs: the listing follows */
		U.pane[U.screen] = p; U.rjmode = 0;
	}
	else switch (U.screen) {
	case SCR_RUN: run_key(k, sh); break;
	case SCR_JOG: jog_key(k, sh); break;
	case SCR_FILES: files_key(k, sh); break;
	case SCR_WORK: work_key(k, sh); break;
	case SCR_TOOLS: tools_key(k, sh); break;
	case SCR_SETTINGS: set_key(k, sh); break;
	case SCR_MACROS: macros_key(k, sh); break;
	case SCR_IO: io_key(k, sh); break;
	case SCR_CUSTOM: custom_key(k, sh); break;
	default: break;
	}
}

/* a start is seen before the key (a Tab after it counts from the toolpath) and after it */
void ui_key(pkey_t k) { run_follow(); key_do(k); run_follow(); }

void ui_key_release(pkey_t k) { jog_key_release(k); U.dirty = true; }

/* the seven soft keys as they are right now: the screen's own, then the menus and the keys
 * that are the same on every screen while something moves. No drawing, nothing changed. */
static void soft_keys(sk_t sk[7])
{
	if (ui_asking()) { sk[6] = (sk_t){ "Page R", "screens" }; return; }   /* a question: no soft key does anything, F7 is "no" */
	switch (U.screen) {
	case SCR_RUN: run_sk(sk); break;
	case SCR_JOG: jog_sk(sk); break;
	case SCR_FILES: files_sk(sk); break;
	case SCR_WORK: work_sk(sk); break;
	case SCR_TOOLS: tools_sk(sk); break;
	case SCR_SETTINGS: set_sk(sk); break;
	case SCR_MACROS: macros_sk(sk); break;
	case SCR_IO: io_sk(sk); break;
	case SCR_CUSTOM: custom_sk(sk); break;
	default: break;
	}
	if (U.wcssel) {                         /* the WCS menu: G54-G59 - only those in the job or the G-code open (user 2026-11-02) */
		for (int i = 0; i < NWCS; i++) {
			static const char *const nm[NWCS] = { "G54", "G55", "G56", "G57", "G58", "G59" };
			static const char *const act[NWCS] = { "> G54 <", "> G55 <", "> G56 <", "> G57 <", "> G58 <", "> G59 <" };
			bool job = ctl_wcs_in_job(i), sel = ctl_wcs_selectable(i);
			const char *sub = ctl_wcs_fixed(i) ? "in G-code" : job ? "in job" : sel ? "" : "not in job";
			sk[i] = (sk_t){ i == WD.active ? act[i] : sel ? nm[i] : "", sub, job ? COL_AMBER : 0 };   /* user 2026-10-26: > active < */
			if (ui_wcs_why() || (!sel && i != WD.active)) sk[i].on = SK_OFF;   /* the pick is refused */
		}
		sk[6] = (sk_t){ "Close", "" };
	}
	sk[6] = (sk_t){ "Page R", U.shift ? "last screen" : "screens" };
	if (U.homesel) {                        /* the Home menu (user 2026-11-02): All, X, Y, Z, A, -, return */
		sk[0] = (sk_t){ "All", HOME_ORDERS[SET.home_order], 0, ui_sk_can(C_HOME, NULL) };
		for (int a = 0; a < NAXES; a++) {
			static const char *const nm[NAXES] = { "X", "Y", "Z", "A" };
			bool ok = SET.ax[a].enabled && axis_home_port(a);
			arg_t h = { .kind = 1, .axis = a };
			sk[1 + a] = (sk_t){ nm[a], ok ? "this axis" : "no switch", ok ? 0 : COL_DIM2, ok ? ui_sk_can(C_HOME, &h) : SK_OFF };
		}
		sk[5] = (sk_t){ "-", "", 0, SK_OFF };
		sk[6] = (sk_t){ "Return", "no homing" };
	}
	if (hmsg_pending()) sk[6] = (sk_t){ U.shift ? "Message" : "Page R", U.shift ? "acknowledge" : "Shift = msg OK", COL_AMBER };
	if (U.pagesel) {                        /* the screen menu: F1-F6 = the screens */
		for (int i = 0; i < 6; i++) sk[i] = (sk_t){ SCR_SHORT[PAGE_KEYS[i]], PAGE_KEYS[i] == U.screen ? "screen · here" : "screen" };
		sk[6] = (sk_t){ "Page R", "close · Mode: moves", 0, 1 };
	}
	/* F3 reads what its press does in this state (owner 2026-12-10: "if it is not a reset, use
	 * the word Stop"): Stop where it sends C_STOP - the run or move ends, the resume point
	 * stays; Reset only where it goes back to line 1. The same on every screen; see key_do */
	bool menus = U.pagesel || U.wcssel || U.homesel;
	if (C.m == M_TOOL) sk[2] = (sk_t){ "Stop", "ends the program" };
	if (C.m == M_LIMIT && !menus) sk[2] = (sk_t){ "Stop", "all off" };
	if (C.macro_on && C.m == M_IDLE && !menus) sk[2] = (sk_t){ "Stop", "cancel macro" };
	if (C.countdown && !menus) sk[2] = (sk_t){ "Stop", "cancel start" };
	bool save = U.screen == SCR_SETTINGS && !U.pagesel;   /* F1 there is Save in every state */
	if (ctl_busy()) {                       /* while anything moves, F2/F3 are Pause/Reset everywhere */
		if (C.m == M_HOLD) sk[1] = (sk_t){ "Stop", C.hold_move ? "end the move" : "end the run" };
		else sk[1] = (sk_t){ "Pause", C.m == M_RUN || C.m == M_MOVE ? "feed hold" : C.m == M_HOMING ? "ends homing" : "ends probing" };
		if (run_reset_locked()) sk[2] = (sk_t){ "Stop", "pause first", 0, SK_OFF };
		else if (run_reset_rewinds()) sk[2] = (sk_t){ "Reset", run_rewind_asking() ? "again = line 1" : "to line 1 (asks)" };
		else sk[2] = (sk_t){ "Stop", C.macro_on ? "ends the macro" : C.m == M_HOMING ? "ends homing" : C.m == M_PROBING ? "ends probing" : "ends the move" };
		if (U.screen != SCR_RUN && !U.pagesel && !save) sk[0] = (sk_t){ NULL, NULL };
		if (save) { /* stays Save */ }
		else if (C.m == M_HOLD) sk[0] = (sk_t){ "Start", "resume", 0, ui_sk_can(C_START, NULL) };
		/* Start and Pause show which one can be pressed (owner 2026-12-09): while it moves Start
		 * is greyed out; the Run page greys Pause out while nothing does (run_sk) */
		else if (U.screen == SCR_RUN && !U.pagesel && !U.wcssel && !U.homesel) sk[0].on = SK_OFF;
	}
	if (C.m == M_OFF) sk[2] = (sk_t){ "Drives", "switch ON" };
	if (C.m == M_ESTOP) sk[2] = (sk_t){ "E-stop", "release it", 0, SK_OFF };   /* the press only says so */
}

void ui_render(fb_t *fb)
{
	sk_t sk[7];
	memset(sk, 0, sizeof sk);
	gfx_noclip(fb);
	STALL_WATCH("render:bg", { gfx_vgrad(fb, 0, 0, SCR_W, 140, COL_BG0, COL_BG1);
	gfx_fill(fb, 0, 140, SCR_W, SCR_H - 140, COL_BG1); });
	if (ui_yield) STALL_WATCH("render:yield", ui_yield());   /* the long draws outside the toolpath yield too (2026-10-31) */
	if (C.m == M_RUN && U.screen == SCR_JOG) U.screen = SCR_RUN;   /* started remotely while on Jog */
	run_follow();
	set_asking();                                         /* the question goes when the screen does */
	if (U.screen == SCR_RUN && U.pane[SCR_RUN] % 3 == 2 && !run_jog_allowed()) { U.pane[SCR_RUN] = 0; U.rjmode = 0; }   /* a program started: back to the toolpath */
	static uint32_t load_seen;                            /* a program loaded (panel, API, Files): */
	if (C.load_seq != load_seen) {                       /* the Run page back on the toolpath (owner 2026-11-08) */
		load_seen = C.load_seq;
		if (U.pane[SCR_RUN] % 3 == 2) { U.pane[SCR_RUN] = 0; U.rjmode = 0; }
	}
	run_probe_poll();
	/* CPU saver ends on an E-stop or a limit: the operator needs to see where the tool is
	 * (user requirement). It stays on ISO until changed again with F4. */
	static mstate_t last_m;
	if (C.m != last_m && (C.m == M_ESTOP || C.m == M_LIMIT) && U.view.saver) {
		U.view.saver = false; U.view.iso = true;
		ctl_toast(false, "G-code view off - showing the isometric view");
	}
	last_m = C.m;
	gfx_clip(fb, 0, BODY_Y + ui_banner_h(), CONTENT_W, SCR_H - SK_H);
	switch (U.screen) {
	case SCR_RUN: STALL_WATCH("render:run", run_render(fb)); break;
	case SCR_JOG: jog_render(fb); break;
	case SCR_FILES: files_render(fb); break;
	case SCR_WORK: work_render(fb); break;
	case SCR_TOOLS: tools_render(fb); break;
	case SCR_SETTINGS: set_render(fb); break;
	case SCR_MACROS: macros_render(fb); break;
	case SCR_IO: io_render(fb); break;
	case SCR_CUSTOM: custom_render(fb); break;
	default: break;
	}
	gfx_noclip(fb);
	if (ui_yield) ui_yield();
	if (U.pagesel && now_ms() - U.pagesel_t > 8000) U.pagesel = false;
	if (U.wcssel && (now_ms() - U.wcssel_t > 8000 || U.screen != SCR_RUN)) U.wcssel = false;
	if (U.homesel && (now_ms() - U.homesel_t > 8000 || ctl_busy())) U.homesel = false;
	/* Shift colours a key only when it changes it (owner 2026-12-09): the keys are worked out
	 * without Shift first, and whatever reads differently with it is marked */
	uint8_t alt = 0;
	if (U.shift) {
		sk_t base[7];
		char bl[7][64], bs[7][64];
		memset(base, 0, sizeof base);
		U.shift = false; soft_keys(base); U.shift = true;
		for (int i = 0; i < 7; i++) {                       /* copied: the labels live in static buffers */
			snprintf(bl[i], sizeof bl[i], "%s", base[i].label ? base[i].label : "");
			snprintf(bs[i], sizeof bs[i], "%s", base[i].sub ? base[i].sub : "");
		}
		soft_keys(sk);
		for (int i = 0; i < 7; i++)
			if (sk[i].label && (strcmp(sk[i].label, bl[i]) || strcmp(sk[i].sub ? sk[i].sub : "", bs[i]))) alt |= (uint8_t)(1u << i);
	} else soft_keys(sk);
	ui_sk_alt = alt;
	memcpy(ui_sk_shown, sk, sizeof ui_sk_shown);
	ask_render(fb);
	ui_frame(fb, sk);
	ui_editor_render(fb);
	run_goto_list(fb);
	/* a toolpath picture still being built: the next frame draws its next slice */
	U.dirty = ui_view_pending;
	ui_view_pending = false;
}

uint8_t ui_leds(void)
{
	bool blink = (now_ms() / 350) & 1;
	uint8_t l = 0;
	if (C.m == M_RUN && (C.run_mode == ARM_RUN || blink)) l |= LED_START;
	if (C.m == M_HOLD) l |= LED_PAUSE;
	if (C.m == M_ESTOP || (C.m == M_LIMIT && blink)) l |= LED_RESET;
	if (C.spindle) l |= LED_SPINDLE;
	if (U.shift) l |= LED_SHIFT;
	if (C.agent.on) l |= LED_ETH;
	return l;
}
