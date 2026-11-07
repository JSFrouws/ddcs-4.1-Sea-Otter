/* Custom moves (user 2026-11-07, redesigned with the owner after local-86): a short list of
 * steps entered on the panel, turned into an ordinary G-code program (work coordinates of the
 * active offset) and run like a macro. For facing a side, a slot, an outline or a few holes
 * without writing a program. Z0 is taken to be the top of the stock.
 *
 * The first three steps are always there (they can be edited, not removed or moved):
 *   1 start     the safe position X Y Z (Z: the safe height for every move in the air),
 *               feed, spindle
 *   2 tool      the tool (T1 - T12): changed as Settings > Tool change says; tool
 *               compensation uses its diameter from the Tools table
 *   3 first cut the Z of the first pass, and the ramp angle the tool goes down at
 * Then, each continuing from where the one before it ended (directions are the arrow keys):
 *   line      a direction and a length (feed, or rapid = up to the safe height, across)
 *   angled    an angle (from X+, counter-clockwise) and a length, or an end point relative to
 *             here, or an absolute end point (work coordinates); feed or rapid
 *   arc       starts in a direction (tangent), turns left (CCW) or right (CW): radius, angle
 *   drill     a hole here or at X Y: bottom Z, peck (0 = none), retract Z; G81 / G83. Its own
 *             depth: a repeat doesn't step it down
 *   tool      a tool change later on (drill with T2, then mill with T1)
 *   repeat    the steps from step N up to here, again and again Z dZ lower, down to a final Z
 *             (the last pass exactly on it); N follows its step when steps are inserted or
 *             removed before it. Repeat is the only thing that steps Z down.
 * Going down (the first cut, and every pass of a repeat) follows the shape: a ramp along the
 * path at the ramp angle (90 = straight down). A closed shape ramps along its own contour and
 * gets one more round at the final depth; an open path ramps forward and back over its first
 * part and runs its passes back and forth (or, with "lift and return", always forward).
 * Tool compensation (off / left / right of the path, half the diameter of the tool in use)
 * offsets the path itself: a closed shape all round with its corners meeting, an open one
 * sideways with its start; no G41/G42 (cmoves.c, "the offset"). */
#ifndef CMOVES_H
#define CMOVES_H
#include "../common.h"

#define CM_MAX 48
#define CM_FIXED 3                               /* start, tool, first cut */
enum { CM_START, CM_TOOL, CM_DEPTH, CM_LINE, CM_ANGLE, CM_ARC, CM_DRILL, CM_REPEAT, CM__N };
enum { CM_XP, CM_YP, CM_XM, CM_YM };          /* directions: the arrow keys */
enum { CM_BY_ANGLE, CM_TO_REL, CM_TO_ABS };    /* angled line modes */

typedef struct {
	uint8_t kind;
	uint16_t id;                 /* stable: what a repeat points at */
	int8_t dir;                  /* line, arc start: CM_XP ... */
	int8_t turn;                 /* arc: +1 left (CCW, G3), -1 right (CW, G2) */
	bool rapid;                  /* line / angled */
	uint8_t mode;                /* angled: CM_BY_ANGLE ...; drill: 0 here, 1 at X Y */
	double len, ang;             /* line: len; angled: angle (deg) + len */
	double x, y, z;              /* start: X Y Z (work, Z = safe height); angled / drill: X Y; first cut: Z */
	double r, sweep;             /* arc: radius, angle (deg, up to 360) */
	double ramp;                 /* first cut, repeat: ramp angle (deg, 90 = straight down) */
	uint16_t target;             /* repeat: from step id */
	double zstep, final;         /* repeat: down per pass (> 0), final Z */
	bool lift;                   /* repeat, open path: lift and return instead of back and forth */
	double depth, peck, rz;      /* drill: bottom Z, peck (0 = none), retract Z */
	double feed, rpm; int tool;  /* start: feed, spindle; drill: feed; tool: T */
} cm_step_t;

typedef struct {
	cm_step_t s[CM_MAX];
	int n;
	uint16_t next_id;
	int comp;                    /* 0 off, 1 left of the path, 2 right */
} cm_prog_t;

extern const char *const CM_NAMES[CM__N];
extern const char *const CM_DIRS[4];

void cm_init(cm_prog_t *p);                         /* the three fixed steps */
cm_step_t cm_new(cm_prog_t *p, int kind);           /* a step with defaults (not yet in the list) */
bool cm_insert(cm_prog_t *p, int at, const cm_step_t *s);   /* at = its index, CM_FIXED..n */
void cm_remove(cm_prog_t *p, int i);                /* not a fixed step; repeats pointing at it go too */
int cm_index(const cm_prog_t *p, uint16_t id);      /* -1: none */
/* steps are shown and named 1-based ("Step 4"); i is the index (0-based) */
void cm_describe(const cm_prog_t *p, int i, char *out, size_t n);
/* the program: G-code text; line_of[i] = the first line of step i (or -1). Returns the
 * length, or -1 with err (naming the step) */
int cm_gcode(const cm_prog_t *p, char *out, size_t cap, int *line_of, char *err, size_t errn);
int cm_save(const cm_prog_t *p, const char *path);
int cm_load(cm_prog_t *p, const char *path);        /* also the format before the redesign */

#endif
