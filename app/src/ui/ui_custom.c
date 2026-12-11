/* Custom moves (Page R, then Mode): a few steps entered on the panel instead of a G-code
 * program - core/cmoves.h. Left: the top view of the path (work coordinates, the mill as a
 * dot) and under it the side view (Z along the path: the passes down). Middle: the steps,
 * the first three always there. Right: the six keys beside the screen, each adding a step
 * after the selected one; a small dialog sets it up (arrow keys = its direction). F1 arms it
 * on the Run page like a macro: Start runs it, and the loaded program is back afterwards. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "ui.h"
#include "../core/cmoves.h"

extern const char *UI_SRC_DIRS[3];

#define DX4(d) ((d) == CM_XP ? 1 : (d) == CM_XM ? -1 : 0)
#define DY4(d) ((d) == CM_YP ? 1 : (d) == CM_YM ? -1 : 0)

static cm_prog_t P;
static bool loaded;
static int sel;                                   /* the selected step (index) */
static struct {
	bool on, is_new;
	int at;                                       /* new: inserted here; else the step edited */
	cm_step_t s;
	int row;
	int capture;                                  /* waiting for arrow presses: 1 the first, 2 the arc's turn */
	double from;                                  /* repeat: the first step, as its number (1-based) */
} D;
static bool clear_ask;

/* the path for the views, rebuilt after every change */
#define NPTS 6000
static struct { float x, y, z; uint8_t step; bool rapid; } pts[NPTS];
static int npts; static bool path_ok, stale = true;
static char perr[160];
static int line_of[CM_MAX];

static void moves_path(char *p, size_t n) { snprintf(p, n, "%s.moves", C.wd_path ? C.wd_path : "work"); }

static void ensure(void)
{
	if (loaded) return;
	loaded = true;
	char p[300];
	moves_path(p, sizeof p);
	if (cm_load(&P, p)) {
		cm_init(&P);
		P.s[1].tool = WD.loaded_tool > 0 ? WD.loaded_tool : 1;
	}
	sel = P.n - 1;
}

static void changed(void)
{
	char p[300];
	moves_path(p, sizeof p);
	cm_save(&P, p);
	stale = true;
}

static char gbuf[200000];

static void rebuild(void)
{
	if (!stale) return;
	stale = false; npts = 0; path_ok = false;
	int n = cm_gcode(&P, gbuf, sizeof gbuf, line_of, perr, sizeof perr);
	if (n < 0) return;
	static gc_t g;
	const double *o = WD.wcs[WD.active].off;
	gc_begin(&g, gbuf, (size_t)n, C.mo.pos);
	gc_op_t op;
	int r;
	while ((r = gc_next(&g, &op)) == 1 && npts < NPTS) {
		if (op.kind != OP_LINE) continue;
		int st = 0;
		for (int i = 0; i < P.n; i++) if (line_of[i] >= 0 && line_of[i] <= op.line) st = i;
		pts[npts].x = (float)(op.end[AX_X] - o[AX_X]); pts[npts].y = (float)(op.end[AX_Y] - o[AX_Y]); pts[npts].z = (float)(op.end[AX_Z] - o[AX_Z]);
		pts[npts].step = (uint8_t)st; pts[npts].rapid = op.rapid; npts++;
	}
	if (r < 0) {
		int st = 0;
		for (int i = 0; i < P.n; i++) if (line_of[i] >= 0 && line_of[i] <= g.err_line) st = i;
		snprintf(perr, sizeof perr, "Step %d: %s", st + 1, g.err);
		return;
	}
	path_ok = true; perr[0] = 0;
}

/* ---- the dialog: rows per kind ---- */
enum { R_DIR, R_NUM, R_INT, R_BOOL, R_ENUM, R_POS };
typedef struct { const char *label, *unit; int type; double *v; bool *b; uint8_t *e; const char *const *opts; int nopts; int dec; bool neg; double max; int *iv; } row_t;

static const char *const MODES[] = { "angle + length", "end, relative", "end, absolute (work)" };
static const char *const AT[] = { "here", "at X Y (work)" };

