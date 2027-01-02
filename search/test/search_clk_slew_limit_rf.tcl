# Test rise vs fall data-path clock slew limits in report_check_types -max_slew
source ../../test/helpers.tcl

read_liberty ../../test/nangate45/Nangate45_typ.lib
read_verilog search_limit_violations.v
link_design search_limit_violations

create_clock -name clk -period 10 [get_ports clk]
set_input_delay -clock clk 1.0 [get_ports {in1 in2 in3 in4}]
set_output_delay -clock clk 2.0 [get_ports {out1 out2 out3}]
report_checks > /dev/null

puts "--- rise tighter than fall ---"
set_max_transition -data_path -rise 0.005 [get_clocks clk]
set_max_transition -data_path -fall 0.050 [get_clocks clk]
report_check_types -max_slew -verbose -digits 4

puts "--- fall tighter than rise ---"
set_max_transition -data_path -rise 0.050 [get_clocks clk]
set_max_transition -data_path -fall 0.005 [get_clocks clk]
report_check_types -max_slew -verbose -digits 4
