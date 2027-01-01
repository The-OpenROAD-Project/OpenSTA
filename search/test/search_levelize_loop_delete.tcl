# Levelize removes and re-enables loop cuts when loop edges are deleted.
source ../../test/helpers.tcl

read_liberty ../../test/asap7_small.lib.gz
read_verilog ../../test/levelize_loop_cut_move.v
link_design top
set_input_delay 0 [get_ports {in0 in1}]

puts "--- initial loops ---"
report_checks -unconstrained -format end
sta::report_loops
report_disabled_edges

puts "--- move g6/B to in1 ---"
disconnect_pin in0 g6/B
connect_pin in1 g6/B
report_checks -unconstrained -format end

puts "--- delete g4 loop edge ---"
disconnect_pin n4 g4/A
report_checks -unconstrained -format end
sta::report_loops
report_disabled_edges

puts "--- break g2/g6 loop ---"
disconnect_pin n2 g6/A
report_checks -unconstrained -format end
sta::report_loops
report_disabled_edges
