/* Machine state machine + controller.
 *
 * act(cmd, arg, src) is the ONLY entry point that moves the machine or changes its
 * state. Panel keys, the pendant, the Ethernet API and internal events (limit switch,
 * E-stop, motion finished) all call it. It checks a state table (ALLOW) plus a few
 * extra guards, runs the command's effect, then the transition (NEXT). A refused
 * command changes nothing and returns the reason. See docs/operator-procedures.md. */
#ifndef MACHINE_H
#define MACHINE_H
#include "motion.h"
#include "program.h"
#include "settings.h"

/* M_TOOL: a program waits at an M6 for the tool to be changed by hand - jogging and
 * touch-off are allowed, Start (twice: the return move is confirmed) goes back and continues */
typedef enum { M_ESTOP, M_OFF, M_IDLE, M_MOVE, M_HOMING, M_PROBING, M_RUN, M_HOLD, M_LIMIT, M_TOOL, M__N } mstate_t;
typedef enum {
	C_JOG, C_TOUCHOFF, C_GOTOZERO, C_HOME, C_PROBE, C_START, C_PAUSE, C_STOP, C_SPINDLE,
	C_DRIVES_ON, C_DRIVES_OFF, C_LOAD, C_EDIT_TABLE, C_EDIT_SETTING, C_OVERRIDE,
	C_ESTOP_IN, C_ESTOP_OUT, C_LIMIT_HIT, C_LIMIT_CLEAR, C_DONE, C_MACRO, C_COOLANT, C_TOOL_READY, C__N
} cmd_t;
typedef enum { SRC_PANEL, SRC_API, SRC_MACHINE } src_t;
enum { ARM_RUN, ARM_TRYCUT, ARM_SIM };

typedef struct {
	int axis, dir;          /* jog / touch-off / limit */
	double dist;            /* jog step (mm); 0 with cont = continuous */
	                        /* kind 1 with C_GOTOZERO: Z up to the safe height only */
	bool cont;
	int kind, delta;        /* override: kind 0 feed, 1 spindle, 2 rapid; delta in % */
	const char *path;       /* load */
	const char *text; size_t len;  /* load from API upload */
} arg_t;

#define AGENT_STEPS 8
typedef struct {
	bool on;
	char title[64], who[32];
	struct { char text[96]; char check[24]; bool done; } step[AGENT_STEPS];
	int n;
} agent_t;

