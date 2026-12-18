# Test Levelize with top-level bidirect port and post-delete full relevelize.
source ../../test/helpers.tcl

read_liberty ../../test/nangate45/Nangate45_typ.lib
read_verilog ../../test/write_timing_model8.v
link_design top

create_clock -name clk -period 10 [get_ports clk]
set_input_delay 1.0 -clock clk [get_ports {in1 in2 in3 in4 io}]
set_output_delay 1.0 -clock clk [get_ports {out1 out2 out3 out4 out5 io}]

puts "--- bidirect inst paths enabled with top-level inout ---"
sta::set_bidirect_inst_paths_enabled 1
report_checks -from [get_ports in4] -to [get_ports out4] -format end

puts "--- delete instance and force full relevelize ---"
delete_instance b1
sta::set_preset_clr_arcs_enabled 1
report_checks -from [get_ports in4] -to [get_ports out4] -format end
report_checks -to [get_ports out5] -format end
