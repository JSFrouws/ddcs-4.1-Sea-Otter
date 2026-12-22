#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "settings.h"

settings_t SET;
workdata_t WD;

const char *const SETTING_GROUPS[] = {
	"Display", "Jog & touch-off", "Pendant", "API", "Axes", "Homing & limits",
	"Spindle & outputs", "Tool change", "Macros", "Probe", "G-code", "I/O & diagnostics", NULL
};
const char *const HOME_ORDERS[] = { "Z X Y A", "Z X Y", "Z Y X A", "X Y Z A", NULL };
static const char *const DECS[] = { "0.0", "0.00", "0.000", NULL };
static const char *const VIEWS[] = { "2D plan", "Isometric wireframe", "G-code view (no wireframe)", NULL };
static const char *const DIRS[] = { "Negative", "Positive", NULL };
static const char *const TC_MODES[] = { "Pause: change by hand", "Run a tool-change macro", "Ignore M6", NULL };
static const char *const JOB_ORDERS[] = { "One tool at a time (all parts, then change)", "One part at a time (all tools on it)", NULL };
static const char *const SETTER_MODES[] = { "Off", "Measure every tool change by hand", NULL };
static const char *const TC_WHERE[] ={ "Z up to the tool-change Z, stay here", "Tool-change position (homed)", NULL };
static const char *const IN_PORTS[] = { "-", "IN01", "IN02", "IN03", "IN04", "IN05", "IN06", "IN07", "IN08", "IN09",
	"IN10", "IN11", "IN12", "IN13", "IN14", "IN15", "IN16", "IN17", "IN18", NULL };
static const char *const OUT_PORTS[] = { "-", "OUT1", "OUT2", "OUT3", NULL };
/* named as on the connector (the back of the unit lists XP+/XP-/XD+/XD- per axis) */
static const char *const AXIS_OUTS[] = { "-", "X (XP/XD)", "Y (YP/YD)", "Z (ZP/ZD)", "A (AP/AD)", NULL };
static const char *const DWELLS[] = { "Seconds (G4 P1.5 = 1.5 s)", "Milliseconds (Fanuc: G4 P1500 = 1.5 s)", "Automatic (whole P of 100 or more = ms)", NULL };
static const char *const TLOS[] = { "Ignore: Z is touched off per tool", "Apply the Tools table length", NULL };
static const char *const CUTCOMPS[] = { "Refuse the program", "Ignore: path already compensated (CAM wear mode)", "Compensate: radius = Tools table diameter / 2", NULL };
static const char *const LEVELS[] = { "low", "high", NULL };
static const char *const FOLLOW[] = { "Exact: every click is moved", "Velocity: stops with the wheel, surplus dropped", NULL };

#define O(f) offsetof(settings_t, f)
#define A(i, f) (offsetof(settings_t, ax) + (i) * sizeof(axis_set_t) + offsetof(axis_set_t, f))
#define AXROWS(i, n) \
	{ "axis." n ".steps", "Axes", n " steps/mm", "", ST_DBL, A(i, steps_per_mm), 1, 100000, 1, 0, 1, 0 }, \
	{ "axis." n ".max_speed", "Axes", n " max speed", "mm/s", ST_DBL, A(i, max_speed), 0.1, 500, 1, 0, 1, 0 }, \
	{ "axis." n ".accel", "Axes", n " acceleration", "mm/s²", ST_DBL, A(i, accel), 1, 10000, 0, 0, 1, 0 }, \
	{ "axis." n ".jerk", "Axes", n " jerk (S-curve)", "mm/s³", ST_DBL, A(i, jerk), 10, 1000000, 0, 0, 1, 0 }, \
	{ "axis." n ".corner_speed", "Axes", n " corner speed jump", "mm/s", ST_DBL, A(i, corner_speed), 0, 100, 1, 0, 1, 0 }, \
	{ "axis." n ".output", "Axes", n " drive output (pulse/dir)", "", ST_PORT, A(i, output), 0, 4, 0, AXIS_OUTS, 1, 0 }, \
	{ "axis." n ".dir_invert", "Axes", n " DIR invert", "", ST_BOOL, A(i, dir_invert), 0, 1, 0, 0, 1, 0 }, \
	/* per axis: the switches first (input, level, which way, where, back-off), the boxes after */ \
	{ "axis." n ".limit_port", "Homing & limits", n " limit switch input", "", ST_PORT, A(i, limit_port), 0, 18, 0, IN_PORTS, 1, 0 }, \
	{ "axis." n ".home_port", "Homing & limits", n " home switch input", "", ST_PORT, A(i, home_port), 0, 18, 0, IN_PORTS, 1, 0 }, \
	/* the level rows: ONE when the switch is shared, a limit and a home one when it is not (the
	 * first two write the same field - the shared switch is the limit switch) */ \
	{ "axis." n ".level_high", "Homing & limits", n " switch active when open (NC)", "", ST_BOOL, A(i, limit_level_high), 0, 1, 0, 0, 1, 0 }, \
	{ "axis." n ".limit_level_high", "Homing & limits", n " limit switch active when open (NC)", "", ST_BOOL, A(i, limit_level_high), 0, 1, 0, 0, 1, 0 }, \
	{ "axis." n ".home_level_high", "Homing & limits", n " home switch active when open (NC)", "", ST_BOOL, A(i, home_level_high), 0, 1, 0, 0, 1, 0 }, \
	{ "axis." n ".home_dir", "Homing & limits", n " homes towards", "", ST_ENUM, A(i, home_dir), 0, 1, 0, DIRS, 1, 0 }, \
	{ "axis." n ".home_pos", "Homing & limits", n " position at the home switch", "mm", ST_DBL, A(i, home_pos), -9999, 9999, DEC_POS, 0, 1, 0 }, \
	{ "axis." n ".home_backoff", "Homing & limits", n " back-off from the switch", "mm", ST_DBL, A(i, home_backoff), 0, 500, DEC_POS, 0, 1, 0 }, \
	{ "axis." n ".soft_min", "Homing & limits", n " soft limit −", "mm", ST_DBL, A(i, soft_min), -9999, 9999, DEC_POS, 0, 1, 0 }, \
	{ "axis." n ".soft_max", "Homing & limits", n " soft limit +", "mm", ST_DBL, A(i, soft_max), -9999, 9999, DEC_POS, 0, 1, 0 }, \
	{ "axis." n ".bench_min", "Homing & limits", n " bench limit −", "mm", ST_DBL, A(i, bench_min), -99999, 99999, DEC_POS, 0, 1, 0 }, \
	{ "axis." n ".bench_max", "Homing & limits", n " bench limit +", "mm", ST_DBL, A(i, bench_max), -99999, 99999, DEC_POS, 0, 1, 0 }

