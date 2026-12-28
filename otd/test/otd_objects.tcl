# Check mixed, net-only, and pin-only OTD exports.
source ../../test/helpers.tcl

read_liberty otd_fixture.lib
read_verilog otd_write.v
link_design otd_write
create_clock -name ref -period 2
set_input_delay -clock ref 0.5 [get_ports a]

proc read_export { filename } {
  set stream [open $filename r]
  set data [read $stream]
  close $stream
  return $data
}

set out [make_result_file otd_objects.otd]
write_otd -no_timestamp $out
set both [read_export $out]
write_otd -no_timestamp -objects both $out
if {$both ne [read_export $out]} {
  error "Default export must match explicit -objects both"
}
if {![regexp -line {^writer_options digits=4 objects=both } $both]} {
  error "Expected the effective both layout in writer_options"
}

write_otd -no_timestamp -objects nets $out
set nets [read_export $out]
if {![regexp -line {^writer_options digits=4 objects=nets } $nets]
    || [regexp -line {^[ip] } $nets]
    || ![regexp -line {^end [1-9][0-9]* 0 [1-9][0-9]*$} $nets]} {
  error "Expected a net-only file with matching metadata and counts"
}
set net_driver {^n y d driver_instance=y_buf driver_pin=Z\n((?:[wa] [^\n]*\n)+)}
if {![regexp -line $net_driver $nets group net_timing]
    || ![regexp -line {^a r A r } $net_timing]} {
  error "Expected the driver identity, windows, and cell arcs on net y"
}

write_otd -no_timestamp -objects pins $out
set pins [read_export $out]
if {![regexp -line {^writer_options digits=4 objects=pins } $pins]
    || [regexp -line {^n } $pins]
    || ![regexp -line {^end 0 [1-9][0-9]* [1-9][0-9]*$} $pins]} {
  error "Expected a pin-only file with matching metadata and counts"
}
set pin_driver {^i y_buf\n(?:[pw] [^\n]*\n)*p Z d\n((?:[wa] [^\n]*\n)+)}
if {![regexp -line $pin_driver $pins group pin_timing] || $pin_timing ne $net_timing} {
  error "Expected y_buf/Z to carry its driver windows and cell arcs"
}
if {![regexp -line {^i -\np a d\nw 0 r d } $pins]
    || ![regexp -line {^i y_buf\np A d\nw 0 r d } $pins]} {
  error "Expected a driver window on input port a and sink windows on y_buf/A"
}
if {![regexp -line {^i tbuf\n(?:[pw] [^\n]*\n)*p Z d clocks=0\ni } $pins]} {
  error "Expected the tri-state driver pin to carry domains without windows"
}
if {![regexp -line {^i y_buf\np A d\nw 0 r d } $both]
    || ![regexp -line {^i y_buf\n(?:[pw] [^\n]*\n)*p Z d clocks=0\nend } $both]} {
  error "Expected sink windows and a windowless driver pin in the mixed file"
}

if {![catch {write_otd -objects other $out} message]
    || ![string match {*-objects*nets*pins*both*} $message]
    || $pins ne [read_export $out]} {
  error "Invalid -objects must be rejected without replacing the export"
}
puts "OTD object layouts verified"
