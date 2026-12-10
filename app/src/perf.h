/* Loop timing counters (reported in GET /api/v1/status as "perf"): where the CPU time goes
 * on the ARM926, and how much motion time the main loop's dt clamp throws away. */
#ifndef PERF_H
#define PERF_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {
	uint32_t loops;
	uint32_t tick_us_avg, tick_us_max;      /* ctl_tick (planner, motion, FPGA I/O) */
	uint32_t render_us_avg, render_us_max;  /* ui_render + display_present */
	uint32_t draw_us_avg, present_us_avg;   /* the two halves of a render */
	uint32_t gap_ms_max;                    /* longest real time between two ticks */
	uint64_t motion_ms, lost_ms;            /* motion time given to ticks / real time lost to the clamp */
	uint32_t stalls;                        /* loop sections over 100 ms, named on stderr (STALL_WATCH) */
	uint32_t tick_us_last;                  /* the last ctl_tick, for the trace's tick_us column */
	uint32_t part_us[5], part_max[5];       /* while a program runs: inputs, feeder, motion (planner + FPGA blocks), outputs, estimate - average and worst, us */
	bool debug;                             /* GET /api/v1/debug?loop=1: every slice, block and frame on stderr */
} perf_t;

extern perf_t PERF;
uint64_t now_us(void);

/* Which part of the loop held the machine up: anything over 100 ms (a motion slice is 10)
 * is named on stderr. The pendant trace showed 550 ms holes it could not attribute. */
#include <stdio.h>
#define STALL_WATCH(name, stmt) do { uint64_t sw_ = now_us(); stmt; uint32_t sw_ms = (uint32_t)((now_us() - sw_) / 1000); \
	if (sw_ms > 100) { fprintf(stderr, "stall: %s took %u ms\n", name, sw_ms); PERF.stalls++; } } while (0)

/* one part of ctl_tick, timed while a program runs (status: perf.parts / perf.partsMax) */
#define PERF_PART(i, run, stmt) do { uint64_t pp_ = now_us(); stmt; if (run) { uint32_t pd_ = (uint32_t)(now_us() - pp_); \
	PERF.part_us[i] = (PERF.part_us[i] * 15 + pd_) / 16; if (pd_ > PERF.part_max[i]) PERF.part_max[i] = pd_; } } while (0)

#endif