static int rows(row_t *r)
{
	cm_step_t *s = &D.s;
	int n = 0;
#define NUM(l, u, p, d, ng, mx) r[n++] = (row_t){ l, u, R_NUM, p, 0, 0, 0, 0, d, ng, mx, 0 }
#define INT(l, p, mx) r[n++] = (row_t){ l, "", R_INT, 0, 0, 0, 0, 0, 0, false, mx, p }
	switch (s->kind) {
	case CM_START:
		r[n++] = (row_t){ "X Y = the current position", "", R_POS };
		NUM("X", "mm", &s->x, 3, true, 99999); NUM("Y", "mm", &s->y, 3, true, 99999);
		NUM("Safe Z (above the stock, Z0 = its top)", "mm", &s->z, 3, false, 9999);
		NUM("Feed", "mm/min", &s->feed, 0, false, 20000); NUM("Spindle (0 = off)", "rpm", &s->rpm, 0, false, 60000);
		break;
	case CM_TOOL:
		INT("Tool (its Ø from Tools for comp)", &s->tool, NTOOLS);
		break;
	case CM_DEPTH:
		NUM("First cut Z (Z0 = stock top)", "mm", &s->z, 3, true, 9999);
		NUM("Ramp angle going down (90 = straight)", "°", &s->ramp, 1, false, 90);
		break;
	case CM_LINE:
		r[n++] = (row_t){ "Direction", "", R_DIR };
		NUM("Length", "mm", &s->len, 3, false, 9999);
		r[n++] = (row_t){ "Rapid (up to safe Z, across)", "", R_BOOL, 0, &s->rapid };
		break;
	case CM_ANGLE:
		r[n++] = (row_t){ "Given as", "", R_ENUM, 0, 0, &s->mode, MODES, 3 };
		if (s->mode == CM_BY_ANGLE) { NUM("Angle from X+ (CCW)", "°", &s->ang, 2, true, 360); NUM("Length", "mm", &s->len, 3, false, 9999); }
		else { NUM(s->mode == CM_TO_ABS ? "End X" : "X +/-", "mm", &s->x, 3, true, 99999); NUM(s->mode == CM_TO_ABS ? "End Y" : "Y +/-", "mm", &s->y, 3, true, 99999); }
		r[n++] = (row_t){ "Rapid (up to safe Z, across)", "", R_BOOL, 0, &s->rapid };
		break;
	case CM_ARC:
		r[n++] = (row_t){ "Direction, then turn", "", R_DIR };
		NUM("Radius", "mm", &s->r, 3, false, 9999); NUM("Arc angle", "°", &s->sweep, 1, false, 360);
		break;
	case CM_DRILL:
		r[n++] = (row_t){ "Hole", "", R_ENUM, 0, 0, &s->mode, AT, 2 };
		if (s->mode) { NUM("X", "mm", &s->x, 3, true, 99999); NUM("Y", "mm", &s->y, 3, true, 99999); }
		NUM("Bottom Z", "mm", &s->depth, 3, true, 9999);
		NUM("Peck (0 = in one go)", "mm", &s->peck, 3, false, 999);
		NUM("Retract Z (between pecks)", "mm", &s->rz, 3, true, 9999);
		NUM("Feed", "mm/min", &s->feed, 0, false, 20000);
		break;
	case CM_REPEAT:
		NUM("Repeat from step", "", &D.from, 0, false, CM_MAX);
		NUM("Down per pass", "mm", &s->zstep, 3, false, 999);
		NUM("Final Z (the last pass)", "mm", &s->final, 3, true, 9999);
		NUM("Ramp angle along the path (90 = straight)", "°", &s->ramp, 1, false, 90);
		r[n++] = (row_t){ "Open path: lift and return (else back and forth)", "", R_BOOL, 0, &s->lift };
		break;
	}
#undef NUM
#undef INT
	return n;
}

static void dir_text(char *b, size_t n)
{
	const cm_step_t *s = &D.s;
	if (D.capture == 1) { snprintf(b, n, "press X+ X- Y+ Y-"); return; }
	if (D.capture == 2) { snprintf(b, n, "%s, now the turn: an arrow at right angles", CM_DIRS[s->dir & 3]); return; }
	if (s->kind == CM_ARC) snprintf(b, n, "%s, turning %s (%s)", CM_DIRS[s->dir & 3], s->turn > 0 ? "left" : "right", s->turn > 0 ? "CCW" : "CW");
	else snprintf(b, n, "%s", CM_DIRS[s->dir & 3]);
}

static void open_dialog(int kind, bool is_new, int at)
{
	memset(&D, 0, sizeof D);
	D.on = true; D.is_new = is_new; D.at = at;
	if (is_new) {
		D.s = cm_new(&P, kind);
		if (kind == CM_REPEAT) D.s.target = P.s[CM_FIXED].id;   /* by default: everything after the first cut */
		if (kind == CM_LINE || kind == CM_ARC) D.capture = 1;
	} else D.s = P.s[at];
	D.from = D.s.kind == CM_REPEAT ? cm_index(&P, D.s.target) + 1 : 0;
}

