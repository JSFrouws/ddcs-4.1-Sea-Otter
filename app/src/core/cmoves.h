/* Custom moves (user 2026-11-07): a short list of steps - line, angled line, arc, ramp in,
 * repeat - entered on the panel, turned into an ordinary G-code program (work coordinates of
 * the active offset) and run like a macro. For facing a side or cutting a simple shape
 * without writing a program.
 *
 * Every step continues from where the one before it ended. Step 0 is the start: X Y Z, feed,
 * spindle, tool. Directions are the four arrow keys: X+, Y+, X-, Y-.
 *   line      a direction and a length (rapid or feed)
 *   angled    an angle (from X+, counter-clockwise) and a length, or an end point relative to
 *             here, or an absolute end point (work coordinates); rapid or feed
 *   arc       starts in a direction (tangent), turns left (CCW) or right (CW): radius, angle,
 *             and an optional Z change (a helix)
 *   ramp in   down by a depth, zig-zagging along a direction over a width, never steeper than
 *             an angle; ends where it began
 *   repeat    the steps from step N up to here, again count times, each time Z lower by a step
 *             (N follows its step when steps are inserted or removed before it)
 * Tool compensation (off / left / right of the path, half the tool's diameter from the Tools
 * table) offsets the path itself: a closed shape all round with its corners meeting, an open
 * one sideways with its start; no G41/G42 (cmoves.c, "the offset"). */
#ifndef CMOVES_H
#define CMOVES_H
#include "../common.h"

#define CM_MAX 48
enum { CM_START, CM_LINE, CM_ANGLE, CM_ARC, CM_RAMP, CM_REPEAT, CM__N };
enum { CM_XP, CM_YP, CM_XM, CM_YM };          /* directions: the arrow keys */
enum { CM_BY_ANGLE, CM_TO_REL, CM_TO_ABS };    /* angled line modes */

typedef struct {
	uint8_t kind;
	uint16_t id;                 /* stable: what a repeat points at */
	int8_t dir;                  /* line, arc start, ramp zig-zag: CM_XP ... */
	int8_t turn;                 /* arc: +1 left (CCW, G3), -1 right (CW, G2) */
	bool rapid;                  /* line / angled */
	uint8_t mode;                /* angled: CM_BY_ANGLE ... */
	double len, ang;             /* line: len; angled: angle (deg) + len */
	double x, y, z;              /* start: X Y Z (work); angled: end X Y; arc: Z change */
	double r, sweep;             /* arc: radius, angle (deg, up to 360) */
	double depth, width, ramp;   /* ramp in: depth (mm, down), zig-zag width, max angle (deg) */
	uint16_t target; int count; double zstep;   /* repeat: from step id, extra times, Z per pass */
	double feed, rpm; int tool;  /* start */
} cm_step_t;

typedef struct {
	cm_step_t s[CM_MAX];
	int n;
	uint16_t next_id;
	int comp;                    /* 0 off, 1 left of the path (G41), 2 right (G42) */
} cm_prog_t;

extern const char *const CM_NAMES[CM__N];
extern const char *const CM_DIRS[4];

void cm_init(cm_prog_t *p);                         /* just the start step */
cm_step_t cm_new(cm_prog_t *p, int kind);           /* a step with defaults (not yet in the list) */
bool cm_insert(cm_prog_t *p, int at, const cm_step_t *s);   /* at = its index, 1..n */
void cm_remove(cm_prog_t *p, int i);                /* not the start; repeats pointing at it go too */
int cm_index(const cm_prog_t *p, uint16_t id);      /* -1: none */
void cm_describe(const cm_prog_t *p, int i, char *out, size_t n);
/* the program: G-code text; line_of[i] = the first line of step i (or -1). Returns the
 * length, or -1 with err (naming the step) */
int cm_gcode(const cm_prog_t *p, char *out, size_t cap, int *line_of, char *err, size_t errn);
int cm_save(const cm_prog_t *p, const char *path);
int cm_load(cm_prog_t *p, const char *path);

#endif