const setting_desc_t SETTINGS[] = {
	{ "display.pos_dec", "Display", "Position decimals (X Y Z A)", "", ST_ENUM, O(pos_dec), 1, 3, 0, DECS, 0, 0 },
	{ "display.tool_dec", "Display", "Tool size decimals (Ø, length)", "", ST_ENUM, O(tool_dec), 1, 3, 0, DECS, 0, 0 },
	{ "display.view", "Display", "Default toolpath view", "", ST_ENUM, O(view_iso), 0, 2, 0, VIEWS, 0, 0 },
	{ "jog.edge_dia", "Jog & touch-off", "Edge finder / tool Ø", "mm", ST_DBL, O(edge_dia), 0, 50, DEC_TOOL, 0, 0, 0 },
	{ "jog.speed", "Jog & touch-off", "Jog speed", "mm/s", ST_DBL, O(jog_speed), 0.1, 100, 1, 0, 1, 0 },
	{ "jog.safe_z", "Jog & touch-off", "Safe Z above work zero", "mm", ST_DBL, O(safe_z), 0, 200, DEC_POS, 0, 1, 0 },
	{ "jog.jerk", "Jog & touch-off", "Jog / wheel jerk (0 = acceleration only)", "mm/s³", ST_DBL, O(jog_jerk), 0, 1000000, 0, 0, 1, 0 },
	/* the two freedoms on top of the group (user 2026-11-02): a level per axis, a home switch apart from the limit */
	{ "limits.level_per_axis", "Homing & limits", "Show limit and home switch level per axis", "", ST_BOOL, O(limit_level_per_axis), 0, 1, 0, 0, 1, 0 },
	{ "home.combined", "Homing & limits", "Combine home and limit switch", "", ST_BOOL, O(home_combined), 0, 1, 0, 0, 1, 0 },
	{ "limits.level_high", "Homing & limits", "Switches active when open (NC)", "", ST_BOOL, O(limit_level_high), 0, 1, 0, 0, 1, 0 },
	/* every machine-wide row above the per-axis ones (user 2026-11-02) */
	{ "home.order", "Homing & limits", "Home order", "", ST_ENUM, O(home_order), 0, 3, 0, HOME_ORDERS, 1, 0 },
	{ "home.retain", "Homing & limits", "Keep the homed state after a restart / power cut", "", ST_BOOL, O(retain_homed), 0, 1, 0, 0, 1, 0 },
	{ "limits.soft", "Homing & limits", "Soft limits (when homed)", "", ST_BOOL, O(soft_limits), 0, 1, 0, 0, 1, 0 },
	{ "limits.bench", "Homing & limits", "Bench limits (work box, also un-homed)", "", ST_BOOL, O(bench_limits), 0, 1, 0, 0, 1, 0 },
	{ "estop.port", "Homing & limits", "External E-stop input", "", ST_PORT, O(estop_port), 0, 18, 0, IN_PORTS, 1, 0 },
	{ "estop.level_high", "Homing & limits", "E-stop active when open (NC)", "", ST_BOOL, O(estop_level_high), 0, 1, 0, 0, 1, 0 },
	{ "limits.approach_pct", "Homing & limits", "Speed towards a limit inside the approach zone", "%", ST_INT, O(approach_pct), 10, 100, 0, 0, 1, 0 },
	{ "motion.graceful_stop", "Homing & limits", "Controlled stop on Reset, E-stop, limit (no lost steps)", "", ST_BOOL, O(graceful_stop), 0, 1, 0, 0, 1, 0 },
	{ "motion.queue_ms", "Axes", "Motion kept queued in the FPGA", "ms", ST_INT, O(queue_ms), 20, 200, 0, 0, 1, 0 },
	{ "planner.lookahead", "Axes", "Planner lookahead (segments)", "", ST_INT, O(lookahead), 4, 400, 0, 0, 1, 0 },
	{ "planner.junction_dev", "Axes", "Corner tolerance", "mm", ST_DBL, O(junction_dev), 0, 1, 3, 0, 1, 0 },
	{ "planner.path_tol", "Axes", "Path tolerance (smoothing)", "mm", ST_DBL, O(path_tol), 0, 0.5, 3, 0, 1, 0 },
	{ "gcode.default_feed", "Jog & touch-off", "Feed when a program sets none", "mm/min", ST_DBL, O(default_feed), 1, 20000, 0, 0, 1, 0 },
	{ "pendant.on", "Pendant", "MPG pendant fitted (optional)", "", ST_BOOL, O(pendant), 0, 1, 0, 0, 0, 0 },
	{ "pendant.quick_ms", "Pendant", "Quick press = Enter, shorter than", "ms", ST_INT, O(quick_ms), 100, 1500, 0, 0, 0, 0 },
	{ "pendant.wheel_div", "Pendant", "Counts per wheel detent", "", ST_INT, O(wheel_div), 1, 8, 0, 0, 0, 0 },
	{ "pendant.wheel_reverse", "Pendant", "Reverse wheel direction", "", ST_BOOL, O(wheel_reverse), 0, 1, 0, 0, 0, 0 },
	{ "pendant.follow", "Pendant", "Wheel follow mode", "", ST_ENUM, O(pendant_follow), 0, 1, 0, FOLLOW, 0, 0 },
	{ "pendant.smooth_ms", "Pendant", "Wheel smoothing: queued distance covered in", "ms", ST_INT, O(pendant_smooth_ms), 0, 2000, 0, 0, 0, 0 },
	{ "pendant.estop", "Pendant", "Pendant E-stop enabled", "", ST_BOOL, O(pendant_estop), 0, 1, 0, 0, 1, 0 },
	{ "api.on", "API", "ENABLE the REST API endpoint (HTTP)", "", ST_BOOL, O(api), 0, 1, 0, 0, 0, 1 },
	{ "api.port", "API", "Port (restart to apply)", "", ST_INT, O(api_port), 1, 65535, 0, 0, 0, 1 },
	{ "api.programs", "API", "Allow: send / load programs, arm, rewind", "", ST_BOOL, O(api_programs), 0, 1, 0, 0, 0, 1 },
	{ "api.offsets", "API", "Allow: work offsets and touch-off", "", ST_BOOL, O(api_offsets), 0, 1, 0, 0, 0, 1 },
	{ "api.tools", "API", "Allow: tool table, tool in the spindle", "", ST_BOOL, O(api_tools), 0, 1, 0, 0, 0, 1 },
	{ "api.settings", "API", "Allow: change settings", "", ST_BOOL, O(api_settings), 0, 1, 0, 0, 0, 1 },
	{ "api.overrides", "API", "Allow: feed / spindle overrides", "", ST_BOOL, O(api_overrides), 0, 1, 0, 0, 0, 1 },
	{ "api.panel", "API", "Allow: messages, checklists, screens on the panel", "", ST_BOOL, O(api_panel), 0, 1, 0, 0, 0, 1 },
	{ "api.agent_msgs", "API", "Show agent checklists on the Run screen", "", ST_BOOL, O(agent_msgs), 0, 1, 0, 0, 0, 0 },
	{ "api.remote_start", "API", "Allow: START programs, macros, tool-change return", "", ST_BOOL, O(remote_start), 0, 1, 0, 0, 0, 1 },
	{ "api.start_delay", "API", "Remote start countdown", "s", ST_INT, O(start_delay), 0, 30, 0, 0, 0, 1 },
	{ "api.jog", "API", "Allow: jog", "", ST_BOOL, O(api_jog), 0, 1, 0, 0, 0, 1 },
	{ "api.moves", "API", "Allow: home, Goto 0, Safe Z", "", ST_BOOL, O(api_moves), 0, 1, 0, 0, 0, 1 },
	{ "api.spindle", "API", "Allow: spindle on / off", "", ST_BOOL, O(api_spindle), 0, 1, 0, 0, 0, 1 },
	{ "api.coolant", "API", "Allow: coolant on / off", "", ST_BOOL, O(api_coolant), 0, 1, 0, 0, 0, 1 },
	{ "api.drives", "API", "Allow: drives ON (OFF is always allowed)", "", ST_BOOL, O(api_drives), 0, 1, 0, 0, 0, 1 },
	{ "api.keys", "API", "Allow: panel keys (browser panel, key presses)", "", ST_BOOL, O(api_keys), 0, 1, 0, 0, 0, 1 },
	AXROWS(0, "X"), AXROWS(1, "Y"), AXROWS(2, "Z"), AXROWS(3, "A"),
	{ "spindle.max", "Spindle & outputs", "Spindle max RPM (10 V)", "rpm", ST_DBL, O(spindle_max), 100, 60000, 0, 0, 1, 0 },
	{ "spindle.default", "Spindle & outputs", "Spindle RPM when none given", "rpm", ST_DBL, O(spindle_default), 0, 60000, 0, 0, 1, 0 },
	{ "spindle.delay", "Spindle & outputs", "Spin-up wait", "s", ST_DBL, O(spindle_delay), 0, 30, 1, 0, 1, 0 },
	{ "out.spindle", "Spindle & outputs", "M3 output", "", ST_PORT, O(out_spindle), 0, 3, 0, OUT_PORTS, 1, 0 },
	{ "out.flood", "Spindle & outputs", "M8 output", "", ST_PORT, O(out_flood), 0, 3, 0, OUT_PORTS, 1, 0 },
	{ "out.aux", "Spindle & outputs", "M10 output", "", ST_PORT, O(out_aux), 0, 3, 0, OUT_PORTS, 1, 0 },
	{ "drives.enable_out", "Spindle & outputs", "Drive enable output (all axes)", "", ST_PORT, O(out_enable), 0, 3, 0, OUT_PORTS, 1, 0 },
	{ "drives.enable_on", "Spindle & outputs", "Drive enable: drives on when output", "", ST_ENUM, O(enable_level), 0, 1, 0, LEVELS, 1, 0 },
	{ "macro.park_x", "Macros", "Park X (machine)", "mm", ST_DBL, O(park[0]), -9999, 9999, DEC_POS, 0, 1, 0 },
	{ "macro.park_y", "Macros", "Park Y (machine)", "mm", ST_DBL, O(park[1]), -9999, 9999, DEC_POS, 0, 1, 0 },
	{ "macro.park_z", "Macros", "Park Z (machine)", "mm", ST_DBL, O(park[2]), -9999, 9999, DEC_POS, 0, 1, 0 },
	{ "tool.mode", "Tool change", "On M6", "", ST_ENUM, O(tc_mode), 0, 2, 0, TC_MODES, 1, 0 },
	{ "job.order", "Tool change", "Several JOB parts: cut", "", ST_ENUM, O(job_order), 0, 1, 0, JOB_ORDERS, 1, 0 },
	{ "tool.where", "Tool change", "Change the tool at", "", ST_ENUM, O(tc_where), 0, 1, 0, TC_WHERE, 1, 0 },
	{ "tool.return_pct", "Tool change", "Return to the program at (% of rapid)", "%", ST_DBL, O(tc_return_pct), 5, 100, 0, 0, 1, 0 },
	{ "macro.tc_x", "Tool change", "Tool change X (machine)", "mm", ST_DBL, O(tc[0]), -9999, 9999, DEC_POS, 0, 1, 0 },
	{ "macro.tc_y", "Tool change", "Tool change Y (machine)", "mm", ST_DBL, O(tc[1]), -9999, 9999, DEC_POS, 0, 1, 0 },
	{ "macro.tc_z", "Tool change", "Tool change Z (machine)", "mm", ST_DBL, O(tc[2]), -9999, 9999, DEC_POS, 0, 1, 0 },
	{ "probe.port", "Probe", "Probe input", "", ST_PORT, O(probe_port), 0, 18, 0, IN_PORTS, 1, 0 },
	{ "probe.level_high", "Probe", "Probe active when open (NC probe)", "", ST_BOOL, O(probe_level_high), 0, 1, 0, 0, 1, 0 },
	{ "probe.feed", "Probe", "Search feed", "mm/min", ST_DBL, O(probe_feed), 1, 2000, 0, 0, 1, 0 },
	{ "probe.slow_feed", "Probe", "Second touch feed (0 = one touch)", "mm/min", ST_DBL, O(probe_slow), 0, 500, 0, 0, 1, 0 },
	{ "probe.travel", "Probe", "Furthest search distance", "mm", ST_DBL, O(probe_travel), 0.1, 500, DEC_POS, 0, 1, 0 },
	{ "probe.retract", "Probe", "Back-off after a touch", "mm", ST_DBL, O(probe_retract), 0.1, 50, DEC_POS, 0, 1, 0 },
	{ "probe.plate", "Probe", "Touch plate thickness", "mm", ST_DBL, O(probe_plate), 0, 200, DEC_POS, 0, 1, 0 },
	{ "probe.tip_dia", "Probe", "Probe tip / tool diameter", "mm", ST_DBL, O(probe_tip), 0, 50, DEC_TOOL, 0, 1, 0 },
	{ "probe.clearance", "Probe", "Edge and corner macros: out beside the edge", "mm", ST_DBL, O(probe_clear), 1, 100, DEC_POS, 0, 1, 0 },
	{ "probe.depth", "Probe", "Edge and corner macros: down below the top", "mm", ST_DBL, O(probe_depth), 0.5, 100, DEC_POS, 0, 1, 0 },
	{ "probe.dir_radius", "Probe", "Directional probe: radius last entered", "mm", ST_DBL, O(probe_dir_r), 0, 50, DEC_TOOL, 0, 1, 0 },
	{ "gcode.dwell_p", "G-code", "G4 P / drilling cycle P in", "", ST_ENUM, O(gc_dwell_ms), 0, 2, 0, DWELLS, 1, 0 },
	{ "gcode.tool_length", "G-code", "G43 / G44 tool length", "", ST_ENUM, O(gc_tlo), 0, 1, 0, TLOS, 1, 0 },
	{ "gcode.cutter_comp", "G-code", "G41 / G42 cutter compensation", "", ST_ENUM, O(gc_cutcomp), 0, 2, 0, CUTCOMPS, 1, 0 },
	{ "gcode.block_delete", "G-code", "Block delete: skip lines that start with /", "", ST_BOOL, O(gc_block_delete), 0, 1, 0, 0, 1, 0 },
	{ "setter.mode", "Tool change", "Tool setter (length sensor)", "", ST_ENUM, O(setter), 0, 1, 0, SETTER_MODES, 1, 0 },
	{ "setter.x", "Tool change", "Tool setter X (machine)", "mm", ST_DBL, O(setter_pos[0]), -9999, 9999, DEC_POS, 0, 1, 0 },
	{ "setter.y", "Tool change", "Tool setter Y (machine)", "mm", ST_DBL, O(setter_pos[1]), -9999, 9999, DEC_POS, 0, 1, 0 },
	{ "setter.z", "Tool change", "Tool setter: start probing at Z (machine)", "mm", ST_DBL, O(setter_pos[2]), -9999, 9999, DEC_POS, 0, 1, 0 },
	{ "setter.travel", "Tool change", "Tool setter: probe down at most", "mm", ST_DBL, O(setter_travel), 1, 500, 1, 0, 1, 0 },
	{ "setter.seek", "Tool change", "Tool setter: seek speed", "mm/min", ST_DBL, O(setter_seek), 10, 1200, 0, 0, 1, 0 },
	{ "setter.latch", "Tool change", "Tool setter: measuring speed (back-off)", "mm/min", ST_DBL, O(setter_latch), 1, 300, 0, 0, 1, 0 },
	{ "macro.warm_rpm", "Macros", "Warm-up spindle speed", "rpm", ST_DBL, O(warm_rpm), 0, 60000, 0, 0, 1, 0 },
	{ "macro.warm_s", "Macros", "Warm-up time", "s", ST_DBL, O(warm_s), 1, 3600, 0, 0, 1, 0 },
};
const int NSETTINGS = ARRAY_LEN(SETTINGS);

