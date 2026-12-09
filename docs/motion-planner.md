# Motion planner: lookahead, corner speeds, S-curve

_2026-10-18. Code: [../app/src/core/motion.c](../app/src/core/motion.c), tests:
[../app/tests/test_planner.c](../app/tests/test_planner.c)._

**Since 2026-11-01 the planner's output goes to the FPGA's block queue**
([block-mode.md](block-mode.md)): the planner is advanced in fixed 10 ms blocks, each block
carries all four axes, and the loop keeps `motion.queue_ms` (default 50 ms) queued ahead of
now, so the pulses never pause between slices. Everything on this page about the planner
itself — lookahead, corner speeds, S-curve and jerk, the jog/wheel follower with its
feedforward and smoothing, the approach zone — is unchanged. The burst emitter (one burst
per axis per slice) was removed 2026-11-02. The two long sections at the bottom ("The half
a second late pendant", "Bursts back to back") were measured in the burst era and stay as
the record of why (the loop-stall and wheel fixes in the first still apply); the burst-end
wake, `BURST_MAX_S` and `slice_for_frame` they describe no longer exist.

## What a "segment" is

One straight line the machine moves along: a G0/G1 block, or one chord of an arc (G2/G3
are cut into chords that deviate at most 0.005 mm from the true circle). A 10 mm circle
is ~100 segments; engraving programs are often thousands of 0.01–0.1 mm segments.

## Lookahead depth

The queue (up to 512 segments) is kept filled to **at least `planner.lookahead` segments
(default 64) AND at least the braking distance from top speed** (at 200 % feed override,
jerk included). Lots of tiny segments therefore don't shorten the view ahead: in the test,
3000 segments of 0.01 mm run at full feed (20/20 mm/s) instead of crawling.

## Corner speed (per axis, not by angle)

At each junction every axis may change speed **instantly** by at most its
**corner jump** (`axis.X.corner_jump`, mm/min, default 300). The corner speed is the highest
speed at which no axis exceeds that:

| Corner | What happens (1200 mm/min feed, defaults) |
|---|---|
| X-only line bending 10° towards Y | Y must jump from 0 to v·sin10° → keeps full speed (20 of 20 mm/s) |
| 90° | X must drop to 0 and Y start → ~3.9 mm/s |
| reversal | X needs 2·v → nearly stops (an exact 180° reversal stops; one with a sideways component, like `G0 X-5` then `G1 X5 Y5`, keeps a few mm/s) |

A junction-deviation tolerance (`planner.junction_dev`, default 0.02 mm, 0 = off) adds the
usual centripetal limit; the lower of the two applies.

A run of chords at gentle turns (below 0.6 rad) is a curve, and the sideways acceleration
v²/r must stay within the axes' acceleration. The radius is the mean of both chord lengths
divided by the turn, at the junction and for both chords' own speed caps.

## Path smoothing (`planner.path_tol`, G64 P)

G1 runs (not rapids, arc chords or A moves) may leave each programmed point by up to the
path tolerance (default 0.04 mm, 0 = exact) so that CAM polylines run at feed. In the queue,
before a segment executes, the newest segment absorbs points that stay within tol/4 of a
longer chord (merge), and the queued vertices move within 3/4 tol of their programmed
points to minimise the bending energy Σ h·|κ|² (projected Gauss–Seidel over the newest 16
vertices). Turns above 0.6 rad are real corners and stay exactly where they are. Merged
segments show and resume from their first source line. Details, measurements and the math:
[path-smoothing.md](path-smoothing.md).

## Braking for what's coming

Every time segments are added (or the feed override changes) the planner re-plans:

- **backward pass**: each segment's entry speed ≤ its corner speed, its own and the
  previous segment's nominal speed, and the speed from which it can still brake down to
  the next segment's entry within its length (the end of the queue counts as a stop);
- **forward pass**: ≤ what acceleration can reach from the speed before.

It stops early once a value comes out unchanged (nothing before it can change), so the
cost per added segment is small even with a deep queue.

## Acceleration and jerk (S-curve)

Per axis: `axis.X.accel` (mm/s²) and `axis.X.jerk` (mm/s³, default 10 000). Along a segment
the limits are the tightest of the axes involved, scaled by the direction.

- Execution changes the **acceleration** at most by jerk·dt per tick, with rounded tops and
  rounded bottoms (speed eases into the target instead of slamming at full ±A).
- Braking starts when the jerk-aware stopping distance
  `(v² − ve²)/2A + (v + ve)·A/2J` (plus undoing any acceleration still in progress) reaches the
  distance left. From then on (since 2026-11-07) it **lands**: every tick it brakes at exactly
  `(v² − ve²)/(2 · distance left)` (never above A), so the segment ends at its exit speed ON
  its end point. The distance is integrated with the tick's average speed (exact for a
  constant deceleration) and the segment ends in the tick where the speed reaches the exit
  speed. Before, the jerk-shaped braking curve tapered to zero and was decided once per
  10 ms tick: it fell below the exit speed, sped up and braked again (hunting on chains of
  short segments), and a stop came to rest 5–15 µm short and crept up to the end point
  from a negative acceleration. The last steps of an arc arrived ~80 ms late, as a burst of
  their own (logic analyzer, 2026-11-07). The first landing (build local-22) ended too
  hard when braking began late: a short move still accelerating, or a soft jerk, finished
  its last block at 2.5–9 mm/s and then nothing (test manager). Since then:
  - the braking decision is made **one block ahead**, from the speed and acceleration the
    axis will have after this block (starting early only brakes more gently);
  - `brake_dist` counts undoing an acceleration in progress exactly (the speed still rises
    by a²/2J while it unwinds);
  - the landing deceleration allows for its own jerk ramp: d is chosen so that ramping the
    acceleration to −d at jerk J and then holding it ends exactly on the point;
  - a landing into the next segment (arc chords) keeps its deceleration; only a stop sets it
    to 0.
  `test_stop_tail` covers arcs, lines, a corner path and a 0.2 mm move at A 100/300 mm/s²,
  J 10 000/2 000, F120–F1200: no block-to-block speed step over 1.5·A·10 ms, the last block
  before rest at most ~0.2·A·10 ms, no late tail. The acceleration jumps to 0 at rest (as
  in every trapezoid stop); the jerk limit holds everywhere else.