typedef struct {
	mstate_t m;
	bool homed;
	int limit_axis, limit_dir;     /* dir 0 = unknown (switch active since power-up) */
	bool lim_active[NAXES];
	int lim_dir[NAXES];            /* per axis: 0 free, +1/-1 tripped moving that way, 2 = active, direction unknown */
	bool spindle; double rpm; int coolant;
	uint8_t out_manual;            /* OUT1..3 switched by hand (Run, jog pane, F6 Outputs): the ones with no function */
	uint32_t probe_seq;            /* +1 for every probe result (probe_last) */
	uint32_t load_seq;             /* +1 for every program loaded */
	uint64_t jog_press_ms[NAXES];  /* when a jog key was pressed (the held key's ramp) */
	int armed, run_mode;
	program_t prog;
	gc_t gc; bool feeding;
	/* multi-part job (several WCS marked JOB): each tool segment of the program (between M6
	 * lines) is cut on every JOB part in turn, then the next tool - one tool change per tool */
	int job_idx, job_seg;
	/* tool change at an M6 (Settings > Tool change). The feeder waits at the M6 (feed_wait)
	 * until it has been dealt with: by hand (TC_GOING to the change position, then M_TOOL),
	 * by a macro (TC_MACRO: its moves run as part of the program), or skipped */
	enum { TC_NONE, TC_GOING, TC_MACRO, TC_MEASURE } tc_state;
	int tc_tool;
	bool tc_confirm;                /* Start pressed once in M_TOOL: the return move is shown */
	/* tool setter (Settings > Tool change). The way bCNC / CNCjs / BitSetter-style setups do
	 * it: measure the tool in the spindle (unless measured since the work Z was last set),
	 * change, measure the new one, shift every work Z by the difference. ts_ref = where the
	 * tool the work Z offsets belong to triggers the setter (machine Z); it holds while those
	 * offsets are unchanged and the machine stays homed */
	bool tc_setter, tc_measured;    /* this change uses the setter / the new tool has been measured */
	struct { int phase, why; double lift; uint64_t t0; } ts;   /* phase 0 idle, 1 going there, 2 probing, 3 back up; why TS_*;
	                                                              lift = the machine Z it travels at; t0 = start (spin-down wait) */
	bool ts_ref_ok; double ts_ref, ts_ref_z[NWCS];
	bool feed_wait;
	/* probing (G31 / G38.x): the feeder also waits at a probing move until the motion has
	 * stopped - at the touch, or at its end - and the program continues from where it is */
	/* queued = false: the probing move waits (op) until all motion before it has played out,
	 * then the input is checked BEFORE any of it reaches the FPGA (test manager, local-57:
	 * "already touching" first moved Z 0.08 mm) */
	struct { int kind, line; bool queued, hit; double at[NAXES]; gc_op_t op; } probe;
	struct { bool valid, hit; double at[NAXES]; } probe_last;   /* the last result (machine), for the screen / API */
	char probe_note[64];            /* this run's last probe result, shown with "Finished" (owner: it was gone at once) */
	bool probe_was;                 /* the probe input last tick (a touch while jogging stops the jog) */
	struct { int axis, dir; } probe_block;   /* the wheel: blocked that way after a touch, until dead-man/axis changes (axis -1: none) */
	uint64_t probe_chg_ms;          /* when the probe input last changed (a bouncing contact settles first) */
	double tc_off[NWCS][NAXES];     /* work offsets when the change began (Z touch-off = new tool length) */
	char *tc_text; gc_t tc_gc;      /* the tool-change macro, expanded */
	int resume_line, work_done;
	/* the last load: a failed one leaves the program before it (and its resume point) loaded */
	bool load_ok; char load_err[136]; int load_err_line;
	/* where the program started, in work coordinates of run_start_wcs (a G91 program's moves
	 * are relative to it: a resume and every job part rebuild the state from there). Until a
	 * run starts: what the load assumes (work zero, safe Z) */
	double run_start[NAXES]; int run_start_wcs;
	int run_from;                   /* the line the running program started (or resumed) at */
	uint64_t rewind_ask;            /* Reset pressed once to go back to line 1: when (it needs a second press) */
	int touch_axis, touch_dir;     /* last touch-off (same key again = 0) */
	bool touched[NAXES];
	int countdown; uint64_t countdown_t;
	char msg[160]; bool msg_bad; uint64_t msg_t; uint32_t msg_ms;   /* msg_ms: how long it shows (0 = default) */
	char pause_msg[96];
	bool hold_move;                 /* HOLD of a move (Goto 0, Safe Z), not of a program: Start resumes it */
	char move_name[48];             /* the move in progress, shown on the Run page */
	motion_t mo;
	fpga_t fp;
	agent_t agent;
	uint32_t inputs;
	/* an armed / running macro: it is C.prog for that time, the operator's program waits in
	 * saved_prog and comes back when the macro ends, is reset or stopped (core/macro.h) */
	bool macro_on;
	char macro_name[48], macro_path[256];
	program_t saved_prog;
	int saved_resume, saved_done, saved_armed;
	double saved_run_start[NAXES]; int saved_run_start_wcs;   /* the program's start, kept over a macro */
	char stop_cause[96];            /* why the drives are off / E-stop is active, shown on the panel */
	char driver_warn[200];          /* set at start-up when motiondev.ko is not the tested one */
	int32_t fpos[NAXES];            /* FPGA position counters (latched every 20 ms) */
	int32_t pos_err[NAXES];         /* counter - commanded steps, checked when at rest */
	uint32_t pos_checks, pos_faults;
	int fault_line;                 /* program line / state when the last fault was found */
	pendant_t pend;
	bool sim;
	const char *cfg_path, *wd_path;
} ctl_t;

