# Slowdowns on CAM contours, and path smoothing (proposal)

_2026-11-23, implemented 2026-11-28 (owner's choice: step 1 plus the tolerance tube, default
0.04 mm). Simulator and unit tests only: not yet tried on the machine. See "Implemented" at the end._

## Symptom

On CAM programs made of G1 polylines (no arcs) the machine does not move continuously. It slows
down hard about twice a second during what should be one steady contour move. The test program
was a SolidCraft CAM concave finish pass, run in TryCut at F800.

Typical geometry (lines 4700–4800): 101 segments, 143 mm. The usual pattern is a long segment
(1–3.7 mm), then a tiny one (0.014–0.029 mm), then the next long one. The path turns 3–16° at
every vertex. The tiny segments look like rounding or tessellation points left by the CAM.

## Cause: the curvature cap treats every tiny segment as a tight curve

`motion_push` (`app/src/core/motion.c`) caps the speed of a chord on a gentle turn
(`motion_is_chord`: turn < 0.6 rad) at `motion_curve_limit(prev, &p, p.len)` = √(A · len / θ).
That is the centripetal limit v²/r ≤ A with r = chord / turn. It uses **the chord's own
length** (the 2026-11-03 fix, so that a stub would not throttle a long rapid next to it).

For a 0.017 mm segment with a 7° turn, that gives r = 0.14 mm, so v ≤ √(100 · 0.017 / 0.126)
= 3.7 mm/s, about **222 mm/min** at the unit's 100 mm/s². The real curve is nowhere near that
tight: the turn belongs to the long neighbours as much as to the stub. The planner obeys the
cap anyway. It brakes from 800 to about 220 mm/min before every stub and accelerates again on
the next long segment, which is too short to settle (at A 100, J 2000 the ramp back takes about
0.8 mm). One stub every 2–3 long segments gives about 2 dips per second.

## Measurements

| | time for lines 4700–4800 | mean speed | dips < 650 mm/min | slowest |
|---|---|---|---|---|
| ideal (F800 all the way) | 10.75 s | 800 | – | – |
| **current planner** (simulator, unit settings) | **14.46 s** | 595 | **31 (2.14 / s)** | 102–235 mm/min, every one at a stub |
| curvature radius from the mean of both chord lengths | 10.94 s | 786 | 0 | 708 mm/min |
| polyline merged to 0.005 mm first (Douglas–Peucker; 101 → 70 segments) | 11.02 s | 780 | 1 | 199 mm/min |
| both | 10.93 s | 787 | 0 | 775 mm/min |

Simulator = the real `motion.c` driven in dry mode in 10 ms ticks, with the unit's settings:
400 steps/mm, X/Y accel 100, jerk 2000, `corner_speed` 5, `junction_dev` 0.02, lookahead 64.

**On the unit**, TryCut at lines 6900–7290 (the same kind of contour), measured from the FPGA step
counters polled at about 17 Hz:
- median speed 727 mm/min; dips to 100–260 mm/min at the stubs, about twice a second;
- `overrides.feedApplied` falls to 5–50 % at each dip, so it is the planner's own decision;
- on long straight stretches the speed holds 800.

**Ruled out:**
- CPU or screen redraws: `perf.stalls` and `lostMs` did not change, and the FPGA queue stayed at 5–6 blocks.
- The block queue length (`motion.queue_ms`): the simulator has no CPU limits and shows the same dips.
- Lookahead depth: 64 segments plus the braking distance is enough. The planner brakes on purpose.

## Proposal

### Step 1: fix the curvature estimate (small, recommended now)

Take the radius over the length that actually forms the bend: the **mean of the two chord
lengths** for both caps, as `motion_corner_limit` already does at the junction. Circles (equal
chords) are unchanged. The case the own-length rule was made for, a 0.006 mm stub before a
306 mm rapid, gets a 153 mm radius length, so it is not throttled either. A real sharp corner
that a short segment cuts off is still limited at each junction by `corner_speed` and
`junction_dev`. Test to add to `test_planner`: the long–stub–long pattern keeps ≥ 90 % of the
feed, and the existing circle and stub cases still pass.

The simulator shows this alone recovers this contour: 14.46 → 10.94 s.

### Step 2: path tolerance, like LinuxCNC `G64 P<tol>` (the owner's request)

New setting **`planner.path_tol`** (mm, default 0.005, 0 = follow every point exactly). G-code
`G64 P<tol>` sets it for the program and `G61` turns it off (exact path), both until program end.

1. **Merge within tolerance, in the queue (streaming).** When a segment is pushed, try to extend
   the last queued, not yet executing segment so that it ends at the new point. Do it only if
   every original point it covers stays within `path_tol` of the merged line, and only for the
   same motion type, feed, plane and non-rapid moves. Non-motion ops (M-codes, dwell, tool
   change) end the merge. The merged segment carries the last source line, so the line display,
   resume points and the estimate keep working. It costs O(points) per merge, limited by a
   maximum merged length (for example 10 mm), which is cheap on the ARM926. It removes the
   stubs and the noise and gives the planner fewer, longer segments.
2. **Corners within the same tolerance.** Today `junction_dev` (default 0.02 mm) is the
   centripetal speed of an imagined arc, but the machine still drives through the sharp vertex.
   With `path_tol` set, use `path_tol` as that deviation, so there is one accuracy number instead
   of two. Real corner blending (leaving the vertex by at most `path_tol` on a short arc, as the
   LinuxCNC trajectory planner does) needs curved segments in the executor and `emit_block`.
   That is a larger change: only do it if steps 1 and 2.1 still leave visible slowing at corners.

Step 1 is a bug fix and stands on its own. Step 2.1 is the "draw a smooth motion through it
within 0.005 mm" behaviour. It also helps programs whose stubs are not at gentle turns. Both
need the usual unit test before they ship: a TryCut of this contour, with the step counters
sampled, before and after.

