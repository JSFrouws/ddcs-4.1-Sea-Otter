/* UI against the controller: key routing, screens, editor, pendant; every screen is
 * rendered headless and written to build/snapshots/NN_name.ppm for a visual check. */
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <glob.h>
#include <utime.h>
#include "t.h"
#include "ui/ui.h"
#include "core/macro.h"
#include "sim/fpga_sim.h"
#include "hal/display.h"
#include "net/api_message.h"

static fb_t fb;
extern const char *UI_SRC_DIRS[3];

static void snap(const char *name)
{
	ui_render(&fb);
	mkdir("snapshots", 0755);
	char path[128];
	snprintf(path, sizeof path, "snapshots/%s.ppm", name);
	FILE *f = fopen(path, "wb");
	if (!f) return;
	fprintf(f, "P6\n%d %d\n255\n", SCR_W, SCR_H);
	for (int i = 0; i < SCR_W * SCR_H; i++) {
		uint16_t v = fb.px[i];
		unsigned char c[3] = { (unsigned char)((v >> 8) & 0xF8), (unsigned char)((v >> 3) & 0xFC), (unsigned char)((v << 3) & 0xF8) };
		fwrite(c, 1, 3, f);
	}
	fclose(f);
}

static void keys(const pkey_t *k, int n) { for (int i = 0; i < n; i++) ui_key(k[i]); }

/* Every soft key that is drawn blank or greyed out - every screen, pane and layer, in the
 * state the machine is in now: a press changes nothing (settings, work data, macro keys, the
 * machine). Owner 2026-12-10: a blank F1 on Settings still saved. Returns the keys pressed */
static int walk_dead_keys(mstate_t want)
{
	int pressed = 0, pane0[SCR__N];
	scr_t s0 = U.screen;
	memcpy(pane0, U.pane, sizeof pane0);
	for (int s = 0; s < SCR__N; s++) for (int pane = 0; pane < ui_npanes((scr_t)s); pane++) for (int sh = 0; sh < 2; sh++) {
		U.screen = (scr_t)s; U.pane[s] = pane; U.shift = sh; U.rjmode = 0;
		ui_render(&fb);
		if (U.screen != (scr_t)s || ui_pane() != pane) continue;   /* not to be had in this state */
		sk_t sk[7];
		memcpy(sk, ui_sk_shown, sizeof sk);
		for (int i = 0; i < 7; i++) {
			if (sk[i].label && sk[i].on != SK_OFF) continue;
			static settings_t set0; static workdata_t wd0; static char mk0[sizeof macro_keys];
			memcpy(&set0, &SET, sizeof SET); memcpy(&wd0, &WD, sizeof WD); memcpy(mk0, macro_keys, sizeof mk0);
			int armed = C.armed, resume = C.resume_line, done = C.work_done, line = U.prog_line;
			bool sp = C.spindle, mo = C.macro_on, ld = C.prog.loaded; int co = C.coolant;
			C.msg[0] = 0;
			U.screen = (scr_t)s; U.pane[s] = pane; U.shift = sh;
			ui_key((pkey_t)(K_F1 + i));
			bool same = !memcmp(&set0, &SET, sizeof SET) && !memcmp(&wd0, &WD, sizeof WD) && !memcmp(mk0, macro_keys, sizeof mk0) &&
				C.m == want && C.armed == armed && C.resume_line == resume && C.work_done == done && U.prog_line == line &&
				C.spindle == sp && C.macro_on == mo && C.prog.loaded == ld && C.coolant == co &&
				U.screen == (scr_t)s && !U.ed.on && !U.pagesel && !U.wcssel && !U.homesel && !set_asking() &&
				!strstr(C.msg, "saved") && !strstr(C.msg, "Exported");
			if (!same) printf("  dead key acted: state %d screen %d pane %d shift %d F%d (%s) msg '%s'\n", want, s, pane, sh, i + 1, sk[i].label ? sk[i].label : "blank", C.msg);
			CHECK(same);
			U.ed.on = false;
			pressed++;
		}
	}
	U.screen = s0; memcpy(U.pane, pane0, sizeof pane0); U.shift = false; U.rjmode = 0; C.msg[0] = 0;
	return pressed;
}

