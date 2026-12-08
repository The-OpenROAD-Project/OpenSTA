# write_timing_model warns when the model has more combinational input
# -> output arcs than a sign-off macro, and recommends -compact. The
# full model still writes. The block has 1001 x 1001 such arcs.
#
# Passes by exit status.
source helpers.tcl
source write_timing_model_wide.tcl

set failed 0
proc check { what ok } {
  if { !$ok } {
    puts "FAIL: $what"
    set ::failed 1
  }
}

set n 1001
set wide_v [make_result_file write_timing_model_large.v]
write_wide_verilog $wide_v $n $n
read_liberty nangate45/Nangate45_typ.lib
read_verilog $wide_v
link_design wide
create_clock -name clk -period 10 [get_ports clk]

capture_output log {
  write_timing_model -cell_name wide /dev/null
}
puts $log
set arcs [expr {$n * $n}]
check "stats" [regexp "wide: $arcs combinational input-output arcs" $log]
check "no warning" [regexp "Warning 1383: wide has $arcs combinational\
  input-output arcs, more than 1000000\\..*-compact" $log]
exit $failed
