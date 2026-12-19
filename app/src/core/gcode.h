/* Streaming G-code interpreter: text in, machine-coordinate operations out. Fanuc-style
 * dialect (most LinuxCNC / Grbl programs read the same). The full list, with what each code
 * does here, is in docs/user-manual.md "Supported G-code"; in short:
 *
 *   motion     G0 G1 G2 G3 (IJK or R; G17/G18/G19; G90.1/G91.1), G4 (P or X), G9, G61/G64 (P = path tolerance),
 *              G27 G28 G29 G30, G53, G93/G94/G95 (inverse time, per minute, per revolution)
 *   transforms G68/G69 rotation, G51/G50 scaling, G51.1/G50.1 mirror, G16/G15 polar
 *   offsets    G54-G59, G52 (local shift), G92/G92.1/G92.2/G92.3, G10 L2/L20 (work offsets),
 *              G10 L1/L10/L12 (tool table), G43/G44 Hn/G49 (Settings > G-code), G20/G21,
 *              G41/G42 Dn / G40 cutter radius compensation in G17 (Settings > G-code)
 *   probing    G31 (skip), G38.2 G38.3 G38.4 G38.5 - result in #5061-#5064, #5070 (Settings > Probe)
 *   cycles     G73 G76 G81 G82 G83 G85 G86 G89 with G98/G99, R Z Q P, K/L repeats, G80
 *   program    M0 M1 M2 M30 M60, M3 M4 M5, M6, M7 M8 M9 M10 M11, M98/M99 (O subprograms in
 *              the same file, P and L repeats), M97 (local, by N), N, O, %, ( ) ;, block
 *              delete /
 *   macro B    #1-#33 (local), #100-#199, #500-#999, system variables (positions, offsets,
 *              modal state, #3000 alarm, #3006 stop), [expressions], functions, IF GOTO,
 *              IF THEN, GOTO, WHILE DO / END, G65 calls with arguments
 *
 * A code that can be ignored without cutting anything different is accepted with a warning
 * (shown when the program loads); a code that would cut wrong or be unsafe if ignored
 * refuses the load, and the message says why. Unknown G codes refuse, unknown M codes warn.
 * Arcs are cut into chords (0.005 mm sagitta) one at a time, so memory stays flat. */
#ifndef GCODE_H
#define GCODE_H
#include "settings.h"

typedef enum { OP_LINE, OP_DWELL, OP_SPINDLE, OP_COOLANT, OP_PAUSE, OP_TOOL, OP_END } op_kind_t;
enum { PAUSE_M0, PAUSE_M1, PAUSE_TOOL };

typedef struct {
	op_kind_t kind;
	bool rapid;
	double end[NAXES];   /* machine coordinates, mm */
	double feed;         /* mm/min */
	int line;            /* 0-based source line */
	int arc;             /* != 0: chord of arc #arc (lets the planner keep speed) */
	double value;        /* S rpm, dwell s, tool number */
	int ival;            /* spindle 0/3/4, coolant mask (1 flood, 2 mist, 4 aux), pause kind */
	int8_t probe;        /* a probing move (OP_LINE): one of PROBE_* - it stops at the touch */
	float tol;           /* G1: path tolerance, mm; < 0 = planner.path_tol, 0 = exact (jogs, G61) */
} gc_op_t;

/* G31 / G38.2 / G38.3: stop on contact; G38.4 / G38.5: stop when contact is lost.
 * _ERR: reaching the end without it stops the program (G38.2, G38.4) */
enum { PROBE_NONE, PROBE_TOUCH, PROBE_TOUCH_ERR, PROBE_LOSE, PROBE_LOSE_ERR };

/* cutter compensation: an element of the path (programmed, or compensated on its way out) */
typedef struct {
	uint8_t kind;                 /* 0 line, 1 arc, 2 another op (held in order), 3 a move without X/Y */
	bool rapid, cw, stop, full;
	double s[NAXES], e[NAXES];    /* machine coordinates */
	double c0, c1;                /* arc centre (X Y) */
	double feed;
	int line;
	gc_op_t op;                   /* kind 2 */
} gc_ccel_t;

#define GC_DEPTH 8           /* M98 / M97 / G65 nesting */
#define GC_MAX_JUMPS 1000000 /* GOTO / loop / call jumps per run: more = an endless loop */

