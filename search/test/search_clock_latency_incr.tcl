# Test incremental leaf register clock-pin latency updates on a buffered
# clock tree with reg-to-reg paths, CRPR, data checks, and fallbacks
# (set_input_delay -reference_pin, generated clocks, multi-mode).
source ../../test/helpers.tcl
read_liberty ../../test/nangate45/Nangate45_typ.lib
read_verilog search_crpr.v
link_design search_crpr

create_clock -name clk -period 10 [get_ports clk]
set_input_delay -clock clk 1.0 [get_ports in1]
set_input_delay -clock clk 1.0 [get_ports in2]
set_output_delay -clock clk 2.0 [get_ports out1]
set_clock_uncertainty 0.5 -setup [get_clocks clk]
set_clock_uncertainty 0.3 -hold [get_clocks clk]
set_timing_derate -early 0.95
set_timing_derate -late 1.05
sta::set_crpr_enabled 1

proc snapshot_timing {} {
  set snap {}
  lappend snap [list wns_max [worst_slack -max]]
  lappend snap [list wns_min [worst_slack -min]]
  lappend snap [list tns_max [total_negative_slack -max]]
  lappend snap [list tns_min [total_negative_slack -min]]
  set pin_names {}
  foreach pin [get_pins *] {
    lappend pin_names [get_property $pin full_name]
  }
  foreach name [lsort $pin_names] {
    set pin [get_pins $name]
    lappend snap [list pin $name \
      [get_property $pin arrival_max_rise] \
      [get_property $pin arrival_max_fall] \
      [get_property $pin arrival_min_rise] \
      [get_property $pin arrival_min_fall] \
      [get_property $pin slack_max_rise] \
      [get_property $pin slack_max_fall] \
      [get_property $pin slack_min_rise] \
      [get_property $pin slack_min_fall]]
  }
  set port_names {}
  foreach port [get_ports *] {
    lappend port_names [get_property $port full_name]
  }
  foreach name [lsort $port_names] {
    set port [get_ports $name]
    lappend snap [list port $name \
      [get_property $port slack_max_rise] \
      [get_property $port slack_max_fall] \
      [get_property $port slack_min_rise] \
      [get_property $port slack_min_fall]]
  }
  foreach dir {max min} {
    set path_slacks {}
    foreach pe [find_timing_paths -path_delay $dir -endpoint_path_count 4] {
      lappend path_slacks [$pe slack]
    }
    lappend snap [list paths_$dir $path_slacks]
  }
  return $snap
}

proc check_incr { label cmd } {
  sta::find_timing
  worst_slack -max
  sta::set_debug "search" 1
  uplevel 1 $cmd
  sta::set_debug "search" 0
  set incr [snapshot_timing]
  sta::find_timing -full_update
  set full [snapshot_timing]
  if { $incr eq $full } {
    puts "PASS: $label"
  } else {
    puts "FAIL: $label"
    foreach a $incr b $full {
      if { $a ne $b } {
        puts "  incr: $a"
        puts "  full: $b"
      }
    }
  }
}

proc report_key_slacks { tag } {
  foreach name {ckbuf1/Z ckbuf2/Z reg2/D} {
    set p [get_pins $name]
    puts "$tag $name max=[get_property $p slack_max] min=[get_property $p slack_min]"
  }
  set o [get_ports out1]
  puts "$tag out1 max=[get_property $o slack_max] min=[get_property $o slack_min]"
}

puts "--- ideal clock ---"
check_incr "ideal set reg1/CK 0.25" {set_clock_latency 0.25 [get_pins reg1/CK]}
check_incr "ideal set reg2/CK -min 0.10" {set_clock_latency -min 0.10 [get_pins reg2/CK]}
check_incr "ideal set reg2/CK -max 0.35" {set_clock_latency -max 0.35 [get_pins reg2/CK]}
check_incr "ideal unset reg1/CK" {unset_clock_latency [get_pins reg1/CK]}
check_incr "ideal unset reg2/CK" {unset_clock_latency [get_pins reg2/CK]}