- Planning across many segments uses each segment's **effective** acceleration
  `A·v/(v + A²/J)` (the average of a full S-curve speed change), so chains of tiny segments
  aren't charged a full jerk ramp per segment.

Measured in the tests while moving: acceleration and jerk stay within their limits.
At standstill moments (end of a move, the turning point of a reversal) any leftover
deceleration is dropped; nothing moves at that instant.

## Applied feed on the Run screen

The Feed bar is blue up to the selected override. While cutting, the speed actually applied
right now (`applied % = speed / programmed feed`) is marked, and the gap up to the selected
value is shaded **orange-grey**: you see the machine slowing for a corner or braking for
what's ahead. `GET /api/v1/status` reports it as `overrides.feedApplied`.

## Tuning

| Setting | Effect |
|---|---|
| `axis.X.corner_jump` up | faster through corners, harder on the mechanics |
| `axis.X.jerk` down | softer, smoother starts and stops; longer braking |
| `axis.X.accel` | overall braking / speed-up rate |
| `planner.junction_dev` | 0 = corners limited by the corner jump only |
| `planner.path_tol` | how far a G1 path may leave its points to run smoothly; 0 = exact |
| `planner.lookahead` | minimum segments ahead (distance-based depth applies too) |

Not verified with motors attached yet: the step counts are exact on the real FPGA, but the
smoothness of the pulse stream between 10 ms bursts can only be judged on a real axis.
(2026-11-01: in block mode there are no gaps between blocks; the owner, at the machine with
the block test tool: "very steady, with ramp ups and downs that are real nice".)