static void set_num(double v, int ctx)
{
	row_t r[12];
	int n = rows(r);
	if (ctx < 0 || ctx >= n) return;
	if (r[ctx].type == R_NUM) *r[ctx].v = v;
	else if (r[ctx].type == R_INT) *r[ctx].iv = (int)lround(v);
}

static void accept(void)
{
	if (D.s.kind == CM_REPEAT) {
		int f = (int)lround(D.from) - 1, limit = D.at;   /* the steps before this one */
		if (f < CM_FIXED || f >= limit) { ctl_toast(true, "Repeat from step %d - %d", CM_FIXED + 1, limit); return; }
		D.s.target = P.s[f].id;
	}
	if (D.s.kind == CM_TOOL && (D.s.tool < 1 || D.s.tool > NTOOLS)) { ctl_toast(true, "Tool T1 - T%d", NTOOLS); return; }
	if (D.is_new) {
		if (!cm_insert(&P, D.at, &D.s)) { ctl_toast(true, "No room for more steps (%d)", CM_MAX); return; }
		sel = D.at;
	} else P.s[D.at] = D.s;
	D.on = false;
	changed();
}

static void dialog_key(pkey_t k)
{
	cm_step_t *s = &D.s;
	int dk = k == K_XP ? CM_XP : k == K_YP ? CM_YP : k == K_XM ? CM_XM : k == K_YM ? CM_YM : -1;
	if (D.capture && dk >= 0) {
		if (D.capture == 1) { s->dir = (int8_t)dk; D.capture = s->kind == CM_ARC ? 2 : 0; return; }
		if (dk == ((s->dir + 1) & 3)) s->turn = 1;
		else if (dk == ((s->dir + 3) & 3)) s->turn = -1;
		else { ctl_toast(true, "Turn: an arrow at right angles to %s", CM_DIRS[s->dir & 3]); return; }
		D.capture = 0;
		return;
	}
	if (k == K_CANCEL) { if (D.capture) D.capture = 0; else D.on = false; return; }
	if (k == K_F1) { if (D.capture) { ctl_toast(true, "Set the direction first (arrows)"); return; } accept(); return; }
	row_t r[12];
	int n = rows(r);
	if (k == K_YP) { D.row = (D.row + n - 1) % n; return; }
	if (k == K_YM) { D.row = (D.row + 1) % n; return; }
	if (D.row >= n) D.row = n - 1;
	row_t *w = &r[D.row];
	bool go = k == K_ENTER || k == K_SEL || k == K_MOD;
	if (w->type == R_ENUM && (go || k == K_XP || k == K_XM)) { *w->e = (uint8_t)((*w->e + (k == K_XM ? w->nopts - 1 : 1)) % w->nopts); return; }
	if (w->type == R_BOOL && (go || k == K_XP || k == K_XM)) { *w->b = !*w->b; return; }
	if (!go) return;
	if (w->type == R_DIR) { D.capture = 1; return; }
	if (w->type == R_POS) {
		s->x = ctl_work(AX_X); s->y = ctl_work(AX_Y);
		ctl_toast(false, "Start X Y = here (G%d)", 54 + WD.active);
		return;
	}
	if (w->type == R_NUM || w->type == R_INT) {
		char l[64];
		snprintf(l, sizeof l, "%s  %s", CM_NAMES[s->kind], w->label);
		double v = w->type == R_INT ? *w->iv : *w->v;
		ui_editor_open(l, v, w->dec, w->unit, w->dec ? 3 : 4, w->max, w->neg, false, set_num, D.row);
	}
}

/* ---- keys ---- */
static const int KEY_KIND[] = { [K_SEL] = CM_LINE, [K_TAB] = CM_TOOL, [K_MOD] = CM_ANGLE, [K_SHIFT] = CM_ARC, [K_CANCEL] = CM_DRILL, [K_MODE] = CM_REPEAT };

bool custom_own_keys(void) { return !ctl_busy() && !U.ed.on && !ui_asking(); }

/* the screen takes Tab, Shift and Mode (the step buttons) while nothing runs */
bool custom_owns(pkey_t k)
{
	return U.screen == SCR_CUSTOM && !ctl_busy() && (k == K_TAB || k == K_SHIFT || k == K_MODE || D.on);
}