puts "--- propagated clock with CRPR ---"
set_propagated_clock [get_clocks clk]
sta::find_timing
report_key_slacks "before"
check_incr "prop set reg2/CK 0.25" {set_clock_latency 0.25 [get_pins reg2/CK]}
report_key_slacks "after_reg2"
check_incr "prop set reg1/CK -min 0.10" {set_clock_latency -min 0.10 [get_pins reg1/CK]}
check_incr "prop set reg1/CK -max 0.35" {set_clock_latency -max 0.35 [get_pins reg1/CK]}
report_key_slacks "after_both"
check_incr "prop unset reg1/CK" {unset_clock_latency [get_pins reg1/CK]}
check_incr "prop unset reg2/CK" {unset_clock_latency [get_pins reg2/CK]}
report_key_slacks "restored"

puts "--- propagated -> ideal after requiredsInvalid (set_clock_groups) ---"
sta::find_timing
worst_slack -max
set_clock_groups -name cg1 -asynchronous -group {clk}
sta::set_debug "search" 1
set_clock_latency 0.25 [get_pins reg2/CK]
sta::set_debug "search" 0
set incr [snapshot_timing]
sta::find_timing -full_update
set full [snapshot_timing]
if { $incr eq $full } {
  puts "PASS: prop->ideal after set_clock_groups reg2/CK"
} else {
  puts "FAIL: prop->ideal after set_clock_groups reg2/CK"
  foreach a $incr b $full {
    if { $a ne $b } {
      puts "  incr: $a"
      puts "  full: $b"
    }
  }
}
report_key_slacks "after_clk_groups_reg2"
unset_clock_latency [get_pins reg2/CK]
unset_clock_groups -asynchronous -name cg1

puts "--- propagated -> ideal followed by set_clock_groups (requiredsInvalid) ---"
create_clock -name clk2 -period 7
foreach name {ckbuf1/A ckbuf1/Z ckbuf2/A ckbuf2/Z} {
  get_property [get_pins $name] slack_max
}
set_clock_latency 0.25 [get_pins reg2/CK]
set_clock_groups -name cg2 -asynchronous -group {clk} -group {clk2}
set incr [snapshot_timing]
sta::find_timing -full_update
set full [snapshot_timing]
if { $incr eq $full } {
  puts "PASS: prop->ideal then set_clock_groups reg2/CK"
} else {
  puts "FAIL: prop->ideal then set_clock_groups reg2/CK"
  foreach a $incr b $full {
    if { $a ne $b } {
      puts "  incr: $a"
      puts "  full: $b"
    }
  }
}
foreach name {ckbuf1/A ckbuf1/Z ckbuf2/A ckbuf2/Z} {
  puts "after_cg2 $name max=[get_property [get_pins $name] slack_max]"
}
unset_clock_latency [get_pins reg2/CK]
unset_clock_groups -asynchronous -name cg2
delete_clock [get_clocks clk2]

puts "--- data check ---"
set_data_check -from [get_pins reg1/CK] -to [get_pins reg2/D] -setup 0.2
set_data_check -from [get_pins reg1/CK] -to [get_pins reg2/D] -hold 0.1
check_incr "datacheck set reg1/CK 0.20" {set_clock_latency 0.20 [get_pins reg1/CK]}
check_incr "datacheck unset reg1/CK" {unset_clock_latency [get_pins reg1/CK]}
unset_data_check -from [get_pins reg1/CK] -to [get_pins reg2/D] -setup
unset_data_check -from [get_pins reg1/CK] -to [get_pins reg2/D] -hold

puts "--- fallback: set_input_delay -reference_pin ---"
set_input_delay -clock clk -reference_pin [get_pins reg1/CK] 0.5 [get_ports in1]
check_incr "refpin set reg1/CK 0.30" {set_clock_latency 0.30 [get_pins reg1/CK]}
check_incr "refpin unset reg1/CK" {unset_clock_latency [get_pins reg1/CK]}
set_input_delay -clock clk 1.0 [get_ports in1]

puts "--- fallback: generated clock ---"
create_generated_clock -name gclk -source [get_pins ckbuf1/Z] -divide_by 2 [get_pins reg1/Q]
check_incr "genclk set reg2/CK 0.25" {set_clock_latency 0.25 [get_pins reg2/CK]}
check_incr "genclk unset reg2/CK" {unset_clock_latency [get_pins reg2/CK]}
delete_generated_clock [get_clocks gclk]