## Cost of smoothness (planned time, simulator)

| jerk (mm/s³) | Sign_rosette.nc | Bracket_v3.nc |
|---|---|---|
| 3 000 | 270 s | 71.6 s |
| **10 000 (default)** | 242 s | 69.7 s |
| 30 000 | 233 s | 69.0 s |
| ∞ (plain trapezoid) | 222 s | 68.4 s |

Corner jump 600 instead of 300 saves another ~3 %; 0 (stop at every bend) costs ~18 %. On the
real unit add the burst overhead (stop-go bursts, 40 000 steps/s ceiling): the rosette took 282 s
with the old trapezoid planner and 367 s with this planner at jerk 3000. Measure with
`tools/plan_bench.c` (virtual time, any program, several settings in one run).

## Measured on the real unit (2026-10-18, build local-54, jerk 10 000)

| | old trapezoid planner | this planner, before the render fix | **this planner** |
|---|---|---|---|
| Sign_rosette.nc (incl. 5 s start countdown) | 282 s | 367 s | **258 s** |
| Bracket_v3.nc (incl. countdown + M6 resume) | 86 s | 113 s | **93 s** |
| motion time lost to the 40 ms dt clamp | – | 18 % | **0** |

0 position faults in every run. The "before" column was CPU starvation from ~95 ms screen
renders, fixed in the UI by drawing/copying in pieces with a motion slice in between; the
planner itself costs ~0.13 ms per tick on the ARM926.

## Speed cap and stop overshoot (2026-10-18, after the graceful-stop change)

The real unit overshot stops by 2.0 mm (abrupt) and 3.1–3.5 mm (graceful) at 20 mm/s. Cause:
the plan ran at the FPGA's full 40 000 steps/s, but idle-only bursts with ~2 ms start overhead
can't sustain that, so a backlog of planned-but-unsent steps built up, and a stop still sent it.

- Planned axis speed is capped at **80 % of the FPGA ceiling** (32 000 steps/s = 16 mm/s =
  960 mm/min at 2000 steps/mm), per axis along the path direction. `vrun()` applies feed
  override (up to 300 %) and then this cap, so an override can never plan faster than the
  hardware delivers.
- One burst carries at most **30 ms** of motion (1 200 steps = 0.6 mm); the rest waits for
  the next slice. Steps in flight can't be recalled by a stop, so this bounds the abrupt-stop
  overshoot.
- The lookahead depth is sized with the same effective acceleration the planner uses, so tiny
  segments reach the cap (15.9 of 16 mm/s).

Simulator (now models the 2 ms burst overhead): backlog 0 steps at full speed; abrupt stop
0.00 mm overshoot; graceful stop 0.50 mm (≈ v²/2a 0.43 mm + jerk ramp).

On the unit (2026-10-18, Reset during a 60 mm X jog at the 16 mm/s cap, 3 runs each):

| Stop | Before the fix (20 mm/s) | After |
|---|---|---|
| Abrupt | ~2.0 mm | 0.51, 0.24, 0.28 mm |
| Graceful | 3.1–3.5 mm | 0.88, 0.97, 0.90 mm |

0 position faults, lostMs 0. The real FPGA runs on ~0.3–0.4 mm more than the simulator in both
modes: steps already in flight plus the time until the next tick notices the stop.

## Jogs and the wheel (2026-10-31, after the slow-wheel review)

Jogs and pendant moves do **not** run through the planner: `motion.c` `run_simple()` /
`follow()` chase a target per axis. Since the slow-wheel review (two Sea Otter sessions
reviewing, owner's choices):

- **Acceleration only by default** (`jog.jerk` = 0, a plain trapezoid): LinuxCNC and grbl
  jog without a jerk limit too, and the S-curve's A/J ramp-in (30 ms at 300/10 000, 3 s at
  the jerk 100 X once had) is pure latency at the wheel. A value in `jog.jerk` restores the
  S-curve for jogs only; programs keep each axis' jerk.
