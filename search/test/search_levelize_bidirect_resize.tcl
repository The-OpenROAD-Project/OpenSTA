# Test Levelize with top-level bidirect loop port and post-delete relevelize.
source ../../test/helpers.tcl

read_liberty ../../test/nangate45/Nangate45_typ.lib
read_verilog search_levelize_bidirect_resize.v
link_design top

create_clock -name clk -period 10 [get_ports clk]
set_input_delay 1.0 -clock clk [get_ports {in1 in3 in4 io io2}]
set_output_delay 1.0 -clock clk [get_ports {out1 out3 out4 out5 io io2}]

puts "--- bidirect inst paths enabled with top-level inout loop ---"
sta::set_bidirect_inst_paths_enabled 1
report_checks -from [get_ports in4] -to [get_ports out4] -format end

puts "--- delete instance and force full relevelize ---"
delete_instance b1
sta::set_preset_clr_arcs_enabled 1
report_checks -from [get_ports in4] -to [get_ports out4] -format end
report_checks -to [get_ports out5] -format end
