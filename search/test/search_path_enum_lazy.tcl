# Test PathEnum lazy vs eager diversion equivalence across CRPR + OCV derates,
# latch D->Q heads, output-delay and gated-clock endpoints, and debug level 3.
source ../../test/helpers.tcl

read_liberty ../../test/nangate45/Nangate45_typ.lib
read_verilog search_path_enum_lazy.v
link_design search_path_enum_lazy

create_clock -name clk -period 10 [get_ports clk]
set_propagated_clock [get_clocks clk]
sta::set_crpr_enabled 1
set_timing_derate -early 0.5
set_timing_derate -late 1.5

set_input_delay -clock clk 1.0 [get_ports in1]
set_input_delay -clock clk 1.0 [get_ports in2]
set_output_delay -clock clk 1.0 [get_ports out1]
set_output_delay -clock clk 1.0 [get_ports out2]

puts "--- reconvergent CRPR min epc 4 ---"
report_checks -to [get_pins ff3/D] -path_delay min -endpoint_path_count 4 -digits 6

puts "--- reconvergent CRPR max epc 4 ---"
report_checks -to [get_pins ff3/D] -path_delay max -endpoint_path_count 4 -digits 6

puts "--- latch D->Q head max epc 4 ---"
report_checks -to [get_pins ff_lat/D] -path_delay max -endpoint_path_count 4 -digits 6

puts "--- latch D->Q head min epc 4 ---"
report_checks -to [get_pins ff_lat/D] -path_delay min -endpoint_path_count 4 -digits 6

puts "--- latch check endpoint max epc 2 ---"
report_checks -to [get_pins lat1/D] -path_delay max -endpoint_path_count 2 -digits 6

puts "--- output-delay endpoint max epc 4 ---"
report_checks -to [get_ports out1] -path_delay max -endpoint_path_count 4 -digits 6

puts "--- output-delay endpoint min epc 4 ---"
report_checks -to [get_ports out1] -path_delay min -endpoint_path_count 4 -digits 6

puts "--- gated-clock endpoint max epc 2 ---"
report_checks -to [get_pins clk_gate/A2] -path_delay max -endpoint_path_count 2 -digits 6

puts "--- gated-clock endpoint min epc 2 ---"
report_checks -to [get_pins clk_gate/A2] -path_delay min -endpoint_path_count 2 -digits 6

puts "--- debug path_enum level 3 on lazy endpoint ---"
sta::set_debug "path_enum" 3
report_checks -to [get_ports out1] -path_delay max -endpoint_path_count 2 -digits 6
sta::set_debug "path_enum" 0
