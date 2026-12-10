/* Files: Local (/local = the CNCDISK share) and USB sticks; Select loads. */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "ui.h"

extern const char *UI_SRC_DIRS[3];
extern const char *const UI_SRC_NAMES[3];

void files_render(fb_t *fb)
{
	int top = BODY_Y + ui_banner_h() + 8, bot = SCR_H - SK_H - 8, h = bot - top;
	int x = 8, w = 330;
	gfx_panel(fb, x, top, w, h, ui_pane() == 0);
	int tx = x + 10;
	tx += gfx_text(fb, &font_12, tx, top + 6, COL_DIM, "X±  ") ;
	for (int i = 0; i < 3; i++) tx += gfx_text(fb, &font_12, tx, top + 6, i == U.src ? COL_TXT : COL_DIM2, UI_SRC_NAMES[i]) + 12;
	int ly = top + 28, rows = 18;
	if (U.files_sub[0]) {                                  /* where we are: the folder path */
		char b[240];
		snprintf(b, sizeof b, "/%s", U.files_sub);
		gfx_text_fit(fb, &font_12, x + 12, ly - 4, w - 24, COL_CYAN, b);
		ly += 16; rows = 17;
	}
	bool only_up = U.nfiles == (U.files_sub[0] ? 1 : 0);
	if (only_up) gfx_text(fb, &font_14, x + 12, ly + 6 + (U.files_sub[0] ? 24 : 0), COL_DIM, U.files_all ? "no files here" : "no .nc / .ngc / .tap files here (F5 shows all)");
	int first = CLAMP(U.files_idx - 8, 0, U.nfiles > rows ? U.nfiles - rows : 0);
	for (int i = first; i < U.nfiles && i < first + rows; i++) {
		int y = ly + (i - first) * 24;
		bool f = i == U.files_idx;
		if (f) { gfx_hgrad(fb, x + 2, y - 3, w - 4, 24, RGB(0x1f, 0x5a, 0x86), COL_PANE2); gfx_fill(fb, x + 2, y - 3, 3, 24, COL_CYAN); }
		if (U.fdir[i]) {                                    /* a folder: a small folder shape, name in cyan */
			gfx_fill(fb, x + 12, y + 4, 7, 3, COL_CYAN); gfx_fill(fb, x + 12, y + 6, 16, 11, COL_CYAN);
			gfx_text_fit(fb, &font_16, x + 34, y, w - 60, COL_CYAN, strcmp(U.files[i], "..") ? U.files[i] : ".. (up)");
			continue;
		}
		bool loaded = C.prog.loaded && !strcmp(C.prog.name, U.files[i]);
		gfx_text_fit(fb, &font_16, x + 12, y, w - 60, COL_TXT, U.files[i]);
		if (loaded) gfx_text_r(fb, &font_12, x + w - 10, y + 3, COL_GREEN, "LOADED");
	}
	int px = x + w + 8, pw = CONTENT_W - px - 8;
	gfx_panel(fb, px, top, pw, h, ui_pane() == 1);
	char b[256];
	bool isdir = U.nfiles && U.fdir[U.files_idx];
	const char *name = U.nfiles && !isdir ? U.files[U.files_idx] : "";
	bool loaded = C.prog.loaded && name[0] && !strcmp(C.prog.name, name);
	snprintf(b, sizeof b, "PREVIEW  ·  %s", loaded ? name : C.prog.loaded ? C.prog.name : "nothing loaded");
	gfx_text_fit(fb, &font_12, px + 10, top + 6, pw - 20, COL_DIM, b);
	ui_view_render(fb, px + 2, top + 24, pw - 4, h - 140, true);
	int y = top + h - 108;
	if (isdir) {
		snprintf(b, sizeof b, strcmp(U.files[U.files_idx], "..") ? "Folder %s  ·  Select opens it  ·  Cancel goes back up" : "Select or Cancel: back up one folder", U.files[U.files_idx]);
		gfx_text_fit(fb, &font_14, px + 12, y + 30, pw - 24, COL_CYAN, b);
		return;
	}
	if (name[0] && !loaded) {
		struct stat st;
		ui_files_path(b, sizeof b, name);
		long sz = stat(b, &st) == 0 ? (long)st.st_size : 0;
		snprintf(b, sizeof b, "%s  ·  %ld kB  ·  Select or F1 loads it (parsed and checked first)", name, (sz + 1023) / 1024);
		gfx_text_fit(fb, &font_14, px + 12, y + 30, pw - 24, COL_AMBER, b);
		return;
	}
	if (!C.prog.loaded) return;
	char lo[3][24], hi[3][24];
	for (int a = 0; a < 3; a++) {
		if (!(C.prog.moved >> a & 1)) { snprintf(lo[a], sizeof lo[a], "-"); snprintf(hi[a], sizeof hi[a], "-"); continue; }   /* not programmed */
		fmt_pos(lo[a], sizeof lo[a], C.prog.lo[a]); fmt_pos(hi[a], sizeof hi[a], C.prog.hi[a]);
	}
	if (!C.prog.est_cum) snprintf(b, sizeof b, "%d lines  ·  estimate …", C.prog.nlines);   /* still being worked out */
	else snprintf(b, sizeof b, "%d lines  ·  estimate %d:%02d:%02d", C.prog.nlines, (int)C.prog.est_s / 3600, (int)C.prog.est_s / 60 % 60, (int)C.prog.est_s % 60);
	gfx_text(fb, &font_14, px + 12, y, COL_TXT, b);
	snprintf(b, sizeof b, "X %s … %s   Y %s … %s   Z %s … %s  (work)", lo[0], hi[0], lo[1], hi[1], lo[2], hi[2]);
	gfx_text_fit(fb, &font_14, px + 12, y + 24, pw - 24, COL_DIM, b);
	bool inside = true;
	if (C.homed && SET.soft_limits)
		for (int a = 0; a < 3; a++) {
			double o = WD.wcs[WD.active].off[a];
			/* every move, rapids too (as the Start check), and only axes the program moves */
			if (!(C.prog.moved >> a & 1) || C.prog.mlo[a] > C.prog.mhi[a]) continue;
			if (C.prog.mlo[a] + o < SET.ax[a].soft_min || C.prog.mhi[a] + o > SET.ax[a].soft_max) inside = false;
		}
	snprintf(b, sizeof b, C.homed ? (inside ? "Inside the soft limits on G%d" : "OUTSIDE the soft limits on G%d - check the work zero (Start still allowed)")
		: "Not homed - soft-limit check skipped (G%d)", 54 + WD.active);
	gfx_text_fit(fb, &font_14, px + 12, y + 48, pw - 24, inside ? COL_GREEN : COL_AMBER, b);
	if (C.prog.warn[0]) gfx_text_fit(fb, &font_12, px + 12, y + 72, pw - 24, COL_AMBER, C.prog.warn);
}