- **The wheel is read before the motion slice**, not after it (one tick of latency gone),
  and before a frame is drawn the slice that would fall inside the frame is run ahead
  (`main.c` `motion_slice_ahead`), so the burst in flight lasts the ~26 ms draw instead of
  ending a third of the way in. The screens also `ui_yield` between their parts.
- `pendant.follow`: *Exact* moves every click however long it takes (default, "50 clicks =
  50 mm"); *Velocity* keeps at most ~100 ms of travel plus the stop queued, so the axis stops
  with the wheel and drops what it could not keep up with (LinuxCNC's `jog-vel-mode`).
- **Approach zone** (`limits.approach_pct`, default 40): towards the nearer limit, inside
  the band between the bench box and the soft limit (at least 10 mm from whichever limit
  binds), jog and wheel speed is capped at that % of `max_vel`; away from it the full speed
  stays. Overtravel on a switch goes with v², so 40 % speed is 16 % of the braking distance.
- A click at x1 / x10 / x100 is 0.001 / 0.01 / 0.1 mm (`ui_pendant.c`).
- `GET trace` now also records `mpg` (raw wheel count), `bursts` and `held`, and records
  while the pendant is held, so a click's latency (count → burst → FPGA counter) can be
  read from one CSV (`app/tools/wheel_trace.py` does the reading). Since 2026-11-01 a `queue`
  column (blocks queued in the FPGA) follows `tick_us`; since 2026-11-02 the `bursts` column
  is `blocks` (blocks sent).

## The "half a second late" pendant (2026-11-01, measured on the unit)

Five pendant sessions traced through the real `api → loop → FPGA` path, with the owner at
the wheel and the instructions posted on the screen (`POST /api/v1/message`). What the
first trace showed: click-to-step latency of **20–65 ms**, but **73 holes of 520–570 ms**
in one session — the loop simply stopped, about every 700 ms. Three separate causes, each
invisible from the code and from the perf averages:

1. **`fsync()` on the position file at every move start.** `pos_track()` marks the file
   "moving" when an axis leaves rest, and the wheel leaves rest on every click. An fsync on
   this ext3/eMMC blocks the single thread ~550 ms. The tick now writes without fsync
   (kernel commit interval 5 s; the file is stale-marked either way); only the 30 s idle
   save and exit sync, and the idle save is skipped while the wheel is held.
2. **The start-correction replay.** `est_now()` (run screen + every `/status` poll) calls
   `prefix_update()`, which replays the program's first ~2000 ops twice whenever the machine
   position changed by ≥ 0.01 mm at rest — i.e. between every two clicks. 535–920 ms on a
   4928-line program. It is now a background job (`prefix_run`, same 1–3 ms budget as the
   estimate itself, from `est_background`), started only once the machine has stood still
   for a second with the wheel released; the old correction serves meanwhile
   (`est_settle()` computes it in one go for tests).
3. **The browser panel's raw 1.2 MB `/frame` poll** at 8 Hz: ~1 MB/s and half the CPU at
   idle. `/frame?since=N` + RLE and a 3 ms HTTP budget per tick (see api-reference.md).

Two wheel bugs found in the same traces:

- **"Skips a click / ignores a step back"**: detents were derived from a running
  remainder of counts, and the remainder left from the previous direction ate the first
  click after every reversal (11 lost clicks in one session). `ui_pendant.c` now takes the
  detent index from the absolute count — the wheel rests at multiples of `wheel_div`
  (every rest value in the traces was 0 mod 4) — with the boundary half a detent past rest,
  so a count of jitter cannot toggle it. 0 lost clicks since; counts in = steps out.
- **Stop-and-go per click.** Every click was its own full-speed move. `pendant.smooth_ms`
  (default 200) makes the wheel speed follow what is still queued: speed = queued
  distance / 0.2 s (floor: a 0.01 mm click's pace). One click is a gentle move, a steady
  turn one continuous move lagging the wheel by 0.2 s (traces: 2.5–3.3 s unbroken
  stretches), and the stop settles exponentially. Owner's rule: 0.5 mm in 0.2 s is
  already too fast. Then (owner: "smoother, not slower; a bigger error, more speed;
  average the input without delaying the first response") the wheel's own speed,
  averaged over ~80 ms (`motion_t.wheel_v`), is added as **feedforward**: speed =
  wheel speed + queued distance / 0.2 s. The correction term answers the first click at
  once; the average keeps a hard turn from building lag; both decay to the settle.

After all four: no loop hole over 110 ms during a session (the only ones left are the
first draw after start, and `GET trace` itself rendering 3500 rows — don't fetch it
mid-test), command reaction from standstill median 42 ms, p90 87 ms. Any loop section
over 100 ms is now named on stderr (`STALL_WATCH` in `perf.h`, `perf.stalls` counts them):
tick, scan, leds, render (and its parts), present, save, http, and the HTTP handler by path.

## Bursts back to back: the jumpy jog (2026-11-01, loop log on the unit)

A held jog key felt jumpy. The FPGA takes a burst only into an idle axis and needs ~2.3 ms
to start one, so continuous motion is a chain of bursts with a dead gap at every joint;
the status counters said **2217 slices found the axis busy for 1700 bursts sent**, and a
burst that ended between two 10 ms slices left the axis idle until the next one. The old
step cap (1200 steps = 30 ms at the top rate) was 150 ms at a jog's 8000 steps/s, so the
motor ran 0 → 23 mm/s → 0 every 150 ms. `GET /api/v1/debug?loop=1` prints every slice,
burst, wake and frame on stderr (`/tmp/seaotter.log`); it is what found the rest:

- **The loop slices at the burst's end** (`motion_t.burst_end_us`, `set_wake` / `g_served`
  in `main.c`) and then plans a whole `BURST_MS` (60 ms) ahead, so bursts are long and
  the next one is sent the moment the axis reads idle (retried per ms, 8 ms at most). An
  end that passed while the slice itself was still computing (1–4 ms) must still be
  served — dropped, it cost an 8 ms gap per burst.
- **Planner and motors in lock-step.** A regular slice that comes before planned time
  plans nothing (`el = 0`, `motion_tick` returns), and a burst's rate is its steps over
  its planned time minus the 2.3 ms start (`emit`): a fixed +11 % surplus plus 2 ms
  minimum slices let the planner run 50 ms further ahead per burst (767-step bursts for
  60 ms planned; the backlog never drained — the stop after a key release would have
  come seconds late). Planner lead now stays under one burst (1.8 mm at 20 mm/s).
- **`BURST_MAX_S` 0.030 → 0.080**: a frame takes 50–100 ms while jogging; the burst sent
  before it (`slice_for_frame`, which first waits for the one in flight) must outlast it.
  E-stop / Reset cut a burst with the FPGA stop; a planned stop brakes on the ramp anyway.
- The estimate's background replay gets 1 ms per tick while anything moves (it made every
  slice 3 ms late), and its dry bursts no longer appear in the loop log.

Measured after (jog test 9, Z then X at 20 / 16.7 mm/s): bursts chain with a median gap of
**2.0 ms** (the FPGA start), **dead time 4.2 % (Z) / 3.8 % (X)** of the moving time,
p90 gap 3.3 ms; 14 of ~190 wakes found the axis still busy and retried; one 58 ms outlier.
The 20 ms heartbeat trace still shows ~15 % "slow rows" — those are sampling artefacts of
the latched counters against 60–96 ms bursts, not gaps; the loop log timestamps are the
truth here. What is left per burst is inside the FPGA: whatever it does at a burst's
start and end (its own ramp, `RATE_B`), which only a logic analyser on the step line can
show — and whether appending to a running burst in the same direction is reliable at the
pulse level (docs/fpga-motion.md says it loses steps at some timings). That is the
remaining step to a truly continuous jog; the planner side is done.
