# Coming from the original DDCS V4.1 software

_What Sea Otter runs the same way as the original software, what it runs differently, and
what it does not run. Written for [issue #3](https://github.com/JSFrouws/ddcs-4.1-Sea-Otter/issues/3)._

**Short version.** Plain G-code programs from a CAM post run. Sea Otter's macro language is
**Fanuc macro B**, not the original software's own macro dialect, so the original's macro
programs, its `slib` M-code library and its `.rc` operator dialogs do not run. Nothing from
that dialect is half-run: a program that uses it is refused when it loads, with a message
that names the line.

How the original behaves is taken from its own system files, which are kept in this
repository under [`raw/sysdisk-2026-10-15/`](raw/sysdisk-2026-10-15/) (`slib.nc`,
`slib-m.nc`, `slib-g.nc`, the `probe-*.nc` programs and the `.rc` files). Where this page
says "inferred", the meaning was read from how those files use a code, not from vendor
documentation.

## Status by item

| Item | Original software | Sea Otter | Status |
|---|---|---|---|
| G0–G3, planes, G90/G91, G20/G21, G54–G59, drilling cycles | yes | yes | same |
| `G04 P` | milliseconds | *Settings › G-code › G4 P*: **Automatic** by default: a whole P of 100 or more is milliseconds, anything else seconds. `G04 P1000` is 1 s. | same result for stock programs |
| `G04 P-1` | waits for Start (inferred: `slib.nc` writes M0 as `G04P-1`) | refused: "use M0" | refuses, never skipped |
| `#` variables | `#0`–`#99` local, `#100`–`#499` kept, `#1300`+ system (settings, positions, outputs) | Fanuc numbering: `#1`–`#33` local, `#100`–`#199` common, `#500`–`#999` common, `#2001`+ tool lengths, `#4001`+ modal, `#5021`+ positions, `#5061`+ probe result, `#5221`+ work offsets | **different numbers** |
| Variables kept over a restart | `#100`–`#499` | none yet: `#500`–`#999` start vacant on every run (the load says so) | not yet |
| Expressions | bare: `X#63+#44`, `Z#2-#1502` | in brackets: `X[#63+#44]` | different syntax; the bare form is refused |
| `IF` / `GOTO` | `IF#1405==0GOTO3`, `IF #60<=#5 GOTO1` (C operators, no brackets) | `IF [#1 EQ 0] GOTO 3`, also `IF [...] THEN`, `WHILE [...] DO1` … `END1` | different syntax; the stock form is refused |
| `M98` / `M99`, `O` numbers | yes | yes: subprograms in the same file, `P`, `L` repeats, nesting 8 deep, `M99 P`, `M97`, `G65` with arguments | same for programs that carry their own subprograms |
| Custom M-codes (`slib.nc`: `M<n>` runs `O(10000+n)`, inferred) | yes: `M0`, `M30`, `M47`, `M50`, the `M6` hook `O10006` | no. An unknown M-code is accepted with a warning at load and does nothing | not supported |
| Custom G-codes (`slib-g.nc`: `G12`, `G13`, `G100`, `G102`, `G103`) | yes | refused | not supported |
| `M6` tool change | `O10006` in `slib-m.nc` with the `M6.rc` dialog | its own: pause for a change by hand, or a `toolchange.nc` / `toolchange-T<n>.nc` macro (*Settings › Tool change*) | different mechanism |
| `MarcoDialog "x.rc"` operator dialogs | yes (the `.rc` files are emWin GUI-builder sources) | refused | not supported; the panel's own pages (Probe, Custom moves, Macros) cover the stock dialogs' jobs |
| `G31` probing | `G31` with `L`, `Q`, `K` words; result in `#1500`+ | `G31` and `G38.2`–`G38.5`; result in `#5061`–`#5064`, `#5070` (*Settings › Probe*). `L`, `Q`, `K` are not read | works; result variables differ |
| `G92`, `G52` | yes | yes, plus `G92.1`–`G92.3`, `G10 L2` / `L20` | same |
| Tool length `G43 H` | H table in `#1554`+ (inferred) | tool table, `G43`/`G44`/`G49`, `G10 L1`/`L10`; off by default because Z is touched off per tool (*Settings › G-code*) | works; table lives elsewhere |
| `M47` (run the program again) | via `slib` | accepted with a warning, does nothing | not supported |
| Lines longer than 511 characters | — | refused if words would be lost; a long comment is fine | refuses, never cut silently |

## What "refused" looks like

The whole file is checked when it loads, before anything moves:

| In the program | Message |
|---|---|
| `IF#1405==0GOTO3` | `IF needs [ ]: IF [#1 EQ 0] GOTO 1 (the stock DDCS form IF #1==0 GOTO 1 is not read)` |
| `G1X#1+#2` | `unexpected '+': arithmetic in a word needs [ ], as in X[#1+#2]` |
| `#20=#0-#1500` | `#1500 not supported (a stock DDCS system variable: docs/stock-compatibility.md)` |
| `#60=1` | `#60 cannot be written (variables: #1-#33, #100-#199, #500-#999)` |
| `MarcoDialog "M6.rc"` | `MarcoDialog (stock DDCS operator dialog) is not supported` |
| `G04P-1` | `G4 with a negative time (stock DDCS: wait for Start) - use M0` |

The one case that is accepted and does nothing is an unknown **M-code** (for example a
`slib` code such as `M50`). The load lists it as a warning, "M50 ignored". If such a code
switches something the cut depends on, the program must not be run as it is.

## Rewriting a stock macro

| Stock | Sea Otter |
|---|---|
| `IF#1==0GOTO3` | `IF [#1 EQ 0] GOTO 3` |
| `IF #60<=#5 GOTO1` | `IF [#60 LE #5] GOTO 1` (and move `#60` to `#100`–`#199`) |
| `G1X#63+#44` | `G1 X[#63+#44]` |
| `#1500`–`#1503` (machine position, inferred) | `#5021`–`#5024` |
| `G04P-1` | `M0` |
| `G91G31Z-1000L#682Q1K0F#106` | `G91 G31 Z-1000 F[#106]`, then read `#5063` |
| a `slib` M-code | `M98 P<n>` with the subprogram in the same file, or a macro in the Macros page |

## Why not simply read both dialects

The two dialects use the same variable numbers for different things. In a stock macro `#0`
is the X argument and `#1500` the machine X position; in Fanuc macro B `#0` is always empty
and `#1` is the A argument. A program that parsed under both rules but picked up the other
dialect's values would move to the wrong place without any error. Reading the stock dialect
therefore needs to be a separate mode with its own variable table, not a few extra
operators. The steps, in the order they would be built:

1. A dialect setting (Fanuc / original DDCS), fixed per program load.
2. The stock grammar: bare expressions in words, C comparison operators, `IF … GOTO` without
   brackets.
3. The stock variable table: `#0`–`#99`, `#100`–`#499` kept in a file, and the `#1300`+
   system variables that can be mapped to Sea Otter settings and positions. Any other
   `#1300`+ number stays a refusal.
4. `slib` lookup: `M<n>` → `O(10000+n)` and the custom G-codes, from a library file.
5. `G31` with the stock `L`/`Q`/`K` words and result variables.
6. `MarcoDialog`: the `.rc` files are C sources for the original's GUI library. They would
   need their own small form renderer; until then a dialog call stays a refusal.

None of these steps is built yet.