void settings_defaults(settings_t *s)
{
	memset(s, 0, sizeof *s);
	/* docs/machine-settings.md: steps #2-5, speeds #91-94, soft limits #235-242,
	 * home #199-221 (home_pos is ours: vendor #214/215 semantics are unverified) */
	/* user 2026-10-23: the machine is 400 x 200 x 100 mm (X Y from their home switch at 0,
	 * Z down from its switch at the top) */
	const double smin[NAXES] = { 0, 0, -100, -99999 }, smax[NAXES] = { 400, 200, 0, 99999 };
	const double back[NAXES] = { 50, 50, 15, 0 };
	const int hdir[NAXES] = { 0, 0, 1, 0 }, lim[NAXES] = { 2, 3, 4, 0 }, alarm[NAXES] = { 10, 11, 12, 13 };
	for (int i = 0; i < NAXES; i++) {
		axis_set_t *a = &s->ax[i];
		a->steps_per_mm = 2000; a->max_speed = 20; a->accel = 300;   /* 20 mm/s = 1200 mm/min = vendor #91-94 = FPGA cap */
		a->jerk = 10000; a->corner_speed = 5;   /* jerk: 30 ms acceleration ramp; 3000 cost ~20 % on the rosette */
		a->soft_min = smin[i]; a->soft_max = smax[i];
		a->bench_min = smin[i]; a->bench_max = smax[i];       /* starts as the soft box: narrow it to the bench */
		a->home_search = i == AX_A ? 700 : 1000; a->home_locate = 50; a->home_pos = 0;
		a->home_backoff = back[i]; a->home_dir = hdir[i];
		a->dir_invert = i == AX_X; a->pulse_high = true; a->enabled = true;
		a->limit_port = lim[i]; a->home_port = lim[i]; a->alarm_port = alarm[i]; a->limit_level_high = a->home_level_high = true;
		a->output = i + 1;                                     /* each axis on its own connector */
	}
	s->home_order = 0; s->soft_limits = false;             /* off by default (user 2026-11-02); a saved config keeps its own */
	s->limit_level_high = true; s->home_combined = true; s->estop_port = 1; s->estop_level_high = false;
	s->pendant_estop = true;
	s->spindle_max = 24000; s->spindle_default = 12000; s->spindle_delay = 2;
	s->out_spindle = 1; s->out_flood = 2; s->out_aux = 3;
	s->out_enable = 0; s->enable_level = 0;                  /* user 2026-10-31: unused until chosen */
	s->safe_z = 5; s->jog_speed = 20; s->default_feed = 1000;
	s->lookahead = 64; s->junction_dev = 0.02;
	s->path_tol = 0.04;                                      /* owner 2026-11-28: smooth CAM polylines within 0.04 mm */
	s->park[0] = 380; s->park[1] = 180; s->park[2] = -5;      /* back corner, Z up (inside the soft limits) */
	s->tc[0] = 200; s->tc[1] = 20; s->tc[2] = -20;           /* front middle; Z: G53 Z-20 (owner 2026-12-19) */
	s->warm_rpm = 8000; s->warm_s = 120;
	/* G41/G42: refuse until the operator chooses (test manager 2026-11-07): many CAM posts write
	 * G41/G42 + D on a path that is already offset, and compensating by the full table radius
	 * would then cut a tool radius wrong without a warning */
	s->gc_cutcomp = 0;
	s->gc_dwell_ms = 2;                                      /* issue #3: a stock / Fanuc G04 P1000 must not become 1000 s */
	/* probe: no input until one is chosen; a slow, short, two-touch search (the input is read
	 * every 10 ms and the FPGA has ~30 ms queued, so the feed sets accuracy and overtravel) */
	s->probe_port = 0; s->probe_level_high = false;
	s->probe_feed = 100; s->probe_slow = 25; s->probe_travel = 25; s->probe_retract = 2;
	s->probe_plate = 0; s->probe_tip = 0; s->probe_clear = 10; s->probe_depth = 5;
	s->tc_mode = 0; s->tc_where = 0; s->tc_return_pct = 50;   /* user 2026-10-22: by hand, back at half rapid */
	/* user 2026-11-07: no tool setter on this machine - off, and no probe input; when one is
	 * fitted: a normally-open sensor (vendor #182 "Low"), probing from the top of Z */
	s->probe_port = 0; s->probe_level_high = false;
	s->setter = 0; s->setter_pos[0] = 10; s->setter_pos[1] = 10; s->setter_pos[2] = -5;
	s->setter_travel = 80; s->setter_seek = 200; s->setter_latch = 20;
	s->graceful_stop = true;   /* user 2026-10-18: brake at max deceleration, never lose steps */
	s->queue_ms = 50;   /* 2026-11-01: the FPGA's block queue, decoded and driven (docs/block-mode.md) */
	s->pos_dec = 3; s->tool_dec = 2; s->view_iso = 0; s->edge_dia = 0;
	s->pendant = true; s->quick_ms = 400; s->wheel_div = 4;
	s->jog_jerk = 0; s->pendant_follow = 0; s->approach_pct = 40;   /* user 2026-10-31 */
	s->pendant_smooth_ms = 200;   /* user 2026-11-01: 0.5 mm in 0.2 s is already too fast */
	s->wheel_reverse = true;   /* user, 2026-10-18: clockwise (numbers up) must move + and increase values */
	s->api = true; s->api_port = 8080; s->start_delay = 5; s->agent_msgs = true;
	/* user 2026-10-24: reading, programs, offsets, tools, settings, overrides and panel
	 * messages on; anything that can hurt someone at the machine off until chosen on the panel */
	s->api_programs = s->api_offsets = s->api_tools = s->api_settings = s->api_overrides = s->api_panel = true;
	s->remote_start = false;
	s->api_jog = s->api_moves = s->api_spindle = s->api_coolant = s->api_drives = s->api_keys = false;
}

