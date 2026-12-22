# Sea Otter — DDCS V4.1 user manual

For the person at the machine. Sea Otter is the replacement controller software for the
DDCS V4.1 (`app/`). This manual covers daily use. Design background is in
[operator-procedures.md](operator-procedures.md), the network API in
[api-reference.md](api-reference.md).

> **Runs on a real machine (2026-11-03).** Tested on a DDCS V4.1 with its drives
> connected: step-exact positions, real CAM programs up to 64 000 lines, jogging, homing on
> the switches and controlled stops through the real input path. Do your own first tests
> with a hand on a hard-wired E-stop that cuts the drives. No warranty, no liability: see
> the README.

---

## 0. Installing

From a USB stick, no PC tools needed on the controller: [usb-install.md](usb-install.md).
In short: copy the `ddcsv4` install folder to a FAT32 stick, set the IP address in
`network.conf`, plug it in, switch on, then take the stick out. The browser panel and the
API answer at `http://<that IP>:8080/`. This is the controller's own update route: the
vendor's manual (section 3.4.3) updates its software the same way.

**Back to the original software:** download the newest DDCS V4.1 software from Digital Dream
at [www.ddcnc.com › Downloads › Software & firmware](http://www.ddcnc.com/?m=home&c=Lists&a=index&tid=106&lang=en)
(newest at the time of writing: *DDCS V4.1 (2025-04-04) software*), unpack it, copy its
`ddcsv4` folder to an empty FAT32 stick, power off 10 s, insert, power on, wait ~30 s, remove
the stick. Details in [usb-install.md](usb-install.md#restoring-the-original-software).
Remote access with a password: [ssh-setup.md](ssh-setup.md).

## 1. The screen

```
┌ mode │ screen title · program · line ───────────── WCS · Homed · state ┐
│ banner (only when something needs you: E-STOP, LIMIT, DRIVES OFF, countdown) │
│                                                          │ TAB   │
│                 screen content                           │ SHIFT │
│                                                          │ MODE  │
├ F1 ─┬ F2 ─┬ F3 ─┬ F4 ─┬ F5 ─┬ F6 ─┬ F7 ─┬ build ───────────────────────┤
```

- **Top right**: active work offset (G54…), `Homed XYZA` or, in amber, `NOT HOMED!`, and the machine **state**
  (READY, RUN, HOLD, TOOL CHANGE, E-STOP, LIMIT, DRIVES OFF, SIMULATE…).
- **Soft keys F1–F7** along the bottom: their labels change per screen. **F7 is always
  Page R**: it opens the **screen menu** (below). With **Shift** lit the keys show their second functions; a key turns amber
  only when Shift changes it (a key that stays the same, such as Pause while something moves,
  keeps its colour), and the Shift button on the right turns orange.
- **A greyed-out key** does nothing in the state the machine is in. It stays readable, and
  pressing it says why. The rule is the same on every screen: a key is greyed out exactly
  where its press would be refused. Examples: Start while a program runs, with no program
  loaded or with the drives off; Pause while nothing moves; **F5 TryCut** while a program
  runs, is paused, waits at a tool change or a remote start counts down; Shift + F5 *Goto
  line* while a program runs or is paused; Home, Goto 0 and Spindle on the Jog screen with
  the drives off; the table keys on Work offsets while something moves; Load on Files at a
  tool change; Reset while the E-stop is pressed; an axis without a home switch in the Home
  menu; the F1-F5 keys in the probe list, where only F6 does something. A menu whose every
  entry would be refused (Home with the drives off, the WCS menu while a program runs) does
  not open: its key is greyed out and says why.
- **A key without a label** (a dash) does nothing at all, in every state.
- **Keys that overwrite or delete stored data ask first**: a box names what will change, with
  the old and the new value. **Enter** = yes, any other key = no; it goes away after 30 s or
  with the screen. On the **Work** table the two such keys are on the Shift layer: **Shift +
  F2 From pos** (the selected cell becomes the machine position, so work zero of that axis is
  where the tool is) and **Shift + F5 Clear** (the whole row becomes 0). Plain F2 and F5 do
  nothing there. Deleting a step in Custom moves (F3) asks the same way.
- **An orange key** (soft key or side button) means its mode or menu is active, for
  example Zero axis or Probe·Macro on the Run page, the screen menu on Page R, or Shift.
  Machine states such as the spindle or an output keep their on/off line instead.
- **Right strip**: what **Tab**, **Shift** and **Mode** do right now. Under Tab it says which
  pane has the focus, counting the panes Tab reaches at that moment: *pane 1/3* on the Run
  screen while nothing runs, *pane 1/2* and *2/2* while a program runs or is paused (the jog
  pane is skipped then).
- **Toasts** (white box near the bottom): the result of what you just did, or why a key
  was refused. Nothing is refused silently. A message stays until the next one comes, at
  most 5 s (a refusal 7 s), or 0.3 s per character when that is longer (30 s at most).

## 2. Keys

| Key | Does |
|---|---|
| **Mode** | Run ↔ Jog. While a program runs, holds or waits at a tool change, Mode always returns to the Run screen, from any screen. Jog is locked while a program runs or holds (not during a tool change). |
| **F7 Page R** | Opens the **screen menu**: the soft keys become the screens, press one to go there (see below). Page R again or Cancel closes it |
| **Shift + F7** | Back to the last screen. While a **message box** is up: acknowledges it instead (below) |
| **Tab** | Next pane on the screen (e.g. Toolpath ↔ Program) |
| **Shift** | ALT layer for the next key (lit while active): touch-off, second functions (below) |
| **Y± / X±** | Move in lists and tables; jog in Jog |
| **Enter / Select / Modify** | Open / accept / edit the focused item |
| **Cancel** | Back / discard |
| **F1 Start** | Start or resume the program |
| **F2 Pause** | Feed hold on **every** screen while something moves. Once the program is on hold the key reads **Stop**: it ends the run and keeps the resume point |
| **F3** (called *F3 Reset* in this manual) | The key reads what a press does right now, on every screen. **Stop**: it ends what is going on and the resume point stays: homing (*ends homing*), a Goto move (*ends the move*), probing, a macro (*ends the macro*, or *cancel macro* before Start), a tool change (*ends the program*), a remote start counting down (*cancel start*), at a limit or idle on Run (*all off*: spindle, coolant, outputs). While a program runs it reads **Stop · pause first**, greyed out: it does **not** stop a running program. **Reset**: only where it goes back to line 1: on a paused program, or on Run with a resume point (*to line 1 (asks)*). **Drives · switch ON** after DRIVES OFF. **E-stop · release it** (greyed out) while the E-stop is pressed. **Close · agent card** on Run with an agent card open. Never Pause |

**The screen menu** (Page R, then):

| F1 | F2 | F3 | F4 | F5 | F6 | F7 |
|---|---|---|---|---|---|---|
| Run | Macros | Tools | Files | Work | Settings | close |

Jog isn't in the menu: **Mode** goes there directly. While something moves, F2 and F3 stay
**Pause** and **Reset**, menu or not. The menu closes after any key, or by itself after 8 s.

**Second functions (Shift, then the key)**:

| Screen | F1 | F2 | F3 | F4 | F5 | F6 |
|---|---|---|---|---|---|---|
| Run | Start from the line picked in the listing | **WCS menu**: F1-F6 become G54-G59 (also **A+**, see below) | Rewind to line 1 (asks first) | View: fit / reset | **Goto line** (below) | Coolant on/off |
| Jog | Home | **Safe Z** (Z up only) | Drives | Step size back | WCS back | Coolant on/off |
| Work | | | | **Job: none** (clears every JOB mark) | | |

A running program still pauses with F2, Shift or not (F3 Reset does nothing to it: § 3.5).

**Message box.** Someone working remotely can put an instruction on the screen over the
network (amber box above the soft keys, on whatever screen you are on, headed *MESSAGE FOR
THE OPERATOR*). Do what it says, then press **Shift**, then **F7**: the line at the bottom
says what that confirms (*Shift+F7: Part clamped*). The box goes and the sender sees it
done. While the box is up, Shift + F7 only acknowledges; it does not change the screen.
Every other key works as usual, F2 Pause and F3 Reset included.

## 3. Daily procedure

### 3.1 Power up
1. Switch on. If the E-stop is pressed, release it. The banner tells you what's needed.
2. **Mode** → Jog. **F1 Home** opens the Home menu on the soft keys: **All** (in the
   configured order), **X**, **Y**, **Z**, **A** for one axis, **Return** (since 2026-11-02).
   Homing one axis leaves the homed state as it was; a failure un-homes. Homing is only
   needed for soft limits. Reset stops homing.
3. *Optional:* **Keep the homed state after a restart** (*Settings › Homing & limits*, off by
   default). The position is saved 2 s after every stop. After a restart or power cut,
   Sea Otter is still homed if the machine was at rest when the power went. It is not homed
   if the power went while it was moving. For a quick reboot when you don't need the last
   hundredth: the drives were reset too (a small *clunk* is normal), so expect up to
   1/100–1/50 turn, **0.05–0.1 mm on a 5 mm screw**. Home again for precision work.

### 3.2 Load a program
1. **Page R** → Files. **F3** switches Local / USB. **Y±** picks a file. Folders are listed
   first (cyan), then the programs: **Select** opens a folder, **Cancel** (or the `..` line)
   goes back up. Only `.nc`, `.ngc`, `.tap`, `.gcode` and `.txt` files are listed; **F5 All
   files** shows everything.
2. **F1 Load** (or Select). The whole file is checked first. The dialect is Fanuc-style
   (most LinuxCNC and Grbl programs read the same), with subprograms, macro variables and
   loops. Codes that change nothing on this machine are **accepted with a warning**
   (amber, on the Files page and in the load message). Only codes that would cut something
   different if ignored, or are unsafe, **refuse the load**: the message gives the line and
   the reason. The full list is in **§ 10 Supported G-code**. A file that does not load leaves
   the program loaded before it (and its resume point) as it was, and you stay on the Files
   page; only a program that loads (warnings or not) switches to the Run page.
   A program written in G91 (incremental) moves relative to where it starts: Start after a
   stop, resume-from-line and every part of a multi-part job rebuild it from that start
   (on each part relative to its zero). Before it has run, that is work zero at safe Z,
   as the preview shows it.
   The Files page then shows the program's box (cutting moves, work coordinates; `-` for an
   axis the program never moves) and whether **every** move, rapids included, stays inside
   the soft limits - the same check Start makes.
   G53 (with an axis), G28, G29 and G30 move in **machine coordinates**, which only mean
   something once the machine is homed: a program with them is refused at Start until it is
   (the message names the line). CAM posts often end with `G53 G0 Z0` - machine Z0 is the Z
   switch at the top. Simulate runs regardless.

### 3.3 Zero the workpiece
1. Jog to the part's edge (Jog: arrow keys; **F4 Step** picks 0.01 / 0.1 / **0.5** (the
   default) / 1 / 10 mm or continuous).
   - **A press moves one step**, and presses add up: ten quick presses of 0.5 mm make
     exactly 5 mm, also when you press faster than the axis moves. Reset (F3) stops it and
     drops what is left.
   - **The step is made at its own, modest speed**: the step's distance in about 0.3 s
     (0.2 s + the motion kept queued + a margin; a 0.5 mm step runs at about 1.8 mm/s), never
     above the jog speed. A press let go within 0.2 s is exactly the step.
   - **Held on**, the key jogs on continuously without stopping in between (2026-12-09):
     where the step would begin to brake, the axis keeps the step's speed and speeds up from
     there, 9 mm/s more every second, up to the jog speed. The speed never drops between
     the step and the continuous part. Releasing it brakes, at the axis's acceleration.
   - *Continuous* has no step: the key jogs from the press on a slow ramp (1 mm/s for the
     first second, then 9 mm/s more every second), for small continuous moves. The step is set only on the Jog page (F4); the Run page's jog pane shows
     it in its title.
