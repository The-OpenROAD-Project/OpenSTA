# Test graph changes with network modifications, multi-corner, and
# incremental graph updates.
# Targets: Graph.cc (deleteVertexBefore, addEdge, removeEdge,
#   makeWireEdge, removeWireEdge, pinVertex, pinDrvrVertex,
#   pinLoadVertex, setConstant, clearConstants, hasDownstreamClkPin,
#   widthCheckAnnotation, periodCheckAnnotation, regClkVertices, isRegClk)
# GraphCmp.cc (sortEdges, VertexNameLess with added/removed vertices)

source ../../test/helpers.tcl

#---------------------------------------------------------------
# Multi-corner setup
#---------------------------------------------------------------

read_liberty ../../test/nangate45/Nangate45_fast.lib
read_liberty ../../test/nangate45/Nangate45_slow.lib
define_scene fast -liberty ../../test/nangate45/Nangate45_fast.lib
define_scene slow -liberty ../../test/nangate45/Nangate45_slow.lib
# define_corners left the first corner as the command scene.
set_scene fast

read_verilog graph_test3.v
link_design graph_test3

create_clock -name clk1 -period 10 [get_ports clk1]
create_clock -name clk2 -period 15 [get_ports clk2]
set_input_delay -clock clk1 1.0 [get_ports {d1 d2 d3 d4}]
set_output_delay -clock clk1 1.0 [get_ports {q1 q3}]
set_output_delay -clock clk2 1.0 [get_ports q2]
set_input_transition 0.1 [get_ports {d1 d2 d3 d4 rst clk1 clk2}]

#---------------------------------------------------------------
# Multi-corner baseline timing
#---------------------------------------------------------------
puts "--- multi-corner baseline ---"
report_checks -scenes fast

report_checks -scenes slow

report_checks -scenes fast -path_delay min

report_checks -scenes slow -path_delay min

report_checks -scenes fast -path_delay max

report_checks -scenes slow -path_delay max

#---------------------------------------------------------------
# Multi-corner per-path (exercises delay comparison across corners)
#---------------------------------------------------------------
puts "--- multi-corner per-path ---"
report_checks -scenes fast -from [get_ports d1] -to [get_ports q1]

report_checks -scenes slow -from [get_ports d1] -to [get_ports q1]

report_checks -scenes fast -from [get_ports d3] -to [get_ports q1]

report_checks -scenes slow -from [get_ports d3] -to [get_ports q1]

# Cross-clock domain paths
report_checks -scenes fast -from [get_ports d1] -to [get_ports q2]

report_checks -scenes slow -from [get_ports d1] -to [get_ports q2]

#---------------------------------------------------------------
# Multi-corner report_dcalc
# Exercises: delay value comparison across corners
#---------------------------------------------------------------
puts "--- multi-corner report_dcalc ---"
report_dcalc -scene fast -from [get_pins buf1/A] -to [get_pins buf1/Z]
puts "fast buf1 dcalc: done"

report_dcalc -scene slow -from [get_pins buf1/A] -to [get_pins buf1/Z]
puts "slow buf1 dcalc: done"

report_dcalc -scene fast -from [get_pins nand1/A1] -to [get_pins nand1/ZN]
puts "fast nand1 dcalc: done"

report_dcalc -scene slow -from [get_pins nand1/A1] -to [get_pins nand1/ZN]
puts "slow nand1 dcalc: done"

report_dcalc -scene fast -from [get_pins nor1/A1] -to [get_pins nor1/ZN]
puts "fast nor1 dcalc: done"

report_dcalc -scene slow -from [get_pins nor1/A1] -to [get_pins nor1/ZN]
puts "slow nor1 dcalc: done"

report_dcalc -scene fast -from [get_pins reg1/CK] -to [get_pins reg1/Q] -max
puts "fast reg1 CK->Q: done"

report_dcalc -scene slow -from [get_pins reg1/CK] -to [get_pins reg1/Q] -max
puts "slow reg1 CK->Q: done"

report_dcalc -scene fast -from [get_pins reg1/CK] -to [get_pins reg1/D] -max
puts "fast reg1 setup: done"

report_dcalc -scene slow -from [get_pins reg1/CK] -to [get_pins reg1/D] -min
puts "slow reg1 hold: done"

# Cross-clock domain DFF
report_dcalc -scene fast -from [get_pins reg3/CK] -to [get_pins reg3/Q] -max
puts "fast reg3 CK->Q: done"

