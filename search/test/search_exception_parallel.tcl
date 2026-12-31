# Test exception -to/-thru fast paths, unset_path_exceptions transitions,
# and multi-threaded ClkInfo/Tag caching parity for timing & write_timing_model.
source ../../test/helpers.tcl

read_liberty ../../test/nangate45/Nangate45_typ.lib
read_verilog search_path_end_types.v
link_design search_path_end_types

create_clock -name clk -period 10 [get_ports clk]
set_input_delay -clock clk 1.0 [get_ports in1]
set_input_delay -clock clk 1.0 [get_ports in2]
set_input_delay -clock clk 0.5 [get_ports rst]
set_output_delay -clock clk 2.0 [get_ports out1]
set_output_delay -clock clk 2.0 [get_ports out2]
set_output_delay -clock clk 2.0 [get_ports out3]

# Helper to compare multi-thread results against 1T on the unit circuit.
proc check_threads_equiv { label cmd } {
  sta::set_thread_count 1
  sta::find_timing -full_update
  sta::redirect_string_begin
  uplevel 1 $cmd
  set ref [sta::redirect_string_end]
  foreach t {4 8} {
    sta::set_thread_count $t
    sta::find_timing -full_update
    sta::redirect_string_begin
    uplevel 1 $cmd
    set cur [sta::redirect_string_end]
    if { $cur ne $ref } {
      error "Mismatch on $label at $t threads vs 1 thread"
    }
  }
  puts "$label"
  puts $ref
}

puts "--- baseline ---"
check_threads_equiv "baseline" {
  report_checks -path_delay max -to [get_pins reg1/D] -digits 4
}

puts "--- -to cell vs -to output pin ---"
set_max_delay 3.0 -from [get_ports in1] -to [get_cells buf1]
set_max_delay 4.0 -from [get_ports in1] -to [get_pins buf1/Z]
check_threads_equiv "to_cell_and_out_pin" {
  report_checks -path_delay max -to [get_pins buf1/A] -digits 4
  report_checks -path_delay max -to [get_pins buf1/Z] -digits 4
  report_checks -path_delay max -to [get_pins reg1/D] -digits 4
}
unset_path_exceptions -from [get_ports in1] -to [get_cells buf1]
unset_path_exceptions -from [get_ports in1] -to [get_pins buf1/Z]

puts "--- -rise_to / -fall_to cell ---"
set_max_delay 2.5 -from [get_ports in1] -rise_to [get_cells reg1]
set_max_delay 5.5 -from [get_ports in1] -fall_to [get_cells reg1]
check_threads_equiv "rise_fall_to_cell" {
  report_checks -path_delay max -rise_to [get_pins reg1/D] -digits 4
  report_checks -path_delay max -fall_to [get_pins reg1/D] -digits 4
}
unset_path_exceptions -from [get_ports in1] -rise_to [get_cells reg1]
unset_path_exceptions -from [get_ports in1] -fall_to [get_cells reg1]

puts "--- -through net and pin then unset ---"
set_max_delay 3.5 -through [get_nets n1] -to [get_pins reg1/D]
set_max_delay 6.0 -through [get_pins buf1/Z] -to [get_ports out1]
check_threads_equiv "thru_net_and_pin" {
  report_checks -path_delay max -through [get_nets n1] -digits 4
  report_checks -path_delay max -through [get_pins buf1/Z] -digits 4
}
unset_path_exceptions -through [get_nets n1] -to [get_pins reg1/D]
unset_path_exceptions -through [get_pins buf1/Z] -to [get_ports out1]
check_threads_equiv "after_unset" {
  report_checks -path_delay max -to [get_pins reg1/D] -digits 4
}

# Multi-threaded timing & write_timing_model parity on gcd_sky130hd.
sta::clear_network
read_liberty ../../examples/sky130hd_tt.lib.gz
read_verilog ../../examples/gcd_sky130hd.v.gz
link_design gcd
read_sdc ../../examples/gcd_sky130hd.sdc
read_spef ../../examples/gcd_sky130hd.spef.gz

set ins [all_inputs -no_clocks]
set outs [all_outputs]
set regs [all_registers]
set reg_d [lsort [lmap p [all_registers -data_pins] { get_full_name $p }]]
set half_d [lrange $reg_d 0 9]
set internal_y [lsort [lmap p [get_pins */Y] { get_full_name $p }]]
set thru_pins [get_pins [lrange $internal_y 0 4]]
set thru_nets {}
foreach p [lrange $internal_y 5 8] {
  lappend thru_nets [get_nets -of_objects [get_pins $p]]
}

set_max_delay 0.8 -from $ins -to $regs
set_max_delay 0.9 -from $regs -to $outs
set_max_delay 0.7 -from $ins -rise_to [get_pins $half_d]
set_max_delay 1.1 -from $ins -fall_to [get_pins $half_d]
set_max_delay 1.0 -through $thru_pins -to $outs
if { [llength $thru_nets] > 0 } {
  set_max_delay 1.2 -through $thru_nets -to $outs
}

proc read_text_file { path } {
  set fp [open $path r]
  set data [read $fp]
  close $fp
  return $data
}

sta::set_thread_count 1
sta::find_timing -full_update
set wns_1 [sta::worst_slack -max]
set tns_1 [sta::total_negative_slack -max]
set lib_1 [make_result_file "search_exception_parallel_1t.lib"]
write_timing_model $lib_1
set lib_txt_1 [read_text_file $lib_1]

sta::set_thread_count 8
sta::find_timing -full_update
set wns_8 [sta::worst_slack -max]
set tns_8 [sta::total_negative_slack -max]
set lib_8 [make_result_file "search_exception_parallel_8t.lib"]
write_timing_model $lib_8
set lib_txt_8 [read_text_file $lib_8]

if { $wns_8 ne $wns_1 || $tns_8 ne $tns_1 } {
  error "gcd slack mismatch 8T ($wns_8/$tns_8) vs 1T ($wns_1/$tns_1)"
}
if { $lib_txt_8 ne $lib_txt_1 } {
  error "gcd write_timing_model .lib mismatch between 1T and 8T"
}

unset_path_exceptions -from $ins -to $regs
unset_path_exceptions -from $regs -to $outs
unset_path_exceptions -from $ins -rise_to [get_pins $half_d]
unset_path_exceptions -from $ins -fall_to [get_pins $half_d]
unset_path_exceptions -through $thru_pins -to $outs
if { [llength $thru_nets] > 0 } {
  unset_path_exceptions -through $thru_nets -to $outs
}

sta::set_thread_count 1
sta::find_timing -full_update
set wns_unset_1 [sta::worst_slack -max]
sta::set_thread_count 8
sta::find_timing -full_update
set wns_unset_8 [sta::worst_slack -max]
if { $wns_unset_8 ne $wns_unset_1 } {
  error "gcd post-unset WNS mismatch 8T ($wns_unset_8) vs 1T ($wns_unset_1)"
}
puts "gcd_exception_parallel_1t_8t_exact=OK"