extern ctl_t C;
extern const char *const STATE_NAMES[M__N];
extern const char *const CMD_NAMES[C__N];

void ctl_init(bus_t *bus, bool sim, const char *cfg_path, const char *wd_path);
void ctl_tick(double dt);
void ctl_motion_only(double dt);   /* stream the planned motion + FPGA heartbeat, nothing else (from inside a long seek) */
/* C_MACRO arms a macro: arg path = its file (or its name). See core/macro.h */
const char *can(cmd_t c, const arg_t *a, src_t src);   /* NULL = allowed, else why not */
bool act(cmd_t c, const arg_t *a, src_t src);
bool ctl_busy(void);                                   /* RUN HOLD HOMING MOVE PROBING */
/* tool setter: TS_REF measures the tool in now (Work > Probe), TS_OLD / TS_NEW the tools of an M6 */
enum { TS_REF = 1, TS_OLD, TS_NEW };
const char *ctl_setter_why_not(void);                  /* NULL = probe input set and homed */
bool ctl_setter_ref_ok(void);                          /* the tool in now is measured for the current work Z */
void ctl_setter_start(int why);
void ctl_toast(bool bad, const char *fmt, ...);
uint32_t ctl_toast_ms(void);                           /* how long the message in C.msg stays up */
void ctl_run_start_assumed(void);
bool ctl_probe_active(void);                           /* the probe input reads touched (false: none set) */                     /* run_start = what the load assumes */
void ctl_run_start_at(int wcs, double out[NAXES]);    /* the program's start on part wcs (machine) */
double ctl_start_z(int wcs);                           /* the Z a real run first lifts to: its own max Z (G53 / G28 moves apart) + 10 mm, at most the top of travel (machine) */
bool ctl_axis_range(int axis, double *lo, double *hi);   /* soft + bench limits in force; false = none */
double ctl_trycut_z(void);                             /* TryCut: clearance level above the work plane */
double ctl_work(int axis);                             /* work position, active WCS */
/* M_TOOL: where Start (confirmed) goes back to - machine coordinates: a straight line to
 * (x, y, via_z), then down to z when via_z is higher. Returns the speed in mm/min. */
double ctl_tc_target(double t[NAXES], double *via_z);
double ctl_tc_travel_z(int wcs);                       /* the height a tool change travels at (machine Z) */
double ctl_tc_z(int wcs);                              /* the Z a tool change by hand goes up to (machine) */
bool ctl_tc_cap_z(double t[NAXES], double from_z, int wcs, double *via_z);   /* the return never goes up to the program's Z */
int ctl_prog_wcs(void);
/* multi-part job: how many JOB parts count (0 when the program switches G54-G59 itself), and the
 * part to resume / show progress on: the active WCS when it is a JOB part, else the last one cut */
int ctl_job_parts(void);
int ctl_resume_part(void);                                /* the WCS the running program uses */
/* the job as it stands (2026-11-02): a WCS marked JOB on the Work page, or one the loaded
 * program writes itself - a G54-G59 word in the code FIXES that WCS in the job */
bool ctl_wcs_in_job(int i);
bool ctl_wcs_fixed(int i);                                /* fixed by the program's G-code */
bool ctl_wcs_selectable(int i);                           /* Run's WCS menu: in the job or the code; all six when that set is empty */
void ctl_apply_axis_config(void);                      /* push settings to the FPGA */
/* the motion trace (20 ms: commanded steps + FPGA counters per axis) as CSV; malloc'd */
size_t ctl_trace_csv(char **out, bool clear);
void ctl_save(void);
int ctl_cur_line(void);

#endif
