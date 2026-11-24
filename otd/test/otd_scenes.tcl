# Check scene isolation, arc extrema, and corner validation for OTD.
source ../../test/helpers.tcl

set typ otd_fixture.lib
set fast [make_result_file otd_scenes_fast.lib]
set stream [open $typ r]
set fixture [read $stream]
close $stream
set stream [open $fast w]
puts -nonewline $stream [string map {otd_fixture otd_fixture_fast
                                    typical fast {voltage : 1;} {voltage : 0.9;}} $fixture]
close $stream
read_liberty $typ
read_liberty $fast

set file [make_result_file otd_scenes_slew.lib]
set stream [open $file w]
puts $stream {
library (otd_scenes_slew) {
  delay_model : table_lookup;
  time_unit : "1ns";
  slew_derate_from_library : 0.5;
  slew_lower_threshold_pct_rise : 30;
  slew_lower_threshold_pct_fall : 30;
  slew_upper_threshold_pct_rise : 70;
  slew_upper_threshold_pct_fall : 70;
  input_threshold_pct_rise : 50;
  input_threshold_pct_fall : 50;
  output_threshold_pct_rise : 50;
  output_threshold_pct_fall : 50;
}
}
close $stream
read_liberty $file
define_scene one -liberty $typ
define_scene two -liberty $typ
define_scene mixed -liberty_min $fast -liberty_max $typ
define_scene derated -liberty [list $typ $file]
read_verilog otd_scenes.v
link_design otd_scenes

create_clock -name clk -period 10
set_input_delay -clock clk 1 [get_ports a]
set_input_delay -clock clk 2 [get_ports b]
set_input_delay -clock clk 4 [get_ports c]
set_disable_timing -from A4 -to ZN [get_cells reconvergent]

foreach {scene delays} {one {0.5 0.1 0.8} two {2.5 2.1 2.8}} {
  foreach input {A1 A2 A3} delay $delays {
    set_assigned_delay -cell -scene $scene -from [get_pins reconvergent/$input] \
      -to [get_pins reconvergent/ZN] $delay
  }
}

set out [make_result_file otd_scenes.otd]
foreach scene {one two} {
  write_otd -scene $scene -no_timestamp $out
  puts $scene
  set stream [open $out r]
  set data [read $stream]
  close $stream
  if {![regexp -line {^slew_thresholds 30 70$} $data]} {
    error "Expected shared slew thresholds"
  }
  # A1 and A3 set the two arrival bounds. The shortest arc is A2.
  if {![regexp -line {^n y [^\n]*\n(w [^\n]*\n(a [^\n]*\n)+)} $data group]} {
    error "No output timing group for scene $scene"
  }
  puts -nonewline $group
}

if {![catch {write_otd -scene mixed $out} message]
    || ![string match {*different min and max Liberty*} $message]} {
  error "Expected mixed-corner rejection, got $message"
}
if {![catch {write_otd $out} message]
    || ![string match {*-scene keyword required*} $message]} {
  error "Expected a required scene, got $message"
}
write_otd -scene derated -no_timestamp $out
set stream [open $out r]
set data [read $stream]
close $stream
if {[regexp -line {^slew_thresholds } $data]} {
  error "Expected slew thresholds to be omitted for non-unit derate"
}

define_analysis_corner overlay_corner -liberty $typ
define_scene overlay -analysis_corner overlay_corner
set_cmd_analysis_corner overlay_corner
set_input_delay -clock clk 2 [get_ports corner_in]
unset_cmd_analysis_corner
write_otd -scene overlay -no_timestamp $out
set stream [open $out r]
set data [read $stream]
close $stream
if {![regexp -line {^n corner_in d [^\n]*\nw 0 r d 2 2 2 2 } $data]} {
  error "Expected the selected scene's corner input delay to constrain corner_in"
}

# Extrema that print the same delay still describe different evaluations.
set_input_delay -clock clk -min 1 [get_ports corner_in]
set_input_delay -clock clk -max 2 [get_ports corner_in]
set_assigned_delay -cell -scene one -min -from [get_pins corner_buf/A] \
  -to [get_pins corner_buf/Z] 0.10
set_assigned_delay -cell -scene one -max -from [get_pins corner_buf/A] \
  -to [get_pins corner_buf/Z] 0.11
write_otd -scene one -digits 1 -no_timestamp $out
set stream [open $out r]
set data [read $stream]
close $stream
if {![regexp -line {^a r A r 0\.1 tags=min_delay output_arrival=1\.1$} $data]
    || ![regexp -line {^a r A r 0\.1 tags=max_delay output_arrival=2\.1$} $data]} {
  error "Expected both arc evaluations with distinct output arrivals"
}

# Keep the minimum-delay arc when its evaluated arrival lies outside the window.
set_input_delay -clock clk -min 10 [get_ports b]
foreach input {A1 A2 A3} delay {0.5 0.1 0.8} {
  set_assigned_delay -cell -scene one -from [get_pins reconvergent/$input] \
    -to [get_pins reconvergent/ZN] $delay
}
set_assigned_delay -cell -scene one -max -from [get_pins reconvergent/A2] \
  -to [get_pins reconvergent/ZN] 0.2
write_otd -scene one -no_timestamp $out
set stream [open $out r]
set data [read $stream]
close $stream
if {![regexp -line {^a r A2 r 0\.1 tags=min_delay$} $data]} {
  error "Expected the minimum-delay arc without its out-of-bounds arrival"
}

set_operating_conditions -min typical -max fast
if {![catch {write_otd -scene one $out} message]
    || ![string match {*Different min and max operating conditions*} $message]} {
  error "Expected mixed operating conditions to be rejected, got $message"
}
set_operating_conditions typical
set_pvt -max -voltage 1.2 [get_cells reconvergent]
if {![catch {write_otd -scene one $out} message]
    || ![string match {*reconvergent*different min and max PVT*} $message]} {
  error "Expected mixed instance PVT to be rejected, got $message"
}