2. **Shift + the axis key towards the part** sets that axis: with an edge Ø set (Jog setup,
   or Tools › F3) it accounts for the radius (X+ edge → X = −Ø/2). Press the same key again
   to set 0 instead.
3. Z: touch the top, **Shift + Z−** → Z = 0. With a probe or touch plate: § 3.3a.
4. Check with **Goto 0** (Jog F2): Z up to safe height, then XY to 0. A blue banner shows it
   while it moves. **F2 Pause** holds it and **F1 Start** continues it, from any screen.
   **F3 Reset** ends it. **Shift + F2** on Jog is *Safe Z*: Z up only.
5. Several parts: **Jog F5 WCS** steps to the next work offset (G54 → G55 → … → G59 → G54, the same
   with Shift). The bottom-right pane of the Jog screen shows all six; the active one, which a
   touch-off sets, is bright. Not while a program runs or waits at a tool change; on **Work** mark them **F4 In job**.
   Start then cuts **per tool**: everything the first tool does, on every JOB part in turn,
   then **one** tool change, then the second tool on every part, and so on. So 4 parts
   with 3 tools means 3 tool changes, not 12. Between parts Z goes up to the safe height.
   **Shift + F4** on Work clears the job. *Settings › Tool change › Several JOB parts: cut*
   switches to **one part at a time**: each part is finished with all its tools before the next
   one starts (a tool change per tool per part, but every part is done early). The colouring
   in the view and the resume part (Modify) follow the chosen order.

### 3.3a Zero with a probe or touch plate
Any touch probe or touch plate that switches an input works: a plate with a clip on the
tool, a 3D probe, or a tool setter. Set it up once in *Settings › Probe*:
- **Probe input**: the input it is wired to (`-` by default: until then G31 / G38 programs
  do not load and the probe routines refuse). The I/O screen (Settings, **F6**) shows the
  input change when you touch the probe.
- **Probe active when open**: off for a plate or a normally-open probe (active when the
  contact closes); on for a normally-closed probe (a broken wire then reads as touched).
- **Search feed** (100 mm/min) and **Second touch feed** (25 mm/min): the routines search,
  back off by **Back-off** and touch again slowly. **Touch plate thickness**, **Probe tip
  diameter**, and for edges and corners **out beside the edge** (10 mm) and **down below the
  top** (5 mm).

**Running a routine:** **Work** page, **F6 Probe** (or **Alt + Modify** on the Run page), **Y±**
pick, **Select**. The routine is armed like a macro (§ 5): **F1 Start** runs it, **F2** holds,
**F3 Reset** stops. It sets the **active** work offset (G54–G59) and comes back to where it
started.

| Routine | Start | Sets |
|---|---|---|
| Probe Z - touch plate | tool above the plate (within *Furthest search*) | Z0 = the surface the plate lies on (plate top = plate thickness) |
| Probe X - left / right edge, Probe Y - front / back edge | **above** the work, within *out beside the edge* of that edge | that axis: 0 = the edge (half the tip added) |
| Probe corner - front left / front right / back left / back right | above the work, near that corner | X and Y: 0 = the outside corner |
| Probe bore centre | inside the hole, below its top | X and Y: 0 = the centre of the hole |

Edges and corners go out beside the edge, down, and search back in. If the probe touches on
the way down (started too far from the edge), the routine stops with a message and changes
nothing. A search that finds nothing within its distance stops too.

**Accuracy:** the input is read every 10 ms, and the position is the motor counter at that
moment, so the result is within *feed × 10 ms*: 0.017 mm at 100 mm/min, 0.004 mm at the 25
mm/min second touch. The probe runs on past the touch by about *feed × 40 ms* (0.07 mm at
100 mm/min) while it brakes, so the probe or plate must give way that much: keep the
search feed slow. The routines are ordinary macro files (`macro-probe-*.nc`); copy one into
your macros folder to change it, or write your own with G38.2 and `#5061`–`#5063` (§ 10).
A G38.2 on its own only measures; only the routines (or your own G10 L20) set a work zero.

**On screen:** while the probe input reads touched, an amber **PROBE** shows in the top bar on
every screen. After a program or routine that probed, the end message shows where it
touched (e.g. "Finished · probe Z-44.387", work coordinates) for 12 s. The Work page's probe
pane keeps the last result.

**Jogging into it:** with a probe input set, a touch while jogging (keys or wheel, any axis)
or during Goto 0 / Safe Z stops the motion with "Probe touched - jog stopped". It brakes on the
jog's ramp, so it runs on by the jog's braking distance (about 2 mm at 1200 mm/min): jog
slowly near the work. Moving away from a touch is never stopped. A contact that bounces as it
closes or lifts off (a loose clip, a real probe) counts once: a bounce shorter than 30 ms
neither stops a jog nor reads as "already touching" at the next probing move.

### 3.4 Check, then run
**F5 TryCut** on Run cycles what Start will do:

| Armed | What happens |
|---|---|
| **Run** | The real job. **Z first goes straight up, clear of the program**: to 10 mm above the highest Z the program goes to in work coordinates (rapids included; a `G53 G0 Z0` or G28 retract to the top of the machine does not count), at most 1 mm under the top of the Z travel, and never down. Only then does the first move go across. Not for a macro, a program that begins with a probing move or a G91 program: those start where the tool stands |
| **TryCut** | Spindle off; Z goes once to the **clearance level** (work Z0 + Safe Z) and stays there. The machine flies the whole path in the air. The program's M3 / M5 do nothing; **F6 Spindle** switches it by hand, running or paused, and it goes off when the TryCut finishes, is stopped or hits an E-stop |
| **Simulate** | Nothing moves. The position readout turns **orange**: those coordinates are fictitious. Afterwards the real position is shown again. M0/M1/M6 pauses still stop it, just like a real run |