static void del_yes(int at)
{
	if (at < CM_FIXED || at >= P.n) return;
	int was = P.n;
	cm_remove(&P, at);
	if (P.n < was - 1) ctl_toast(false, "Step removed, and %d repeat%s of it", was - 1 - P.n, was - 1 - P.n > 1 ? "s" : "");
	else ctl_toast(false, "Step removed");
	sel = CLAMP(at - 1, 0, P.n - 1);
	changed();
}

void custom_key(pkey_t k, bool sh)
{
	(void)sh;
	ensure();
	if (D.on) { dialog_key(k); return; }
	if (k != K_F5) clear_ask = false;
	if (k == K_YP) { sel = CLAMP(sel - 1, 0, P.n - 1); return; }
	if (k == K_YM) { sel = CLAMP(sel + 1, 0, P.n - 1); return; }
	if (k == K_TAB || k == K_SEL || k == K_SHIFT || k == K_MOD || k == K_MODE || k == K_CANCEL) {
		int kind = KEY_KIND[k];
		if (P.n >= CM_MAX) { ctl_toast(true, "No room for more steps (%d)", CM_MAX); return; }
		int at = sel + 1 < CM_FIXED ? CM_FIXED : sel + 1;
		if (kind == CM_REPEAT && at <= CM_FIXED) { ctl_toast(true, "Add the steps to repeat first"); return; }
		open_dialog(kind, true, at);
		return;
	}
	if (k == K_ENTER || k == K_F2) { open_dialog(P.s[sel].kind, false, sel); return; }
	if (k == K_F3) {                                    /* delete: asks first (owner 2026-12-10) */
		if (sel < CM_FIXED) { ctl_toast(true, "Steps 1-3 stay - edit them instead"); return; }
		char t[80];
		snprintf(t, sizeof t, "Delete step %d (%s)?", sel + 1, CM_NAMES[P.s[sel].kind]);
		ui_ask(t, "The step is removed from the list, and a repeat of it goes too.", "", del_yes, sel);
		return;
	}
	if (k == K_F4) { P.comp = (P.comp + 1) % 3; changed(); return; }
	if (k == K_F5) {
		if (!clear_ask) { clear_ask = true; ctl_toast(false, "F5 again clears steps 4 and on"); return; }
		clear_ask = false;
		P.n = CM_FIXED; sel = CM_FIXED - 1;
		changed();
		return;
	}
	if (k == K_F6) {
		rebuild();
		int n = cm_gcode(&P, gbuf, sizeof gbuf, NULL, perr, sizeof perr);
		if (n < 0) { ctl_toast(true, "%s", perr); return; }
		char p[300];
		snprintf(p, sizeof p, "%s/custom-moves.nc", UI_SRC_DIRS[0]);
		FILE *f = fopen(p, "w");
		if (!f || fwrite(gbuf, 1, (size_t)n, f) != (size_t)n) { if (f) fclose(f); ctl_toast(true, "Could not write %s", p); return; }
		fclose(f);
		ctl_toast(false, "Saved as %s (Files, Local)", p);
		return;
	}
	if (k == K_F1) {
		rebuild();
		if (!path_ok) { ctl_toast(true, "%s", perr); return; }
		int n = cm_gcode(&P, gbuf, sizeof gbuf, NULL, perr, sizeof perr);
		if (n < 0) { ctl_toast(true, "%s", perr); return; }
		arg_t a = { .path = "Custom moves", .text = gbuf, .len = (size_t)n };
		if (act(C_MACRO, &a, SRC_PANEL) && C.macro_on) { ui_goto(SCR_RUN); U.prog_line = 0; ctl_toast(false, "Custom moves armed - Start runs them"); }
		return;
	}
}

void custom_sk(sk_t sk[7])
{
	static const char *const COMP[] = { "off", "left of path", "right of path" };
	if (D.on) {
		sk[0] = (sk_t){ "OK", "accept" };
		sk[5] = (sk_t){ NULL, NULL };
		return;
	}
	ensure();
	rebuild();
	sk[0] = (sk_t){ "Run", "arm on Run", 0, !path_ok ? SK_OFF : ui_sk_macro() };
	sk[1] = (sk_t){ "Edit", "step" };
	sk[2] = (sk_t){ "Delete", "step", 0, sel < CM_FIXED ? SK_OFF : 0 };   /* steps 1-3 stay */
	sk[3] = (sk_t){ "Tool comp", COMP[P.comp], 0, P.comp != 0 };
	sk[4] = (sk_t){ "Clear", clear_ask ? "again = all" : "steps 4 on", clear_ask ? COL_AMBER : 0 };
	sk[5] = (sk_t){ "Save .nc", "to Local" };
}