double setting_get(const setting_desc_t *d)
{
	const char *p = (const char *)&SET + d->off;
	switch (d->type) {
	case ST_DBL: return *(const double *)p;
	case ST_BOOL: return *(const bool *)p;
	default: return *(const int *)p;
	}
}

void setting_set(const setting_desc_t *d, double v)
{
	char *p = (char *)&SET + d->off;
	v = CLAMP(v, d->min, d->max);
	switch (d->type) {
	case ST_DBL: *(double *)p = v; break;
	case ST_BOOL: *(bool *)p = v != 0; break;
	default: *(int *)p = (int)(v + (v < 0 ? -0.5 : 0.5)); break;
	}
	/* switching the per-axis level ON starts every axis at the shared level: nothing changes
	 * until an axis is set differently */
	if (!strcmp(d->key, "limits.level_per_axis") && SET.limit_level_per_axis)
		for (int a = 0; a < NAXES; a++) SET.ax[a].limit_level_high = SET.ax[a].home_level_high = SET.limit_level_high;
}

int axis_home_port(int a) { return SET.home_combined ? SET.ax[a].limit_port : SET.ax[a].home_port; }
bool axis_level_high(int a) { return SET.limit_level_per_axis ? SET.ax[a].limit_level_high : SET.limit_level_high; }
bool axis_home_level_high(int a) { return SET.home_combined || !SET.limit_level_per_axis ? axis_level_high(a) : SET.ax[a].home_level_high; }

