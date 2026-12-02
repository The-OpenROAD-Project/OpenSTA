# write_timing_model on an output whose cone mixes a register and an
# input, and on one clock's two edges.
#
# in_last, the last input port, reaches a latch, so its timing comes
# from a filtered search, which deletes the arrivals in its cone. out
# is in that cone, behind ff1/Q, so the clk -> out rising_edge arc
# must still be in the model. in_a's checks are on both edges of clk
# (ff1, and ff2 on the inverted clock), in_b's on clk2.
#
# The flat graph times in_a and in_b; the bidirect port io, which the
# design seeds and the model does not, must not make it fall back to
# the search, nor may the multicycle path from ff1.
#
# Passes by exit status.
source helpers.tcl

# Each timing() group in a pin("name") group, as "related_pin timing_type".
proc model_arcs { lib_file } {
  set in [open $lib_file r]
  set text [read $in]
  close $in
  set arcs [dict create]
  foreach pin_text [lrange [split [string map {"pin(\"" \x01} $text] \x01] 1 end] {
    regexp {^([^"]+)"} $pin_text ignore pin
    foreach timing [lrange [split [string map {"timing()" \x02} $pin_text] \x02] 1 end] {
      set related ""
      regexp {related_pin : "([^"]+)";} $timing ignore related
      set type combinational
      regexp {timing_type : ([a-z_]+);} $timing ignore type
      dict lappend arcs $pin "$related $type"
    }
  }
  return $arcs
}

set failed 0
proc check_arc { arcs pin arc } {
  if { ![dict exists $arcs $pin] || [lsearch -exact [dict get $arcs $pin] $arc] < 0 } {
    puts "FAIL: no $arc arc on $pin"
    set ::failed 1
  }
}

read_liberty nangate45/Nangate45_typ.lib
read_verilog timing_model_mixed_output.v
link_design timing_model_mixed_output

create_clock -name clk -period 2 [get_ports clk]
create_clock -name clk2 -period 3 [get_ports clk2]
set_input_transition 0.05 [all_inputs]
# An exception from an instance starts at no input.
set_multicycle_path -setup 2 -from [get_cells ff1]

set model [make_result_file timing_model_mixed_output.lib]
set log [make_result_file timing_model_mixed_output.log]
sta::set_debug make_timing_model 1
log_begin $log
write_timing_model -library_name mixed_output -cell_name mixed_output $model
log_end
sta::set_debug make_timing_model 0
set in [open $log r]
set log_text [read $in]
close $in
if { ![regexp {2 inputs flat, 1 searched, design arrivals match} $log_text] } {
  puts "FAIL: the flat graph did not time in_a and in_b"
  set failed 1
}
set arcs [model_arcs $model]

check_arc $arcs out "clk rising_edge"
check_arc $arcs out "in_last combinational"
check_arc $arcs out2 "clk falling_edge"
check_arc $arcs out2 "clk2 rising_edge"
check_arc $arcs out_io "in_a combinational"
check_arc $arcs out_lat "clk rising_edge"
foreach type { setup_rising hold_rising setup_falling hold_falling } {
  check_arc $arcs in_a "clk $type"
}
check_arc $arcs in_b "clk2 setup_rising"
check_arc $arcs in_b "clk2 hold_rising"
exit $failed