/* ---- drawing ---- */
/* the four arrow keys each have a colour (owner, local-86: "different colour arrows ... for
 * the direction"): in the button pictures, the top view's key and the dialog */
static const uint16_t DIRC[4] = { RGB(0xff, 0x5d, 0x5d), RGB(0x4c, 0xe0, 0x6a), RGB(0xd8, 0x78, 0xff), RGB(0xff, 0xd8, 0x40) };   /* X+ red, Y+ green, X- violet, Y- yellow */

static void arrow(fb_t *fb, int x, int y, int d, int len, int w)
{
	int dx = (int)DX4(d), dy = -(int)DY4(d);
	int ex = x + dx * len, ey = y + dy * len, hx = ex - dx * 7, hy = ey - dy * 7;
	gfx_line(fb, x, y, hx, hy, DIRC[d], w);
	gfx_tri(fb, ex, ey, hx - dy * 5, hy + dx * 5, hx + dy * 5, hy - dx * 5, DIRC[d]);
}

static void icon(fb_t *fb, int kind, int cx, int cy, uint16_t c)
{
	switch (kind) {
	case CM_ARC:                                         /* starts X+ (red), turns to Y+ (green) */
		for (int i = 0; i < 12; i++) {
			double a0 = M_PI * i / 24, a1 = M_PI * (i + 1) / 24;
			gfx_line(fb, cx - 12 + (int)(16 * sin(a0)), cy + 8 - (int)(16 * (1 - cos(a0))), cx - 12 + (int)(16 * sin(a1)), cy + 8 - (int)(16 * (1 - cos(a1))), i < 6 ? DIRC[CM_XP] : DIRC[CM_YP], 2);
		}
		gfx_tri(fb, cx + 4, cy - 12, cx, cy - 6, cx + 8, cy - 6, DIRC[CM_YP]);
		break;
	case CM_LINE:                                        /* any of the four arrow keys */
		for (int d = 0; d < 4; d++) arrow(fb, cx, cy, d, 15, 2);
		gfx_disc(fb, cx, cy, 2, c);
		break;
	case CM_ANGLE: gfx_line(fb, cx - 12, cy + 10, cx + 9, cy - 7, c, 2); gfx_tri(fb, cx + 13, cy - 11, cx + 3, cy - 9, cx + 10, cy - 2, c); gfx_line(fb, cx - 12, cy + 10, cx + 12, cy + 10, COL_DIM2, 1); break;
	case CM_REPEAT:                                      /* a staircase down */
		gfx_line(fb, cx - 14, cy - 10, cx - 6, cy - 10, c, 2); gfx_line(fb, cx - 6, cy - 10, cx - 6, cy - 3, c, 2);
		gfx_line(fb, cx - 6, cy - 3, cx + 2, cy - 3, c, 2); gfx_line(fb, cx + 2, cy - 3, cx + 2, cy + 4, c, 2);
		gfx_line(fb, cx + 2, cy + 4, cx + 10, cy + 4, c, 2); gfx_line(fb, cx + 10, cy + 4, cx + 10, cy + 11, c, 2);
		break;
	case CM_DRILL:                                       /* a drill bit going into a block */
		gfx_fill(fb, cx - 3, cy - 14, 6, 16, c); gfx_tri(fb, cx - 3, cy + 2, cx + 3, cy + 2, cx, cy + 8, c);
		gfx_line(fb, cx - 16, cy - 2, cx - 6, cy - 2, COL_DIM2, 1); gfx_line(fb, cx + 6, cy - 2, cx + 16, cy - 2, COL_DIM2, 1);
		break;
	case CM_TOOL:                                        /* a tool in a holder */
		gfx_rect(fb, cx - 8, cy - 14, 16, 10, c); gfx_fill(fb, cx - 3, cy - 4, 6, 16, c);
		gfx_line(fb, cx - 3, cy + 2, cx + 3, cy + 6, COL_PANE2, 1);
		break;
	}
}

static double nice(double span)
{
	double r = span / 8, p = pow(10, floor(log10(r))), m = r / p;
	return (m < 1.5 ? 1 : m < 3.5 ? 2 : m < 7.5 ? 5 : 10) * p;
}

