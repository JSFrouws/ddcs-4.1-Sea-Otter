/* Panel UI: seven screens driven by the 18 physical keys and the optional pendant.
 * Mode = Run <-> Jog. Page R opens the screen menu: F1-F6 then show and pick Run, Macros,
 * Tools, Files, Work, Settings (Page R again or Cancel closes it; Shift + Page R = back to the
 * last screen). Tab = next pane, Shift = ALT layer (second functions, amber).
 * Every machine action goes through act() (core/machine.h). */
#ifndef UI_H
#define UI_H
#include "gfx.h"
#include "../core/machine.h"

typedef enum {
	K_NONE, K_F1, K_F2, K_F3, K_F4, K_F5, K_F6, K_F7,
	K_TAB, K_SEL, K_SHIFT, K_MOD, K_MODE, K_CANCEL, K_YP, K_ENTER, K_XM, K_YM, K_XP, K__N
} pkey_t;
extern const char *const KEY_NAMES[K__N];      /* "F1", "TAB", ... (API / host panel) */
pkey_t key_by_name(const char *s);

typedef enum { SCR_RUN, SCR_JOG, SCR_FILES, SCR_WORK, SCR_TOOLS, SCR_SETTINGS, SCR_MACROS, SCR_IO, SCR_CUSTOM, SCR__N } scr_t;

#define MAXFILES 256
typedef struct {
	scr_t screen, last_screen;
	int pane[SCR__N];
	bool shift;
	bool pagesel; uint64_t pagesel_t;   /* Page R pressed: F1-F6 are the screens */
	bool wcssel; uint64_t wcssel_t;     /* Run, Shift+F2 / A+: F1-F6 are G54-G59 */
	bool homesel; uint64_t homesel_t;   /* Home pressed: F1-F6 are All X Y Z A - (user 2026-11-02) */
	bool synth;
	bool goto_list;                      /* the Goto-line editor is open: list its sections beside it */                          /* the key comes from the pendant wheel, not a finger: never jogs */
	struct {
		bool on, neg, allow_neg, locks;
		char label[64], unit[12];
		char d[12]; int n, nint, cur, maxint;
		double max;
		void (*ok)(double v, int ctx); int ctx;
	} ed;
	int macro, prog_line, files_idx, src, wcs_row, wcs_col, probe, tool_row, tool_col, grp, item, jog_field, step;
	struct { bool iso, saver, auto_saver; int throttle; double yaw, pitch, zoom, panx, pany; } view;
	char files[MAXFILES][160]; int nfiles;
	bool fdir[MAXFILES];                 /* Files: that entry is a folder (folders first, ".." on top in a sub-folder) */
	char files_sub[200];                 /* Files: the folder shown, under the source's root ("" = the root) */
	bool files_all;                      /* Files F5: every file, not only the G-code extensions (user 2026-11-02) */
	/* pendant */
	bool held; uint64_t held_t; int held_counts, wheel_rem;
	int32_t wheel_total;
	uint32_t keys_raw;                   /* panel keys held right now, bit = pkey_t (I/O screen) */                 /* raw wheel counts since start (I/O screen, API) */
	/* Run page, third pane (the DRO): jog with the arrows; F4 zero, F5 probe + macros, F6 outputs */
	int rjmode;                          /* 0 jog, 1 zero axis, 2 probe + macros, 3 outputs */
	bool run_nav;                        /* Program pane while running: browsing (Enter), not following the run */
	struct { bool on, ask; int axis, dir; uint32_t seq; } dp;   /* a directional probe on its way / its value asked */
	uint64_t last_render;
	bool dirty;
} ui_t;

extern ui_t U;
extern void (*ui_yield)(void);   /* set by main: runs a motion slice if one is due (long draws call it) */
extern const double JOG_STEPS[];
extern const int NJOG_STEPS;

extern const scr_t PAGE_KEYS[6];                    /* the screen on F1..F6 in the Page R menu */
extern const char *const SCR_SHORT[SCR__N];

void ui_init(void);
void ui_goto(scr_t s);
void ui_key(pkey_t k);
void ui_key_release(pkey_t k);                     /* continuous jog stops on release */
void ui_pendant(const pendant_t *p, int counts);    /* call every tick */
void ui_render(fb_t *fb);
uint8_t ui_leds(void);                              /* LED_* bits for the TM1638 */
enum { LED_START = 1, LED_PAUSE = 2, LED_RESET = 4, LED_SPINDLE = 8, LED_SHIFT = 16, LED_ETH = 32, LED_USB = 64 };

