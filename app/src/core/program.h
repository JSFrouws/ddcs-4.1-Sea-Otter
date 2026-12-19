/* A loaded G-code program: text, line index, and a decimated preview polyline in
 * WORK coordinates (so it doesn't depend on which WCS it will run on). */
#ifndef PROGRAM_H
#define PROGRAM_H
#include "../common.h"

#define PREVIEW_MAX 120000
#define PROG_MAX_TC 64           /* tool changes remembered (multi-part jobs cut per tool) */

typedef struct { float x, y, z; int32_t line; uint8_t rapid, wcs, peck; } pv_t;   /* wcs = the G54-G59 the move went through (0-5); peck = G73 / G83: which peck (1, 2, ...), else 0 */

typedef struct {
	char name[128], path[256];
	char *text; size_t len;
	int nlines;
	uint32_t *line_off;          /* byte offset of each line */
	pv_t *pv; int npv;           /* preview vertices; segment i = pv[i-1] -> pv[i] */
	/* every preview vertex is in WORK coordinates of its own WCS (pv_t.wcs: the one the
	 * move went through), so the view places it with the offsets as they are NOW, whatever
	 * changed since the load (2026-11-02). pv_wcs0 = the program's own WCS: the one G54-G59
	 * word it writes, else the one it starts in (active at load). */
	int pv_wcs0;
	uint8_t code_wcs;            /* bit k = the program writes G(54+k) itself: that WCS is fixed in the job */
	bool multi_wcs;
	bool incremental;            /* it writes G91: its positions depend on where it starts */              /* it writes two or more: no multi-part job (they would mix), it runs once */
	float lo[3], hi[3];          /* bounding box of cutting moves (view), work coordinates of each move's own WCS */
	uint8_t moved;               /* bit a: the program moves axis a (else its box is only the assumed start: not shown, not checked) */
	bool probe_first;            /* its first move is a probing move: it starts where the probe was put, no lift */
	float zclear;                /* highest work Z of its own moves: not of G53 / G28 / G30, those name the machine (the lift before a start) */
	float mlo[3], mhi[3];        /* ... of every move, rapids included (soft/bench limit check) */
	double est_s;                /* run time at 100 %, margin included (core/estimate.h); 0 until est_cum is there */
	float *est_cum;              /* seconds before each line, per override level: [line * EST_COLS + level], and its rapid part [line * EST_COLS + EST_RAPID];
	                                NULL while it is still being worked out */
	float *exact_cum;            /* seconds before each line at 100 %, from replaying the program through
	                                the real motion executor (dry): exact; NULL until that is done */
	uint32_t gen;                /* load counter: which program this is */
	/* tool changes: the M6 lines split the program into tool segments; segment 0 is before the
	 * first M6, segment i starts at tc_line[i-1] (the M6 line itself) */
	int ntc; int tc_line[PROG_MAX_TC]; int tc_tool[PROG_MAX_TC];
	/* good places to go to (Run, Shift + F5): the program's sections (comment lines that
	 * start a block, like CAM operation names) or, without those, every retract to the
	 * safe height it uses most (the highest Z that occurs often) */
	int *goto_line; int ngoto; bool goto_sections; float goto_z;
	char err[136]; int err_line;
	char warn[256];
	int mc_line;                 /* first line with G53 (with an axis) or G28/G29/G30: machine coordinates, needs homing; -1 none */
	bool loaded;
} program_t;

int program_load(program_t *p, const char *path);           /* 0 ok, -1 error (p->err) */
int program_load_text(program_t *p, const char *name, const char *text, size_t len);
void program_free(program_t *p);
/* copy line n (0-based) into buf, trimmed */
void program_line(const program_t *p, int n, char *buf, size_t sz);

#endif