static void view(fb_t *fb, int x, int y, int w, int h)
{
	double mx = ctl_work(AX_X), my = ctl_work(AX_Y);
	double lo[2] = { mx, my }, hi[2] = { mx, my };
	lo[0] = fmin(lo[0], 0); lo[1] = fmin(lo[1], 0); hi[0] = fmax(hi[0], 0); hi[1] = fmax(hi[1], 0);
	for (int i = 0; i < npts; i++) { lo[0] = fmin(lo[0], pts[i].x); hi[0] = fmax(hi[0], pts[i].x); lo[1] = fmin(lo[1], pts[i].y); hi[1] = fmax(hi[1], pts[i].y); }
	lo[0] = fmin(lo[0], P.s[0].x); hi[0] = fmax(hi[0], P.s[0].x); lo[1] = fmin(lo[1], P.s[0].y); hi[1] = fmax(hi[1], P.s[0].y);
	double span = fmax(fmax(hi[0] - lo[0], hi[1] - lo[1]), 10) * 1.15;
	double sc = fmin(w, h) / span, cx = (lo[0] + hi[0]) / 2, cy = (lo[1] + hi[1]) / 2;
#define PX(v) (x + w / 2 + (int)lround(((v) - cx) * sc))
#define PY(v) (y + h / 2 - (int)lround(((v) - cy) * sc))
	double g = nice(span);
	for (double v = floor((cx - w / 2 / sc) / g) * g; v <= cx + w / 2 / sc; v += g) { int px = PX(v); if (px > x && px < x + w) gfx_fill(fb, px, y, 1, h, fabs(v) < g / 2 ? COL_EDGE2 : RGB(0x14, 0x33, 0x58)); }
	for (double v = floor((cy - h / 2 / sc) / g) * g; v <= cy + h / 2 / sc; v += g) { int py = PY(v); if (py > y && py < y + h) gfx_fill(fb, x, py, w, 1, fabs(v) < g / 2 ? COL_EDGE2 : RGB(0x14, 0x33, 0x58)); }
	char b[48];
	snprintf(b, sizeof b, "grid %g mm", g);
	gfx_text_r(fb, &font_12, x + w - 4, y + h - 16, COL_DIM2, b);
	int px = PX(mx), py = PY(my);                         /* the program starts where the mill is */
	for (int i = 0; i < npts; i++) {
		int qx = PX(pts[i].x), qy = PY(pts[i].y);
		uint16_t c = pts[i].step == sel ? COL_AMBER : pts[i].rapid ? COL_DIM2 : COL_CYAN;
		if (pts[i].rapid) gfx_dash(fb, px, py, qx, qy, c); else gfx_line(fb, px, py, qx, qy, c, pts[i].step == sel ? 3 : 2);
		px = qx; py = qy;
	}
	gfx_circle(fb, PX(P.s[0].x), PY(P.s[0].y), 6, COL_TEAL);
	gfx_disc(fb, PX(mx), PY(my), 5, COL_RED);
#undef PX
#undef PY
}

/* the side view: Z along the path (the distance travelled in X Y), the stock top and safe Z */
static void side(fb_t *fb, int x, int y, int w, int h)
{
	if (npts < 2) return;
	double len = 0, zlo = 0, zhi = P.s[0].z;
	for (int i = 1; i < npts; i++) {
		len += hypot(pts[i].x - pts[i - 1].x, pts[i].y - pts[i - 1].y);
		zlo = fmin(zlo, pts[i].z); zhi = fmax(zhi, pts[i].z);
	}
	if (len < 1e-6) len = 1;
	double zs = (zhi - zlo) < 1e-6 ? 1 : (zhi - zlo);
#define SX(d) (x + (int)lround((d) / len * (w - 1)))
#define SY(z) (y + (int)lround((zhi - (z)) / zs * (h - 1)))
	gfx_fill(fb, x, SY(0), w, 1, COL_EDGE2);                         /* Z0, the stock top */
	gfx_dash(fb, x, SY(P.s[0].z), x + w - 1, SY(P.s[0].z), COL_DIM2); /* safe Z */
	double d = 0;
	for (int i = 1; i < npts; i++) {
		double dd = d + hypot(pts[i].x - pts[i - 1].x, pts[i].y - pts[i - 1].y);
		uint16_t c = pts[i].step == sel ? COL_AMBER : pts[i].rapid ? COL_DIM2 : COL_CYAN;
		if (pts[i].rapid) gfx_dash(fb, SX(d), SY(pts[i - 1].z), SX(dd), SY(pts[i].z), c);
		else gfx_line(fb, SX(d), SY(pts[i - 1].z), SX(dd), SY(pts[i].z), c, 1);
		d = dd;
	}
	char b[48];
	snprintf(b, sizeof b, "Z%g", zlo);
	gfx_text_r(fb, &font_12, x + w - 2, y + h - 14, COL_DIM2, b);
#undef SX
#undef SY
}