const setting_desc_t *setting_find(const char *key)
{
	for (int i = 0; i < NSETTINGS; i++)
		if (!strcmp(SETTINGS[i].key, key)) return &SETTINGS[i];
	return NULL;
}

int setting_decimals(const setting_desc_t *d)
{
	return d->dec == DEC_POS ? SET.pos_dec : d->dec == DEC_TOOL ? SET.tool_dec : d->dec;
}

void setting_format(const setting_desc_t *d, char *b, size_t n)
{
	double v = setting_get(d);
	if (d->type == ST_BOOL) snprintf(b, n, "%s", v ? "ON" : "OFF");
	else if (d->type == ST_ENUM || d->type == ST_PORT) snprintf(b, n, "%s", d->opts[(int)v - (int)d->min]);
	else snprintf(b, n, "%.*f%s%s", setting_decimals(d), v, *d->unit ? " " : "", d->unit);
}

const char *setting_port_name(const setting_desc_t *d, int v)
{
	static char b[16];
	const char *o = d->opts[CLAMP(v, (int)d->min, (int)d->max) - (int)d->min];
	size_t n = strcspn(o, " ");                       /* "A (AP/AD)" -> "A" */
	snprintf(b, sizeof b, "%.*s", (int)(n < sizeof b ? n : sizeof b - 1), o);
	return b;
}

