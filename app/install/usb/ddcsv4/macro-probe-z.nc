(name: Probe Z - touch plate)
(info: Plate under the tool, tool above it: Z zero = the surface the plate lies on (Settings > Probe))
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
G91 G38.2 Z-[#12] F#11
IF [#3 LE 0] GOTO 20
G91 G0 Z#2
G91 G38.2 Z-[#2 * 2] F#3
N20 #20 = #5063
G91 G0 Z#2
G10 L20 P0 Z[#5003 - #20 + {probe.plate}]
G90