void custom_render(fb_t *fb)
{
	ensure();
	rebuild();
	int top = BODY_Y + ui_banner_h() + 8, bot = SCR_H - SK_H - 8, h = bot - top;
	int x = 8, vw = 340, sh = 78;
	gfx_panel(fb, x, top, vw, h, false);
	gfx_text(fb, &font_12, x + 10, top + 6, COL_DIM, "TOP VIEW  ·  WORK X Y  ·  RED = THE MILL");
	gfx_clip(fb, x + 2, top + 22, x + vw - 2, bot - 2);
	view(fb, x + 4, top + 24, vw - 8, h - 50 - sh - 18);
	gfx_text(fb, &font_12, x + 10, bot - 26 - sh - 16, COL_DIM, "SIDE  ·  Z ALONG THE PATH  ·  Z0 = STOCK TOP");
	side(fb, x + 8, bot - 26 - sh, vw - 16, sh);
	gfx_clip(fb, 0, BODY_Y + ui_banner_h(), CONTENT_W, SCR_H - SK_H);
	if (perr[0]) gfx_text_fit(fb, &font_12, x + 10, bot - 20, vw - 20, COL_RED, perr);
	else {
		char b[80];
		snprintf(b, sizeof b, "G%d  ·  %s", 54 + WD.active, P.comp ? (P.comp == 1 ? "tool comp: left of the path" : "tool comp: right of the path") : "no tool comp");
		gfx_text_fit(fb, &font_12, x + 10, bot - 20, vw - 20, P.comp ? COL_AMBER : COL_DIM, b);
	}
	/* the steps */
	int lx = x + vw + 8, lw = 300;
	gfx_panel(fb, lx, top, lw, h, true);
	gfx_text(fb, &font_12, lx + 10, top + 6, COL_DIM, "STEPS  ·  Y± PICK  ·  ENTER EDITS");
	int nr = (h - 34) / 24, first = CLAMP(sel - nr / 2, 0, P.n > nr ? P.n - nr : 0);
	for (int i = first; i < P.n && i < first + nr; i++) {
		int y = top + 26 + (i - first) * 24;
		if (i == sel) { gfx_hgrad(fb, lx + 2, y - 3, lw - 4, 24, RGB(0x1f, 0x5a, 0x86), COL_PANE2); gfx_fill(fb, lx + 2, y - 3, 3, 24, COL_CYAN); }
		char b[120], d[100];
		cm_describe(&P, i, d, sizeof d);
		snprintf(b, sizeof b, "%2d  %s", i + 1, d);
		uint16_t c = P.s[i].kind == CM_REPEAT ? COL_AMBER : i < CM_FIXED ? COL_TEAL : COL_TXT;
		gfx_text_fit(fb, &font_14, lx + 10, y, lw - 20, c, b);
		if (i == CM_FIXED - 1) gfx_fill(fb, lx + 8, y + 21, lw - 16, 1, COL_EDGE2);   /* under the fixed three */
	}
	/* the six buttons, one per key beside the screen and in the same places (owner,
	 * local-78 / local-86): the rows level with the keys (166, 309, 453), Tab / Shift / Mode
	 * in the column next to the screen, Select / Modify / Cancel to the right of them, out
	 * to the edge; the standard side hints are not drawn here (ui_frame.c) */
	bool own = custom_own_keys();
	int bx = lx + lw + 8, right = own ? SCR_W - 6 : CONTENT_W - 8, bw = (right - bx - 6) / 2, bh = 104;
	if (own) gfx_clip(fb, 0, BODY_Y + ui_banner_h(), SCR_W, SCR_H - SK_H);
	static const int ROW_Y[3] = { 166, 309, 453 };
	static const struct { pkey_t k; int kind; const char *label, *key; } B[6] = {
		{ K_TAB, CM_TOOL, "Tool change", "Tab" }, { K_SEL, CM_LINE, "Line", "Select" },
		{ K_SHIFT, CM_ARC, "Arc", "Shift" }, { K_MOD, CM_ANGLE, "Angled line", "Modify" },
		{ K_MODE, CM_REPEAT, "Repeat", "Mode" }, { K_CANCEL, CM_DRILL, "Drill", "Cancel" } };
	for (int i = 0; i < 6; i++) {
		int qx = bx + (i % 2) * (bw + 6), qy = ROW_Y[i / 2] - bh / 2;
		gfx_panel(fb, qx, qy, bw, bh, false);
		icon(fb, B[i].kind, qx + bw / 2, qy + 32, own ? COL_CYAN : COL_DIM2);
		gfx_text_c(fb, &font_14, qx + bw / 2, qy + 56, own ? COL_TXT : COL_DIM2, B[i].label);
		gfx_text_c(fb, &font_12, qx + bw / 2, qy + 76, own ? COL_CYAN : COL_DIM2, B[i].key);
	}
	gfx_text_fit(fb, &font_12, bx, top + 2, right - bx, COL_DIM, "A key adds that step after the selected one.");
	{                                                   /* the arrow keys' colours, as on the buttons */
		const char *t = "Its direction: the arrow keys";
		gfx_text(fb, &font_12, bx, top + 18, COL_DIM, t);
		int kx = bx + gfx_text_w(&font_12, t) + 10;
		for (int d = 0; d < 4; d++) { gfx_text(fb, &font_12, kx, top + 18, DIRC[d], CM_DIRS[d]); kx += gfx_text_w(&font_12, CM_DIRS[d]) + 8; }
	}
	gfx_clip(fb, 0, BODY_Y + ui_banner_h(), CONTENT_W, SCR_H - SK_H);
	if (!D.on) return;
	/* the dialog */
	row_t r[12];
	int n = rows(r);
	int dw = 470, dh = 74 + n * 28, dx = 140, dy = top + 30;
	gfx_fill(fb, dx, dy, dw, dh, COL_PANE2);
	gfx_rect(fb, dx, dy, dw, dh, COL_AMBER); gfx_rect(fb, dx + 1, dy + 1, dw - 2, dh - 2, COL_AMBER);
	char t[96];
	snprintf(t, sizeof t, "%s  ·  step %d%s", CM_NAMES[D.s.kind], D.at + 1, D.is_new ? " (new)" : "");
	gfx_text(fb, &font_16, dx + 12, dy + 8, COL_TXT, t);
	for (int i = 0; i < n; i++) {
		int y = dy + 36 + i * 28;
		bool f = i == D.row && !D.capture;
		if (f) gfx_fill(fb, dx + 4, y - 4, dw - 8, 26, RGB(0x17, 0x4a, 0x78));
		char v[96];
		uint16_t c = COL_TXT;
		switch (r[i].type) {
		case R_DIR: dir_text(v, sizeof v); c = D.capture ? COL_TXT : DIRC[D.s.dir & 3]; break;
		case R_NUM: snprintf(v, sizeof v, "%.*f %s", r[i].dec, *r[i].v, r[i].unit); break;
		case R_INT:
			if (D.s.kind == CM_TOOL && *r[i].iv >= 1 && *r[i].iv <= NTOOLS && WD.tool[*r[i].iv - 1].dia > 0) snprintf(v, sizeof v, "T%d  Ø%g", *r[i].iv, WD.tool[*r[i].iv - 1].dia);
			else snprintf(v, sizeof v, D.s.kind == CM_TOOL ? "T%d" : "%d", *r[i].iv);
			break;
		case R_BOOL: snprintf(v, sizeof v, "[%s]", *r[i].b ? "x" : " "); break;
		case R_ENUM: snprintf(v, sizeof v, "< %s >", r[i].opts[*r[i].e % r[i].nopts]); break;
		case R_POS: snprintf(v, sizeof v, "Enter"); c = COL_CYAN; break;
		}
		int vw2 = gfx_text_w(&font_14, v);
		gfx_text_fit(fb, &font_14, dx + 14, y, dw - 40 - vw2, COL_DIM, r[i].label);
		gfx_text_r(fb, &font_14, dx + dw - 14, y, c, v);
	}
	gfx_text_fit(fb, &font_12, dx + 12, dy + dh - 22, dw - 24, COL_DIM,
		D.capture ? "Arrow keys set the direction  ·  Cancel stops" : "Y± row  ·  Enter edits / toggles  ·  F1 OK  ·  Cancel discards");
}