/* ---- internals shared by the screen files ---- */
#define TOP_H 42
#define SK_H 52
#define SIDE_W 112
#define CONTENT_W (SCR_W - SIDE_W)
#define BODY_Y TOP_H
#define BODY_H (SCR_H - TOP_H - SK_H)

/* subc 0 = the usual dim colour. on = the key's mode or menu is active: the whole key is drawn
 * orange instead of "on" in the second line (owner 2026-11-08). Not for machine states such as
 * the spindle or an output, which have their LED or their own on/off. */
typedef struct { const char *label, *sub; uint16_t subc; uint8_t on; } sk_t;
extern sk_t ui_sk_shown[7];                                /* the soft keys as last drawn (tests) */
extern uint8_t ui_sk_alt;                                  /* bit i: Shift is on and changes soft key i (drawn orange) */
#define SK_OFF 2                                           /* sk_t.on: the key does nothing right now - drawn greyed out */
#define COL_ACTIVE RGB(0xd8, 0x74, 0x10)                   /* an active soft key or side button */
int ui_pane(void);                                 /* index of the focused pane */
int ui_npanes(scr_t s);
const char *ui_pane_name(scr_t s, int i);
void ui_frame(fb_t *fb, const sk_t sk[7]);          /* top bar, banner, soft keys, side strip, toast */
int ui_banner_h(void);
void fmt_pos(char *b, size_t n, double v);
void fmt_tool(char *b, size_t n, double v);
void ui_editor_open(const char *label, double v, int dec, const char *unit, int intdig, double max, bool neg, bool locks, void (*ok)(double, int), int ctx);
void ui_editor_key(pkey_t k, bool shift);
void ui_editor_turn(int n);
void ui_editor_render(fb_t *fb);
void ui_view_render(fb_t *fb, int x, int y, int w, int h, bool mini);
extern int ui_view_still;            /* x as many vertices per frame while nothing moves */
extern int ui_view_slice;            /* path vertices drawn per frame while a toolpath picture is built */
extern int ui_view_builds, ui_view_slices;   /* counters: builds started, slices drawn */
void ui_view_invalidate(void);       /* the cached picture and a build under way are dropped */
bool ui_view_building(void);         /* a picture is being built in the background */
extern bool ui_view_pending;         /* this frame left it unfinished */
bool ui_view_key(pkey_t k);
void ui_scan_files(void);
void ui_files_path(char *out, size_t n, const char *name);   /* source root / folder / name */

/* per screen */
void run_render(fb_t *fb);  void run_key(pkey_t k, bool sh);  void run_sk(sk_t sk[7]);
void jog_render(fb_t *fb);  void jog_key(pkey_t k, bool sh);  void jog_sk(sk_t sk[7]);
void jog_key_release(pkey_t k); bool jog_is_jog_key(pkey_t k);
void files_render(fb_t *fb); void files_key(pkey_t k, bool sh); void files_sk(sk_t sk[7]);
void work_render(fb_t *fb); void work_key(pkey_t k, bool sh); void work_sk(sk_t sk[7]);
void tools_render(fb_t *fb); void tools_key(pkey_t k, bool sh); void tools_sk(sk_t sk[7]);
void set_render(fb_t *fb);  void set_key(pkey_t k, bool sh);  void set_sk(sk_t sk[7]);
bool set_asking(void);        /* Settings: "reset ALL settings?" is on the screen */
/* A question before a key overwrites or deletes stored data (owner 2026-12-10): a box that
 * names what will happen; Enter = yes (then yes(ctx) runs), any other key = no. One step.
 * It goes after 30 s, with the screen, and when the machine starts to move */
