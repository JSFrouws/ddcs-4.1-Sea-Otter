(name: Probe bore centre)
(info: Start inside the hole, below its top: X Y zero = the centre)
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
G91 G38.2 X[#12] F#11
IF [#3 LE 0] GOTO 20
G91 G0 X-#2
G91 G38.2 X[#2 * 2] F#3
N20 #20 = #5061
G91 G0 X-#2
G90 G0 X#7
G91 G38.2 X-[#12] F#11
IF [#3 LE 0] GOTO 30
G91 G0 X#2
G91 G38.2 X-[#2 * 2] F#3
N30 #21 = #5061
G91 G0 X#2
#7 = [#20 + #21] / 2
G90 G0 X#7
G91 G38.2 Y[#12] F#11
IF [#3 LE 0] GOTO 40
G91 G0 Y-#2
G91 G38.2 Y[#2 * 2] F#3
N40 #22 = #5062
G91 G0 Y-#2
G90 G0 Y#8
G91 G38.2 Y-[#12] F#11
IF [#3 LE 0] GOTO 50
G91 G0 Y#2
G91 G38.2 Y-[#2 * 2] F#3
N50 #23 = #5062
G91 G0 Y#2
#8 = [#22 + #23] / 2
G90 G0 Y#8
#24 = #20 - #21 + #5 * 2 (diameter in X)
G10 L20 P0 X[#5001 - #7] Y[#5002 - #8]
G90