**F1 Start**. A program started over the network counts down on the panel first
(default 5 s); **Reset cancels**.

F5 only changes while the machine is idle: while a program runs, is paused or waits at a
tool change, during homing, a Goto move or probing, and during the countdown of a remote
start the key is greyed out and a press says why.

### 3.5 During the run
- **Overrides**: while the program runs or is on hold nothing can be jogged, so the pendant's
  axis switch picks an override: **X = feed**, **Y = spindle**, **Z = rapid**. Hold the
  dead-man and turn the wheel: 2 % per click. A coloured balloon with X, Y or Z stands in
  front of each bar while the program runs, and the picked one lights up. The same balloons
  stand around the X, Y, Z and A of the coordinates whenever the axes can be jogged (Run and
  Jog screens): the balloon shows what the switch position acts on right now.
  With the switch on OFF or on 4 the wheel changes no override.
  Feed and spindle go up to **300 %**. The bars stop at 200 % and the number shows the rest
  in amber. The rapid bar is half width, so 100 % lines up on all three bars.
- **Feed and rapid are linked** (a chain symbol behind *Feed* and *Rapid*): the rapid follows
  the feed down and never goes above 100 %. Turning the rapid itself (switch on Z) **unlinks**
  it: the chain on *Rapid* is struck through and the feed no longer moves it. **To link them
  again**, turn the rapid back to the value the feed would give it (the feed's percentage, or
  100 % when the feed is above 100): the message says *follows the feed again*. The run-time
  estimate splits its time into feed moves and rapids and applies each percentage to its
  own part.
- **The speed is capped** at what the controller can actually deliver (960 mm/min per axis
  at 2000 steps/mm). A higher F or override runs at the cap.
- **Run time** (top right of the toolpath): *estimate* while idle (the whole program, every
  JOB part), *remaining* while it runs, holds or waits at a tool change. It follows the feed
  override and the rapid override at once, each on its own part of the time. It is worked out the way the motion
  planner moves: acceleration, corners, the controller's speed limit, dwells and the spindle
  spin-up wait, and from where the machine stands now. It is exact: the controller replays the
  program through its own motion control in the background. On the controller a 4-minute
  engraving was estimated at 261 s and ran 260.9 s. Right after loading, a first figure from a
  simpler model is shown (a little long); for very long programs the exact one follows within
  minutes. *…* means it is still being worked out. The operator's tool changes are not in it;
  *+ N tool changes* is shown below it instead.
- **Time to the next tool change**: *T2 change in 0:41:10*, below the run time: how long
  until the program stops for a tool that is not in. Before Start it counts from the line
  Start begins at. Not shown for a multi-part job.
- **Start and Pause show which one can be pressed**: while the program runs **F1 Start** is
  greyed out (a press only says *Already running*) and **F2 Pause** is lit; while nothing
  runs Pause is greyed out and Start is lit. On hold both are lit: Start continues, F2 reads
  Stop.
- **The listing follows the run**: a start (F1, a start over the network, F1 after a
  Pause, going on after a tool change) puts the focus on the toolpath pane, and the program
  listing below it scrolls with the line being run, also when you had just picked a resume
  line in the Program pane.
- **The Program pane during a run** (Tab): it opens **following** the running line. **Enter**
  switches to **browsing**: the listing stops where it is and **Y±** (one line) / **X±** (ten)
  scroll it, as when idle. **Cancel** goes back to the running line. The line at the bottom
  of the pane says which one it is in and the key that switches. While the program runs
  Enter and Cancel only switch this; they never change the resume point. On **Pause** the
  pane always browses, its cursor on the line the run stopped on.
- **Browsing survives Pause and Start**: if the Program pane has the focus and its cursor
  is on another line than the one the paused run stands on, Start leaves you there, still
  browsing on that line: after a Pause while browsing, or after moving the cursor during the
  pause. **Cancel** goes back to the running line. With the cursor on the line the run
  continues from (you did not move it), Start puts the focus back on the toolpath and the
  listing follows.
- **A fresh Start** (not from a pause) always puts the focus on the toolpath, and the listing
  follows, wherever the cursor was.
- **Pendant in the Program pane**: while it browses (also on Pause), dead-man held + switch
  OFF + wheel scrolls the listing (X1 / X10 / X100 = 1 / 10 / 100 lines a click) and changes
  no override.
- **In the view pane** (Tab): **X± / Y±** move the view, in 2D and ISO alike (40 px a press;
  the keys move the camera, so X+ looks further right and the picture slides left). The ISO
  view stays at its one angle; it no longer turns or tilts (2026-11-08). **Cancel / Enter**
  zoom, **Shift + F4** fits / resets.
- **Peck drilling** (G73 / G83): each peck's feed down has its own colour (yellow, orange,
  violet, blue, then yellow again), so in the ISO view you see how deep every peck goes. The
  rapids in and out of the hole are not drawn over them.
- **The grid is the bed** (since 2026-11-02): it fills the machine's X/Y travel (the soft
  limit box, whether soft limits are switched on or not) seen from the active work zero, and
  stops at the bed's edge, which is drawn. Grid lines pass through work zero. Without a
  travel set the grid just covers the picture.
- **F4 View** cycles **2D → ISO → G-code view**; the key shows the view you are in (the
  soft keys name the state, not the next value: Jog's *Drives* reads **On** in green or
  **Off** in red, *WCS* reads **> G59 <**, the active one). The G-code view draws no wireframe at all:
  the program listing fills the whole right side (about 18 lines), and the screen redraws
  less often, leaving more time for motion. It's the best choice for heavy programs. After an
  E-stop or limit the view switches to ISO by itself.
- **Too heavy?** If drawing the wireframe takes time from motion while something moves,
  Sea Otter first redraws it less often (an amber note in the view says so), then switches to
  the G-code view by itself, with an amber line that stays until you press F4.
- **Work offset menu**: **A+** (or **Shift + F2**) turns F1-F6 into G54-G59. Each key says
  **in job** in orange when that offset is part of the job, **in G-code** when the program
  writes it itself, and which one is active; press one to make it active (when idle). Only
  the offsets in the job or in the program's G-code open (the others say *not in job* and
  refuse); with nothing marked and nothing in the code, all six do (2026-11-02). The active JOB part is also the part the Program pane, Goto
  line and Start are about: with G55 active, the parts before it show as done (orange) up to
  the tool being cut, and a Goto line + Start continue on G55. F7 or Cancel closes the menu. The active offset is shown at the bottom of the left panel,
  with whether it's in the job.
- **A G54-G59 the program writes itself is in the job, fixed** (2026-11-02): the Work page
  shows **In G-code** after it and its JOB mark can't be cleared while the program is loaded
  (Shift + F4 clears the other marks). One such WCS - the usual CAM header - still allows a
  multi-part job: mark more parts and the program's WCS maps to each in turn. **Two or more**
  can't be a multi-part job (they would mix): the program runs once, as written, and no part
  can be added.
- **G54-G59 in the program** are drawn where they cut: every move is kept in the work
  coordinates of the WCS it went through, so a program that switches to G55 halfway shows
  that part at G55's zero, and a touch-off or a switch of the active offset after the load
  moves the picture to where the machine will actually go (2026-11-02).
- **The preview** always fits and centres the whole picture: the program, the work zero's
  axes, and small axes labelled G55, G56… at the zero of every other JOB part. The thin box
  around the toolpath is the program's size (there is none without a program). The grid lies
  on the **machine's Z floor** (the Z soft limit −) in the ISO view. Its coarse lines are 1 cm
  when the picture is under 10 cm, 5 cm up to 50 cm and 10 cm up to 1 m. Its fine lines, barely
  lighter than the background, are a tenth or a fifth of that. Both steps are shown bottom right.
- **No program loaded**: the listing says so. Enter or Select picks nothing.
- **M0 / M1**: the machine holds with a message; **F1 Start** continues.
- **M6** (tool change): see § 3.7.
- **F2 Pause** = feed hold. On hold, **F1 Start** continues and F2 has become **Stop**:
  it ends the run. The machine is idle again, the stopped line is the resume point (§ 3.6),
  and what a hold blocks is free: picking a resume line, the spindle, jogging.
- **F3 Reset does not stop a running program** (2026-12-09). While it runs the key is greyed
  out and a press only says *Pause first (F2)*. A running program is stopped from the panel
  with **F2 Pause, then F2 Stop**, or with the **E-stop**. On a paused program Reset asks
  *back to line 1?* at once: a second Reset within 5 s ends the run and goes back to line 1,
  any other key keeps the hold. Everything else Reset still stops as before: a jog, homing, a
  Goto move, a macro, probing, a tool change; and it still cancels a start countdown.