void test_ui(void)
{
	/* the boot logo: the committed placeholder loads (1024 x 600, 24-bit BMP, the vendor's
	 * format), anything else is refused and leaves the screen alone */
	{
		display_t d;
		display_open(&d, NULL);
		CHECK(display_logo(&d, "../install/usb/ddcsv4/logo.bmp"));
		int colours = 0;                                         /* a picture, not a blank screen */
		for (int i = 1; i < SCR_W * SCR_H && colours < 50; i += 997) colours += d.front[i] != d.front[i - 1];
		CHECK(colours >= 50);
		CHECK(d.frame_no == 1);
		display_logo_caption(&d, "Starting…", "Sea Otter test");   /* the start script's splash */
		CHECK(d.frame_no == 2);
		{
			mkdir("snapshots", 0755);
			FILE *sf = fopen("snapshots/00a_boot_splash.ppm", "wb");
			if (sf) {
				fprintf(sf, "P6\n%d %d\n255\n", SCR_W, SCR_H);
				for (int i = 0; i < SCR_W * SCR_H; i++) {
					uint16_t v = d.back.px[i];
					unsigned char c[3] = { (unsigned char)((v >> 8) & 0xF8), (unsigned char)((v >> 3) & 0xFC), (unsigned char)((v << 3) & 0xF8) };
					fwrite(c, 1, 3, sf);
				}
				fclose(sf);
			}
		}
		FILE *f = fopen("not_a_logo.bmp", "wb");
		if (f) { fputs("BM this is not a 1024x600 bitmap", f); fclose(f); }
		CHECK(!display_logo(&d, "not_a_logo.bmp"));
		CHECK(!display_logo(&d, "missing.bmp"));
		CHECK(d.frame_no == 2);
		remove("not_a_logo.bmp");
		free(d.back.px); free(d.front);
	}

	SUITE("ui");
	fx_reset();
	SET.spindle_delay = 0;
	ui_init();
	fb.w = SCR_W; fb.h = SCR_H; fb.px = calloc(SCR_W * SCR_H, 2);
	const char *prog = "(demo part)\nG21 G90 G54\nG0 Z5\nG0 X0 Y0\nM3 S12000\nG1 Z-2 F300\nG1 X40 F900\nG2 X60 Y20 I0 J20\nG1 Y40\nG3 X40 Y60 I-20 J0\n"
		"G1 X0\nG1 Y0\nG0 Z5\nG81 X70 Y10 Z-6 R2 F200\nX70 Y30\nX70 Y50\nG80\nM5\nM30\n";
	/* no program: the listing says so, Enter doesn't invent a resume line */
	U.view.iso = true; snap("00_run_no_program");
	ui_key(K_TAB); ui_key(K_ENTER);
	CHECK(C.resume_line < 0 && strstr(C.msg, "No program"));
	ui_key(K_TAB); U.view.iso = false;
	arg_t a = { .path = "demo.nc", .text = prog, .len = strlen(prog) };
	act(C_LOAD, &a, SRC_PANEL);
	snap("01_run_idle");

	/* Mode -> Jog, the side strip and the touch-off ALT layer */
	ui_key(K_MODE);
	CHECK(U.screen == SCR_JOG);
	SET.edge_dia = 12;
	ui_key(K_SHIFT);
	snap("02_jog_alt_touchoff");
	ui_key(K_XP);                                    /* touch-off X+ -> -6, Shift stays lit */
	CHECK_NEAR(ctl_work(AX_X), -6, 1e-9);
	CHECK(U.shift);
	ui_key(K_XP);                                    /* same key again -> 0, Shift still lit (user 2026-11-02) */
	CHECK_NEAR(ctl_work(AX_X), 0, 1e-9);
	CHECK(U.shift);
	ui_key(K_SHIFT);                                 /* off by hand */
	CHECK(!U.shift);

	/* the jog setup pane + digit editor: 0.00, two left, Y+ -> 100.00; Y- would give 900 */
	ui_key(K_TAB);
	CHECK(ui_pane() == 1);
	U.jog_field = 0;
	SET.edge_dia = 0;
	ui_key(K_ENTER);
	CHECK(U.ed.on);
	pkey_t e1[] = { K_XM, K_XM, K_YP };
	keys(e1, 3);
	snap("03_digit_editor");
	ui_key(K_ENTER);
	CHECK_NEAR(SET.edge_dia, 50, 1e-9);              /* clamped to the setting's max (50) */
	ui_key(K_ENTER);
	pkey_t e2[] = { K_XM, K_YM, K_ENTER };            /* 50.00 -> tens digit 5-1 = 4 -> 40.00 */
	keys(e2, 3);
	CHECK_NEAR(SET.edge_dia, 40, 1e-9);
	/* a value that may be negative: X- past a leading zero reaches the sign, Modify flips it */
	{
		static double got; got = 0;
		void cb(double v, int c) { (void)c; got = v; }
		ui_editor_open("WCS test", 12.345, 3, "mm", 3, 99999, true, false, cb, 0);
		snap("03b_editor_greyed_keys");
		pkey_t s1[] = { K_XM, K_XM, K_XM, K_YP, K_ENTER };      /* cursor 2 -> 1 -> 0 (a '0') -> sign; flip */
		keys(s1, 5);
		CHECK_NEAR(got, -12.345, 1e-9);
		ui_editor_open("WCS test", -5, 3, "mm", 3, 99999, true, false, cb, 0);
		ui_key(K_MOD); ui_key(K_ENTER);
		CHECK_NEAR(got, 5, 1e-9);
		ui_editor_open("Edge", 3, 2, "mm", 2, 50, false, false, cb, 0);
		ui_key(K_MOD); ui_key(K_ENTER);
		CHECK_NEAR(got, 3, 1e-9);                                  /* no sign where it can't be negative */
	}
	ui_key(K_TAB);

	/* jog keys move the machine; Mode back to Run; start -> Mode refuses Jog */
	double y0 = C.mo.pos[AX_Y];
	ui_key(K_YP); ui_key_release(K_YP);                      /* a press: one step (0.5 mm) */
	fx_until_idle(5000);
	CHECK_NEAR(C.mo.pos[AX_Y], y0 + 0.5, 1e-9);
	ui_key(K_MODE);
	CHECK(U.screen == SCR_RUN);
	ui_key(K_F1);
	CHECK(C.m == M_RUN);
	fx_run(1500);
	snap("04_run_running");
	ui_key(K_MODE);
	CHECK(U.screen == SCR_RUN);                      /* jog locked while running */
	ui_key(K_F7);                                    /* the screen menu: still usable while running */
	CHECK(U.pagesel && U.screen == SCR_RUN);
	snap("04b_page_menu_running");
	ui_key(K_F4);                                    /* Files sits above View */
	CHECK(U.screen == SCR_FILES && !U.pagesel);
	ui_key(K_YP);                                    /* nothing directional happens */
	CHECK(C.m == M_RUN);
	ui_key(K_F7); ui_key(K_F2);                      /* F2 = Pause on every screen while moving, menu or not */
	CHECK(C.m == M_HOLD && U.screen == SCR_FILES);
	ui_key(K_F2);                                    /* on hold F2 is Stop: the run ends */
	CHECK(C.m == M_IDLE);
	fx_until_idle(5000);                             /* Reset decelerates before it flushes */
	snap("05_files");

	/* the screen menu: F1 Run, F2 Macros, F3 Tools, F4 Files, F5 Work, F6 Settings */
	ui_key(K_F7); CHECK(U.pagesel);
	snap("05b_page_menu");
	ui_key(K_F7); CHECK(!U.pagesel && U.screen == SCR_FILES);       /* Page R again closes it */
	ui_key(K_F7); ui_key(K_YP); CHECK(!U.pagesel && U.screen == SCR_FILES);   /* any key closes it */
	ui_key(K_F7); ui_key(K_F5); CHECK(U.screen == SCR_WORK); snap("06_work");
	ui_key(K_F7); ui_key(K_F3); CHECK(U.screen == SCR_TOOLS); snap("07_tools");
	ui_key(K_SHIFT); ui_key(K_F7); CHECK(U.screen == SCR_WORK);     /* Shift + Page R = last screen */
	ui_key(K_SHIFT); ui_key(K_F7); CHECK(U.screen == SCR_TOOLS);
	ui_key(K_F7); ui_key(K_F2); CHECK(U.screen == SCR_MACROS); snap("07b_macros");
	{                                                 /* Enter arms the macro and goes to Run */
		char keep[128]; snprintf(keep, sizeof keep, "%s", C.prog.name);
		U.macro = 0; ui_key(K_ENTER);
		CHECK(U.screen == SCR_RUN && C.macro_on && ui_banner_h() > 0);
		snap("07c_macro_armed");
		ui_key(K_F3);                                 /* Reset cancels: the program is back */
		CHECK(!C.macro_on && !strcmp(C.prog.name, keep));
		U.screen = SCR_MACROS;
	}
	ui_key(K_F7); ui_key(K_F6); CHECK(U.screen == SCR_SETTINGS); snap("08_settings");
	ui_key(K_F6); CHECK(U.screen == SCR_IO); snap("08f_io");      /* Settings F6: the I/O overview */
	ui_key(K_F6); CHECK(U.screen == SCR_SETTINGS);
	for (int g = 0; SETTING_GROUPS[g]; g++) if (!strcmp(SETTING_GROUPS[g], "API")) U.grp = g;
	U.pane[SCR_SETTINGS] = 1; U.item = 0; snap("08g_settings_api");
	for (int i = 0; i < NSETTINGS; i++) {                           /* F5: every setting has a hint */
		const char *h = setting_hint(SETTINGS[i].key);
		if (!h) printf("  no hint for %s\n", SETTINGS[i].key);
		CHECK(h && strlen(h) > 20);
	}
	ui_key(K_F5); U.item = 1; snap("08h_settings_hint");
	for (int i = 0; i < 40; i++) ui_key(K_YM);                     /* to the bottom: the back line clears the notes */
	snap("08i_settings_api_bottom");
	ui_key(K_F5); U.pane[SCR_SETTINGS] = 0; U.grp = 0;
	ui_key(K_F7); ui_key(K_F1); CHECK(U.screen == SCR_RUN);
	/* Shift: second functions on F1-F6 (Run) */
	ui_key(K_SHIFT); snap("08c_run_shift");
	{
		int w0 = WD.active;
		ui_key(K_F2); CHECK(U.wcssel && !U.shift);                      /* Shift + F2: F1-F6 = G54-G59 */
		snap("08k_wcs_menu");
		ui_key(K_F3); CHECK(WD.active == w0 && !U.wcssel);               /* F3 = G56: not in the job (only G54 is) - refused (2026-11-02) */
		WD.wcs[2].job = true;
		ui_key(K_SHIFT); ui_key(K_F2); ui_key(K_F3); CHECK(WD.active == 2 && !U.wcssel);   /* in the job: taken */
		WD.wcs[2].job = false;
		U.pane[SCR_RUN] = 0; ui_key(K_SEL); CHECK(U.wcssel);             /* A+ opens it too */
		ui_key(K_CANCEL); CHECK(!U.wcssel && WD.active == 2);
		/* the drawing follows: a program switching to G55 itself, then another active offset */
		{
			wcs_t k0 = WD.wcs[0], k1 = WD.wcs[1];
			WD.active = 0; WD.wcs[1] = WD.wcs[0]; WD.wcs[1].off[AX_X] += 60; WD.wcs[1].job = false;
			const char *wp = "G21 G90 G54\nG0 Z5\nG0 X0 Y0\nG1 Z-1 F300\nG1 X20\nG0 Z5\nG55\nG0 X0 Y0\nG1 Z-1\nG1 Y20\nG0 Z5\nM30\n";
			arg_t wl = { .path = "two-wcs.nc", .text = wp, .len = strlen(wp) };
			act(C_LOAD, &wl, SRC_PANEL);
			CHECK(C.prog.pv_wcs0 == 0 && C.prog.multi_wcs);     /* it switches G54 -> G55 itself */
			{ settings_t dd; settings_defaults(&dd); CHECK(dd.job_order == 0); }
			U.view.iso = false; snap("08l_program_g55_inside");
			WD.active = 1; snap("08m_same_active_g55");        /* the same picture, seen from G55 */
			WD.wcs[0] = k0; WD.wcs[1] = k1;
		}
		WD.active = w0;
		/* Shift + F5: go to a line, with the program's sections / retracts listed beside it */
		const char *sp = "(header)\nG21 G90\n(Op 1 - face)\nG0 Z10\nG0 X0 Y0\nG1 Z-1 F300\nG1 X20\nG0 Z10\n(Op 2 - pocket)\nG0 X30\nG1 Z-2\nG1 Y20\nG0 Z10\nM30\n";
		char keep[128]; snprintf(keep, sizeof keep, "%s", C.prog.name);
		arg_t sl = { .path = "sections.nc", .text = sp, .len = strlen(sp) };
		act(C_LOAD, &sl, SRC_PANEL);
		CHECK(C.prog.goto_sections && C.prog.ngoto == 2 && C.prog.goto_line[0] == 2 && C.prog.goto_line[1] == 8);
		U.prog_line = 8;
		ui_key(K_SHIFT); ui_key(K_F5);
		CHECK(U.ed.on && U.goto_list);
		{                                                  /* user 2026-10-25: X picked on the pendant while the editor is up: */
			double x0 = C.mo.pos[AX_X];                    /* the wheel edits the number, nothing moves */
			pendant_t q = { .held = true, .axis = AX_X, .mult = 1 };
			char before[12]; memcpy(before, U.ed.d, sizeof before);
			ui_pendant(&q, 0); ui_pendant(&q, -8);
			fx_run(300);
			CHECK_NEAR(C.mo.pos[AX_X], x0, 1e-9);
			CHECK(memcmp(before, U.ed.d, sizeof before) != 0 && ui_pend_axis() == -1);
			q.held = false; ui_pendant(&q, 0);
			memcpy(U.ed.d, before, sizeof before);
		}
		snap("08d_goto_line");
		ui_key(K_ENTER);                                   /* line 9 = "(Op 2 - pocket)" */
		CHECK(!U.ed.on && C.resume_line == 8);
		/* not running: the lines before the picked one turn orange, a dot marks where it leads */
		CHECK(ui_pick_line() == 8);
		U.pane[SCR_RUN] = 0; CHECK(ui_pick_line() == 8);              /* the resume point, pane or not */
		U.view.iso = true; snap("08j_pick_orange_dot"); U.view.iso = false; U.pane[SCR_RUN] = 1;
		/* back to line 1 only with a second Reset */
		ui_key(K_F3); CHECK(C.resume_line == 8 && C.rewind_ask);
		snap("08e_rewind_asks");
		ui_key(K_YP); CHECK(C.resume_line == 8 && !C.rewind_ask);   /* any other key: stays */
		ui_key(K_F3); ui_key(K_F3); CHECK(C.resume_line == -1 && C.work_done == -1);
		/* without sections: the retracts to the most used safe height */
		const char *rp = "G21 G90\nG0 Z10\nG0 X0 Y0\nG1 Z-1 F300\nG1 X20\nG0 Z10\nG0 X30\nG1 Z-2\nG0 Z10\nG0 X40\nG1 Z-1\nG0 Z3\nM30\n";
		arg_t rl = { .path = "retracts.nc", .text = rp, .len = strlen(rp) };
		act(C_LOAD, &rl, SRC_PANEL);
		CHECK(!C.prog.goto_sections && C.prog.ngoto == 3 && C.prog.goto_line[0] == 1 && C.prog.goto_line[1] == 5 && C.prog.goto_line[2] == 8 && fabsf(C.prog.goto_z - 10) < 1e-4);
		arg_t back = { .path = "demo.nc", .text = prog, .len = strlen(prog) };
		act(C_LOAD, &back, SRC_PANEL);
		(void)keep;
		U.view.zoom = 3; ui_key(K_SHIFT); ui_key(K_F4); CHECK(U.view.zoom == 1);
		U.pane[SCR_RUN] = 0;
	}
	U.view.iso = U.view.saver = false;
	ui_key(K_F4);
	CHECK(U.view.iso && !U.view.saver);
	/* ISO: the arrows move the view (the camera), it doesn't turn (user 2026-11-08) */
	ui_key(K_XP); ui_key(K_XP); ui_key(K_YM);
	CHECK(U.view.yaw == -30 && U.view.pitch == 32 && U.view.panx == -80 && U.view.pany == 40);
	snap("09_iso_panned");
	U.view.panx = U.view.pany = 0;
	/* F4 cycles 2D -> ISO -> CPU saver -> 2D; an E-stop or limit brings ISO back */
	ui_key(K_F4); CHECK(U.view.saver && !U.view.iso); snap("09b_cpu_saver");
	ui_key(K_F4); CHECK(!U.view.saver && !U.view.iso);
	ui_key(K_F4); ui_key(K_F4); CHECK(U.view.saver);
	ui_render(&fb); C.m = M_ESTOP; ui_render(&fb); C.m = M_IDLE; ui_render(&fb);
	CHECK(!U.view.saver && U.view.iso);
	snap("10_iso");

	/* settings: decimals change what the DRO shows */
	U.screen = SCR_SETTINGS; U.pane[SCR_SETTINGS] = 1; U.grp = 0; U.item = 0;
	ui_key(K_XP);                                    /* nothing happens until editing starts */
	CHECK(SET.pos_dec == 3);
	ui_key(K_MOD);                                   /* start inline edit (= a pendant quick press) */
	ui_key(K_XP);                                    /* 0.000 -> 0.0 (cycles), not applied yet */
	CHECK(SET.pos_dec == 3);
	ui_key(K_ENTER);                                 /* accept */
	CHECK(SET.pos_dec == 1);
	ui_key(K_MOD); ui_key(K_XP); ui_key(K_CANCEL);   /* Cancel discards */
	CHECK(SET.pos_dec == 1);
	/* past either end: an orange "back to the groups" position that does NOT leave the group
	 * by itself - one step back returns to the list, Enter there goes to the categories */
	U.item = 0; ui_key(K_YP);
	CHECK(ui_pane() == 1 && U.item == -1);
	snap("08a_settings_back_top");
	ui_key(K_YP); CHECK(ui_pane() == 1 && U.item == -1);            /* stays, doesn't wrap */
	ui_key(K_YM); CHECK(ui_pane() == 1 && U.item == 0);             /* back into the list */
	ui_key(K_YP); ui_key(K_ENTER);
	CHECK(ui_pane() == 0);
	ui_key(K_ENTER); U.item = 0;
	int last = -1;
	for (int i = 0; i < 40; i++) { ui_key(K_YM); if (U.item == last) break; last = U.item; }
	CHECK(ui_pane() == 1 && U.item > 0);                            /* scrolled to the bottom, still in the group */
	snap("08b_settings_back_bottom");
	ui_key(K_YP); CHECK(ui_pane() == 1 && U.item == last - 1);      /* the last real item again */
	ui_key(K_YM); ui_key(K_SEL);                                    /* a quick press on the back line */
	CHECK(ui_pane() == 0);
	char b[32]; fmt_pos(b, sizeof b, -12.3456);
	CHECK(!strcmp(b, "−12.3"));
	SET.pos_dec = 3;

	/* pendant: wheel without hold navigates, hold+wheel changes, a quick press is Enter */
	U.screen = SCR_SETTINGS; U.pane[SCR_SETTINGS] = 0; U.grp = 0;
	pendant_t pd = { .axis = -1, .mult = 1 };
	/* raw counts as the real pendant gives them: clockwise (numbers up) counts DOWN */
	ui_pendant(&pd, -4);                             /* one detent clockwise = next item */
	CHECK(U.grp == 1);
	pd.held = true;
	ui_pendant(&pd, 0);
	pd.held = false;
	ui_pendant(&pd, 0);                              /* quick press -> Enter -> values pane */
	CHECK(ui_pane() == 1);
	U.screen = SCR_RUN; U.pane[SCR_RUN] = 1;
	act(C_START, NULL, SRC_PANEL);
	pd.held = true; pd.mult = 1;
	ui_pendant(&pd, 8);                              /* running: hold + wheel counter-clockwise = feed - */
	CHECK(C.mo.feed_ov == 96 && rapid_override(C.mo.feed_ov) == 96);   /* 2 % per detent */
	{                                                /* X100 changes no override (owner: no 10 % feed steps); X10 = spindle */
		int m0 = C.pend.mult, s0 = C.mo.spin_ov;
		C.pend.mult = 100; pd.mult = 100;
		ui_pendant(&pd, 8); ui_pendant(&pd, -40);
		CHECK(C.mo.feed_ov == 96 && C.mo.spin_ov == s0);
		C.pend.mult = 10; pd.mult = 10;
		ui_pendant(&pd, -8);
		CHECK(C.mo.feed_ov == 96 && C.mo.spin_ov == s0 + 4);
		ui_pendant(&pd, 8);
		CHECK(C.mo.spin_ov == s0);
		C.pend.mult = 1; pd.mult = 1;
		ui_pendant(&pd, -4);                         /* X1 still the feed, 2 % a click */
		CHECK(C.mo.feed_ov == 98);
		ui_pendant(&pd, 4);
		CHECK(C.mo.feed_ov == 96);
		C.pend.mult = m0;
	}
	{	/* running: the axis switch picks the override - X feed, Y spindle, Z rapid (owner 2026-12-19) */
		int f0 = C.mo.feed_ov, s0 = C.mo.spin_ov;
		double p0[NAXES]; memcpy(p0, C.mo.pos, sizeof p0);
		CHECK(ui_ov_mode() && !C.mo.rapid_free);
		pd.axis = 0; C.pend.axis = 0; C.pend.held = true;
		ui_pendant(&pd, -4);
		CHECK(C.mo.feed_ov == f0 + 2 && motion_rapid_ov(&C.mo) == f0 + 2 && ui_pend_ov() == 0);
		pd.axis = 1; C.pend.axis = 1;
		ui_pendant(&pd, -4);
		CHECK(C.mo.spin_ov == s0 + 2 && C.mo.feed_ov == f0 + 2 && ui_pend_ov() == 1);
		pd.axis = 2; C.pend.axis = 2;
		ui_pendant(&pd, 8);                          /* rapid down 4 %: on its own */
		CHECK(C.mo.rapid_free && motion_rapid_ov(&C.mo) == f0 - 2 && C.mo.feed_ov == f0 + 2 && ui_pend_ov() == 2);
		ui_render(&fb); snap("run-override-rapid-free");
		pd.axis = 0; C.pend.axis = 0;
		ui_pendant(&pd, 4);                          /* the feed alone */
		CHECK(C.mo.feed_ov == f0 && motion_rapid_ov(&C.mo) == f0 - 2);
		pd.axis = 2; C.pend.axis = 2;
		ui_pendant(&pd, -4);                         /* rapid back to the feed's value: linked again */
		CHECK(!C.mo.rapid_free && motion_rapid_ov(&C.mo) == f0);
		pd.axis = 3; C.pend.axis = 3;
		ui_pendant(&pd, -8);                         /* the 4th position: nothing, and never a jog */
		CHECK(C.mo.feed_ov == f0 && C.mo.spin_ov == s0 + 2 && !C.mo.rapid_free);
		pd.axis = 1; C.pend.axis = 1; ui_pendant(&pd, 4);
		CHECK(C.mo.spin_ov == s0);
		ui_render(&fb); snap("run-override-linked");
		pd.axis = -1; C.pend.axis = -1; C.pend.held = false;
	}
	pd.axis = 0;
	double x0 = C.mo.pos[AX_X];
	ui_pendant(&pd, 40);                             /* X selected while running: refused */
	fx_run(50);
	CHECK(C.m == M_RUN);
	(void)x0;
	act(C_STOP, NULL, SRC_PANEL);
	fx_until_idle(5000);
	pd.held = false; pd.axis = -1;
	ui_pendant(&pd, 0);

	/* jog screen, step "continuous": the wheel never presses a jog key (it once started a Y
	 * jog that never stopped), the axis switch picks the pane, the picked axis gets a diamond */
	{
		U.screen = SCR_JOG; U.pane[SCR_JOG] = 0; U.step = NJOG_STEPS - 1;   /* continuous */
		double p0[NAXES]; memcpy(p0, C.mo.pos, sizeof p0);
		pendant_t q = { .axis = -1, .mult = 1 };
		ui_pendant(&q, -8);                              /* not held: nothing moves */
		q.held = true; ui_pendant(&q, 0);
		CHECK(ui_pane() == 1);                           /* held, switch OFF: the setup pane */
		ui_pendant(&q, -8); ui_pendant(&q, 8);           /* changes setup fields, never jogs */
		U.pane[SCR_JOG] = 0;
		ui_pendant(&q, -8); ui_pendant(&q, 8);           /* even on the jog pane: nothing */
		fx_run(300);
		CHECK(!motion_jogging(&C.mo) && motion_idle(&C.mo));
		for (int a = 0; a < NAXES; a++) CHECK_NEAR(C.mo.pos[a], p0[a], 1e-9);
		q.axis = AX_Y; ui_pendant(&q, 0);                /* Y picked: jog pane, diamond */
		CHECK(ui_pane() == 0);
		C.pend = q; snap("12a_jog_pendant_axis");
		{                                                /* Run: the same tint; a JOB part G55 gets its own small axes */
			wcs_t keep = WD.wcs[1];
			memcpy(WD.wcs[1].off, WD.wcs[0].off, sizeof WD.wcs[1].off); WD.wcs[1].off[AX_X] += 90; WD.wcs[1].off[AX_Y] += 10;
			bool j0 = WD.wcs[0].job; WD.wcs[0].job = WD.wcs[1].job = true;
			U.screen = SCR_RUN; U.view.iso = false; U.view.saver = false; snap("12b_run_pendant_axis_job");
			U.view.iso = true; snap("12c_run_iso_job");
			/* every JOB part drawn; a resume point on G55 colours G54's whole section as done */
			int act0 = WD.active;
			C.resume_line = -1; WD.active = 1; U.pane[SCR_RUN] = 0;
			snap("12e_job_g55_active");                     /* G55 active, no pick: G54 counts as done */
			C.resume_line = 6; C.job_idx = 1;
			snap("12d_job_parts_pick");
			ui_key(K_TAB); ui_key(K_MOD); CHECK(C.job_idx == 0 && WD.active == 0); ui_key(K_MOD); CHECK(C.job_idx == 1 && WD.active == 1); ui_key(K_TAB);
			WD.active = act0;
			C.resume_line = -1; C.job_idx = -1;
			WD.wcs[1] = keep; WD.wcs[0].job = j0; U.view.iso = false; U.screen = SCR_JOG;
		}
		C.pend = (pendant_t){ .axis = -1 };
		q.held = false; q.axis = -1; ui_pendant(&q, 0);
		/* a continuous jog stops on any other key, and touch-off waits for a standstill */
		ui_key(K_YP); fx_run(100);
		CHECK(C.mo.jog[AX_Y] == 1);
		ui_key(K_XP); fx_run(100);                       /* a second jog key adds its axis (2026-11-02) */
		CHECK(C.mo.jog[AX_Y] == 1 && C.mo.jog[AX_X] == 1 && C.mo.jv[AX_X] > 0 && C.mo.jv[AX_Y] > 0);
		ui_key_release(K_XP); fx_run(300);
		CHECK(C.mo.jog[AX_Y] == 1 && !C.mo.jog[AX_X]);   /* X released, Y goes on */
		ui_key(K_SHIFT); ui_key(K_XM);
		CHECK(!motion_jogging(&C.mo));
		fx_run(20);
		CHECK(can(C_TOUCHOFF, &(arg_t){ .axis = AX_X, .dir = -1 }, SRC_PANEL) != NULL || motion_idle(&C.mo));
		fx_until_idle(5000);
		U.shift = false; U.step = 2; U.screen = SCR_RUN;
	}

	/* clockwise jogs the selected axis positive (it was reversed, as in the vendor app) */
	double xj = C.mo.pos[AX_X];
	pd.held = true; pd.axis = AX_X; pd.mult = 100;
	ui_pendant(&pd, -40);                            /* 10 detents clockwise, x100 = +1.0 mm */
	fx_until_idle(5000);
	CHECK_NEAR(C.mo.pos[AX_X] - xj, 1.0, 1e-6);
	pd.held = false; pd.axis = -1;
	ui_pendant(&pd, 0);

	/* drives off: Reset turns them on from any screen, and the banner says why */
	U.screen = SCR_FILES;
	act(C_DRIVES_OFF, NULL, SRC_API);
	CHECK(C.m == M_OFF && strstr(C.stop_cause, "API"));
	snap("12_drives_off");
	ui_key(K_F3);
	CHECK(C.m == M_IDLE);
	U.screen = SCR_RUN;

	/* E-stop + limit banners */
	SIM.ext_estop = true; fx_run(30); snap("11_estop"); SIM.ext_estop = false; fx_run(30);
	act(C_DRIVES_ON, NULL, SRC_PANEL);
	CHECK(C.m == M_IDLE);

	/* tool change by hand: the banner, Mode -> Jog allowed, F1 asks, Enter goes */
	{
		const char *tp = "G21 G90 G54\nG0 X5 Y5\nG1 Z-1 F600\nG0 Z3\nT4 M6\nG0 X20\nM30\n";
		arg_t ld = { .path = "two-tools.nc", .text = tp, .len = strlen(tp) };
		act(C_LOAD, &ld, SRC_PANEL);
		WD.loaded_tool = 1; WD.tool[3].dia = 6;
		U.screen = SCR_RUN;
		ui_key(K_F1);
		for (int i = 0; i < 6000 && C.m == M_RUN; i++) fx_run(10);
		CHECK(C.m == M_TOOL);
		snap("13_tool_change");
		ui_key(K_MODE); CHECK(U.screen == SCR_JOG);
		ui_key(K_MODE);
		ui_key(K_F1); CHECK(C.tc_confirm && C.m == M_TOOL);
		snap("13b_tool_back_prompt");
		ui_key(K_ENTER); CHECK(C.m == M_RUN && WD.loaded_tool == 4);
		fx_until_idle(30000);
		CHECK(C.m == M_IDLE);
	}
	/* a start puts the Run page on the toolpath pane and the listing follows the running line
	 * (owner: a resume line had just been picked in the Program pane, and the listing stayed on
	 * it while the machine ran on): panel F1, a start over the API, F1 on Hold, after a tool change */
	{
		static char lp[4096];
		int o = snprintf(lp, sizeof lp, "G21 G90 G54\nG0 X10 Y10\n");
		for (int i = 0; i < 220; i++) o += snprintf(lp + o, sizeof lp - o, "G1 X%d F900\n", i & 1 ? 10 : 11);
		snprintf(lp + o, sizeof lp - o, "M30\n");
		arg_t ld = { .path = "long.nc", .text = lp, .len = strlen(lp) };
		const uint16_t curc = RGB(0x17, 0x4a, 0x78);            /* the running line's bar */
		int armed0 = C.armed;
		bool rs0 = SET.remote_start;
		SET.remote_start = true;                                /* the API may start (off by default) */
		bool iso0 = U.view.iso, sav0 = U.view.saver;
		C.armed = ARM_RUN; U.view.iso = false; U.view.saver = false;
		for (int via = 0; via < 2; via++) {                     /* 0 = panel F1, 1 = the API's start */
			act(C_LOAD, &ld, SRC_PANEL);
			CHECK(C.load_ok && C.prog.nlines > 220);
			U.screen = SCR_RUN; U.pane[SCR_RUN] = 0;
			ui_render(&fb);
			ui_key(K_TAB); CHECK(ui_pane() == 1);               /* the Program pane has the focus, on the start line */
			U.prog_line = 0;
			ui_render(&fb);
			if (via == 0) ui_key(K_F1); else CHECK(act(C_START, NULL, SRC_API));
			CHECK(C.m == M_RUN);
			for (int i = 0; i < 6000 && C.m == M_RUN && ctl_cur_line() < 80; i++) fx_run(10);
			CHECK(C.m == M_RUN && ctl_cur_line() >= 80);
			ui_render(&fb);
			CHECK(ui_pane() == 0);                              /* on the toolpath */
			int bar = 0;                                        /* the running line is in the listing */
			for (int y = BODY_Y; y < SCR_H - SK_H; y++) bar += fb.px[y * SCR_W + 312] == curc;
			CHECK(bar >= 10);
			/* Tab reaches the Program pane during the run. It follows the running line; Enter
			 * browses (the listing stays, the arrows scroll), Cancel follows again - and neither
			 * touches the resume point */
			pendant_t q = { .held = true, .axis = -1, .mult = 1 };
			int rl0 = C.resume_line, f0 = C.mo.feed_ov;
			ui_key(K_TAB); CHECK(ui_pane() == 1 && run_following());
			ui_key(K_YM); ui_key(K_XP); CHECK(U.prog_line == 0);   /* following: the arrows do nothing */
			ui_render(&fb);
			bar = 0;
			for (int y = BODY_Y; y < SCR_H - SK_H; y++) bar += fb.px[y * SCR_W + 312] == curc;
			CHECK(bar >= 10);                                   /* still on the running line */
			if (via == 0) snap("13c_run_listing_follows");
			ui_pendant(&q, 0); C.pend.mult = 1;
			ui_pendant(&q, -4);                                 /* following: the wheel is the feed override */
			CHECK(C.mo.feed_ov == f0 + 2 && U.prog_line == 0);
			ui_pendant(&q, 4);
			CHECK(C.mo.feed_ov == f0);
			ui_key(K_ENTER);                                    /* browse, from the running line */
			CHECK(U.run_nav && !run_following() && U.prog_line >= 80 && C.resume_line == rl0);
			int at = U.prog_line;
			ui_key(K_YP); CHECK(U.prog_line == at - 1);
			ui_key(K_XM); CHECK(U.prog_line == at - 11);
			ui_key(K_ENTER); ui_key(K_SEL);
			CHECK(U.run_nav && U.prog_line == at - 11 && C.resume_line == rl0 && C.m == M_RUN);
			C.pend.mult = 10;
			ui_pendant(&q, -4);                                 /* browsing: the wheel scrolls, no override */
			CHECK(U.prog_line == at - 1 && C.mo.feed_ov == f0 && C.mo.spin_ov == 100);
			C.pend.mult = 1;
			ui_pendant(&q, 4);
			CHECK(U.prog_line == at - 2 && C.mo.feed_ov == f0);
			for (int i = 0; i < 6000 && C.m == M_RUN && ctl_cur_line() < at + 30; i++) fx_run(10);
			CHECK(C.m == M_RUN && ctl_cur_line() >= at + 30);
			ui_render(&fb);
			bar = 0;
			for (int y = BODY_Y; y < SCR_H - SK_H; y++) bar += fb.px[y * SCR_W + 312] == curc;
			CHECK(bar == 0 && U.prog_line == at - 2);           /* the listing stayed, the run went on */
			if (via == 0) snap("13d_run_listing_browsing");
			ui_key(K_CANCEL);                                   /* back to the running line */
			CHECK(run_following() && ui_pane() == 1 && C.resume_line == rl0);
			ui_render(&fb);
			bar = 0;
			for (int y = BODY_Y; y < SCR_H - SK_H; y++) bar += fb.px[y * SCR_W + 312] == curc;
			CHECK(bar >= 10);
			ui_key(K_ENTER); ui_key(K_TAB); ui_key(K_TAB);      /* tabbing away and back in: following again */
			CHECK(ui_pane() == 1 && run_following());
			/* on Hold the pane browses by itself, from the line the run stopped on; the wheel
			 * scrolls there; Start puts the focus back on the toolpath, following */
			ui_key(K_F2);
			for (int i = 0; i < 2000 && C.m != M_HOLD; i++) fx_run(10);
			CHECK(C.m == M_HOLD);
			ui_render(&fb);
			CHECK(ui_pane() == 1 && !run_following() && U.prog_line == ctl_cur_line());
			at = U.prog_line;
			q.held = true; ui_pendant(&q, 0); C.pend.mult = 1;
			ui_pendant(&q, -4);
			CHECK(U.prog_line == at + 1 && C.mo.feed_ov == f0);
			q.held = false; ui_pendant(&q, 0);
			ui_key(K_YP); CHECK(U.prog_line == at);
			ui_key(K_TAB); CHECK(ui_pane() == 0);               /* the jog pane stays closed */
			ui_key(K_TAB); CHECK(ui_pane() == 1);
			fx_run(500); U.prog_line = ctl_cur_line(); ui_render(&fb);   /* the cursor on the line it goes on from */
			if (via == 0) ui_key(K_F1); else CHECK(act(C_START, NULL, SRC_API));
			CHECK(C.m == M_RUN);
			ui_render(&fb);
			CHECK(ui_pane() == 0 && !U.run_nav);
			ui_key(K_TAB); CHECK(ui_pane() == 1 && run_following());
			ui_key(K_TAB); CHECK(ui_pane() == 0);
			act(C_STOP, NULL, SRC_PANEL);
			fx_until_idle(5000);
			CHECK(C.m == M_IDLE);
			ui_render(&fb);
			ui_key(K_TAB); CHECK(ui_pane() == 1);               /* stopped: Program and Jog open again */
			ui_key(K_TAB); CHECK(ui_pane() == 2);
			U.pane[SCR_RUN] = 0; U.rjmode = 0;
			C.resume_line = -1; C.work_done = -1;
		}
		/* after a tool change: the Program pane had the focus at the change */
		const char *tp = "G21 G90 G54\nG0 X5 Y5\nG1 X6 F600\nT4 M6\nG1 X20 F300\nG1 X5\nM30\n";
		arg_t l2 = { .path = "two-tools.nc", .text = tp, .len = strlen(tp) };
		act(C_LOAD, &l2, SRC_PANEL);
		WD.loaded_tool = 1;
		U.screen = SCR_RUN; U.pane[SCR_RUN] = 0;
		ui_key(K_F1);
		for (int i = 0; i < 6000 && C.m == M_RUN; i++) fx_run(10);
		CHECK(C.m == M_TOOL);
		ui_render(&fb);
		ui_key(K_TAB); CHECK(ui_pane() == 1);
		ui_key(K_F1); CHECK(C.tc_confirm && C.m == M_TOOL);
		ui_key(K_ENTER); CHECK(C.m == M_RUN);
		ui_render(&fb);
		CHECK(ui_pane() == 0);
		fx_until_idle(30000);
		CHECK(C.m == M_IDLE);
		/* A pause while browsing leaves the pane, the mode and the picked line where they are
		 * (owner, on the machine: browsing far from the running line in a TryCut, Pause, and the
		 * page went back to the stopped line). Cancel is the way back, not Pause. */
		{
			C.armed = ARM_TRYCUT;
			act(C_LOAD, &ld, SRC_PANEL);
			U.screen = SCR_RUN; U.pane[SCR_RUN] = 0; U.prog_line = 0;
			ui_render(&fb);
			/* Start and Pause show which one can be pressed: idle = Start lit, Pause greyed out */
			CHECK(!strcmp(ui_sk_shown[0].label, "Start") && ui_sk_shown[0].on != SK_OFF);
			CHECK(!strcmp(ui_sk_shown[1].label, "Pause") && ui_sk_shown[1].on == SK_OFF);
			ui_key(K_F2); CHECK(C.m == M_IDLE && strstr(C.msg, "Nothing to pause"));
			/* idle: the arm key can be pressed, and Tab reaches all three panes */
			CHECK(!strcmp(ui_sk_shown[4].label, "TryCut") && ui_sk_shown[4].on != SK_OFF);
			CHECK(ui_pane_count() == 3 && ui_pane_pos() == 0 && ui_pane_step(1) == 1 && ui_pane_step(-1) == 2);
			/* a remote start counting down: the arming stays what was asked for */
			C.countdown = 3; ui_render(&fb);
			CHECK(!strcmp(ui_sk_shown[2].label, "Stop") && !strcmp(ui_sk_shown[2].sub, "cancel start"));
			CHECK(ui_sk_shown[4].on == SK_OFF);
			ui_key(K_F5); CHECK(C.armed == ARM_TRYCUT && strstr(C.msg, "counting down"));
			C.countdown = 0;
			/* Shift colours a key only when it changes it; a Shift key that would be refused is
			 * greyed out. Idle, a program loaded: every Run key has a second function */
			C.msg[0] = 0; ui_render(&fb); snap("14a_run_idle");
			CHECK(ui_sk_alt == 0);
			U.shift = true; ui_render(&fb); snap("14b_run_idle_shift");
			CHECK(ui_sk_alt == 0x7f);
			CHECK(!strcmp(ui_sk_shown[4].label, "Goto line") && ui_sk_shown[4].on != SK_OFF);
			CHECK(!strcmp(ui_sk_shown[5].label, "Coolant") && (ui_sk_shown[5].on == SK_OFF) == !SET.out_flood);
			U.screen = SCR_SETTINGS; ui_render(&fb);            /* a page without second functions: only F7 changes */
			CHECK(ui_sk_alt == 0x58);                           /* and F4, F5: the factory reset, the restore */
			U.screen = SCR_JOG; ui_render(&fb);                 /* Jog: Home and Drives stay what they are */
			CHECK(!(ui_sk_alt & 1) && !(ui_sk_alt & 4) && (ui_sk_alt & 2) && (ui_sk_alt & 0x20));
			/* Jog: F5 walks through the work offsets, the same way with Shift (so the key is not
			 * orange there); the matrix in the bottom-right pane shows all of them. The setup pane
			 * has three fields, none of them the WCS */
			CHECK(!(ui_sk_alt & 0x10) && !strcmp(ui_sk_shown[4].label, "WCS"));
			{
				int w0 = WD.active;
				U.shift = false; ui_key(K_F5); CHECK(WD.active == (w0 + 1) % NWCS && strstr(C.msg, "Touch-off now sets"));
				U.shift = true; ui_key(K_F5); CHECK(WD.active == (w0 + 2) % NWCS);
				for (int i = 0; i < NWCS - 2; i++) ui_key(K_F5);
				CHECK(WD.active == w0);                             /* round once */
				U.pane[SCR_JOG] = 1; U.jog_field = 0;
				for (int i = 0; i < 5; i++) ui_key(K_YM);
				CHECK(U.jog_field == 2);
				ui_key(K_YP); CHECK(U.jog_field == 1);
				U.jog_field = 2; ui_key(K_XP); CHECK(WD.active == w0);
				U.jog_field = 0; U.pane[SCR_JOG] = 0;
				WD.active = 2; C.msg[0] = 0; ui_render(&fb); snap("18a_jog_wcs_matrix");
				WD.active = w0; workdata_save(C.wd_path); C.msg[0] = 0;
			}
			U.screen = SCR_RUN; U.shift = false;
			ui_key(K_F1);
			CHECK(C.m == M_RUN && C.run_mode == ARM_TRYCUT);
			ui_render(&fb);                                     /* running: the other way round */
			CHECK(!strcmp(ui_sk_shown[0].label, "Start") && ui_sk_shown[0].on == SK_OFF);
			CHECK(!strcmp(ui_sk_shown[1].label, "Pause") && ui_sk_shown[1].on != SK_OFF);
			ui_key(K_F1); CHECK(C.m == M_RUN && strstr(C.msg, "Already running"));
			/* running: the arm key is refused, so it is greyed out; Tab reaches two panes, and the
			 * TAB label counts those (1/2, 2/2), not the jog pane it skips */
			CHECK(!strcmp(ui_sk_shown[4].label, "TryCut") && ui_sk_shown[4].on == SK_OFF);
			ui_key(K_F5); CHECK(C.armed == ARM_TRYCUT && strstr(C.msg, "Arming can only change while idle"));
			CHECK(ui_pane_count() == 2 && ui_pane_pos() == 0 && ui_pane_step(1) == 1 && ui_pane_step(-1) == 1);
			U.pane[SCR_RUN] = 1;
			CHECK(ui_pane_count() == 2 && ui_pane_pos() == 1 && ui_pane_step(1) == 0);
			U.pane[SCR_RUN] = 0;
			/* the other pages while it runs: the table keys are refused ("In job", "Clear"), a
			 * file does not load, the WCS menu does not open - all greyed out, all still say why */
			U.screen = SCR_WORK; U.pane[SCR_WORK] = 0; ui_render(&fb); snap("16a_work_running");
			CHECK(!strcmp(ui_sk_shown[3].label, "In job") && ui_sk_shown[3].on == SK_OFF);
			CHECK(!ui_sk_shown[4].label);                       /* Clear is on the Shift layer */
			CHECK(!strcmp(ui_sk_shown[5].label, "Probe") && ui_sk_shown[5].on != SK_OFF);
			C.msg[0] = 0; ui_key(K_F4); CHECK(strstr(C.msg, "Program running"));
			U.shift = true; ui_render(&fb);
			CHECK(!strcmp(ui_sk_shown[3].label, "Job") && ui_sk_shown[3].on == SK_OFF);
			CHECK(!strcmp(ui_sk_shown[4].label, "Clear") && ui_sk_shown[4].on == SK_OFF && !strcmp(ui_sk_shown[1].label, "Pause"));
			C.msg[0] = 0; ui_key(K_F5); CHECK(!ui_asking() && strstr(C.msg, "Program running"));
			U.shift = true;
			U.shift = false;
			U.screen = SCR_RUN; U.pane[SCR_RUN] = 0;
			C.msg[0] = 0; ui_key(K_SEL); CHECK(!U.wcssel && strstr(C.msg, "Change the WCS when idle"));
			C.msg[0] = 0; ui_render(&fb);
			/* running, with Shift: Start, Pause and Reset stay what they are (not orange), View
			 * changes, Goto line is greyed out and still says why */
			C.msg[0] = 0; ui_render(&fb); snap("14c_run_running");
			U.shift = true; ui_render(&fb); snap("14d_run_running_shift");
			CHECK(!(ui_sk_alt & 2) && !(ui_sk_alt & 4) && (ui_sk_alt & 8) && (ui_sk_alt & 0x40));
			CHECK(ui_sk_shown[0].on == SK_OFF && !strcmp(ui_sk_shown[1].label, "Pause") && ui_sk_shown[2].on == SK_OFF);
			CHECK(!strcmp(ui_sk_shown[4].label, "Goto line") && ui_sk_shown[4].on == SK_OFF);
			ui_key(K_F5);                                       /* Shift + F5 */
			CHECK(!U.ed.on && C.m == M_RUN && strstr(C.msg, "Stop the program before choosing a line"));
			CHECK(!U.shift);
			for (int i = 0; i < 9000 && C.m == M_RUN && ctl_cur_line() < 150; i++) { fx_run(10); if (i % 10 == 0) ui_render(&fb); }
			CHECK(C.m == M_RUN && ctl_cur_line() >= 150);
			ui_render(&fb);
			ui_key(K_TAB); ui_key(K_ENTER);
			CHECK(ui_pane() == 1 && U.run_nav);
			pendant_t q = { .held = true, .axis = -1, .mult = 100 };
			ui_pendant(&q, 0); C.pend.mult = 100;
			ui_pendant(&q, 4);                                  /* X100: a hundred lines back */
			q.held = false; ui_pendant(&q, 0);
			for (int i = 0; i < 3; i++) ui_key(K_XM);
			int at = U.prog_line;
			CHECK(at < ctl_cur_line() - 100 && at > 0);
			ui_render(&fb);
			ui_key(K_F2);                                       /* Pause */
			bool stay = true, held = false;
			for (int i = 0; i < 300; i++) {
				fx_run(10); ui_render(&fb);
				stay = stay && ui_pane() == 1 && U.prog_line == at && U.run_nav && (C.m == M_HOLD || C.m == M_RUN);
				held = held || C.m == M_HOLD;
			}
			CHECK(held && C.m == M_HOLD);
			CHECK(stay);
			CHECK(ui_pane() == 1 && U.prog_line == at && !run_following());
			int bar = 0;                                        /* the stopped line is not what is shown */
			for (int y = BODY_Y; y < SCR_H - SK_H; y++) bar += fb.px[y * SCR_W + 312] == curc;
			CHECK(bar == 0);
			snap("13e_pause_while_browsing");
			CHECK(!strcmp(ui_sk_shown[0].label, "Start") && ui_sk_shown[0].on != SK_OFF);   /* on hold: both lit */
			CHECK(!strcmp(ui_sk_shown[1].label, "Stop") && ui_sk_shown[1].on != SK_OFF);
			/* on hold the arm key is refused too (owner, on the machine), and the Program pane is
			 * pane 2 of 2 */
			CHECK(!strcmp(ui_sk_shown[4].label, "TryCut") && ui_sk_shown[4].on == SK_OFF);
			CHECK(ui_pane_count() == 2 && ui_pane_pos() == 1 && ui_pane_step(1) == 0);
			/* on hold, with Shift: Start, Stop and Reset are the same keys; Goto line greyed out */
			C.msg[0] = 0; ui_render(&fb); snap("14e_run_hold");
			U.shift = true; ui_render(&fb); snap("14f_run_hold_shift");
			CHECK(!(ui_sk_alt & 1) && !(ui_sk_alt & 2) && !(ui_sk_alt & 4) && (ui_sk_alt & 8));
			CHECK(!strcmp(ui_sk_shown[0].label, "Start") && ui_sk_shown[0].on != SK_OFF);
			CHECK(!strcmp(ui_sk_shown[4].label, "Goto line") && ui_sk_shown[4].on == SK_OFF);
			ui_key(K_F5);
			CHECK(!U.ed.on && C.m == M_HOLD && U.prog_line == at && strstr(C.msg, "Stop the program before choosing a line"));
			ui_render(&fb);
			ui_key(K_YM); CHECK(U.prog_line == at + 1);         /* still browsing */

			/* TryCut: the spindle key is the operator's, on hold and running (M3 / M5 do nothing
			 * there); over the API it stays refused */
			CHECK(!C.spindle && ui_spindle_sk().on != SK_OFF);
			ui_key(K_F6); CHECK(C.spindle && C.m == M_HOLD);
			ui_key(K_F6); CHECK(!C.spindle);
			ui_key(K_F6); CHECK(C.spindle);
			CHECK(can(C_SPINDLE, NULL, SRC_API) != NULL);
			ui_key(K_F1);                                       /* Start: on, the spindle stays as set */
			CHECK(C.m == M_RUN && C.spindle);
			/* ... and the browsing survives the Start (owner: Pause, then Start, took him off the
			 * line he was reading): same pane, still browsing, same line */
			for (int i = 0; i < 100; i++) { fx_run(10); ui_render(&fb); }
			CHECK(C.m == M_RUN && ui_pane() == 1 && U.run_nav && !run_following() && U.prog_line == at + 1);
			bar = 0;
			for (int y = BODY_Y; y < SCR_H - SK_H; y++) bar += fb.px[y * SCR_W + 312] == curc;
			CHECK(bar == 0);
			ui_key(K_CANCEL);                                   /* Cancel: back to the running line */
			CHECK(ui_pane() == 1 && run_following());
			/* paused while following, the cursor not moved: Start goes to the toolpath */
			ui_key(K_F2);
			for (int i = 0; i < 60; i++) { fx_run(10); ui_render(&fb); }
			CHECK(C.m == M_HOLD && ui_pane() == 1 && U.prog_line == ctl_cur_line());
			ui_key(K_F1);
			CHECK(C.m == M_RUN);
			ui_render(&fb);
			CHECK(ui_pane() == 0 && !U.run_nav);
			/* paused on the toolpath, tabbed to the Program pane, the cursor moved away: Start
			 * stays there, browsing on that line */
			ui_key(K_F2);
			for (int i = 0; i < 60; i++) { fx_run(10); ui_render(&fb); }
			CHECK(C.m == M_HOLD && ui_pane() == 0);
			ui_key(K_TAB);
			CHECK(ui_pane() == 1 && U.prog_line == ctl_cur_line());
			ui_key(K_XM); ui_key(K_XM); ui_key(K_YP);
			int at2 = U.prog_line;
			CHECK(at2 == ctl_cur_line() - 21);
			ui_key(K_ENTER);                                    /* on hold: refused, and nothing moves */
			CHECK(C.m == M_HOLD && U.prog_line == at2 && strstr(C.msg, "Stop the program before choosing"));
			ui_key(K_F1);
			CHECK(C.m == M_RUN);
			for (int i = 0; i < 50; i++) { fx_run(10); ui_render(&fb); }
			CHECK(ui_pane() == 1 && U.run_nav && U.prog_line == at2);
			ui_key(K_CANCEL);
			CHECK(run_following());
			ui_key(K_TAB); CHECK(ui_pane() == 0);
			ui_key(K_F6); CHECK(!C.spindle && C.m == M_RUN);
			ui_key(K_F6); CHECK(C.spindle && ui_spindle_sk().on != SK_OFF);

			/* Reset does not stop a running program: Pause comes first */
			int ln = ctl_cur_line();
			CHECK(run_reset_locked());
			ui_key(K_F3);
			CHECK(C.m == M_RUN && strstr(C.msg, "Pause first (F2)") && !C.rewind_ask);
			for (int i = 0; i < 2000 && C.m == M_RUN && ctl_cur_line() < ln + 5; i++) fx_run(10);
			CHECK(C.m == M_RUN && ctl_cur_line() >= ln + 5 && C.spindle);   /* it ran on */
			/* on hold: Reset asks for line 1 straight away, any other key drops the question;
			 * F2 is Stop there - IDLE, the resume point at the stopped line, the spindle off */
			ui_key(K_F2);
			for (int i = 0; i < 300 && C.m != M_HOLD; i++) fx_run(10);
			CHECK(C.m == M_HOLD && !run_reset_locked() && run_reset_rewinds());
			ui_key(K_F3);
			CHECK(C.m == M_HOLD && run_rewind_asking() && strstr(C.msg, "go back to line 1"));
			ui_render(&fb);
			snap("13f_hold_reset_asks");
			ui_key(K_XP);
			CHECK(C.m == M_HOLD && !C.rewind_ask);
			ln = ctl_cur_line();
			ui_key(K_F2);
			CHECK(C.m == M_IDLE && C.resume_line == ln && ln > 150 && !C.spindle);
			fx_until_idle(5000);
			/* ... and Reset twice on hold ends the run at line 1 */
			U.pane[SCR_RUN] = 0;
			ui_key(K_F1);
			CHECK(C.m == M_RUN);
			for (int i = 0; i < 9000 && C.m == M_RUN && ctl_cur_line() < ln + 3; i++) fx_run(10);
			ui_key(K_F6); CHECK(C.spindle);
			ui_key(K_F2);
			for (int i = 0; i < 300 && C.m != M_HOLD; i++) fx_run(10);
			CHECK(C.m == M_HOLD);
			ui_key(K_F3); CHECK(C.m == M_HOLD && run_rewind_asking());
			ui_key(K_F3);
			CHECK(C.m == M_IDLE && C.resume_line == -1 && C.work_done == -1 && U.prog_line == 0 && !C.spindle);
			fx_until_idle(5000);

			/* a spindle switched on by hand goes off when the TryCut finishes, and on an E-stop */
			const char *sp = "G21 G90 G54\nG0 X10 Y10\nM3 S9000\nG1 X12 F900\nG1 X10\nM5\nG1 X12\nM30\n";
			arg_t l3 = { .path = "short.nc", .text = sp, .len = strlen(sp) };
			act(C_LOAD, &l3, SRC_PANEL);
			ui_key(K_F1);
			CHECK(C.m == M_RUN && !C.spindle);
			ui_key(K_F6); CHECK(C.spindle);
			fx_until_idle(60000);
			CHECK(C.m == M_IDLE && !C.spindle && C.work_done == C.prog.nlines - 1);
			C.work_done = -1;
			ui_key(K_F1);
			CHECK(C.m == M_RUN);
			ui_key(K_F6); CHECK(C.spindle);
			SIM.ext_estop = true; fx_run(30);
			CHECK(C.m == M_ESTOP && !C.spindle);
			CHECK(ui_spindle_sk().on == SK_OFF);                /* nothing to switch in an E-stop: greyed out */
			SIM.ext_estop = false; fx_run(30);
			act(C_DRIVES_ON, NULL, SRC_PANEL);
			fx_until_idle(5000);
			CHECK(C.m == M_IDLE);
			C.resume_line = -1; C.work_done = -1;

			/* a fresh start always goes to the toolpath, following - also with the Program pane's
			 * cursor on another line (owner 2026-12-10); only a Start from Hold may stay browsing */
			act(C_LOAD, &ld, SRC_PANEL);
			U.pane[SCR_RUN] = 1; U.prog_line = 40;
			ui_render(&fb);
			ui_key(K_F1);
			CHECK(C.m == M_RUN && ui_pane() == 0 && !U.run_nav && run_following());
			ui_key(K_F2); fx_run(300); ui_key(K_F2);
			CHECK(C.m == M_IDLE);
			fx_until_idle(5000);
			U.pane[SCR_RUN] = 1; U.prog_line = 40;
			ui_key(K_SEL);
			CHECK(C.resume_line == 40);
			ui_key(K_F1);
			CHECK(C.m == M_RUN && ui_pane() == 0 && !U.run_nav);
			ui_key(K_F2); fx_run(300); ui_key(K_F2);
			CHECK(C.m == M_IDLE);
			fx_until_idle(5000);
			C.resume_line = -1; C.work_done = -1; U.prog_line = 0;

			/* a real run: the key cannot switch the spindle, running or on hold, and says why */
			C.armed = ARM_RUN;
			act(C_LOAD, &ld, SRC_PANEL);
			ui_key(K_F1);
			CHECK(C.m == M_RUN && C.run_mode == ARM_RUN);
			C.spindle = true;                                   /* as after the program's M3 */
			CHECK(ui_spindle_sk().on == SK_OFF);
			ui_key(K_F6);
			CHECK(C.spindle && strstr(C.msg, "The program controls the spindle"));
			ui_render(&fb);
			snap("13g_run_reset_spindle_off_keys");
			ui_key(K_F2);
			for (int i = 0; i < 300 && C.m != M_HOLD; i++) fx_run(10);
			CHECK(C.m == M_HOLD);
			ui_key(K_F6);
			CHECK(C.spindle && strstr(C.msg, "The program controls the spindle") && ui_spindle_sk().on == SK_OFF);
			ui_render(&fb);
			snap("13h_hold_stop_key");
			ui_key(K_F2);                                       /* Stop */
			CHECK(C.m == M_IDLE && !C.spindle);
			fx_until_idle(5000);
			CHECK(ui_spindle_sk().on != SK_OFF);                /* stopped: the key is free again */
			ui_key(K_F6); CHECK(C.spindle);
			ui_key(K_F6); CHECK(!C.spindle);
			/* stopped, in the Program pane: Cancel goes to the line Start begins from (the resume
			 * point, else line 1); already on it, Cancel clears the resume point as before */
			act(C_LOAD, &ld, SRC_PANEL);
			U.pane[SCR_RUN] = 1; C.resume_line = 120; U.prog_line = 30;
			ui_render(&fb); snap("15a_stopped_cancel_hint");
			ui_key(K_CANCEL);
			CHECK(U.prog_line == 120 && C.resume_line == 120 && strstr(C.msg, "Line 121"));
			ui_render(&fb); snap("15b_stopped_on_resume_line");
			ui_key(K_CANCEL);
			CHECK(U.prog_line == 120 && C.resume_line == -1 && strstr(C.msg, "Resume point cleared"));
			ui_key(K_CANCEL);
			CHECK(U.prog_line == 0 && C.resume_line == -1 && strstr(C.msg, "Line 1:"));
			C.msg[0] = 0;
			ui_key(K_CANCEL);                                   /* on line 1, nothing to clear */
			CHECK(U.prog_line == 0 && C.resume_line == -1 && !C.msg[0]);
			C.resume_line = -1; C.work_done = -1;
			U.pane[SCR_RUN] = 0; U.rjmode = 0;
			/* Greyed-out keys follow can(): what a press would be refused for is drawn greyed out,
			 * on every page. Stopped and idle first: nothing on Run or Jog is */
			fx_until_idle(5000);
			ui_render(&fb);
			CHECK(ui_sk_shown[0].on != SK_OFF && ui_sk_shown[4].on != SK_OFF && ui_pane_count() == 3);
			U.screen = SCR_JOG; U.pane[SCR_JOG] = 0; ui_render(&fb);
			CHECK(!strcmp(ui_sk_shown[0].label, "Home") && ui_sk_shown[0].on != SK_OFF);
			CHECK(!strcmp(ui_sk_shown[1].label, "Goto 0") && (ui_sk_shown[1].on == SK_OFF) == !!can(C_GOTOZERO, NULL, SRC_PANEL));
			CHECK(ui_sk_shown[2].on != SK_OFF && ui_sk_shown[4].on != SK_OFF && ui_sk_shown[5].on != SK_OFF);
			ui_key(K_F1); CHECK(U.homesel);                     /* the Home menu: an axis without a switch is greyed out */
			ui_render(&fb);
			for (int a = 0; a < NAXES; a++) {
				arg_t h = { .kind = 1, .axis = a };
				CHECK((ui_sk_shown[1 + a].on == SK_OFF) == (!SET.ax[a].enabled || !!can(C_HOME, &h, SRC_PANEL)));
			}
			CHECK(ui_sk_shown[0].on != SK_OFF && ui_sk_shown[5].on == SK_OFF);
			ui_key(K_CANCEL); CHECK(!U.homesel);
			/* drives off: Home, Goto 0 and the spindle are refused; F3 Reset switches them on */
			CHECK(act(C_DRIVES_OFF, NULL, SRC_PANEL) && C.m == M_OFF);
			C.msg[0] = 0; ui_render(&fb); snap("16b_jog_drives_off");
			CHECK(ui_sk_shown[0].on == SK_OFF && ui_sk_shown[1].on == SK_OFF && ui_sk_shown[5].on == SK_OFF);
			CHECK(!strcmp(ui_sk_shown[2].label, "Drives") && ui_sk_shown[2].on != SK_OFF);   /* F3: drives on */
			CHECK(ui_sk_shown[3].on != SK_OFF && ui_sk_shown[4].on != SK_OFF);   /* Step and WCS still work */
			ui_key(K_F1); CHECK(!U.homesel && strstr(C.msg, "Drives are off"));
			U.shift = true; ui_render(&fb);
			CHECK(!strcmp(ui_sk_shown[1].label, "Safe Z") && ui_sk_shown[1].on == SK_OFF);
			U.shift = false;
			U.screen = SCR_RUN; U.pane[SCR_RUN] = 0; C.msg[0] = 0; ui_render(&fb); snap("16c_run_drives_off");
			CHECK(!strcmp(ui_sk_shown[0].label, "Start") && ui_sk_shown[0].on == SK_OFF);
			CHECK(!strcmp(ui_sk_shown[4].label, "TryCut") && ui_sk_shown[4].on != SK_OFF);   /* arming is free */
			CHECK(ui_sk_shown[5].on == SK_OFF);
			ui_key(K_F1); CHECK(C.m == M_OFF && strstr(C.msg, "Drives are off"));
			/* the jog pane there: the modes whose every key is refused do not open */
			U.pane[SCR_RUN] = 2; U.rjmode = 0; ui_render(&fb);
			CHECK(!strcmp(ui_sk_shown[3].label, "Zero axis") && ui_sk_shown[3].on == SK_OFF);
			CHECK(!strcmp(ui_sk_shown[4].label, "Probe·Macro") && ui_sk_shown[4].on == SK_OFF);
			CHECK(!strcmp(ui_sk_shown[5].label, "Outputs") && ui_sk_shown[5].on != SK_OFF);
			C.msg[0] = 0; ui_key(K_F4); CHECK(U.rjmode == 0 && strstr(C.msg, "Drives are off"));
			C.msg[0] = 0; ui_key(K_F5); CHECK(U.rjmode == 0 && strstr(C.msg, "Drives are off"));
			U.pane[SCR_RUN] = 0;
			U.screen = SCR_MACROS; ui_render(&fb);
			CHECK(!strcmp(ui_sk_shown[0].label, "Arm") && ui_sk_shown[0].on == SK_OFF);
			U.screen = SCR_RUN;
			ui_key(K_F3); CHECK(C.m == M_IDLE);                 /* Reset: drives on */
			U.pane[SCR_RUN] = 2; U.rjmode = 0; ui_render(&fb);
			CHECK(ui_sk_shown[3].on != SK_OFF && ui_sk_shown[4].on != SK_OFF);
			ui_key(K_F4); CHECK(U.rjmode == 1);
			ui_key(K_F4); CHECK(U.rjmode == 0);
			U.pane[SCR_RUN] = 0;
			/* E-stop: Reset only says "release it", so it is greyed out as well */
			SIM.ext_estop = true; fx_run(30); ui_render(&fb);
			CHECK(C.m == M_ESTOP && !strcmp(ui_sk_shown[2].label, "E-stop") && ui_sk_shown[2].on == SK_OFF && ui_sk_shown[0].on == SK_OFF);
			SIM.ext_estop = false; fx_run(30);
			CHECK(C.m == M_IDLE);
			/* no program: Start is refused; with Shift too ("from line"), and so is Goto line */
			C.prog.loaded = false; C.msg[0] = 0; ui_render(&fb); snap("16d_run_no_program");
			CHECK(!strcmp(ui_sk_shown[0].label, "Start") && ui_sk_shown[0].on == SK_OFF);
			ui_key(K_F1); CHECK(C.m == M_IDLE && strstr(C.msg, "No program loaded"));
			U.shift = true; ui_render(&fb);
			CHECK(ui_sk_shown[0].on == SK_OFF && ui_sk_shown[4].on == SK_OFF && ui_sk_shown[1].on != SK_OFF);
			U.shift = false;
			C.prog.loaded = true;
			/* keys that do nothing where the cursor is: F1-F5 in the probe list, Edit in the
			 * list of setting categories */
			U.screen = SCR_WORK; U.pane[SCR_WORK] = 1; ui_render(&fb);
			for (int i = 0; i < 5; i++) CHECK(!ui_sk_shown[i].label || ui_sk_shown[i].on == SK_OFF);
			U.pane[SCR_WORK] = 0; ui_render(&fb);
			CHECK(ui_sk_shown[0].on != SK_OFF && !ui_sk_shown[1].label && !ui_sk_shown[4].label);
			/* Work table: "From pos" and "Clear" overwrite an offset. Not on the plain layer (F2 is
			 * Pause elsewhere): Shift + F2 / F5, and they ask, naming the old and the new value */
			{
				wcs_t k0 = WD.wcs[3];
				WD.wcs[3].off[0] = 11; WD.wcs[3].off[1] = 22; WD.wcs[3].off[2] = -3;
				U.wcs_row = 3; U.wcs_col = 1;
				ui_key(K_F2); ui_key(K_F5); ui_key(K_F2);       /* plain: nothing */
				CHECK(!ui_asking() && WD.wcs[3].off[0] == 11 && WD.wcs[3].off[1] == 22 && WD.wcs[3].off[2] == -3);
				U.shift = true; ui_render(&fb);
				CHECK(!strcmp(ui_sk_shown[1].label, "From pos") && !strcmp(ui_sk_shown[4].label, "Clear") && (ui_sk_alt & 2) && (ui_sk_alt & 0x10));
				ui_key(K_F2);
				CHECK(ui_asking() && WD.wcs[3].off[1] == 22);
				ui_render(&fb); snap("19a_work_from_pos_ask");
				for (int i = 0; i < 6; i++) CHECK(!ui_sk_shown[i].label);
				ui_key(K_F2);                                   /* the same key again: no */
				CHECK(!ui_asking() && WD.wcs[3].off[1] == 22 && strstr(C.msg, "Nothing changed"));
				U.shift = true; ui_key(K_F2); ui_key(K_ENTER);  /* yes */
				CHECK(!ui_asking() && WD.wcs[3].off[1] == C.mo.pos[1] && WD.wcs[3].off[0] == 11);
				U.shift = true; ui_key(K_F5);
				CHECK(ui_asking() && WD.wcs[3].off[0] == 11);
				ui_render(&fb); snap("19b_work_clear_ask");
				ui_key(K_CANCEL); CHECK(!ui_asking() && WD.wcs[3].off[0] == 11);
				U.shift = true; ui_key(K_F5); U.screen = SCR_RUN; ui_render(&fb); U.screen = SCR_WORK;   /* goes with the screen */
				CHECK(!ui_asking());
				ui_key(K_ENTER); U.ed.on = false; CHECK(WD.wcs[3].off[0] == 11);
				U.shift = true; ui_key(K_F5); ui_key(K_ENTER);
				CHECK(WD.wcs[3].off[0] == 0 && WD.wcs[3].off[1] == 0 && WD.wcs[3].off[2] == 0 && strstr(C.msg, "G57 cleared"));
				WD.wcs[3] = k0; workdata_save(C.wd_path); U.wcs_row = 0; U.wcs_col = 0; C.msg[0] = 0;
			}
			int sp0 = U.pane[SCR_SETTINGS];
			U.screen = SCR_SETTINGS; U.pane[SCR_SETTINGS] = 0; ui_render(&fb);
			CHECK(!strcmp(ui_sk_shown[2].label, "Edit") && ui_sk_shown[2].on == SK_OFF && ui_sk_shown[0].on != SK_OFF);
			U.pane[SCR_SETTINGS] = sp0;
			U.screen = SCR_RUN; U.pane[SCR_RUN] = 0; C.msg[0] = 0;

			/* Settings (owner 2026-12-10, after every setting went to the factory defaults on one
			 * press of F2, the key that is Pause elsewhere): F2 is nothing there. The reset is
			 * Shift + F4, asks, takes Enter only, and keeps the old settings in a dated file */
			static settings_t keep;
			memcpy(&keep, &SET, sizeof SET);
			SET.ax[0].steps_per_mm = 400;                       /* not the default (2000) */
			static settings_t mine;
			memcpy(&mine, &SET, sizeof SET);
			U.screen = SCR_SETTINGS; U.pane[SCR_SETTINGS] = 1; U.item = 0; ui_render(&fb);
			CHECK(!strcmp(ui_sk_shown[0].label, "Save") && ui_sk_shown[0].on != SK_OFF);
			CHECK(!ui_sk_shown[1].label);                       /* F2: nothing */
			ui_key(K_F2); ui_key(K_F2);
			CHECK(!memcmp(&mine, &SET, sizeof SET) && !set_asking());
			U.shift = true; ui_render(&fb);
			CHECK(!strcmp(ui_sk_shown[3].label, "Factory") && ui_sk_shown[3].on != SK_OFF && (ui_sk_alt & 8));
			/* three presses of three keys: Shift + F4 "Are you sure?", Enter "Are you really sure?",
			 * then (after its first second) Modify. Anything else at either box is "no" */
			ui_key(K_F4);
			CHECK(set_ask_step() == 1 && !memcmp(&mine, &SET, sizeof SET));
			ui_render(&fb); snap("17a_settings_factory_ask");
			for (int i = 0; i < 6; i++) CHECK(!ui_sk_shown[i].label);
			ui_key(K_F2);                                       /* any key but Enter: no */
			CHECK(!set_asking() && !memcmp(&mine, &SET, sizeof SET) && strstr(C.msg, "Nothing reset"));
			static const pkey_t NO1[] = { K_F1, K_F3, K_F4, K_CANCEL, K_SHIFT, K_XP, K_MODE, K_F7, K_MOD, K_SEL, K_TAB };
			for (size_t i = 0; i < ARRAY_LEN(NO1); i++) {
				U.screen = SCR_SETTINGS; U.shift = true; ui_key(K_F4);
				CHECK(set_ask_step() == 1);
				C.msg[0] = 0; ui_key(NO1[i]);
				CHECK(!set_asking() && U.screen == SCR_SETTINGS && !U.pagesel && !memcmp(&mine, &SET, sizeof SET) && strstr(C.msg, "Nothing reset"));
			}
			static const pkey_t NO2[] = { K_F1, K_F2, K_F3, K_F4, K_ENTER, K_CANCEL, K_SHIFT, K_XP, K_MODE, K_F7, K_SEL, K_TAB };
			for (size_t i = 0; i < ARRAY_LEN(NO2); i++) {
				U.screen = SCR_SETTINGS; U.shift = true; ui_key(K_F4); ui_key(K_ENTER);
				CHECK(set_ask_step() == 2);
				fx_run(1100);
				if (i == 0) { ui_render(&fb); snap("17c_settings_factory_ask2"); for (int j = 0; j < 6; j++) CHECK(!ui_sk_shown[j].label); }
				C.msg[0] = 0; ui_key(NO2[i]);
				CHECK(!set_asking() && U.screen == SCR_SETTINGS && !U.pagesel && !memcmp(&mine, &SET, sizeof SET) && strstr(C.msg, "Nothing reset"));
			}
			/* the second box is deaf for its first second: Enter bouncing, or Modify at once, does
			 * nothing - not even "no" */
			U.shift = true; ui_key(K_F4); ui_key(K_ENTER); ui_key(K_ENTER); ui_key(K_MOD); ui_key(K_MOD);
			CHECK(set_ask_step() == 2 && !memcmp(&mine, &SET, sizeof SET));
			fx_run(1100); ui_key(K_CANCEL);
			CHECK(!set_asking() && !memcmp(&mine, &SET, sizeof SET));
			/* hammering one key never resets: Shift + F4 three times, F4, Enter, Modify three times */
			U.pane[SCR_SETTINGS] = 0;
			for (int i = 0; i < 3; i++) { ui_key(K_SHIFT); ui_key(K_F4); fx_run(1100); }
			CHECK(!memcmp(&mine, &SET, sizeof SET));
			ui_key(K_CANCEL); U.shift = false;
			CHECK(!set_asking());
			for (int i = 0; i < 3; i++) { ui_key(K_F4); fx_run(1100); }
			CHECK(!set_asking() && !memcmp(&mine, &SET, sizeof SET));
			U.pane[SCR_SETTINGS] = 0;
			for (int i = 0; i < 3; i++) { ui_key(K_ENTER); fx_run(1100); U.ed.on = false; ui_key(K_CANCEL); U.pane[SCR_SETTINGS] = 0; }
			CHECK(!set_asking() && SET.ax[0].steps_per_mm == 400);
			for (int i = 0; i < 3; i++) { ui_key(K_MOD); fx_run(1100); U.ed.on = false; ui_key(K_CANCEL); U.pane[SCR_SETTINGS] = 0; }
			CHECK(!set_asking() && SET.ax[0].steps_per_mm == 400);
			memcpy(&SET, &mine, sizeof SET);
			U.shift = true; ui_key(K_F4);                       /* a box goes with the screen */
			U.screen = SCR_RUN; ui_render(&fb); U.screen = SCR_SETTINGS; U.pane[SCR_SETTINGS] = 0;
			CHECK(!set_asking());
			U.shift = true; ui_key(K_F4); ui_key(K_ENTER);      /* ... and after 30 s */
			fx_run(31000); ui_render(&fb);
			CHECK(!set_asking());
			ui_key(K_MOD); U.ed.on = false; ui_key(K_CANCEL); U.pane[SCR_SETTINGS] = 0;
			CHECK(SET.ax[0].steps_per_mm == 400);
			memcpy(&SET, &mine, sizeof SET);
			U.item = 0; U.shift = true; ui_key(K_F4); CHECK(set_ask_step() == 1);
			ui_key(K_ENTER); CHECK(set_ask_step() == 2);
			fx_run(1100);
			ui_key(K_MOD);                                      /* yes */
			CHECK(!set_asking() && SET.ax[0].steps_per_mm == 2000 && strstr(C.msg, "before-defaults-"));
			{
				const char *nm = strstr(C.msg, "kept in ");     /* the old settings are in that file */
				char line[128]; bool had = false;
				FILE *bf = nm ? fopen(nm + 8, "r") : NULL;
				CHECK(bf != NULL);
				while (bf && fgets(line, sizeof line, bf)) had = had || !strncasecmp(line, "axis.x.steps=400", 16);
				if (bf) fclose(bf);
				CHECK(had);
				if (nm) remove(nm + 8);
			}
			memcpy(&SET, &keep, sizeof SET); settings_save(C.cfg_path); ctl_apply_axis_config();

			/* Restore (Shift + F5): the dated backups next to the settings file, newest first, with
			 * how many settings differ. Enter asks once; yes saves the current settings first, then
			 * loads the file over the defaults */
			{
				glob_t g;
				char pat[300], b1[300], b2[300], b3[300];
				snprintf(pat, sizeof pat, "%s.before-*", C.cfg_path);
				if (!glob(pat, 0, NULL, &g)) { for (size_t i = 0; i < g.gl_pathc; i++) remove(g.gl_pathv[i]); globfree(&g); }
				/* the fixture sets values a settings file cannot hold (they are limited on load):
				 * start from settings as a file gives them, so that only what the test changes differs */
				settings_save("t_norm.cfg"); settings_defaults(&SET); settings_load("t_norm.cfg"); remove("t_norm.cfg");
				U.screen = SCR_SETTINGS; U.pane[SCR_SETTINGS] = 1; U.item = 0;
				C.msg[0] = 0; U.shift = true; ui_key(K_F5);
				CHECK(strstr(C.msg, "No settings backup found"));
				snprintf(b1, sizeof b1, "%s.before-defaults-20260101-000000", C.cfg_path);
				snprintf(b2, sizeof b2, "%s.before-restore-20260102-000000", C.cfg_path);
				snprintf(b3, sizeof b3, "%s.before-defaults-20260103-000000", C.cfg_path);
				double st0 = SET.ax[0].steps_per_mm, js0 = SET.jog_speed;
				SET.ax[0].steps_per_mm = st0 + 100; SET.jog_speed = js0 + 1; settings_save(b1);   /* oldest: 2 differ, an axis one */
				SET.ax[0].steps_per_mm = st0; settings_save(b2);                                  /* 1 differs */
				SET.jog_speed = js0;
				{ FILE *f = fopen(b3, "w"); if (f) { fprintf(f, "jog.speed=7\nno.such.key=3\n"); fclose(f); } }   /* newest: one key only */
				struct utimbuf u1 = { 1000000, 1000000 }, u2 = { 2000000, 2000000 }, u3 = { 3000000, 3000000 };
				utime(b1, &u1); utime(b2, &u2); utime(b3, &u3);
				static settings_t now;
				memcpy(&now, &SET, sizeof SET);
				U.shift = true; ui_render(&fb);
				CHECK(!strcmp(ui_sk_shown[4].label, "Restore") && ui_sk_shown[4].on != SK_OFF && (ui_sk_alt & 0x10));
				ui_key(K_F5);
				ui_render(&fb); snap("20a_settings_restore_list");
				CHECK(!ui_sk_shown[0].label && !ui_sk_shown[3].label && !strcmp(ui_sk_shown[4].label, "Restore") && ui_sk_shown[4].on == 1);
				ui_key(K_YM);                                   /* the second: saved before a restore, 1 differs */
				ui_key(K_ENTER);
				CHECK(ui_asking() && !memcmp(&now, &SET, sizeof SET));
				ui_render(&fb); snap("20b_settings_restore_ask");
				ui_key(K_F1);                                   /* no */
				CHECK(!ui_asking() && !memcmp(&now, &SET, sizeof SET) && strstr(C.msg, "Nothing changed"));
				ui_key(K_ENTER); ui_key(K_ENTER);               /* yes */
				CHECK(SET.jog_speed == js0 + 1 && SET.ax[0].steps_per_mm == st0);
				CHECK(strstr(C.msg, "1 settings restored") && !strstr(C.msg, "HOME AGAIN") && strstr(C.msg, "before-restore-"));
				{
					const char *nm = strstr(C.msg, "Before: ");   /* the settings from before are in that file */
					char line[128]; bool had = false;
					FILE *bf = nm ? fopen(nm + 8, "r") : NULL;
					CHECK(bf != NULL);
					char want[64]; snprintf(want, sizeof want, "jog.speed=%.6g", js0);
					while (bf && fgets(line, sizeof line, bf)) had = had || !strncmp(line, want, strlen(want));
					if (bf) fclose(bf);
					CHECK(had);
				}
				U.shift = true; ui_key(K_F5);                   /* the oldest (now the last of four): the axis one */
				for (int i = 0; i < 6; i++) ui_key(K_YM);
				ui_key(K_ENTER); ui_key(K_ENTER);
				CHECK(SET.ax[0].steps_per_mm == st0 + 100 && strstr(C.msg, "HOME AGAIN"));
				/* a file with one key and an unknown one: everything else takes its default */
				fx_run(1500);
				utime(b3, &(struct utimbuf){ 4000000000u, 4000000000u });   /* the newest again */
				U.shift = true; ui_key(K_F5); ui_key(K_ENTER); ui_key(K_ENTER);
				CHECK(SET.jog_speed == 7 && SET.ax[0].steps_per_mm == 2000 && strstr(C.msg, "settings restored"));
				/* the list closes with F5, Cancel, and the screen */
				static settings_t then;
				memcpy(&then, &SET, sizeof SET);
				U.shift = true; ui_key(K_F5); ui_key(K_F5); ui_key(K_ENTER); U.ed.on = false; ui_key(K_CANCEL);
				CHECK(!ui_asking() && !memcmp(&then, &SET, sizeof SET));
				if (!glob(pat, 0, NULL, &g)) { CHECK(g.gl_pathc >= 4);   /* b1-b3 and the backups (two in one second share a name) */ for (size_t i = 0; i < g.gl_pathc; i++) remove(g.gl_pathv[i]); globfree(&g); }
				memcpy(&SET, &keep, sizeof SET); settings_save(C.cfg_path); ctl_apply_axis_config();
			}
			U.pane[SCR_SETTINGS] = sp0; U.screen = SCR_RUN; C.msg[0] = 0; C.msg_ms = 0;

			/* the walk: idle, running, on hold. And F1 on Settings is Save in each of them -
			 * greyed out and refused while the program runs, working on hold */
			act(C_LOAD, &ld, SRC_PANEL);
			fx_until_idle(5000);
			U.screen = SCR_RUN; U.pane[SCR_RUN] = 0; U.prog_line = 0; ui_render(&fb);
			{ char mp[300]; snprintf(mp, sizeof mp, "%s.moves", C.wd_path); remove(mp); }   /* Custom moves starts empty */
			CHECK(C.m == M_IDLE && walk_dead_keys(M_IDLE) > 10);
			ui_key(K_F1); fx_run(300); ui_render(&fb);
			CHECK(C.m == M_RUN);
			CHECK(walk_dead_keys(M_RUN) > 20);
			U.screen = SCR_SETTINGS; ui_render(&fb); snap("17b_settings_running");
			CHECK(!strcmp(ui_sk_shown[0].label, "Save") && ui_sk_shown[0].on == SK_OFF);
			CHECK(!strcmp(ui_sk_shown[1].label, "Pause") && !strcmp(ui_sk_shown[2].label, "Stop") && ui_sk_shown[2].on == SK_OFF);
			ui_key(K_F1); CHECK(C.m == M_RUN && strstr(C.msg, "Saving is not possible while a program runs"));
			U.shift = true; ui_render(&fb);
			CHECK(!strcmp(ui_sk_shown[3].label, "Factory") && ui_sk_shown[3].on == SK_OFF);
			ui_key(K_F4); CHECK(!set_asking() && strstr(C.msg, "only while the machine is idle"));
			U.shift = true; ui_render(&fb);
			CHECK(!strcmp(ui_sk_shown[4].label, "Restore") && ui_sk_shown[4].on == SK_OFF);
			C.msg[0] = 0; ui_key(K_F5); ui_render(&fb);
			CHECK(strstr(C.msg, "only while the machine is idle") && !strcmp(ui_sk_shown[4].label, "Hint"));
			ui_key(K_F2);                                       /* Pause, from the Settings screen */
			for (int i = 0; i < 300 && C.m != M_HOLD; i++) fx_run(10);
			fx_run(300); ui_render(&fb);
			CHECK(C.m == M_HOLD && U.screen == SCR_SETTINGS);
			CHECK(!strcmp(ui_sk_shown[0].label, "Save") && ui_sk_shown[0].on != SK_OFF && !strcmp(ui_sk_shown[1].label, "Stop"));
			/* F3 reads what it does: on a paused program it goes back to line 1 - Reset; a macro
			 * armed or a remote start counting down it only stops - Stop */
			CHECK(!strcmp(ui_sk_shown[2].label, "Reset") && strstr(ui_sk_shown[2].sub, "line 1"));
			C.msg[0] = 0; ui_key(K_F1);
			CHECK(C.m == M_HOLD && strstr(C.msg, "Settings saved"));   /* not Start: the run stays on hold */
			U.shift = true; ui_key(K_F4); CHECK(!set_asking());  /* no factory reset under a paused program */
			CHECK(walk_dead_keys(M_HOLD) > 20);
			CHECK(C.m == M_HOLD);
			U.screen = SCR_RUN; U.pane[SCR_RUN] = 0;
			ui_key(K_F2);                                       /* Stop */
			fx_until_idle(5000);
			CHECK(C.m == M_IDLE);
			C.resume_line = -1; C.work_done = -1; U.prog_line = 0; C.msg[0] = 0;
		}
		SET.remote_start = rs0;
		C.armed = armed0; U.view.iso = iso0; U.view.saver = sav0;
		C.resume_line = -1; C.work_done = -1;
	}
	/* HMI message (net/api_message.h): posted over the API, boxed on every screen, Shift+F7
	 * acknowledges it - and only that, not the usual "back to the last screen" */
	{
		char o[1600];
		HMSG.id = 0;
		CHECK(api_message("GET", NULL, o, sizeof o) == 200 && !strcmp(o, "{\"id\":0}"));
		CHECK(api_message("POST", "{\"text\":\"  \"}", o, sizeof o) == 400);
		CHECK(api_message("POST", "{\"button\":\"Go\"}", o, sizeof o) == 400);
		CHECK(api_message("POST", "{\"text\":\"first\"}", o, sizeof o) == 200 && !strcmp(HMSG.button, "OK"));   /* default label */
		unsigned id0 = HMSG.id;
		const char *body = "{\"text\":\"Turn the part over and clamp it on the left fence, the long edge against the stops. "
			"Check that the vise jaw is clear of the \\\"Ø6\\\" drill path before you acknowledge.\\nThen step back from the machine.\","
			"\"button\":\"Part clamped\"}";
		CHECK(api_message("POST", body, o, sizeof o) == 200 && HMSG.id == id0 + 1 && strstr(o, "\"ok\":true"));   /* replaces it */
		CHECK(strchr(HMSG.text, '\n') && strstr(HMSG.text, "\"Ø6\"") && !strcmp(HMSG.button, "Part clamped"));
		CHECK(api_message("GET", NULL, o, sizeof o) == 200 && strstr(o, "\"acked\":false") && strstr(o, "acknowledge.\\nThen") && strstr(o, "\"button\":\"Part clamped\""));
		hmsg_json(o, sizeof o, false);                    /* what /status carries */
		CHECK(strstr(o, "\"acked\":false") && !strstr(o, "text"));
		U.screen = SCR_FILES; U.last_screen = SCR_RUN;
		ui_key(K_F7); CHECK(U.pagesel); ui_key(K_F7); CHECK(!U.pagesel);   /* plain F7 is still the screen menu */
		ui_key(K_SHIFT);
		snap("30_hmi_message");
		ui_key(K_F7);
		CHECK(HMSG.acked && !hmsg_pending() && U.screen == SCR_FILES && !U.shift);
		CHECK(api_message("GET", NULL, o, sizeof o) == 200 && strstr(o, "\"acked\":true") && strstr(o, "Part clamped"));
		ui_key(K_SHIFT); ui_key(K_F7);                    /* nothing pending: Shift+F7 is "last screen" again */
		CHECK(U.screen == SCR_RUN);
		char big[800]; memset(big, 'x', sizeof big); memcpy(big, "{\"text\":\"", 9); memcpy(big + sizeof big - 3, "\"}", 3);
		CHECK(api_message("POST", big, o, sizeof o) == 400 && HMSG.acked);   /* too long: refused, the old record stays */
		CHECK(api_message("DELETE", NULL, o, sizeof o) == 200 && HMSG.id == 0);
	}

	/* Files: folders on top, then programs; into a folder and back; only a program that loads
	 * goes to the Run page (user 2026-11-07) */
	{
		mkdir("fsrc", 0755); mkdir("fsrc/parts", 0755); mkdir("fsrc/parts/old", 0755); mkdir("fsrc/Archive", 0755);
		FILE *f;
		f = fopen("fsrc/b.nc", "w"); fputs("G21 G90\nG0 X1\nM30\n", f); fclose(f);
		f = fopen("fsrc/a.nc", "w"); fputs("G21 G90\nG0 X2\nM30\n", f); fclose(f);
		f = fopen("fsrc/readme", "w"); fputs("not g-code\n", f); fclose(f);
		f = fopen("fsrc/parts/bad.nc", "w"); fputs("G21\nG84 X1 Z-1 R1\n", f); fclose(f);
		f = fopen("fsrc/parts/good.nc", "w"); fputs("G21 G90\nG0 X3\nG5.1 Q1\nM30\n", f); fclose(f);   /* loads with a warning */
		const char *was = UI_SRC_DIRS[0];
		UI_SRC_DIRS[0] = "fsrc";
		U.src = 0; U.files_sub[0] = 0; U.files_all = false; U.files_idx = 0;
		ui_goto(SCR_FILES);
		CHECK(U.nfiles == 4 && U.fdir[0] && !strcmp(U.files[0], "Archive") && U.fdir[1] && !strcmp(U.files[1], "parts")
			&& !U.fdir[2] && !strcmp(U.files[2], "a.nc") && !strcmp(U.files[3], "b.nc"));   /* "readme" only with F5 */
		U.files_idx = 1; ui_key(K_SEL);                  /* into parts */
		CHECK(!strcmp(U.files_sub, "parts") && U.screen == SCR_FILES);
		CHECK(U.nfiles == 4 && !strcmp(U.files[0], "..") && !strcmp(U.files[1], "old") && !strcmp(U.files[2], "bad.nc"));
		snap("31_files_folder");
		U.files_idx = 2; ui_key(K_SEL);                  /* a refused program: stays here, the reason shown */
		CHECK(U.screen == SCR_FILES && !C.load_ok && strstr(C.msg, "Load failed"));
		U.files_idx = 3; ui_key(K_SEL);                  /* loads (with a warning): to the Run page */
		CHECK(U.screen == SCR_RUN && C.load_ok && !strcmp(C.prog.name, "good.nc") && C.prog.warn[0]);
		ui_goto(SCR_FILES);
		CHECK(!strcmp(U.files_sub, "parts"));            /* still in the folder it loaded from */
		U.files_idx = 1; ui_key(K_SEL); CHECK(!strcmp(U.files_sub, "parts/old") && U.nfiles == 1);
		ui_key(K_CANCEL); CHECK(!strcmp(U.files_sub, "parts") && U.files_idx == 1);   /* back, on the folder it came from */
		U.files_idx = 0; ui_key(K_SEL); CHECK(U.files_sub[0] == 0 && U.files_idx == 1);   /* ".." */
		ui_key(K_CANCEL); CHECK(U.files_sub[0] == 0);     /* at the root Cancel does nothing here */
		U.files_sub[0] = 0; UI_SRC_DIRS[0] = was; ui_scan_files();
	}
	free(fb.px);
}