typedef struct {
	/* modal state - also what "resume from line" restores */
	bool absolute, inches, retract_r;
	int plane, wcs, motion, spindle, coolant, tool;
	int cycle;                    /* 0, or the active canned cycle (73, 81 ...) */
	double cy_r, cy_z, cy_q, cy_p; /* its modal R / bottom Z (machine mm), peck Q (mm), dwell P (s) */
	double cy_init;               /* G98 return level: Z when the cycle started */
	double feed, rpm;             /* feed: mm/min (G94) */
	int feedmode;                 /* 94, 93 (inverse time), 95 (per revolution) */
	double feed_rev, invf, bfeed; /* G95 mm/rev, G93 1/min, the feed of the move being built */
	bool arc_abs;                 /* G90.1: I J K are absolute */
	bool exact;                   /* G61: stop at the end of every move */
	double path_tol;              /* G64 P: path tolerance, mm; -1 = planner.path_tol */
	int ccomp;                    /* 40, or 41/42 accepted and ignored (Settings > G-code) */
	int tlo_code;                 /* 43, 44, 49 */
	double tlo;                   /* active tool length offset, mm, added to Z (0 unless Settings > G-code says so) */
	double g52[NAXES], g92[NAXES], g92_saved[NAXES];   /* local shift (G52), G92 shift: on top of G54-G59 */
	double mid[NAXES]; bool mid_set;                   /* G28/G30 intermediate point (machine), for G29 */
	double pos[NAXES];
	/* source */
	const char *text; size_t len, cur;
	int line;
	int prog_no, seq_no;          /* the O of the main program, the last N */
	bool started;                 /* a block was executed: a later O or % ends the main program */
	/* pending output (one block can yield several ops) */
	gc_op_t q[16]; int qn, qi;
	/* arc in progress */
	struct { bool on, stop; int n, i, a0, a1, a2; double c0, c1, r, start, sweep, h0, dh; double end[NAXES]; double feed; int line; } arc;
	int arc_seq;
	/* hole in progress (pecks are emitted a few ops at a time, like arc chords) */
	struct { bool on; int phase, n, line, reps; double depth, ret; double p[NAXES]; double inc[2]; } hole;
	double default_feed;
	double wcs_off[NWCS][NAXES];  /* private copy: G10 in a preview/seek must not touch WD */
	double tl_len[NTOOLS], tl_dia[NTOOLS];   /* ... and of the tool table */
	bool apply_g10;               /* real run: G10 (and #5221... writes) also update WD */
	int force_wcs;                /* >= 0: multi-part job, every G54-G59 maps to this WCS */
	/* subprograms, macro calls, loops */
	struct { size_t ret, sub; int ret_line, sub_line, reps; bool macro; } st[GC_DEPTH]; int sp;
	struct { size_t cur; int line; bool on; } dos[GC_DEPTH + 1][4];   /* WHILE ... DO1-3, per call level */
	struct { char letter; int num; size_t off; int line; } lbl[16]; int nlbl;
	long jumps;
	bool flow;                    /* the program jumps (M98, M97, G65, GOTO, WHILE): lines don't run in order */
	int lvl;                      /* macro (G65) level: which local variables */
	double loc[GC_DEPTH + 1][33], com[100], keep[500];   /* #1-#33, #100-#199, #500-#999; NAN = vacant */
	bool emit_now, bad, keep_warned;
	uint8_t named;                /* bit a: a move of the program sets axis a (the load box shows only those) */
	bool shift;
	/* G41 / G42 (Settings > G-code: compensate), XY plane: one move of lookahead */
	int cc;                       /* 41 / 42 while compensating (after a mirror: the side as cut), 0 off */
	double cc_r;                  /* tool radius, mm */
	bool cc_entry;                /* the next X/Y move is the entry move */
	bool cc_pend, cc_p_entry;     /* a programmed element waits for the next one (its corner); it is the entry */
	gc_ccel_t cc_p;
	double cc_ps[2];              /* its compensated start */
	double cc_prog[NAXES];        /* the programmed (uncompensated) position */
	double cc_apos[NAXES];        /* where the compensated output queued so far ends */
	gc_ccel_t cc_q[24]; int cc_qn, cc_qi;   /* compensated output, drained in order by gc_next */
	gc_ccel_t cc_hold[16]; int cc_hn;       /* ops after the waiting element: they follow it */
	bool cc_in_exec;              /* executing a block: push() keeps the order behind the queue */
	/* coordinate transforms in the work frame, applied to program positions (and arc centres)
	 * in this order: G51.1 mirror, G51 scale, G68 rotation. G16: plane words are radius/angle */
	bool xf;                      /* any of mirror / scale / rotation is on */
	bool mir[NAXES]; double mir_c[NAXES];
	double sc[NAXES], sc_c[NAXES];
	int rot_a0, rot_a1; double rot_c0, rot_c1, rot_deg;
	bool polar; double pol_r, pol_a;                   /* any G52 / G92 / tool length offset is non-zero (off() adds them) */
	/* the last probing move: where it stopped (machine), and whether it touched (#5061-#5064,
	 * #5070). Until the machine reports the real result (gc_probe_done) it is the target, as if
	 * it touched (G31, G38.2, G38.4) or not (G38.3, G38.5) - so a preview takes the normal path */
	double probe_at[NAXES]; double probe_ok; bool probed;
	bool cc_force;                /* the program asked for compensation itself: (cutter comp: compensate) */
	char cmt[64];                 /* the block's comment: the message of #3000 / #3006 */
	char err[112]; int err_line;
	bool cut;                     /* the line just read did not fit and lost more than comment */
	char warn[200]; int warn_line, warn_more;
	int mc_last;                  /* the last line that did so, -1 = none yet */
	int mc_line;                  /* first line that moves in machine coordinates (G53 with an axis, G28/G29/G30), -1 = none */
} gc_t;

void gc_begin(gc_t *g, const char *text, size_t len, const double machine_pos[NAXES]);
/* 1 = op written, 0 = end of program, -1 = error (g->err, g->err_line) */
int gc_next(gc_t *g, gc_op_t *op);
/* Interpret up to (not including) line `line` without emitting motion: rebuilds the
 * modal state and position for a resume. With subprograms and loops this is the FIRST time
 * the program runs that line. Returns 0, or -1 on error. */
int gc_seek(gc_t *g, int line);
/* A probing move has finished (the feeder waits for it): the machine stopped at `at`
 * (machine coordinates), touched or not. The program continues from there. */
void gc_probe_done(gc_t *g, const double at[NAXES], bool touched);
/* Long seeks call this every 1024 lines (main sets it: it streams the motion already
 * planned). A multi-part job seeks to its tool segment at every part switch - 59 000 lines,
 * 1.3 s on the controller - while the previous part's last moves are still running. */
extern void (*gc_yield)(void);

#endif