bool setting_parse_port(const setting_desc_t *d, const char *s, double *v)
{
	char *end;
	double num = strtod(s, &end);
	if (end != s && !*end) { if (num < d->min || num > d->max) return false; *v = num; return true; }
	for (int i = (int)d->min; i <= (int)d->max; i++) {
		const char *o = d->opts[i - (int)d->min];
		if (!strcasecmp(s, o) || !strcasecmp(s, setting_port_name(d, i))) { *v = i; return true; }
	}
	return false;
}

/* the outputs: one function each (the drive enable is one output for every axis) */
static const struct { const char *key; size_t off; const char *what; } OUTS[] = {
	{ "out.spindle", O(out_spindle), "the spindle (M3)" }, { "out.flood", O(out_flood), "coolant (M8)" },
	{ "out.aux", O(out_aux), "aux (M10)" }, { "drives.enable_out", O(out_enable), "the drive enable" },
};

const char *setting_conflict(const setting_desc_t *d, double v)
{
	static char why[96];
	int n = (int)v, mine = -1;
	for (size_t i = 0; i < ARRAY_LEN(OUTS); i++) if (!strcmp(d->key, OUTS[i].key)) mine = (int)i;
	if (mine < 0 || n <= 0) return NULL;
	for (size_t i = 0; i < ARRAY_LEN(OUTS); i++) {
		if ((int)i == mine || *(const int *)((const char *)&SET + OUTS[i].off) != n) continue;
		snprintf(why, sizeof why, "OUT%d is already used for %s - set that to - first", n, OUTS[i].what);
		return why;
	}
	return NULL;
}

