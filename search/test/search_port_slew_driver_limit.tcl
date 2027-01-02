# Output port slew limit takes the driver pin max_transition before the
# library default_max_transition.
source ../../test/helpers.tcl

read_liberty ../../test/sky130hd/sky130hd_tt.lib
read_verilog search_port_slew_driver_limit.v
link_design search_port_slew_driver_limit

create_clock -name clk -period 10 [get_ports clk]
set_input_delay -clock clk 1.0 [get_ports in1]
# Large port loads so the port slews exceed every limit.
set_load 10 [get_ports out1]
set_load 10 [get_ports out2]

puts "--- out1 follows buf_8 pin limit, out2 follows buf_1 pin limit ---"
report_check_types -max_slew -violators

puts "--- set_max_transition on port replaces the driver limit ---"
set_max_transition 2.0 [get_ports out1]
report_check_types -max_slew -violators
