(name: Probe corner - front right)
(info: Start above the work near its front-right corner: X Y zero = that corner)
G21 G90 G94 G17 G40 G49 G80
#1 = {probe.clearance}
#2 = {probe.retract}
#3 = {probe.slow_feed}
#5 = {probe.tip_dia} / 2
#6 = #5003 (start height)
#7 = #5001 (start X)
#8 = #5002 (start Y)
#11 = {probe.feed}
#12 = {probe.travel}
G91 G0 X#1
G91 G38.3 Z-{probe.depth} F#11
IF [#5070 EQ 1] GOTO 900
G91 G38.2 X-[#1 * 2] F#11
IF [#3 LE 0] GOTO 20
G91 G0 X#2
G91 G38.2 X-[#2 * 2] F#3
N20 #20 = #5061
G91 G0 X#2
G90 G0 Z#6
G90 G0 X#7 Y#8
G91 G0 Y-#1
G91 G38.3 Z-{probe.depth} F#11
IF [#5070 EQ 1] GOTO 900
G91 G38.2 Y[#1 * 2] F#11
IF [#3 LE 0] GOTO 30
G91 G0 Y-#2
G91 G38.2 Y[#2 * 2] F#3
N30 #22 = #5062
G91 G0 Y-#2
G90 G0 Z#6
G90 G0 X#7 Y#8
#21 = #20 - #5
#23 = #22 + #5
G10 L20 P0 X[#5001 - #21] Y[#5002 - #23]
GOTO 990
N900 #3000 = 1 (Probe touched on the way down: start nearer the edge)
N990 G90
