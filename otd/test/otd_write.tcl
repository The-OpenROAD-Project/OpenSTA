# Check OTD serialization, clock roles, and file options.
source ../../test/helpers.tcl

read_liberty otd_fixture.lib
read_verilog otd_write.v
link_design otd_write
create_clock -name primary -period 2 -waveform {0.2 1.2} [get_ports clk]
create_clock -name virtual -period 4
create_generated_clock -name generated -source [get_ports clk] \
  -divide_by 2 [get_pins clk_buf/Z]
set_input_delay -clock virtual 0.5 [get_ports a]
set_input_delay -clock primary -add_delay 0.4 [get_ports a]
set_input_transition 0.1 [get_ports a]
set sta_input_port_default_clock 1

set plain [make_result_file otd_write.otd]
set compressed [make_result_file otd_write.otd.gz]
write_otd -no_timestamp $plain
set stream [open $plain r]
set data [read $stream]
close $stream
if {![regexp -line {^writer_options digits=4 objects=both } $data]} {
  error "Expected the default precision in the OTD writer options"
}
if {[catch {write_otd -no_timestamp $compressed} message]} {
  if {![string match {*requires zlib*} $message]} {
    error $message
  }
} else {
  set stream [open $compressed rb]
  binary scan [read $stream 2] H4 magic
  close $stream
  if {$magic ne "1f8b"} {
    error "Expected a gzip stream"
  }
  set stream [open $compressed rb]
  zlib push gunzip $stream
  set unpacked [read $stream]
  close $stream
  if {$data ne $unpacked} {
    error "Plain and compressed OTD differ"
  }
  write_otd -gzip -no_timestamp $compressed
}
if {![regexp -line {^p highz d clocks=[0-9,]+\np } $data]} {
  error "The tri-state output port must have domains and no windows"
}
set mux_windows {^n muxclk c[^\n]*\n((w|a) [^\n]*\n)*w 1 r c [^\n]*\n(a [^\n]*\n)*w 1 r d }
if {![regexp -line $mux_windows $data]} {
  error "Expected separate clock and data windows launched by the same edge"
}
if {![regexp -line {^n y_branch d driver_instance=u_child/inv } $data]
    || [regexp -line {^n u_child/(branch_alias|y) } $data]} {
  error "Expected one timing group using the shallowest hierarchical net name"
}
regsub -line {^program OpenSTA .+$} $data {program OpenSTA <version>} data
puts -nonewline $data

proc expect_otd_error {args_and_filename pattern} {
  if {![catch {eval [linsert $args_and_filename 0 write_otd]} message]
      || ![string match $pattern $message]} {
    error "Expected $pattern, got $message"
  }
}

expect_otd_error [list -gzip $plain] {*-gzip*\.gz*}
expect_otd_error [list -digits 0 $plain] {*positive*}
expect_otd_error [list [file join $plain absent otd]] {*cannot write file*}
suppress_msg 1578
set sta_pocv_mode normal
expect_otd_error [list $plain] {*scalar*}
set sta_pocv_mode scalar

set sta_input_port_default_clock 0
write_otd -digits 2 -no_timestamp $plain
set stream [open $plain r]
set data [read $stream]
close $stream
if {![regexp -line {^writer_options digits=2 objects=both } $data]} {
  error "Expected the explicit precision in the OTD writer options"
}
if {![regexp -line {^n free_in u driver_instance=- driver_pin=free_in\nw - - u } $data]} {
  error "Expected a clockless unconstrained window without a default clock"
}
if {[regexp -line {^w .*\.[0-9]{3}} $data]} {
  error "Expected at most two fractional digits"
}

set_disable_timing -from A -to Z [get_cells y_buf]
write_otd -no_timestamp $plain
set stream [open $plain r]
set before_report [read $stream]
close $stream
report_checks -unconstrained > [make_result_file otd_unconstrained.rpt]
write_otd -no_timestamp $plain
set stream [open $plain r]
set data [read $stream]
close $stream
if {$data ne $before_report} {
  error "Unconstrained timing reports must not change a later export"
}

suppress_msg 1060
create_generated_clock -name unbound -source [get_ports free_in] \
  -divide_by 2 [get_pins y_buf/Z]
expect_otd_error [list $plain] {*unbound*waveform*}
set stream [open $plain r]
set saved [read $stream]
close $stream
if {$saved ne $data} {
  error "An invalid waveform must not overwrite an existing export"
}
delete_clock unbound
create_clock -name infinite -period Inf
expect_otd_error [list $plain] {*infinite*waveform*}

set invalid_verilog [make_result_file otd_invalid_name.v]
set stream [open $invalid_verilog w]
puts $stream {
module otd_invalid_name(input a, output y);
  OTD_BUF \- (.A(a), .Z(y));
endmodule
}
close $stream
read_verilog $invalid_verilog
link_design otd_invalid_name
expect_otd_error [list $plain] {*cannot represent instance name '-'*}