- **F6 Spindle during a run**: in a **TryCut** the key switches the spindle on and off by
  hand, running or paused. In a real run (and in Simulate) the key is greyed out and refused,
  running or paused: the program controls the spindle, and a key that could stop it under a
  cut would break the tool. Pause, then Stop, and the key is free again.

### 3.5a Jogging from the Run page (the jog pane)
While **no program runs**, **Tab** has a third stop after Toolpath and Program: the
left panel with the coordinates (it gets the focus frame; its title says *JOG*). Tab skips it
while a program runs, holds or waits at a tool change, and starting a program leaves it.
Loading a program, or coming to the Run page from another screen, always opens it on the
toolpath: the arrows move the machine only after a deliberate Tab. Here:
- **The arrows jog**: X− X+ Y+ Y−, **Cancel** Z+, **Enter** Z−, **Select** A+, **Modify** A−,
  as on the Jog page (a press = one step, held = the slow continuous ramp, § 3.3). The step
  is set on the Jog page (F4). No pendant needed.
- **F4 Zero axis**: then a direction key sets that axis to **0** here. The **same key
  again** sets it to minus the direction times the radius of the tool in the spindle (X+
  twice with a 6 mm tool: X = −3, the tool touching an edge on its + side) and **ends zero
  mode**. Z and A are always 0. F4 again also ends it; nothing moves. While zero mode is on,
  the F4 key is orange.
- **F5 Probe·Macro**: then
  - **a direction** (X± Y± with the arrows, **Enter** for Z−) probes that way at once (probe
    feed, as far as *Furthest search distance*, two touches with a slow feed set), backs off to exactly *Back-off* from the touch point (2 mm: entering 0 then reads 2.000),
    and then **asks the value of the touch point**. Enter sets the active work offset so the
    touch point has that value; Cancel changes nothing. The value offered: a value on the side
    the probe came from (X+ probing and −3, or X− probing and +3) is taken as the tool's
    radius and offered again next time with the right sign; a value on the other side is not,
    and next time 0 is offered. Z− always offers 0. **Cancel** (Z+) doesn't probe. The
    probes are built-in macros (§ 5).
  - **F1 F2 F3 F4 F6** run the macro put on that key (§ 5), straight away. F5 again ends it.