void ui_ask(const char *title, const char *line1, const char *line2, void (*yes)(int ctx), int ctx);
bool ui_asking(void);
int set_ask_step(void);       /* ... 1 "Are you sure?", 2 "Are you really sure?", 0 neither */
bool set_ask_key(pkey_t k);   /* ... and takes every key: Enter = yes, anything else = no */
void macros_render(fb_t *fb); void macros_key(pkey_t k, bool sh); void macros_sk(sk_t sk[7]);
void io_render(fb_t *fb);    void io_key(pkey_t k, bool sh);    void io_sk(sk_t sk[7]);
void custom_render(fb_t *fb); void custom_key(pkey_t k, bool sh); void custom_sk(sk_t sk[7]);
bool custom_owns(pkey_t k);  /* Custom moves takes Tab / Shift / Mode (its step keys) */
bool custom_own_keys(void);  /* its six step buttons take the side keys (no standard hints) */
void run_goto_list(fb_t *fb);
bool jog_key_axis(pkey_t k, int *axis, int *dir);   /* X- X+ Y+ Y- Cancel(Z+) Enter(Z-) Select(A+) Modify(A-) */
bool run_jog_allowed(void);  /* the Run page's jog pane: only while no program runs */
bool run_jog_pane(void);     /* on the Run page, in its jog pane */
bool run_following(void);    /* running and not browsing: the Program pane follows the running line */
bool run_rewind_asking(void); /* "back to line 1?" is waiting for the second Reset */
void run_rewind_press(void);  /* Reset when stopped, or on a paused program: asks, the second press goes to line 1 */
bool run_reset_locked(void);  /* a program is running: the panel's Reset does nothing, Pause comes first */
bool run_reset_rewinds(void); /* a program is paused: Reset asks "back to line 1?" instead of stopping */
sk_t ui_spindle_sk(void);     /* the Spindle soft key: greyed out where the key is refused */
sk_t ui_coolant_sk(void);     /* the Coolant soft key, the same way */
/* a soft key's .on for a key that sends this command: SK_OFF where can() refuses the press,
 * so the greyed-out keys and the refusals cannot drift apart */
uint8_t ui_sk_can(cmd_t c, const arg_t *a);
uint8_t ui_sk_macro(void);    /* ... for a key that arms or runs a macro (the state only) */
const char *ui_wcs_why(void); /* why the active work offset cannot change now, or NULL */
const char *run_arm_why(void); /* why Run / TryCut / Simulate cannot change now, or NULL */
void ui_home_menu(void);      /* open the Home menu, or say why homing is refused */
void ui_wcs_menu(void);       /* open the WCS menu, or say why the WCS stays */
/* the panes Tab reaches right now (Run's jog pane is not one while a program runs) */
bool ui_pane_open(scr_t s, int i);
int ui_pane_count(void);      /* how many of them */
int ui_pane_pos(void);        /* the focused pane's place among them, from 0 */
int ui_pane_step(int d);      /* the pane Tab (d = 1) or Shift+Tab (d = -1) goes to */
void run_probe_poll(void);   /* a directional probe done: ask the value of the touch point */
bool ui_edit_modal(void);                           /* an edit dialog is up: the pendant never jogs */
int ui_pend_axis(void);
bool ui_ov_mode(void);                              /* running / on hold: the axis switch picks an override */
bool ui_jog_free(void);                             /* the state lets the axes be jogged */
int ui_pend_ov(void);                               /* the override the pendant has picked (0 feed, 1 spindle, 2 rapid), else -1 */
/* the pendant's X / Y / Z in a coloured balloon: on the axes while they can be jogged, on the
 * overrides while a program runs - it marks what the switch position acts on */
#define COL_AX_X RGB(0xff, 0x6e, 0x8a)
#define COL_AX_Y RGB(0x4c, 0xdc, 0x8c)
#define COL_AX_Z RGB(0x5a, 0xa2, 0xff)
#define COL_AX_A RGB(0xff, 0xc2, 0x4a)
void ui_balloon(fb_t *fb, int cx, int cy, int r, int axis, const font_t *fn);
/* not running: the line picked in the listing (scrolled to, or the resume point); -1 = none.
 * Lines before it are drawn dark orange in the listing and the toolpath, and a dot marks
 * where that line's move ends. */
int ui_pick_line(void);
/* where a preview vertex is drawn (work coordinates of the active WCS): part >= 0 = that
 * copy of a multi-part job, else the vertex's own WCS with the offsets as they are now */
void ui_view_place(const pv_t *v, int part, double o[3]);
/* the screen pixel of work (0, 0, 0) in a view rect (tests: the pan moves it) */
void ui_view_origin(int x, int y, int w, int h, int *ox, int *oy);
#define COL_PICK RGB(0xd0, 0x7c, 0x34)           /* lines before the picked one (not running) */
#define COL_SKIP RGB(0x7a, 0x52, 0x2e)           /* lines a running program skipped (resumed further on) */                             /* the pendant's axis in use (held, no dialog), else -1 */
void ui_pendant_nav(int n);
void ui_pendant_change(int n);
void ui_pendant_click(void);

#endif