int settings_save(const char *path)
{
	char *buf = NULL; size_t len = 0;
	FILE *f = open_memstream(&buf, &len);            /* built in memory, then replaced safely */
	if (!f) return -1;
	fprintf(f, "# Sea Otter settings - key=value, unknown keys are ignored\n");
	for (int i = 0; i < NSETTINGS; i++)
		fprintf(f, "%s=%.6g\n", SETTINGS[i].key, setting_get(&SETTINGS[i]));
	fclose(f);
	int r = file_replace(path, buf, len);
	free(buf);
	return r;
}

static const setting_desc_t *setting_legacy(char *key, double *v);
int settings_load(const char *path)
{
	FILE *f = fopen(path, "r");
	if (!f) return -1;
	char line[256];
	while (fgets(line, sizeof line, f)) {
		char *eq = strchr(line, '=');
		if (line[0] == '#' || !eq) continue;
		*eq = 0;
		double v = atof(eq + 1);
		const setting_desc_t *d = setting_find(line);
		if (!d) d = setting_legacy(line, &v);
		if (d) setting_set(d, v);
	}
	fclose(f);
	return 0;
}

/* keys from before the speeds went to mm/s (2026-11-01): the saved mm/min value is converted
 * once on load and the file is rewritten with the new key on the next save */
