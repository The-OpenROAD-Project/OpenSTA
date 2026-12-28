# Check optional OTD load, resistance, and slack measurements.
source ../../test/helpers.tcl
read_liberty otd_fixture.lib
read_verilog otd_measurements.v
link_design otd_measurements
create_clock -name ref -period 2
set input [get_ports {data[0]}]
set_input_delay -clock ref 0.5 $input
set_output_delay -clock ref 0.2 [get_ports y]
set_load 2 [get_ports y]
set_load 3 [get_nets mid]
set_load -min 4 [get_nets multi]
set_load -max 5 [get_nets multi]
set_load 6 [get_nets sink/a]
set_drive -rise 1 $input
set_drive -fall 2 $input
set_drive -min -rise 1 [get_ports {data[1]}]
set_load -min 1 [get_ports {data[1]}]
set_load -max 2 [get_nets {data[1]}]

set filename [make_result_file otd_measurements.otd]
write_otd -measurements -no_timestamp $filename
set stream [open $filename r]
set data [read $stream]
close $stream
if {![regexp -line {^writer_options .* measurements=on$} $data]
    || ![regexp -line {^default_input_slew 0$} $data]
    || ![regexp -line {^bus_delimiter \[\]$} $data]} {
  error "Expected measurement policy and conventions in the header"
}
if {![regexp -line {^p data\[0\] d clocks=0 drive_rise=1 drive_fall=2$} $data]} {
  error "Expected the input's explicitly configured drive resistance"
}
if {![regexp -line {^p data\[1\] u$} $data]
    || ![regexp -line {^n data\[1\] u driver_instance=- driver_pin=data\[1\]$} $data]
    || [regexp { freq=} $data]} {
  error "Expected no toggle rates or fabricated bounds for one-sided annotations"
}
if {![regexp -line {^n mid d [^\n]* load=3$} $data]
    || ![regexp -line {^n multi d [^\n]* load=4:5$} $data]
    || ![regexp -line {^n undriven u load=6$} $data]
    || ![regexp -line {^p y d load=2$} $data]} {
  error "Expected the annotated net and output-port external loads"
}
if {![regexp -line {^n data\[0\] d [^\n]*\nw [^\n]* rise_res=1 [^\n]*fall_res=2 } $data]
    || ![regexp -line {^w [^\n]* rise_slack=-?[0-9][^ ]* fall_slack=-?[0-9]} $data]} {
  error "Expected source resistance and computed slack on timing windows"
}
if {[regexp -line {^n mid [^\n]*\nw [^\n]* rise_res=} $data]} {
  error "Expected source resistance only when explicitly provided"
}
puts "OTD measurements verified"
