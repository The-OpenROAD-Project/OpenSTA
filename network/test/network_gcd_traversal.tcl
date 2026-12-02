# Test network traversal, cell matching, and property queries on a larger
# design (GCD Sky130HD) to exercise deeper Network.cc code paths.
# Targets:
#   Network.cc: findCellsMatching (with regex/glob patterns),
#     visitConnectedPins, visitConnectedPinsDownNetwork,
#     isDriver, isLoad, isRegClkPin, isLatchData, isCheckClk,
#     highestConnectedNet, netDrvrPinMap, clearNetDrvrPinMap,
#     drivers, connectedNets, isConnected,
#     leafInstanceCount, leafPinCount, leafInstances,
#     instanceCount, pinCount, netCount,
#     findCell, findPort, findPin
#   ConcreteNetwork.cc: findNet, findPort, findPin, findInstance,
#     setAttribute, getAttribute, groupBusPorts, portBitCount,
#     makePins, isPower, isGround, clearConstantNets
source ../../test/helpers.tcl

############################################################
# Read Sky130 library and GCD design
############################################################
read_liberty ../../test/sky130hd/sky130hd_tt.lib

read_verilog ../../examples/gcd_sky130hd.v.gz
link_design gcd

source ../../examples/gcd_sky130hd.sdc

# Build timing graph
report_checks -endpoint_path_count 1

############################################################
# Instance and net counts (exercises leafInstanceCount, etc.)
############################################################
puts "--- design counts ---"
set all_cells [get_cells *]
puts "cells: [llength $all_cells]"

set all_nets [get_nets *]
puts "nets: [llength $all_nets]"

set all_ports [get_ports *]
puts "ports: [llength $all_ports]"

############################################################
# Cell matching with regex and glob patterns
# Exercises: findCellsMatching, PatternMatch
############################################################
puts "--- cell matching ---"
set matches [sta::find_cells_matching "*" 0 0]
puts "glob * = [llength $matches]"

set matches [sta::find_cells_matching "sky130_fd_sc_hd__inv_*" 0 0]
puts "glob inv_* = [llength $matches]"

set matches [sta::find_cells_matching "sky130_fd_sc_hd__buf_*" 0 0]
puts "glob buf_* = [llength $matches]"

set matches [sta::find_cells_matching "sky130_fd_sc_hd__dfxtp_*" 0 0]
puts "glob dfxtp_* = [llength $matches]"

set matches [sta::find_cells_matching "sky130_fd_sc_hd__nand*" 0 0]
puts "glob nand* = [llength $matches]"

# Regex pattern matching
set matches [sta::find_cells_matching {^sky130_fd_sc_hd__inv_[0-9]+$} 1 0]
puts "regex inv = [llength $matches]"

set matches [sta::find_cells_matching {^sky130_fd_sc_hd__.*_1$} 1 0]
puts "regex *_1 = [llength $matches]"

# Case-insensitive matching
set matches [sta::find_cells_matching "SKY130_FD_SC_HD__INV_*" 0 1]
puts "nocase INV_* = [llength $matches]"

############################################################
# Net connectivity queries (exercises connectedPinIterator,
# visitConnectedPins, drivers)
############################################################
puts "--- net connectivity ---"
set net_count 0
foreach net_obj [get_nets *] {
  set nname [get_name $net_obj]
  set pins [get_pins -of_objects $net_obj]
  set npin [llength $pins]
  if {$npin > 3} {
    puts "net $nname pins=$npin"
    incr net_count
    if {$net_count >= 20} break
  }
}

# Report nets to exercise pin iteration
set sample_count 0
foreach net_obj [get_nets *] {
  report_net -digits 4 [get_name $net_obj]
  incr sample_count
  if {$sample_count >= 15} break
}

############################################################
# Instance property queries
############################################################
puts "--- instance properties ---"
set inst_count 0
foreach inst_obj [get_cells *] {
  set iname [get_name $inst_obj]
  set ref [get_property $inst_obj ref_name]
  set fn [get_full_name $inst_obj]
  puts "$iname ref=$ref full_name=$fn"
  incr inst_count
  if {$inst_count >= 20} break
}

############################################################
# Pin direction and property queries
############################################################
puts "--- pin properties ---"
set pin_count 0
foreach inst_obj [get_cells *] {
  # Query pins by object to avoid name-pattern misses on escaped names.
  set pins [get_pins -of_objects $inst_obj]
  foreach p $pins {
    set dir [get_property $p direction]
    set pname [get_full_name $p]
    puts "  $pname dir=$dir"
    incr pin_count
  }
  if {$pin_count >= 40} break
}

############################################################
# Port direction queries
############################################################
puts "--- port properties ---"
foreach port_obj [get_ports *] {
  set pname [get_name $port_obj]
  set dir [get_property $port_obj direction]
  puts "port $pname dir=$dir"
}

############################################################
# Library queries (exercises find_library, library_iterator)
############################################################
puts "--- library queries ---"
set lib [sta::find_library sky130_fd_sc_hd__tt_025C_1v80]
puts "find_library: [$lib name]"

set lib_iter [sta::library_iterator]
while {[$lib_iter has_next]} {
  set lib [$lib_iter next]
  puts "library: [$lib name]"
}
$lib_iter finish

############################################################
# Connected pin traversal via timing paths
############################################################
puts "--- timing path traversal ---"
report_checks -from [get_ports clk] -endpoint_path_count 3

report_checks -from [get_ports reset] -endpoint_path_count 3

report_checks -from [get_ports req_val] -endpoint_path_count 3

report_checks -to [get_ports resp_val] -endpoint_path_count 3

report_checks -to [get_ports resp_rdy] -endpoint_path_count 3

# Path from specific inputs to outputs
foreach in_port {req_val reset req_rdy} {
  foreach out_port {resp_val resp_rdy} {
    report_checks -from [get_ports $in_port] -to [get_ports $out_port]
  }
}

############################################################
# Namespace commands
############################################################
puts "--- namespace ---"
sta::set_cmd_namespace_cmd "sdc"

sta::set_cmd_namespace_cmd "sta"