void files_sk(sk_t sk[7])
{
	/* a folder opens in every state; a file loads where can() lets it (not at a tool change) */
	uint8_t off = !U.nfiles ? SK_OFF : U.fdir[U.files_idx] ? 0 : ui_sk_can(C_LOAD, NULL);
	sk[0] = (sk_t){ "Load", "to Run", 0, off };
	sk[1] = (sk_t){ "Simulate", "load + sim", 0, off };
	sk[2] = (sk_t){ "Source", UI_SRC_NAMES[U.src] };
	sk[3] = (sk_t){ "Rescan", "" };
	sk[4] = (sk_t){ "All files", U.files_all ? "all types" : "G-code only", 0, U.files_all };
}

static void folder_up(void)
{
	char *s = strrchr(U.files_sub, '/');
	char was[sizeof U.files_sub];
	snprintf(was, sizeof was, "%s", s ? s + 1 : U.files_sub);
	if (s) *s = 0; else U.files_sub[0] = 0;
	U.files_idx = 0;
	ui_scan_files();
	for (int i = 0; i < U.nfiles; i++) if (U.fdir[i] && !strcmp(U.files[i], was)) U.files_idx = i;   /* back on the folder we came from */
}

static void folder_in(const char *name)
{
	size_t l = strlen(U.files_sub);
	if (l + strlen(name) + 2 > sizeof U.files_sub) { ctl_toast(true, "Folder path too long"); return; }
	snprintf(U.files_sub + l, sizeof U.files_sub - l, "%s%s", l ? "/" : "", name);
	U.files_idx = 0;
	ui_scan_files();
}

/* Select / F1 / F2 on a folder opens it; on a file loads it. Only a program that loaded
 * (warnings are fine) switches to the Run page; a refused one stays here with the reason */
static void load(bool sim)
{
	if (!U.nfiles) { ctl_toast(true, "No file selected"); return; }
	if (U.fdir[U.files_idx]) {
		if (!strcmp(U.files[U.files_idx], "..")) folder_up(); else folder_in(U.files[U.files_idx]);
		return;
	}
	char path[420];
	ui_files_path(path, sizeof path, U.files[U.files_idx]);
	arg_t a = { .path = path };
	if (act(C_LOAD, &a, SRC_PANEL) && C.load_ok) {
		if (sim) C.armed = ARM_SIM;
		U.screen = SCR_RUN; U.prog_line = 0;
	}
}

void files_key(pkey_t k, bool sh)
{
	if (k == K_F1 || ((k == K_SEL || k == K_ENTER) && ui_pane() == 0)) { load(false); return; }
	if (k == K_F2) { load(true); return; }
	if (k == K_F3 || (ui_pane() == 0 && (k == K_XP || k == K_XM))) { U.src = (U.src + (k == K_XM ? 2 : 1)) % 3; U.files_idx = 0; U.files_sub[0] = 0; ui_scan_files(); return; }
	if (k == K_CANCEL && ui_pane() == 0 && U.files_sub[0]) { folder_up(); return; }
	if (k == K_F4) { ui_scan_files(); return; }
	if (k == K_F5) { U.files_all = !U.files_all; U.files_idx = 0; ui_scan_files(); return; }
	if (ui_pane() == 1) { ui_view_key(k); return; }
	if (k == K_YP) U.files_idx = CLAMP(U.files_idx - 1, 0, U.nfiles - 1);
	if (k == K_YM) U.files_idx = CLAMP(U.files_idx + 1, 0, U.nfiles - 1);
}
