/* Macros: the .nc files in the macro folders (core/macro.h) - nothing is built in. Y± picks,
 * Select / Enter / F1 arms the macro and goes to the Run page, where Start runs it, Pause
 * holds it and Reset stops it; the loaded program comes back afterwards. */
#include <stdio.h>
#include <string.h>
#include "ui.h"
#include "../core/macro.h"

static macro_t list[MACRO_MAX];
static int nlist = -1;
static bool assign;                                /* F5 Key: F1-F4 and F6 choose the key now */

/* also on coming to the page (ui_goto): the choice of a key does not wait there */
void macros_scan(void) { nlist = macro_scan(list, MACRO_MAX); if (U.macro >= nlist) U.macro = nlist > 0 ? nlist - 1 : 0; assign = false; }

void macros_render(fb_t *fb)
{
	if (nlist < 0) macros_scan();
	int top = BODY_Y + ui_banner_h() + 8, bot = SCR_H - SK_H - 8, x = 8, w = CONTENT_W - 16;
	gfx_panel(fb, x, top, w, bot - top, true);
	gfx_text(fb, &font_12, x + 10, top + 6, COL_DIM, "MACROS  ·  Y± PICK  ·  SELECT / ENTER ARMS IT ON THE RUN PAGE  ·  F5 PUTS IT ON A KEY");
	int rows = (bot - top - 110) / 40;
	int first = CLAMP(U.macro - rows + 1, 0, nlist > rows ? nlist - rows : 0);
	for (int i = first; i < nlist && i < first + rows; i++) {
		int y = top + 28 + (i - first) * 40;
		if (i == U.macro) gfx_fill(fb, x + 2, y - 4, w - 4, 38, RGB(0x17, 0x4a, 0x78));
		gfx_text(fb, &font_16, x + 14, y, COL_TXT, list[i].name);
		gfx_text_fit(fb, &font_12, x + 14, y + 19, w - 220, COL_DIM, list[i].info[0] ? list[i].info : "(no info line)");
		const char *tag = list[i].needs_homed && !C.homed ? "home first" : list[i].builtin ? "built in" : list[i].user ? "network share" : "package";
		gfx_text_r(fb, &font_12, x + w - 14, y + 3, list[i].needs_homed && !C.homed ? COL_AMBER : COL_DIM2, tag);
		int ks = macro_key_of(list[i].name);
		if (ks >= 0) { char kb[40]; snprintf(kb, sizeof kb, "Run, jog pane: F5 + %s", macro_key_name(ks)); gfx_text_r(fb, &font_12, x + w - 14, y + 19, COL_CYAN, kb); }
	}
	if (nlist == 0) gfx_text(fb, &font_16, x + 14, top + 32, COL_AMBER, "No macros found - see below how to add them");
	/* how to add your own */
	int hy = bot - 92;
	gfx_coral(fb, x + 8, hy - 12, w - 16);
	char b[256];
	snprintf(b, sizeof b, "Your own macros: put .nc files in %.120s (on the controller: the CNCDISK network share, folder \"macros\").",
		macro_dir_user[0] ? macro_dir_user : "<programs>/macros");
	gfx_text_fit(fb, &font_12, x + 14, hy, w - 28, COL_TXT, b);
	gfx_text_fit(fb, &font_12, x + 14, hy + 18, w - 28, COL_DIM,
		"Plain G-code. Optional first lines: (name: ...)  (info: ...)  (needs: homed). Values filled in at Start: {jog.safe_z} or any setting key,");
	gfx_text_fit(fb, &font_12, x + 14, hy + 34, w - 28, COL_DIM,
		"{machine.x} {work.z} (position), {max:work.z,jog.safe_z}. The package's own macro-*.nc files live in the app folder and come with each update.");
	gfx_text_fit(fb, &font_12, x + 14, hy + 50, w - 28, COL_DIM2, "Details and examples: docs/user-manual.md, section Macros.");
}

