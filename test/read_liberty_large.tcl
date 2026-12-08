# read_liberty warns when a cell has more combinational input -> output
# arcs than a sign-off macro, as soon as the parse passes that count and
# before the cell is built, so the warning is in the log of a read that
# runs out of memory. A cell whose input arcs end at internal pins, as a
# write_timing_model -compact model's do, does not warn.
#
# One timing group per output relates all 1001 inputs, so 1001 arcs
# each: the count passes 1000000 at the 1000th of 1100 outputs. The
# last output has no transition tables, which the reader warns about
# when it builds the cell, after the parse.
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

proc write_wide_liberty { file lib_name n_in n_out compact } {
  set f [open $file w]
  puts $f "library ($lib_name) {
  delay_model : table_lookup;
  time_unit : \"1ns\";
  capacitive_load_unit (1,ff);
  input_threshold_pct_rise : 50;
  input_threshold_pct_fall : 50;
  output_threshold_pct_rise : 50;
  output_threshold_pct_fall : 50;
  slew_lower_threshold_pct_rise : 20;
  slew_lower_threshold_pct_fall : 20;
  slew_upper_threshold_pct_rise : 80;
  slew_upper_threshold_pct_fall : 80;
  lu_table_template (load) {
    variable_1 : total_output_net_capacitance;
    index_1 (\"1, 10\");
  }
  cell ($lib_name) {"
  set inputs {}
  for {set i 0} {$i < $n_in} {incr i} {
    puts $f "    pin (in$i) { direction : input; capacitance : 1; }"
    lappend inputs in$i
  }
  set table {index_1 ("1, 10"); values ("0.1, 0.2");}
  set scalar {values ("0.1");}
  for {set j 0} {$j < $n_out} {incr j} {
    if { $compact } {
      puts $f "    pin (int$j) {
      direction : internal;
      timing () {
        related_pin : \"$inputs\";
        cell_rise (scalar) { $scalar }
        cell_fall (scalar) { $scalar }
        rise_transition (scalar) { $scalar }
        fall_transition (scalar) { $scalar }
      }
    }"
      set related int$j
    } else {
      set related $inputs
    }
    if { $j == $n_out - 1 } {
      set transitions ""
    } else {
      set transitions "rise_transition (load) { $table }
        fall_transition (load) { $table }"
    }
    puts $f "    pin (out$j) {
      direction : output;
      timing () {
        related_pin : \"$related\";
        cell_rise (load) { $table }
        cell_fall (load) { $table }
        $transitions
      }
    }"
  }
  puts $f "  }\n}"
  close $f
}

set full_lib [make_result_file read_liberty_large.lib]
write_wide_liberty $full_lib wide_full 1001 1100 0
capture_output log {
  read_liberty $full_lib
}
puts $log
check "no arc count warning" [regexp {Warning 1182: \S+ line ([0-9]+), cell\
  wide_full has over 1000000 combinational input to output timing arcs\
  \(1001 inputs x 999 outputs read so far\)} $log ignore line]
set arc_warning [string first "Warning 1182" $log]
set build_warning [string first "Warning 1210" $log]
check "the arc count warning is not before the cell build's warning" \
  [expr {$arc_warning >= 0 && $arc_warning < $build_warning}]

set compact_lib [make_result_file read_liberty_large_compact.lib]
write_wide_liberty $compact_lib wide_compact 1001 1100 1
capture_output log {
  read_liberty $compact_lib
}
puts $log
check "compact cell warned about its arc count" \
  [expr {![string match "*Warning 1182*" $log]}]
exit $failed
