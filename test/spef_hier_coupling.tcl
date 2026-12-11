# read_spef grounds coupling caps on hierarchical pins and subnodes (OpenSTA#477).
read_liberty nangate45/Nangate45_typ.lib
read_verilog spef_hier_coupling.v
link_design top

set scene [sta::cmd_scene]

proc check_wire_cap { net_name expected_ff } {
  global scene
  set net [get_nets $net_name]
  set wire_cap [$net wire_capacitance $scene "max"]
  set expected [expr {$expected_ff * 1e-15}]
  if { abs($wire_cap - $expected) > 1e-18 } {
    error [format "net %s wire_cap=%.6e expected=%.6e" \
             $net_name $wire_cap $expected]
  }
}

puts "--- default read_spef ---"
read_spef spef_hier_coupling.spef
report_net -digits 4 n1
report_net -digits 4 out
check_wire_cap n1 3.5
check_wire_cap out 1.5

puts "--- keep_capacitive_coupling ---"
read_spef -replace -keep_capacitive_coupling spef_hier_coupling.spef
report_net -digits 4 n1
report_net -digits 4 out
check_wire_cap n1 3.5
check_wire_cap out 1.5

puts "--- reduce ---"
read_spef -replace -reduce spef_hier_coupling.spef
report_net -digits 4 n1
report_net -digits 4 out
check_wire_cap n1 3.5
check_wire_cap out 1.5
