# Delete the instance owning a loop cut keeps levelization consistent.
source ../../test/helpers.tcl

read_liberty ../../test/asap7_small.lib.gz
read_verilog levelize_loop_delete_buf.v
link_design top
set_input_delay 0 [get_ports in0]

puts "--- initial loop ---"
report_checks -unconstrained -format end
sta::report_loops
report_disabled_edges

puts "--- delete cut instance g1 ---"
delete_instance g1
report_checks -unconstrained -format end
sta::report_loops
report_disabled_edges