void macros_sk(sk_t sk[7])
{
	bool none = U.macro < 0 || U.macro >= nlist;          /* nothing under the cursor */
	if (assign && !none) {                               /* the keys of the Run page's jog pane, F5 mode */
		static char lab[MACRO_KEYS][16], sub[MACRO_KEYS][24];
		const char *nm = list[U.macro].name;
		for (int s = 0; s < MACRO_KEYS; s++) {
			bool own = macro_keys[s][0] && !strcasecmp(macro_keys[s], nm);
			snprintf(lab[s], sizeof lab[s], "Assign to %s", macro_key_name(s));
			if (own) snprintf(sub[s], sizeof sub[s], "this one: take off");
			else snprintf(sub[s], sizeof sub[s], "%.20s", macro_keys[s][0] ? macro_keys[s] : "free");
			sk[s == 4 ? 5 : s] = (sk_t){ lab[s], sub[s], own ? COL_CYAN : macro_keys[s][0] ? COL_AMBER : 0 };
		}
		sk[4] = (sk_t){ "Key", "F5 = back", 0, 1 };
		return;
	}
	sk[0] = (sk_t){ "Arm", "→ Run page", 0, none ? SK_OFF : ui_sk_macro() };
	static char k2[24];
	int ks = U.macro >= 0 && U.macro < nlist ? macro_key_of(list[U.macro].name) : -1;
	if (ks >= 0) snprintf(k2, sizeof k2, "now: F5 + %s", macro_key_name(ks)); else snprintf(k2, sizeof k2, "now: no key");
	sk[4] = (sk_t){ "Key", k2, ks >= 0 ? COL_CYAN : 0, none ? SK_OFF : 0 };
	sk[3] = (sk_t){ "Rescan", "folders" };
}

/* F5 Key, then F1-F4 or F6: the selected macro on that key (Run page, jog pane, F5 then that
 * key runs it; user 2026-11-08). A key holds one macro and a macro has one key. It was F2
 * stepping the macro from key to key, and every step threw out the macro that held the key
 * it passed (owner 2026-12-10): now only the key that is chosen changes hands */
static void assign_key(int slot)
{
	const char *nm = list[U.macro].name, *kn = macro_key_name(slot);
	int cur = macro_key_of(nm);
	char was[48];
	snprintf(was, sizeof was, "%s", macro_keys[slot]);
	if (cur >= 0) macro_keys[cur][0] = 0;
	if (cur != slot) snprintf(macro_keys[slot], sizeof macro_keys[slot], "%s", nm);
	if (macro_keys_save()) { ctl_toast(true, "Could not save the macro keys"); return; }
	if (cur == slot) ctl_toast(false, "%s taken off %s: it has no key now", nm, kn);
	else if (was[0]) ctl_toast(false, "%s is on %s now (Run, jog pane: F5 then %s). %s has no key any more", nm, kn, kn, was);
	else ctl_toast(false, "%s is on %s now (Run page, jog pane: F5, then %s)", nm, kn, kn);
}


void macros_key(pkey_t k, bool sh)
{
	if (nlist < 0) macros_scan();
	bool none = U.macro < 0 || U.macro >= nlist;
	if (assign) {                                       /* a key is being chosen */
		int slot = k == K_F6 ? 4 : k >= K_F1 && k <= K_F4 ? (int)(k - K_F1) : -1;
		assign = false;
		if (slot >= 0 && !none) assign_key(slot);
		if (slot >= 0 || k == K_F5) return;                /* F5 again: nothing assigned */
	}
	if (k == K_F5) {
		if (none) { ctl_toast(true, "No macro selected"); return; }
		assign = true;
		return;
	}
	if (k == K_YP) { U.macro = CLAMP(U.macro - 1, 0, nlist > 0 ? nlist - 1 : 0); return; }
	if (k == K_YM) { U.macro = CLAMP(U.macro + 1, 0, nlist > 0 ? nlist - 1 : 0); return; }
	if (k == K_F4) { macros_scan(); ctl_toast(false, "%d macros", nlist); return; }
	if (k != K_F1 && k != K_SEL && k != K_ENTER) return;
	if (U.macro < 0 || U.macro >= nlist) return;
	arg_t a = { .path = list[U.macro].path };
	if (act(C_MACRO, &a, SRC_PANEL) && C.macro_on) U.screen = SCR_RUN;   /* armed: Start runs it there */
}
