# Output port slew limit defaults to the driver library default_max_transition.
source ../../test/helpers.tcl

read_liberty ../../test/nangate45/Nangate45_typ.lib
read_verilog search_port_slew_default.v
link_design search_port_slew_default

create_clock -name clk -period 10 [get_ports clk]
set_input_delay -clock clk 1.0 [get_ports in1]
set_input_delay -clock clk 1.0 [get_ports in2]
set_input_transition 0.5 [get_ports in2]
# Large port loads so the port slews exceed default_max_transition.
set_load 300 [get_ports out1]
set_load 300 [get_ports out2]

puts "--- default_max_transition on out1, feedthrough out2 unlimited ---"
report_check_types -max_slew -violators

puts "--- set_max_transition on port replaces the default ---"
set_max_transition 0.5 [get_ports out1]
report_check_types -max_slew -violators

puts "--- tighter design limit wins ---"
set_max_transition 0.1 [current_design]
report_check_types -max_slew -violators

puts "--- min slew unaffected ---"
report_check_types -min_slew -violators
