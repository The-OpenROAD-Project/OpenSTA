# write_timing_model -compact times input -> output paths through one
# internal pin per output: a scalar arc from each input to the internal
# pin and one load dependent arc from it to the output. The paths of the
# compact model must match those of the full model within 1 ps, and its
# liberty file must be smaller. Reading it back must not warn.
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

set n_in 64
set n_out 40
set wide_v [make_result_file write_timing_model_compact_wide.v]
write_wide_verilog $wide_v $n_in $n_out
read_liberty nangate45/Nangate45_typ.lib
read_verilog $wide_v
link_design wide
create_clock -name clk -period 10 [get_ports clk]
set_input_transition 0.05 [all_inputs]

set full_lib [make_result_file write_timing_model_compact_full.lib]
set compact_lib [make_result_file write_timing_model_compact.lib]
capture_output full_log {
  write_timing_model -library_name wide_full -cell_name wide_full $full_lib
}
capture_output compact_log {
  write_timing_model -compact -library_name wide_compact \
    -cell_name wide_compact $compact_lib
}
puts $full_log
puts $compact_log
set arcs [expr {$n_in * $n_out}]
check "full model stats" [regexp "wide_full: $arcs combinational input-output\
  arcs \\([expr {$n_in + 1}] inputs x [expr {$n_out + 1}] outputs\\)" $full_log]
check "compact model stats" [regexp "wide_compact: $arcs combinational\
  input-output arcs through $n_out internal pins" $compact_log]
check "write warned" [expr {![string match "*Warning*" "$full_log$compact_log"]}]
set full_size [file size $full_lib]
set compact_size [file size $compact_lib]
puts "full [expr {$full_size / 1000}] KB compact [expr {$compact_size / 1000}] KB"
check "compact model $compact_size bytes is not under half the full\
  model's $full_size" [expr {$compact_size * 2 < $full_size}]

set pair_v [make_result_file write_timing_model_compact_pair.v]
write_wide_pair_verilog $pair_v $n_in $n_out wide_full wide_compact
rename_library $full_lib wide_full_read
rename_library $compact_lib wide_compact_read
capture_output read_log {
  read_liberty $full_lib
  read_liberty $compact_lib
}
check "reading the models warned: $read_log" \
  [expr {![string match "*Warning*" $read_log]}]
read_verilog $pair_v
link_design pair

# A period most paths miss, and loads across and beyond the tables.
create_clock -name clk -period 0.3 [get_ports clk]
set_input_delay 0 -clock clk [get_ports in*]
set_output_delay 0 -clock clk [get_ports {a* b* q*}]
for {set j 0} {$j < $n_out} {incr j} {
  set load [expr {0.5 + 7.3 * $j}]
  set_load $load [get_ports "a$j b$j"]
}

proc path_slack { from to rf } {
  set path [find_timing_paths -from [get_ports $from] -${rf}_to [get_ports $to]]
  return [get_property $path slack]
}

set compared 0
set worst_diff 0.0
for {set i 0} {$i < $n_in} {incr i 3} {
  for {set j 0} {$j < $n_out} {incr j} {
    foreach rf {rise fall} {
      set full [path_slack in$i a$j $rf]
      set compact [path_slack in$i b$j $rf]
      set diff [expr {abs($full - $compact)}]
      set worst_diff [expr {max($worst_diff, $diff)}]
      check "in$i -> out$j $rf slack $compact, full model $full" \
        [expr {$diff < 1e-3}]
      incr compared
    }
  }
}

set tns_full 0.0
set tns_compact 0.0
set wns_full 1e30
set wns_compact 1e30
for {set j 0} {$j < $n_out} {incr j} {
  set full [get_property [get_ports a$j] slack_max]
  set compact [get_property [get_ports b$j] slack_max]
  check "out$j worst slack $compact, full model $full" \
    [expr {abs($full - $compact) < 1e-3}]
  set tns_full [expr {$tns_full + min(0.0, $full)}]
  set tns_compact [expr {$tns_compact + min(0.0, $compact)}]
  set wns_full [expr {min($wns_full, $full)}]
  set wns_compact [expr {min($wns_compact, $compact)}]
}
check "tns $tns_compact, full model $tns_full" \
  [expr {abs($tns_full - $tns_compact) < 1e-3}]
check "wns $wns_compact, full model $wns_full" \
  [expr {abs($wns_full - $wns_compact) < 1e-3}]
check "tns $tns_full is not negative" [expr {$tns_full < 0.0}]
puts "compared $compared paths, worst difference [format %.6f $worst_diff] ns"
report_tns
report_wns
exit $failed