- **F6 Outputs**: F1-F4 switch OUT1-OUT3 (without the spindle's): one with a function shows
  it (*Coolant* = the M8 output, *Aux M10*, *Drives* = the drive enable, which can't be
  switched here), a free one shows *OUT2* and so on. **F6 is always the spindle.** The arrows
  still jog. F5 ends it. An E-stop or a stop switches the free outputs off.

### 3.6 Resume after a stop
**Start continues where the program stopped.** After Stop (F2 on hold), an E-stop or a limit, the
stopped line becomes the resume point. Start rebuilds the state there (WCS, F, S, tool,
coolant) and approaches it: Z up, XY across, then down. Z goes up to the same height as at
a fresh start (10 mm above the program's highest Z). If the program had not made its first
move yet, Z stays up there and the first move starts from it.

- **Back to the beginning** takes **two** Resets. The first asks *"Go back to the
  BEGINNING (line 1)?"* in an amber banner. A second Reset within 5 s confirms; any other key keeps
  the line. On a paused program the same two Resets end the run and go back to line 1.
- **Back to the active line**: stopped, in the Program pane, **Cancel** puts the cursor on
  the line the next Start begins from: the resume point (where the last run stopped), else
  line 1. With the cursor already on that line, Cancel clears the resume point (Start then
  begins at line 1). The line at the bottom of the pane says which of the two Cancel does.
- **Another line**: Run → **Tab** → Program, pick it (**Y±** one line, **X±** ten), **Select**.
  Or **Shift + F5 Goto line**: type the line number in the digit editor. Beside it, a list
  shows good places to continue from. These are the program's **sections** (comment lines that start a
  block, like CAM operation names). Without sections, it lists the **retracts to its usual
  safe height** (the highest Z it goes up to most often), each with its line number. Enter goes
  there, Cancel doesn't.
- **What you skip shows in orange.** While no program runs, the lines before the picked one
  (the one you scroll to in the Program pane, or the resume point) are dark orange, in the
  listing and in the toolpath. A ringed orange dot marks where the picked line's move ends,
  so you see where Start will go. Once the program runs, the skipped part stays a dimmer
  brown, and what is cut turns teal as before.
- **Several JOB parts**: every part gets its own copy of the toolpath. In the Program pane,
  **Modify** picks the part to resume on (the footer says *Resume @ line N on G55*). The
  colouring follows the job order per tool. Up to the picked line's tool section, every part
  counts as done. Parts before the picked one have that whole tool section done. The picked part
  is done up to the line, and later parts only up to the section's start. Drawing N parts
  costs N times the drawing time on a redraw (the G-code view avoids it).
- **Large programs are drawn in the background.** The picture of the path is built a few
  thousand points per frame (4000), off screen, and shown when it is complete; the keys,
  the DRO and the listing go on meanwhile. Until then the picture from before stays - after
  moving the cursor up in the listing its orange part reaches a little too far for a moment,
  after a zoom or pan the path is still the old size for a moment while the tool marker
  already sits at its new place. Whatever changes the picture during that time starts it
  again, so with a key held down the new picture comes once the key is released. A newly
  loaded program first shows the empty pane with the grid and the stock box, and the path
  grows into it. Moving the cursor down, lines getting done during a run and a Tab between
  the panes need no new picture. The small preview on the Files page is drawn the same way.
  A program of a few thousand lines is complete in its first frame, as before.
- **After a restart or a power cut** the program comes back loaded, with the resume point
  near where it was. While a program runs, Sea Otter saves its line once a minute, so the
  resume point can be up to a minute behind. Check the line before you press Start. It never starts
  by itself.

### 3.7 Tool change (M6)
*Settings › Tool change › On M6* chooses what an `M6 T…` in the program does:

**Pause: change by hand** (default):
1. The spindle stops, Z goes up to the **tool-change Z**: *Settings › Tool change › Tool
   change Z (machine)*, a G53 height, −20 by default and kept 1 mm under the top of the Z
   travel. Z never goes down for it. A machine that is not homed goes to the work's safe
   height instead. With *Change the tool at › Tool-change position* it then goes to that
   position in machine coordinates (needs a homed machine).
2. The state becomes **TOOL CHANGE** and the amber banner says which tool to put in.
3. **Jogging is allowed**: **Mode** → Jog, jog, change the tool, and touch off Z with the new
   tool (**Shift + Z−**) if its length differs. In a multi-part job, a Z touch-off on one part
   is applied to the other parts too: it's the same tool.
4. **F1 Start** shows **"Back to the program?"**: the height it travels at, the position the
   program stopped at, the speed, and the tool. Z first goes up to the travel height if it
   is lower (the height a run starts at: 10 mm above the program's own highest Z), then
   straight across at that height, then down to the program's Z. It **never goes up** to
   the program's Z: a program that retracted to the top before its M6 (`G53 G0 Z0`) goes
   on from the travel height. The same holds after a tool-change macro: from where the
   macro leaves the tool, the return never goes up. **F1 Start or Enter** goes, **Cancel** stays. Jogging after the question
   cancels it: Start asks again with the new route.
5. The return speed is *Settings › Tool change › Return at* (% of rapid, default 50 %). The
   spindle and coolant come back on as the program had them before the return move starts.
6. **F6 Spindle** works during the change, on the panel only (not over the API): switch the
   spindle on by hand to try the new tool, at the program's last speed. Start hands the spindle
   back to the program: on at the program's speed, or off if the program had it off. With the
   tool setter on, switch it off before Start: the tool goes onto the setter standing still.

**F3 Reset** during a tool change stops the program. Its progress is remembered, as with any stop.
If the tool asked for is already in, nothing happens. Simulate never stops for a tool.

**With a tool setter** (a fixed length sensor on the table; *Settings › Tool change › Tool
setter* = *Measure every tool change by hand*, off by default). This is how bCNC, CNCjs and
BitSetter-style setups do it: no tool table, the setter compares the old and new tool.
1. At the M6 the tool in now is measured first - Z up to *start probing at Z*, across to
   the setter, down at the seek speed until it switches, then a slow back-off: the length is
   where it releases. Skipped when this tool was measured since the work Z was last set.
2. The change itself as above (the tool-change position, if chosen).
3. **F1 Start** asks, **Start** again measures the new tool, shifts **every** work Z
   (G54-G59) by the difference, and goes back to the program.

A Z touch-off during the change wins: the setter is skipped for that tool (and the next M6
measures again). If the setter isn't reached or doesn't release, the change stays in TOOL
CHANGE with the reason: Start tries again, or touch off by hand. Reset stops a measurement.
It needs a homed machine and *Probe / tool setter input* (Settings › Homing & limits; a
normally-open setter = level off), a setter position inside the soft / bench limits, and
*Settings › G-code › G43* on **Ignore** (with **Apply** the Tools table already sets each
tool's length; using both would correct it twice).
It travels to and from the setter at least at the work's safe height, probes only once it
is really above the setter, and at an M6 waits the spin-up time for the spindle to run down
first; *Tool length* by hand is refused while the spindle is on. Without them an M6 falls back to by hand, and says why.

*Work › Probe › Tool length (fixed sensor)* (also **Shift + Probe** on Run, and
`POST /api/v1/probe/tool-length`) measures the tool in now: do it right after zeroing Z,
and the first M6 only has to measure the new tool. Homing or setting a work Z again
forgets that measurement.

**Run a tool-change macro**: Sea Otter runs a G-code file instead of stopping, then goes
back to the program (Z up first, then across, then down). It looks in the macro folders
(`/local/macros` first, then `/ddcsv4`) for:
- `toolchange-T3.nc`: **one file per tool** (copy one and adjust it per tool), or else
- `toolchange.nc`: **one file for all tools**, using `{tool}` for the tool number.

Besides the macro placeholders (§ 5), a tool-change macro can use `{tool}` (the new tool),
`{tool.prev}` (the one in now), `{tool.dia}` and `{tool.len}` (from the Tools table). Example:
```
(name: Tool change)
(info: to the rack, slot = tool number)
(needs: homed)
G90
G53 G0 Z{macro.tc_z}
G53 G0 X{macro.tc_x} Y{macro.tc_y}
M0 (put in T{tool}, then Start)
```
Without either file, it falls back to changing by hand. A macro that uses machine coordinates
(G53/G28) is not run before the machine is homed: it changes by hand instead, and says so.

**Ignore M6**: the tool number is noted and the program runs on.

## 4. When the machine stops on its own

### 4.1 Controlled stop (no lost steps)
*Settings › Homing & limits › Controlled stop on Reset, E-stop, limit* — **on by default**.
Reset, the E-stop and a limit switch all **brake along the path** at the axes' maximum
deceleration, so the motors don't lose steps and the position stays valid: no re-homing,
no re-zeroing. The machine runs on by the **braking distance**: about **1 mm** at full
speed (measured). **Mount limit switches with at least that much room before the hard
stop.** Switch it off and the stop is abrupt (≈ 0.3–0.5 mm), but a fast-moving motor may
then lose steps.

### 4.2 E-stop
The E-stop is for **unexpected or unwanted movement**. It stops motion, spindle and outputs.
**The drives stay on**, so the axes keep their position and holding torque. Release the
button and the machine is ready again. Jog, or resume from a line. **To remove power,
switch the machine off.**

### 4.3 Limit switch
The banner shows e.g. `X+ LIMIT`. Only that direction is blocked. **Mode** → Jog and:

- **back off** the switch (X− here): the limit clears by itself when the switch releases;
- or move **sideways** (Y) or **up/down** (Z): never blocked.

**Two or three switches at once** (e.g. driving into a corner): each one stops the move and
blocks its own direction; the banner lists them all (`X+ Y− LIMIT · jog X− Y+ to release`).
LIMIT only goes away when the **last** switch is released.

A program that was running has stopped with its progress remembered: resume as in 3.6.
Which input each axis's switch is on: *Settings › Homing & limits › X/Y/Z limit switch
input* (this machine: IN02 / IN03 / IN04; 0 = no switch on that axis). Two switches on
that page (since 2026-11-02) give more freedom: **Show limit and home switch level per
axis** (off by default) replaces the one *active when open* setting by one per axis, and
**Combine home and limit switch** (on by default) switched off gives every axis its own
*home switch input* next to the limit input, so the home switch can sit anywhere along the
travel (*position at the home switch* says where). Rows a flag does not need are not
shown. The inputs
themselves are all the same electrically: opto-coupled, "closed" = pulled to COM−; the
level setting only decides whether open or closed means *active* (NC or NO switch).

### 4.3a Soft limits and bench limits
Two software boxes keep the machine inside its travel, without touching a switch:

| | In force | Set in *Settings › Homing & limits* |
|---|---|---|
| **Soft limits** | once the machine is **homed** (before that, positions mean nothing). Default: the machine's **400 × 200 × 100 mm** (X 0…400, Y 0…200, Z −100…0 below the Z switch) | *X/Y/Z soft limit − / +*, switch: *Soft limits* (**off** by default since 2026-11-02; the − / + rows only show while it is on) |
| **Bench limits** | **always**, homed or not: a work box, e.g. the part of the table you use, or a safe box on the bench while testing | *X/Y/Z bench limit − / +*, switch: *Bench limits* |

When both are on, the tighter one counts. What they do:

- **A program that would leave the box is refused** at Start — rapid moves count, not only
  cutting moves (a `G28` to machine zero can therefore be refused) — with the axis, the side and
  how far: e.g. *Program goes past the X+ bench limit on G54: reaches 675.8 mm, limit
  587.8*. TryCut is checked at its clearance height. Simulate still runs (it moves nothing)
  and says the program is outside.
- **A jog towards the edge slows down and stops exactly on it.** A step jog past the edge is
  shortened to end on the edge; a held (continuous) jog brakes at the axis' acceleration as
  it gets close. Measured on the controller: from 16 mm/s to a standstill within the last
  ~0.7 mm, landing on the edge to the step. The next jog that way is refused (*X+ is at its
  bench limit*); the other way is free.
- Goto 0, Park and Tool change are refused if their target is outside the box.

### 4.4 DRIVES OFF
Only when someone switched the drives off (Jog F3, or over the network). The banner says
who. **F3 Reset** on any screen switches them on again.

## 5. Macros
Macros are **small G-code files** (only the five directional probes are built in). The Macros page lists every macro
file it finds, and you can add, change or remove them yourself.

**Running one:** **Page R** → Macros, **Y±** pick, **Select / Enter / F1**. The macro is
*armed*: Sea Otter switches to the **Run page**, the program pane shows the macro's lines and
a teal banner says *MACRO · Park armed*. Then it behaves exactly like a program:

| Key | Does |
|---|---|
| **F1 Start** | runs the macro (its values are filled in at this moment, see below) |
| **F2 Pause** | holds it; **F1 Start** continues |
| **F3 Reset** | stops it halfway (or cancels it before Start) |

When the macro ends — finished, Reset, E-stop or a limit — **your loaded program is back**,
with its resume line and its Run / TryCut / Simulate setting as they were. A macro that
would leave the soft or bench limits is refused at Start, like a program.

**Where macros come from:**

| Folder | What |
|---|---|
| `macro-*.nc` in the app folder (`/ddcsv4`) | the package's set; installed and updated with the USB package. The package brings: Safe Z, Go to work zero, Park, Tool change position, Spindle warm-up, Zero all, and the probe routines (§ 3.3a) |
| **`macros`** folder on the **CNCDISK** network share (`/local/macros`) | **your own**: copy `.nc` files there from a PC, no USB stick or restart needed (F4 Rescan on the Macros page) |
| *built in* | **Probe X+, X−, Y+, Y−, Z−**: one probe move in that direction (two touches with a slow feed set), then back off. They set nothing themselves; the Run page's jog pane (§ 3.5a) asks the value afterwards. Always there, can't be changed or removed (2026-11-08) |

**On a key**: on the Macros page pick the macro and press **F5 Key** (its second line says
which key the macro has now). The soft keys then read *Assign to F1*, *F2*, *F3*, *F4* and
*F6*, each with the macro that holds it now, or *free*. Press one to put the macro there; **F5
again** leaves without assigning. The macro's own key (*this one: take off*) removes it from
that key. A key holds one macro and a macro has one key: a macro keeps its key unless that
same key is given to another macro, which the message then says (the row in the list shows
*Run, jog pane: F5 + F1*). On the Run page, in the jog
pane, **F5** and then that key runs the macro at once. The keys are kept per machine (next to
the work offsets, `<work data>.keys`). Over the network: `GET macros` shows each macro's key,
`POST macros/keys` sets them, `macros/file` reads, writes and deletes your own macros
(docs/api-reference.md).

**Writing one:** plain G-code, with optional header comments on the first lines, and
`{placeholders}` that are filled in when you press Start:

```
(name: Park)
(info: Z up, X Y to the park position, Z to its height)
(needs: homed)
G90
G53 G0 Z{max:machine.z,macro.park_z}
G53 G0 X{macro.park_x} Y{macro.park_y}
G53 G0 Z{macro.park_z}
```

| | |
|---|---|
| `(name: …)` | the name on the Macros page (default: the file name) |
| `(info: …)` | one line under the name |
| `(needs: homed)` | refused until the machine is homed (for machine coordinates) |
| `{jog.safe_z}`, `{macro.park_x}`, … | the value of any setting (the keys in [api-reference.md](api-reference.md#settings-keys)) |
| `{machine.x}` `{work.z}` … | the current position, machine or work coordinates (x y z a) |
| `{max:A,B}` `{min:A,B}` | the larger / smaller of two numbers or names, e.g. `{max:work.z,jog.safe_z}` = "Z up to the safe height, never down" |

*Settings › Macros* holds the values the package's macros use (park and tool-change
positions, warm-up speed and time); your own macros can use them too.

## 5a. Custom moves
For a quick job without a G-code program: facing a side, a slot, an outline, a few holes.
**Page R**, then **Mode** opens *Custom moves*. Left: the top view of the path in work
coordinates (the mill is the red dot, the start a ring, the selected step amber), and under
it the side view: Z along the path, with the stock top (Z0) and the safe Z, so the passes
down show as a staircase. Middle: the steps. Right: the six keys beside the screen, which on
this screen **add a step after the selected one** (so a step can go in between). Each key has
one button, in the same place as the key: Tab, Shift and Mode next to the screen, Select,
Modify and Cancel beside them (the usual side hints are not shown here). The arrow keys have
a colour in the pictures and the dialog: X+ red, Y+ green, X- violet, Y- yellow.

**Z0 is taken to be the top of the stock**: touch Z off on the stock top before running.

The first three steps are always there. They can be edited but not deleted or moved:

| Step | What | Default |
|---|---|---|
| 1 Start | the safe position: X Y (or *the current position*), the safe Z (every move in the air is made at this height), feed, spindle speed (0 = leave off) | X0 Y0 Z5 |
| 2 Tool | the tool, changed as *Settings › Tool change* says (by hand, macro, or ignore). Tool compensation uses its diameter from the Tools table | T1 |
| 3 First cut | the Z of the first pass, and the ramp angle going down to it (90 = straight down) | Z-1, 5° |

The keys add:

| Key | Adds | Asks for |
|---|---|---|
| Select | Line | direction (an arrow key), length, rapid |
| Modify | Angled line | an angle (from X+, counter-clockwise) and a length, **or** an end point relative to here, **or** an absolute end point (work coordinates); rapid |
| Shift | Arc | direction: an arrow key for where it starts going, then an arrow at right angles for the side it turns to; radius, arc angle |
| Cancel | Drill | here or at X Y; bottom Z, peck (0 = in one go), retract Z between pecks, feed. G83 (G81 without pecks), from the safe Z and back to it. A drill has its own depth; a repeat doesn't step it down |
| Tab | Tool change | the tool for the steps after it (drill with T2, then mill with T1). Tool compensation then uses this tool's diameter |
| Mode | Repeat | the first step to repeat (its number; it keeps pointing at that step when steps are added or removed before it), the step down per pass, the final Z, the ramp angle, and for an open path *lift and return*. The row shows it in one line, e.g. "Steps 4-7: to Z-6 in 1 mm passes, ramp 5° along path" |

A rapid line goes up to the safe Z, across, and the next cut goes down again. Every step
continues from where the one before it ended. **Y±** picks a step, **Enter / F2** edits it,
**F3** deletes it (a repeat of it goes too) after asking: **Enter** = yes, any other key = no. **F5** twice clears steps 4 and on. In the
dialog: **Y±** row, **Enter** edits a number or toggles, **F1 OK**, **Cancel** discards.

**Going down.** Only the first cut (step 3) and Repeat set the depth. The tool rapids to just
above what is already cut (0.5 mm above Z0 the first time), then goes down along the shape at
the ramp angle, never steeper:
- A **closed** shape (it ends where it began) ramps along its own contour, also around arcs,
  more than once round if the ramp is longer than the shape. A repeat goes straight on into
  the next pass, without lifting. After the last pass there is one more full round at the
  final depth, which takes away what is left of the ramp.
- An **open** path ramps forward and back over its first part, ending at its start at the new
  depth, and then runs the whole path. A repeat runs the passes back and forth (pass 2
  backwards, pass 3 forwards, ...) without lifting. With *lift and return* it goes up to the
  safe Z after each pass, back to the start and down again, so it always cuts in the same
  direction. Back and forth needs repeated steps without rapids.
- At 90° it goes straight down (G1 Z) instead.
- Repeat's passes go dZ deeper each time and the last one lands exactly on the final Z (Z-1 to
  Z-3.5 in 1 mm passes: -2, -3, -3.5). The steps after a repeat start at the first cut again.
- A drill or a tool change can't be inside the repeated steps.

**F4 Tool comp**: off, left or right of the path (seen in the direction of travel), by half the
diameter of the tool in use (step 2, or the last tool change). The steps themselves are offset;
no G41/G42 is used, so *Settings › G-code › G41/G42* doesn't matter here. The preview shows the
tool centre.
- A **closed** shape is offset all the way round. Lines move sideways and arcs get a radius
  that is larger or smaller by the tool radius. Where two moves meet, they are lengthened or
  shortened so the corners meet: a 20 × 20 square cut on the outside with a 6 mm tool runs as a
  26 × 26 square, and its start point itself is never touched. An outside corner too sharp for
  that (a spike) is rounded around its tip instead. The ramps follow the offset path.
- An **open** path is shifted sideways by the radius, its start and end included; its backward
  passes stay on the same side.
- The moves between cuts follow the offset: going to the start and going down end on the
  offset start of the cut after them.
- Refused, with the step named: an arc on the inside smaller than the tool radius, an inside
  corner or a move too short for the tool, a tool without a diameter.

**F1 Run** checks the steps and arms them on the Run page like a macro: **Start** runs them,
**Reset** cancels, and the loaded program is back afterwards. **F6 Save .nc** writes them as
`custom-moves.nc` in Local (Files), to keep or edit as G-code. The steps themselves are kept
over a restart (a list from before this layout is converted: its start becomes the first
three steps, a ramp in is dropped, a repeat's count becomes its final Z).

## 6. Settings
**Page R** → Settings. Left: groups, right: values. Quick press / Modify / Enter starts
editing. On/off, lists and small numbers change in place with Y± (or hold + wheel); larger
numbers open the digit editor. **Enter accepts, Cancel discards.** For a value that may be
negative, **Modify** flips the sign (or X− past the leading zero onto the ± cell, then Y±).
While the editor is open, the keys that do nothing are greyed out. F2/F3 still pause/reset
anything that moves (the edit is dropped). One step past the last
value (or before the first) shows an orange **← back to the groups** line, and the group on
the left gets an orange arrow: Enter or a quick press there goes back to the groups, one step
the other way returns to the list. Scrolling to the end never leaves the group by itself, and
the pendant alone can do everything.

- **Grey values don't apply** right now, and the reason is shown (e.g. "API is off"). They
  can't be edited until the setting they depend on is changed.
- Values marked **idle only** (machine settings) can't change while anything moves.
- **F5 Hint** shows a few sentences on what the focused setting does, in a box on the
  right (it moves out of the way of the focused row). F5 again hides it.
- **F1 Save** writes the settings, the work offsets and tools to disk (changes are saved by
  themselves as well). The key always reads *Save*: greyed out and refused while a program
  runs or the machine moves, working while idle and on hold. On this screen F1 is never
  Start: to continue a paused program go back to the Run screen (Mode).
- **F2 does nothing** on this screen while nothing moves (it is Pause while something does).
- **F4** exports the settings to a USB stick, as `seaotter-settings.cfg`.
- **Factory defaults** take three presses of three different keys, only while the machine is
  idle:
  1. **Shift + F4** opens an amber box, *Are you sure?* It lists what is reset: the axes
     (steps per mm, speeds, accelerations, jerk, drive outputs and directions), homing and
     limits (limit, home and E-stop inputs and their levels, soft limits and travel), spindle
     and outputs, tool change and tool setter, probe, macro positions, G-code and path
     options, the API switches and port, pendant, display and jog preferences. It does
     **not** touch the work offsets, the tool table, the loaded program, the macros or their
     keys.
  2. **Enter** there opens a red box, *Are you really sure?* It says what follows: the machine
     moves wrongly until it is set up again (wrong distance or direction, a limit switch or
     the E-stop possibly not seen). For its first second this box ignores every key.
  3. **Modify** there resets everything.

  Any other key at either box answers *Nothing reset*. A box goes away by itself after 30 s,
  when the screen is left or when the machine is no longer idle, and while one is up no soft
  key does anything. Before anything is reset, the settings as they are go into a file next
  to the settings file, named after it with `.before-defaults-` and the date and time; the
  message names it, and if that file cannot be written nothing is reset. To go back, use
  **Restore** (next point). There is no reset of a single setting; a single value is changed
  by editing it.
- **Restore a backup: Shift + F5**, only while the machine is idle. It lists the backups
  next to the settings file (those saved before a factory reset, `.before-defaults-`, and
  before an earlier restore, `.before-restore-`) and the export on a USB stick if one is in
  (`seaotter-settings.cfg`, or the older `pandora-settings.cfg`), newest first, at most
  twelve. Each line gives the file's date and time, what it is, and how many settings differ
  from the ones in use now, in amber when axis settings are among them. **Y±** picks one, **Enter** asks once (*Restore the settings of ...?*) and Enter
  there restores it; any other key answers *Nothing changed*. **Cancel**, **F5** or any
  other key leaves the list.
  Before the restore the settings as they are go into a new `.before-restore-` file (if it
  cannot be written, nothing is restored), so a restore can itself be undone from the same
  list. The file is read like the settings file at start-up, on top of the defaults: a
  setting the file does not have takes its default, a line this version does not know is
  ignored. The axis configuration applies at once, and when axis settings changed the
  message says **HOME AGAIN**: the position the machine thinks it has no longer fits. The
  work offsets, the tool table, the macros and the loaded program are not touched.

Useful ones: *Display › Default toolpath view* (2D / ISO / G-code view) ·
*G-code* (§ 10: G4 P in seconds or ms, G43 tool length, G41/G42, block delete) ·
*Jog & touch-off › Safe Z* · *Homing & limits › Controlled stop* · *Probe* (§ 3.3a) ·
*API* (below) · *Pendant › Reverse wheel direction* ·
*Tool change* (§ 3.7: by hand / macro / ignore, where, return speed).

**API** (*Settings › API*): the first line, **ENABLE the REST API endpoint**, switches the
whole network API on or off. Under it, each kind of action can be allowed or not. Reading,
programs, offsets, tools, settings, overrides and panel messages are on. **Starting programs,
jogging, moves (home, Goto 0, Safe Z), spindle, coolant, drives on and panel keys are off**
until you switch them on here. These switches can only be changed on the panel. Details:
[api-reference.md](api-reference.md#permissions).

**I/O overview** (Settings, **F6**): every input IN01–IN18 with its level, what is wired to it
and whether that function is active (amber). Also shown: the outputs, the spindle voltage, the pendant
(E-stop, dead-man, axis switch, multiplier, wheel counts, raw register), the panel keys held
right now, the LEDs and the FPGA position counters. **F6** or **Cancel** goes back to Settings.

## 7. The pendant (optional)

| Input | Does |
|---|---|
| Wheel, dead-man released | **Moves the focus**: list items, settings, digit cursor, view |
| Wheel, dead-man held, switch OFF | **Changes** the focused value; while running: nothing, or scrolls the listing when the Program pane browses (the overrides are on X / Y / Z, § 3.5) |
| Wheel, dead-man held, switch X/Y/Z/4 | **Jogs** that axis 0.001 / 0.01 / 0.1 mm per count. **Letting go of the dead-man brakes the axis at once**, on its normal ramp; clicks the axis had not yet travelled are dropped. While running or on hold: **X feed, Y spindle, Z rapid** override, 2 % per click (§ 3.5); 4 does nothing |
| Quick press of the dead-man (switch OFF) | **Enter** on the focused item |
| **Jog screen**: dead-man held, switch X/Y/Z/4 | That axis's row lights up in a soft amber (on Jog and Run) and the jog pane is focused: only then does the wheel jog |
| **Jog screen**: dead-man held, switch OFF | The **Jog setup** pane is focused: the wheel changes the setup (edge Ø, step, jog speed), never jogs |
| Pendant E-stop | Same as the panel E-stop (§ 4.2) |

The wheel never acts as a jog key. Before this fix, turning it on the Jog screen with the
switch on OFF and the step on *continuous* started a Y jog that kept going. Also: any key
that is not a jog key ends a continuous jog, and touch-off waits until the axis stands still.
**Several jog keys at once** (since 2026-11-02): hold X and press Y (or Z) too and both
move, each at its own speed, and each stops when its own key is released. This is
positioning, not milling, so a diagonal is not slowed down.
**While an edit box is open** (the digit editor, Goto line, a setting being changed, the
tool-change question), the axis switch is ignored. The wheel then works as with the switch
on OFF: it edits, and nothing moves.

**Continuous motion** (since 2026-11-01): jogs, the wheel, programs and homing are fed to
the motion controller's own queue, so the axes move in one steady stream with smooth ramps
instead of short bursts (the old burst mode was removed 2026-11-02). One setting under
*Settings › Axes*: **Motion kept queued in the FPGA** (50 ms): more rides out a slow screen
redraw, less makes a jog key or wheel click answer sooner. A jog key or wheel click reacts after about that time.

**Homing ramps too** (since 2026-11-02): the search runs up to its speed and brakes on the
switch, the slow back-off brakes once the switch releases, and the retract into the free
margin lands gently on its distance, all at the axis' acceleration (and the jog jerk, if
set). The reference is the point where the switch released at the slow speed, taken from the
motion controller's own counter, so the zero sits on the switch edge within one 10 ms tick
at the *locate* speed (50 mm/min = under 0.01 mm). A slower locate speed makes it finer.

**Pendant dead, E-stop "pressed"?** If every pendant line reads high (I/O screen: raw
`0x3FF`), the pendant is unplugged, its cable is loose or it has no power. The E-stop line then
reads "pressed" too, and the banner says so. Nothing in the software can bring the buttons
back, because they all read "not pressed". The motion controller itself also refuses to step while
that line reads "pressed" (measured 2026-10-24), whatever *Pendant › Pendant E-stop enabled* says.
Check the plug and the cable.

## 8. Network
The controller serves a browser panel and the API on port 8080
(`http://<controller-ip>:8080/`). Every panel action is also an API call; see
[api-reference.md](api-reference.md). What the network may do is set in *Settings › API*
(§ 6). A remote start, once allowed, counts down on the panel first, and Reset cancels it.

## 9. Known limits (2026-11-07)
- Probing (§ 3.3a) is tested in the simulator only, not yet with a real probe on the machine.
- Loading a very large file (64 000 lines) takes ~4 s, and the panel freezes for that time.
- Not supported (the program is refused): tapping (G84/G74), threading. See § 10.
- The position readout shows G54–G59 coordinates; a G92 / G52 shift made by a running
  program is not added to it.

## 10. Supported G-code
Fanuc-style. Programs from CAM posts for Fanuc, Haas, LinuxCNC, Mach3 and Grbl load as they
are. **Accepted** = does what it says. **Warns** = accepted and ignored, listed in the load
warning (each different one once). **Refused** = the program does not load, and the message
says why. An unknown G code refuses; an unknown M code warns.

**Program structure**

| Code | Here |
|---|---|
| `%` | the first one is ignored; the closing one ends the program (nothing after it runs) |
| `O1234` / `:1234` | program number. A second O-number in the main flow ends the main program (warns) |
| `N10` | sequence number (a GOTO / M97 / M99 P target) |
| `( … )` `;` | comments |
| `/` at the start of a line | block delete: skipped when *Settings › G-code › Block delete* is on, else it runs |
| upper / lower case, `G01` = `G1`, `X1.` = `X1` | accepted. Numbers are mm (inch with G20), also without a decimal point |

**Motion and modes**

| Code | Here |
|---|---|
| G0, G1, G2, G3 | rapid, line, arcs (I J K or R; G17/G18/G19 planes; helix with the third axis) |
| G4 | dwell: `X` in seconds, or `P` in seconds or milliseconds. *Settings › G-code › G4 P* chooses: **Automatic** (default: a whole P of 100 or more is milliseconds, anything else seconds, so `G4 P1000` is 1 s and `G4 P1.5` is 1.5 s), Seconds (a P of 100 s or more warns) or Milliseconds. A negative time is refused (the original software's "wait for Start": use M0) |
| G9, G61 / G64 | exact stop for one block / for every block (the machine stops at the end of each move); G64 back to blending. `G64 P<mm>` also sets the path tolerance for the following G1 moves (LinuxCNC style; plain G64 = *Settings › Axes › Path tolerance*, default 0.04 mm; G61 = exact) |
| G17 G18 G19 | arc plane |
| G20 G21 | inch / mm |
| G90 G91 | absolute / incremental |
| G90.1 G91.1 | arc centre I J K absolute / incremental (default) |
| G93 G94 G95 | feed: inverse time (F on every feed move), mm/min, mm/rev (× the programmed S) |
| G53 | machine coordinates for this block (rapid) |
| G27 | moves to the point (warns: the position is not checked) |
| G28, G30 | via the named point (in the current G90/G91) to the home position of the named axes. Without axis words: Z home first, then X Y A. G30 uses the home position too (warns) |
| G29 | from home via the G28 point to the named point |
| G28.1, G30.1 | warn (G28/G30 always go to the home position) |
| G5 P…, G5.1 Q…, G8 P…, G187 | high-precision / smoothing modes: warn |
| G60, G61.1, G62, G63 | warn |
| G40, G49, G67, G80, G97 | cancel codes: accepted |

**Probing** (*Settings › Probe*; with no probe input set these refuse the program)

| Code | Here |
|---|---|
| G38.2 X Y Z F | feed towards the point until the probe touches; no touch by the end stops the program |
| G38.3 | the same, but no touch is not an error (`#5070` = 0) |
| G38.4 / G38.5 | feed until the probe stops touching (error / no error when it never does) |
| G31 X Y Z F | Fanuc skip: like G38.3 |
| `#5061`–`#5064` | where it touched (work coordinates of the active offset), `#5070` = 1 touched, 0 not |

The machine stops at the touch, and the program continues from where it stopped: the next
line plans only once the result is known. The machine comes to rest before every probing
move and checks the probe first: touching already (or, for G38.4/.5, not touching) stops the
program without moving. Refused with cutter compensation on, and with G53.
Simulate and TryCut do not probe: the move runs to its end as if it touched there. A resume
past a probing line assumes the same.

**Coordinate transforms** (applied to every programmed point and arc centre, in work
coordinates, in this order: mirror, scale, rotation; drilling cycles follow them in X/Y)

| Code | Here |
|---|---|
| G68 X Y R / G69 | rotate the current plane (G17: about X Y; G18: Z X; G19: Y Z) by R degrees counter-clockwise; an omitted centre = the current position; in G91, R adds to the angle. G69 cancels. Arcs in another plane than the rotation are refused |
| G51 X Y Z P / I J K, G50 | scale about X Y Z (omitted = current position) by P (all of X Y Z) or I J K per axis. A factor below 10 is taken as written (P1.5); 1000 or more as Fanuc 0.001 units (P1500 = 1.5, warns); 10–999 is refused as unclear. A negative factor mirrors. Arcs with unequal X/Y factors (an ellipse) are refused. G50 cancels |
| G51.1 X Y Z, G50.1 | mirror about the given coordinate(s) (arcs turn direction); G50.1 X0 cancels X, G50.1 alone all |
| G16 / G15 | polar coordinates (G90 only): the first plane word is the radius, the second the angle in degrees, from the work zero; arcs with R only. G15 cancels |
| | Refused while a transform is on: G92, G10 L20, canned cycles with Z scaled / mirrored / rotated, G51 under G68 and G51.1 under G51 / G68 (set them in the order mirror, scale, rotate) |

**Offsets and tools**

| Code | Here |
|---|---|
| G54–G59 | work offsets (Work page) |
| G10 L2 Pn / L20 Pn | set work offset n. L2: the value (with G91 it adds); L20: so the current position reads the value. Changes the Work page only when the program really runs |
| G10 L1 / L10 / L12 Pn | tool table: L1 Z = length, R = radius; L10 R = length; L12 R = radius. L11/L13 (wear) warn |
| G52 X Y Z | local shift on top of G54–G59; `G52 X0 Y0 Z0` cancels |
| G92 / G92.1 / G92.2 / G92.3 | shift so the position reads the values / cancel and forget / cancel (kept for G92.3) / restore. Only inside the program: never kept for the next run |
| G43 Hn / G44 / G49 | *Settings › G-code › G43*: **Ignore** (default: you touch off Z for every tool; warns) or **Apply** the Tools table length (G43 adds it, G44 subtracts it; no H = the tool of the last T) |
| G41 Dn / G42 Dn, G40 | cutter radius compensation, tool left / right of the path (*Settings › G-code › G41/G42*; see below) |

**Cutter radius compensation (G41 / G42).** *Settings › G-code › G41/G42*:
- **Refuse** (default): a program with G41/G42 does not load, and the message names this
  setting. Choose once, knowing how your CAM posts compensation: many posts write G41/G42
  with a D word on a path that is already offset (*computer* / *wear*). Compensating such a
  program by the full tool radius would cut the part a tool radius wrong, without a warning.
- **Compensate**: the path is offset by the tool radius. `D` = the tool number in
  the Tools table (its diameter / 2); no `D` = the tool in the spindle; `D0` = no offset.
  XY plane (G17) only. Outside corners are rounded with an arc about the programmed corner;
  inside corners end where the two offset paths meet. The first X/Y move after G41/G42 (a
  line) goes straight to the offset end of that move; after G40 the next move goes straight
  from the offset point to its programmed end. Anything programmed between two cuts (M
  codes, dwells, Z moves) comes after the first of them, at its offset end point.
  **Refused, never gouged**: an inside corner or a slot too tight for the tool, an inside arc
  not larger than the tool radius, an arc as the first move, a tool with diameter 0, and M6,
  drilling cycles, G28/G30/G53/G92/G10 L20 or a transform change while it is on (G40 first).
  A mirror (G51.1) swaps the side, so the tool stays outside a mirrored outside contour.
- **Ignore**: for programs posted with compensation *computer* / *wear*, where the path
  already is the tool centre (warns).
- A program can choose **Compensate** for itself with the comment `(cutter comp: compensate)`
  before its G41/G42. (Custom moves doesn't need it: it offsets its path itself, § 5a.)

**Drilling cycles.** G98 goes back to the start height, G99 to R. R, Z, Q and P stay in force
for the next holes. In G91, R is from the start height and Z from R. `K` or `L` repeats the
hole, shifted by X/Y each time in G91. K0 stores the data only. G80 cancels.

| Code | Here |
|---|---|
| G81 / G82 | drill / drill + dwell P at the bottom |
| G83 / G73 | peck by Q, back to R after each peck / chip break, back off 0.25 mm |
| G85 / G89 | bore, feed out / + dwell |
| G86 | bore; the spindle stops at the bottom, rapid out, spindle on again |
| G76 | fine bore: no spindle orientation here, so dwell and feed out like G89 (warns) |
| G74, G84 | **refused**: tapping needs a spindle synchronised to the feed |
| G87, G88 | **refused**: back boring needs spindle orientation; G88 needs a manual retract |

**M codes**

| Code | Here |
|---|---|
| M0, M1, M60 | stop (M1 only with optional stop on); Start continues |
| M2, M30 | end of program |
| M3, M4, M5 | spindle CW / CCW / off |
| M6 | tool change (*Settings › Tool change*) |
| M7, M8, M9, M10, M11 | mist, flood, off, aux on / off |
| M98 P1000 L3 | call subprogram O1000 (in the same file, after the main program's M30) 3 times. `M98 P31000` = O1000 three times |
| M99 | return. `M99 P50` returns to N50 of the caller. In the main program it ends it (warns; no endless repeat) |
| M97 P100 | call block N100 of this program as a subroutine (up to its M99) |
| others (M19, M48, M49 …) | warn, ignored |

**Macro B**

| Feature | Here |
|---|---|
| `#1`–`#33` local, `#100`–`#199` and `#500`–`#999` common | `#500` and up start vacant every run (not kept between runs; warns) |
| `#1 = [#2 + 3] * SIN[30]` | `+ − * /` MOD, AND OR XOR, EQ NE GT GE LT LE, `[ ]`; SIN COS TAN ASIN ACOS ATAN (also `ATAN[a]/[b]`) SQRT ABS ROUND FIX FUP LN EXP POW BIN BCD (degrees) |
| `X#24`, `X-#1`, `X[#1+2]` | a vacant variable leaves the word out |
| `IF [cond] GOTO n`, `IF [cond] THEN #1 = …`, `GOTO n` | |
| `WHILE [cond] DO1` … `END1` | DO1–DO3, nested |
| `G65 P9010 A1 B2 X3` | macro call with arguments (A→#1, B→#2, X→#24 …, its own locals), `L` repeats |
| `#5001`–`#5004`, `#5021`–`#5024`, `#5041`–`#5044` | position: block end (work), machine, work |
| `#5061`–`#5064`, `#5070` | the last probing move: where it touched (work), touched 1 / 0 |
| `#5221`… (G54 X), `#5241`… (G55) … | work offsets: read, and write like G10 L2 |
| `#4001`–`#4120` | modal state (G group codes, F, S, T, N, O) |
| `#2001`–`#2012` | tool lengths |
| `#3000 = n (TEXT)` | alarm: stops the load / run with TEXT |
| `#3006 = 1 (TEXT)` | stop like M0, TEXT in the warnings |
| I/O (`#1000` …) and anything else | refused |

A program that jumps (M98, M97, G65, GOTO, WHILE) runs its lines out of order. **Resume
from line** goes to the first time the program reaches that line, and a multi-part job then
cuts the whole program per part (not per tool). More than 1 000 000 jumps in one run count
as an endless loop and stop it.

**Refused** (would cut wrong or be unsafe if ignored): G41/G42 when set to refuse (or a
corner the tool cannot reach, see above),
G12/G13 circle pockets, G38.1, G32/G33 threading, G54.1 / G59.1–G59.3 (only
G54–G59 exist), G66, G74/G84 tapping (no spindle synchronised to the feed: a tap would break),
G87/G88, G96 constant surface speed, G5 spline, G7/G7.1, LinuxCNC o-word subroutines.