report_dcalc -scene slow -from [get_pins reg3/CK] -to [get_pins reg3/Q] -max
puts "slow reg3 CK->Q: done"

#---------------------------------------------------------------
# Network modification: add instance, recheck graph
# Exercises: graph incremental update after network changes
#---------------------------------------------------------------
puts "--- network modification and graph update ---"
set new_buf [make_instance added_buf NangateOpenCellLibrary/BUF_X1]

set new_net [make_net added_net]

connect_pin added_net added_buf/A

# Report checks after adding (graph updated incrementally)
report_checks -scenes fast

report_checks -scenes slow

# Disconnect and delete
disconnect_pin added_net added_buf/A
delete_instance added_buf
delete_net added_net

# Report after deletion
report_checks -scenes fast

report_checks -scenes slow

#---------------------------------------------------------------
# Replace cell and check timing
# Exercises: graph update after cell replacement
#---------------------------------------------------------------
puts "--- replace_cell ---"
replace_cell buf1 NangateOpenCellLibrary/BUF_X4
report_checks -scenes fast

report_checks -scenes slow

# Replace back
replace_cell buf1 NangateOpenCellLibrary/BUF_X1
report_checks

#---------------------------------------------------------------
# Load changes with multi-corner
# Exercises: incremental delay recomputation
#---------------------------------------------------------------
puts "--- load changes multi-corner ---"
set_load 0.01 [get_ports q1]
report_checks -scenes fast
report_checks -scenes slow

set_load 0.05 [get_ports q2]
report_checks -scenes fast
report_checks -scenes slow

set_load 0.1 [get_ports q3]
report_checks -scenes fast
report_checks -scenes slow

# Reset loads
set_load 0 [get_ports q1]
set_load 0 [get_ports q2]
set_load 0 [get_ports q3]

#---------------------------------------------------------------
# Disable/enable timing with multi-corner
# Exercises: edge disable/re-enable with multiple analysis points
#---------------------------------------------------------------
puts "--- disable timing multi-corner ---"
set_disable_timing [get_cells and1]
report_checks -scenes fast
report_checks -scenes slow

set_disable_timing [get_cells or1]
report_checks -scenes fast
report_checks -scenes slow

unset_disable_timing [get_cells and1]
unset_disable_timing [get_cells or1]
report_checks -scenes fast
report_checks -scenes slow

#---------------------------------------------------------------
# Case analysis with multi-corner
#---------------------------------------------------------------
puts "--- case analysis multi-corner ---"
set_case_analysis 1 [get_ports d1]
report_checks -scenes fast
report_checks -scenes slow

unset_case_analysis [get_ports d1]
report_checks -scenes fast
report_checks -scenes slow

set_case_analysis 0 [get_ports d4]
report_checks -scenes fast
report_checks -scenes slow

unset_case_analysis [get_ports d4]
report_checks

#---------------------------------------------------------------
# Report slews per corner
#---------------------------------------------------------------
puts "--- report_slews multi-corner ---"
report_slews [get_ports d1]
report_slews [get_ports q1]
report_slews [get_ports q2]
report_slews [get_pins nand1/ZN]
report_slews [get_pins nor1/ZN]
report_slews [get_pins reg3/Q]

#---------------------------------------------------------------
# Report edges (exercises EdgeLess comparator)
#---------------------------------------------------------------
puts "--- report_edges multi-corner ---"
report_edges -from [get_pins nand1/A1] -to [get_pins nand1/ZN]
report_edges -from [get_pins nand1/A2] -to [get_pins nand1/ZN]
report_edges -from [get_pins nor1/A1] -to [get_pins nor1/ZN]
report_edges -from [get_pins nor1/A2] -to [get_pins nor1/ZN]
report_edges -from [get_pins and2/A1] -to [get_pins and2/ZN]
report_edges -from [get_pins and2/A2] -to [get_pins and2/ZN]
report_edges -from [get_pins or2/A1] -to [get_pins or2/ZN]
report_edges -from [get_pins or2/A2] -to [get_pins or2/ZN]

#---------------------------------------------------------------
# report_checks with fields per corner
#---------------------------------------------------------------
puts "--- fields per corner ---"
report_checks -scenes fast -fields {slew cap input_pins net fanout}

report_checks -scenes slow -fields {slew cap input_pins net fanout}

report_checks -scenes fast -format full_clock

report_checks -scenes slow -format full_clock

report_checks -scenes fast -unconstrained

report_checks -scenes slow -unconstrained

report_checks -scenes fast -group_path_count 3

report_checks -scenes slow -endpoint_path_count 5
