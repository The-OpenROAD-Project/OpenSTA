# Test Sdc::isDisabledConstraint guarded branches (lib-pin, cell-arc, hier+inst).
source ../../test/helpers.tcl

read_liberty ../../test/asap7_small.lib.gz
read_verilog ../../test/sdc_hpin_delete.v
link_design sdc_hpin_delete

create_clock -name clk -period 10 [get_ports clk]
set_input_delay 1 -clock clk [get_ports {in1 in2}]
set_output_delay 1 -clock clk [get_ports {out1 out2}]

puts "--- baseline ---"
report_checks -to [get_ports out2] -format end

puts "--- lib-pin disable ---"
set_disable_timing [get_lib_pins asap7_small/BUFx2_ASAP7_75t_R/A]
report_checks -to [get_ports out2] -format end
unset_disable_timing [get_lib_pins asap7_small/BUFx2_ASAP7_75t_R/A]

puts "--- lib-cell from/to arc disable ---"
set_disable_timing [get_lib_cells asap7_small/AND2x2_ASAP7_75t_R] -from A -to Y
report_checks -from [get_ports in2] -to [get_ports out2] -format end
report_checks -from [get_ports in1] -to [get_ports out2] -format end
unset_disable_timing [get_lib_cells asap7_small/AND2x2_ASAP7_75t_R] -from A -to Y

puts "--- hier-pin wire disable combined with inst disable ---"
set_disable_timing [get_pins sub1/out]
set_disable_timing [get_cells buf1]
report_disabled_edges
report_checks -from [get_ports in2] -to [get_ports out2] -format end
report_checks -to [get_ports out1] -format end
unset_disable_timing [get_pins sub1/out]
unset_disable_timing [get_cells buf1]