puts "--- multi-mode ---"
read_verilog search_crpr.v
link_design search_crpr
set_mode m1
create_clock -name clk -period 10 [get_ports clk]
set_propagated_clock [get_clocks clk]
set_input_delay -clock clk 1.0 [get_ports {in1 in2}]
set_output_delay -clock clk 2.0 [get_ports out1]
set_mode m2
create_clock -name clk -period 8 [get_ports clk]
set_propagated_clock [get_clocks clk]
set_input_delay -clock clk 1.0 [get_ports {in1 in2}]
set_output_delay -clock clk 2.0 [get_ports out1]
define_scene s1 -mode m1 -liberty NangateOpenCellLibrary
define_scene s2 -mode m2 -liberty NangateOpenCellLibrary

proc snapshot_modes {} {
  set snap {}
  foreach sc {s1 s2} {
    set_scene $sc
    lappend snap [list $sc [snapshot_timing]]
  }
  return $snap
}

proc check_incr_modes { label cmd } {
  sta::find_timing
  worst_slack -max
  set_mode m1
  sta::set_debug "search" 1
  uplevel 1 $cmd
  sta::set_debug "search" 0
  set incr [snapshot_modes]
  sta::find_timing -full_update
  set full [snapshot_modes]
  if { $incr eq $full } {
    puts "PASS: $label"
  } else {
    puts "FAIL: $label"
    foreach a $incr b $full {
      if { $a ne $b } {
        puts "  incr: $a"
        puts "  full: $b"
      }
    }
  }
}

check_incr_modes "multimode safe set m1 reg2/CK" {set_clock_latency 0.25 [get_pins reg2/CK]}
check_incr_modes "multimode safe incr set m1 reg2/CK" {set_clock_latency 0.35 [get_pins reg2/CK]}
check_incr_modes "multimode safe unset m1 reg2/CK" {unset_clock_latency [get_pins reg2/CK]}

set_mode m2
create_generated_clock -name gclk_m2 -source [get_pins ckbuf1/Z] -divide_by 2 [get_pins reg1/Q]
check_incr_modes "multimode m2 genclk fallback" {set_clock_latency 0.20 [get_pins reg2/CK]}
check_incr_modes "multimode m2 genclk unset" {unset_clock_latency [get_pins reg2/CK]}
set_mode m2
delete_generated_clock [get_clocks gclk_m2]

set_mode m2
set_propagated_clock [get_pins reg1/CK]
check_incr_modes "multimode m2 prop pin fallback" {set_clock_latency 0.15 [get_pins reg1/CK]}
check_incr_modes "multimode m2 prop pin unset" {unset_clock_latency [get_pins reg1/CK]}

puts "--- fallback: corner overlay set_input_delay -reference_pin ---"
read_verilog search_crpr.v
link_design search_crpr
create_clock -name clk -period 10 [get_ports clk]
set_propagated_clock [get_clocks clk]
set_max_delay 5 -ignore_clock_latency -from [get_pins buf1/Z] -to [get_pins reg1/D]
set ov_sdc [make_result_file search_clock_latency_incr_ov.sdc]
set stream [open $ov_sdc "w"]
puts $stream {set_input_delay -clock clk -reference_pin [get_pins reg1/CK] 0.5 [get_pins buf1/Z]}
close $stream
define_analysis_corner ov_c -liberty NangateOpenCellLibrary -sdc [list $ov_sdc]
define_scene ov_s -analysis_corner ov_c
set_scene ov_s
puts "ov_before buf1/Z=[get_property [get_pins buf1/Z] slack_max] reg1/D=[get_property [get_pins reg1/D] slack_max]"
set_clock_latency 0.25 [get_pins reg1/CK]
set incr [snapshot_timing]
puts "ov_after buf1/Z=[get_property [get_pins buf1/Z] slack_max] reg1/D=[get_property [get_pins reg1/D] slack_max]"
sta::find_timing -full_update
set full [snapshot_timing]
if { $incr eq $full } {
  puts "PASS: overlay set_input_delay -reference_pin fallback"
} else {
  puts "FAIL: overlay set_input_delay -reference_pin fallback"
  foreach a $incr b $full {
    if { $a ne $b } {
      puts "  incr: $a"
      puts "  full: $b"
    }
  }
}
