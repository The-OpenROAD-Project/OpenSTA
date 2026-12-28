# Check latch propagation and one-sided arrival bounds in OTD.
source ../../test/helpers.tcl

read_liberty otd_fixture.lib
read_verilog otd_latch.v
link_design otd_latch
create_clock -name clk -period 10 [get_ports clk]
create_clock -name vclk -period 10
set_input_delay -clock vclk -max -rise 1 [get_ports data_in]
set_output_delay -clock clk 2 [get_ports y]

# Export before any other timing command. The D->Q path crosses both latches.
set out [make_result_file otd_latch.otd]
write_otd -no_timestamp $out
set stream [open $out r]
set data [read $stream]
close $stream
foreach net {data_in q y} {
  set pattern [format {^n %s [^\n]*\n([wa] [^\n]*\n)+} $net]
  if {![regexp -line $pattern $data group]} {
    error "No latch timing group for $net"
  }
  puts -nonewline $group
}

set_input_delay -clock vclk -min -rise -add_delay 2 [get_ports data_in]
write_otd -no_timestamp $out
set stream [open $out r]
set data [read $stream]
close $stream
if {![regexp -line {^n data_in d [^\n]*\nw 1 r d 1 2 - - } $data]} {
  error "Expected numerical arrival bounds in ascending order"
}