## Follow-up the same day: what the points are, and the tolerance-tube design

**This contour zig-zags.** The turn changes direction at 60 of 99 vertices, ±10–16° each. A point
that is left out lies 0.1–0.4 mm from a cubic through its neighbours. Against a smoothing spline
the vertices sit 0.02–0.15 mm off. So the points are not a fine sampling of a smooth curve. They
are a sawtooth up to 0.15 mm wide around one, which comes from the CAM. A tolerance of 0.005 mm
cannot smooth that away; it can only merge the stubs.

**Design (owner's request: find the smooth motion through the points within a tolerance).**
1. **Full-feed radius** R* = F²/A, which is 1.78 mm at F800 and 100 mm/s². A curve that never
   bends tighter than R* costs no time. Tighter parts run at √(A·R).
2. **Tolerance tube.** Find the curve with the least ∫κ² ds that passes within `path_tol` of every
   point: a smoothing spline with bounds, a banded system solved over the planner's lookahead
   window.
3. **Corner test, leave one out.** A point that lies more than `path_tol` from the smooth curve
   through its neighbours is a real corner. The curve is split there and the corner stays sharp.
4. **Speed from curvature.** v ≤ √(A/κ) and v ≤ (J/|dκ/ds|)^⅓, then the existing braking passes.
5. **Corners.** Take the faster of two legal ways through: blending within the tolerance,
   r = tol·cos(θ/2)/(1−cos(θ/2)) at v = √(A r), or taking it sharp with an instant change of at
   most `axis.corner_speed`, v = corner_speed/|Δu|. At 5 mm/s and F800 a sharp corner keeps full
   feed up to 21°. Blending does up to 8° at 0.005 mm and up to 24° at 0.04 mm.

Prototype on lines 4700–4800: a smooth curve inside a 0.04 mm tube has a tightest radius of
1.9 mm and takes 10.87 s, lowest speed 702 mm/min, with no vertex jolts. Step 1 alone takes
10.94 s but keeps a small change of direction at every vertex (each within `corner_speed`). The
ideal is 10.75 s. A greedy arc fit and a dense global QP were also tried. They were worse:
lsq_linear did not converge on 7000 unknowns, and the greedy fit kept the stale heading.

The default `path_tol` is the owner's call. Separately, the zig-zag is worth raising with the CAM.

## Implemented (2026-11-28)

- **Step 1:** `motion_curve_limit` gets the mean of both chord lengths for both caps, in
  `motion_push` and in the time estimate.
- **Tolerance tube:** new setting `planner.path_tol` (default **0.04 mm**, 0 = exact).
  `G64 P<mm>` sets it for the following moves, plain `G64` returns to the setting, and `G61`
  is exact. Each G1 op carries its tolerance (`gc_op_t.tol`). Jogs and other internal moves
  carry 0.
  - In `motion_push`, the newest queued segment absorbs the next point when every point it
    covers stays within tol/4 of the longer chord: up to 16 points and 10 mm.
  - The newest 16 vertices are then moved by projected Gauss–Seidel on the discrete bending
    energy Σ h_j·|κ_j|², each kept within 3/4 tol of its programmed point. So every
    programmed point stays within tol of the path driven.
  - A turn above 0.6 rad between programmed points is a real corner. It is pinned and the
    corner rules take it.
  - Rapids, arc chords, A moves, feed changes and non-motion ops end a run.
  - Queue entries 0 and 1 are never changed.
  - A merged segment keeps its first source line, so a resume never skips material.
- **Not done:** real blend arcs at corners. The executor still runs straight segments, so the
  smoothed path is a polyline whose vertices bend only a little. The leave-one-out corner
  test is not used, because this CAM output fails it at every zig-zag point (0.1–0.4 mm). The
  0.6 rad split the planner already used is the corner test instead.
- **Simulator, lines 4700–4800 (real `motion.c`, unit settings):**

  | tol | time | dips < 650 | worst point deviation | per-tick axis speed step, p99 / max |
  |---|---|---|---|---|
  | before | 14.46 s | 31 | – | – |
  | 0 (step 1 only) | 10.94 s | 0 | 0.009 mm* | 2.61 / 3.66 mm/s |
  | 0.005 | 10.93 s | 0 | 0.012 mm* | 2.52 / 3.06 mm/s |
  | 0.02 | 10.92 s | 0 | 0.023 mm* | 2.16 / 2.94 mm/s |
  | 0.04 | 10.90 s | 0 | 0.037 mm* | 1.76 / 2.50 mm/s |

  \* measured against the path sampled every 10 ms, which adds a few µm. More sweeps or a
  wider window (32/10, 64/30) change nothing: the vertices already rest on the edge of their
  tolerance circles. The CAM zig-zag (up to 0.15 mm) is wider than any sensible tolerance,
  so part of it stays.
- **Tests:**
  - `test_planner`, long chord + stub at ±7°: the feed holds.
  - `test_planner`, zig-zag contour with stubs and a 90° corner, at tol 0.04: 29 points
    merged, worst point 0.031 mm, largest per-tick axis step 0.13 mm/s (1.72 mm/s at tol 0),
    and the corner stays exact.
  - `test_gcode`: G64 P, G61, plain G64, inches, and out-of-range values.
- **Still to do on the machine:** TryCut of lines 4700–4800 (or 6900–7290) with the step
  counters sampled, before and after.

## How to reproduce

Extract a line range of the program as `line x y z feed` rows, push them through `motion_push`
with `m.dry = true`, call `motion_tick(&m, 0.010)` in a loop, and log `m.line` and the distance
moved per tick. The CORE sources from `app/Makefile` link without the UI.