static const setting_desc_t *setting_legacy(char *key, double *v)
{
	static const struct { const char *old, *new; } R[] = {
		{ ".max_vel", ".max_speed" }, { ".corner_jump", ".corner_speed" }, { "jog.feed", "jog.speed" } };
	for (size_t i = 0; i < ARRAY_LEN(R); i++) {
		size_t kl = strlen(key), ol = strlen(R[i].old);
		if (kl < ol || strcmp(key + kl - ol, R[i].old)) continue;
		char nk[64];
		snprintf(nk, sizeof nk, "%.*s%s", (int)(kl - ol), key, R[i].new);
		*v /= 60.0;
		return setting_find(nk);
	}
	return NULL;
}

/* ---- work data ---- */
void workdata_defaults(workdata_t *w)
{
	memset(w, 0, sizeof *w);
	const double g54[NAXES] = { 273.510, 137.703, -96.201, 0 };
	memcpy(w->wcs[0].off, g54, sizeof g54);
	w->wcs[0].job = true;
	static const struct { double d, l; const char *n; } t[] = {
		{ 3.175, 52.41, "1/8\" downcut" }, { 4, 48.9, "4 mm ball" }, { 6, 61.205, "6 mm flat 2F" },
		{ 6, 58.33, "6 mm flat 3F" }, { 0, 44.1, "90° V-bit" }, { 12, 0, "edge finder" } };
	for (size_t i = 0; i < ARRAY_LEN(t); i++) {
		w->tool[i].dia = t[i].d; w->tool[i].len = t[i].l;
		snprintf(w->tool[i].note, sizeof w->tool[i].note, "%s", t[i].n);
	}
	w->loaded_tool = 3;
}

int workdata_save(const char *path)
{
	char *buf = NULL; size_t len = 0;
	FILE *f = open_memstream(&buf, &len);            /* built in memory, then replaced safely */
	if (!f) return -1;
	fprintf(f, "active=%d\nloaded_tool=%d\n", WD.active, WD.loaded_tool);
	for (int i = 0; i < NWCS; i++)
		fprintf(f, "wcs%d=%.4f %.4f %.4f %.4f %d\n", 54 + i, WD.wcs[i].off[0], WD.wcs[i].off[1],
			WD.wcs[i].off[2], WD.wcs[i].off[3], WD.wcs[i].job);
	for (int i = 0; i < NTOOLS; i++)
		fprintf(f, "tool%d=%.4f %.4f %s\n", i + 1, WD.tool[i].dia, WD.tool[i].len, WD.tool[i].note);
	fclose(f);
	int r = file_replace(path, buf, len);
	free(buf);
	return r;
}

int workdata_load(const char *path)
{
	FILE *f = fopen(path, "r");
	if (!f) return -1;
	char line[160];
	while (fgets(line, sizeof line, f)) {
		int n, job;
		double a, b, c, d;
		char note[64] = "";
		line[strcspn(line, "\r\n")] = 0;
		if (sscanf(line, "active=%d", &n) == 1) WD.active = CLAMP(n, 0, NWCS - 1);
		else if (sscanf(line, "loaded_tool=%d", &n) == 1) WD.loaded_tool = CLAMP(n, 0, NTOOLS);
		else if (sscanf(line, "wcs%d=%lf %lf %lf %lf %d", &n, &a, &b, &c, &d, &job) == 6 && n >= 54 && n < 54 + NWCS) {
			wcs_t *w = &WD.wcs[n - 54];
			w->off[0] = a; w->off[1] = b; w->off[2] = c; w->off[3] = d; w->job = job;
		} else if (sscanf(line, "tool%d=%lf %lf %63[^\n]", &n, &a, &b, note) >= 3 && n >= 1 && n <= NTOOLS) {
			WD.tool[n - 1].dia = a; WD.tool[n - 1].len = b;
			snprintf(WD.tool[n - 1].note, sizeof WD.tool[n - 1].note, "%.23s", note);
		}
	}
	fclose(f);
	return 0;
}
