# Deleting a path in a multi-path loop rebuilds the loop cut.
source ../../test/helpers.tcl

read_liberty ../../test/asap7_small.lib.gz
read_verilog levelize_loop_delete_parallel.v
link_design top
set_input_delay 0 [get_ports in0]
set ::sta_dynamic_loop_breaking 1

puts "--- initial loop ---"
report_checks -unconstrained -format end
sta::report_loops
report_disabled_edges

puts "--- delete b1 ---"
delete_instance b1
report_checks -unconstrained -format end
sta::report_loops
report_disabled_edges

puts "--- delete b2 ---"
delete_instance b2
report_checks -unconstrained -format end
sta::report_loops
report_disabled_edges

puts "--- dynamic loop breaking off ---"
set ::sta_dynamic_loop_breaking 0
report_checks -unconstrained -format end
