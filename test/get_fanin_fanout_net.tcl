# get_fanin/get_fanout expand all pins of multi-pin nets and validate -from/-to
read_liberty nangate45/Nangate45_typ.lib
read_verilog get_fanin_fanout_net.v
link_design top

proc sorted_names { objs } {
  set r {}
  foreach o $objs {
    lappend r [get_full_name $o]
  }
  return [lsort $r]
}

proc check_eq { label got expected } {
  if { $got eq "" } {
    puts "$label: (empty)"
  } else {
    puts "$label: $got"
  }
  if { $got ne $expected } {
    error "$label mismatch: got {$got}, expected {$expected}"
  }
}

# 1. get_fanout from multi-pin net n4 (loads: reg1/D, or1/A2)
set fo_net_ep [sorted_names [get_fanout -from [get_nets n4] -flat -endpoints_only]]
set fo_pin_ep [sorted_names [get_fanout -from [get_pins {reg1/D or1/A2}] -flat -endpoints_only]]
check_eq "fanout n4 endpoints" $fo_net_ep $fo_pin_ep
if { [llength $fo_net_ep] != 2 } {
  error "expected 2 fanout endpoints from n4, got {$fo_net_ep}"
}

set fo_net_pins [sorted_names [get_fanout -from [get_nets n4] -flat]]
set fo_pin_pins [sorted_names [get_fanout -from [get_pins {reg1/D or1/A2}] -flat]]
check_eq "fanout n4 flat pins" $fo_net_pins $fo_pin_pins

set fo_net_cells [sorted_names [get_fanout -from [get_nets n4] -only_cells]]
set fo_pin_cells [sorted_names [get_fanout -from [get_pins {reg1/D or1/A2}] -only_cells]]
check_eq "fanout n4 cells" $fo_net_cells $fo_pin_cells

# 2. get_fanin to multi-pin net n4 (pins: and1/ZN, reg1/D, or1/A2)
set fi_net_pins [sorted_names [get_fanin -to [get_nets n4] -flat]]
set fi_pin_pins [sorted_names [get_fanin -to [get_pins {and1/ZN reg1/D or1/A2}] -flat]]
check_eq "fanin n4 flat pins" $fi_net_pins $fi_pin_pins

set fi_net_sp [sorted_names [get_fanin -to [get_nets n4] -flat -startpoints_only]]
set fi_pin_sp [sorted_names [get_fanin -to [get_pins {and1/ZN reg1/D or1/A2}] -flat -startpoints_only]]
check_eq "fanin n4 startpoints" $fi_net_sp $fi_pin_sp

set fi_net_cells [sorted_names [get_fanin -to [get_nets n4] -only_cells]]
set fi_pin_cells [sorted_names [get_fanin -to [get_pins {and1/ZN reg1/D or1/A2}] -only_cells]]
check_eq "fanin n4 cells" $fi_net_cells $fi_pin_cells

# 3. Unloaded nets and empty pin lists return empty lists without crashing
check_eq "fanout unloaded net n3 pins" [sorted_names [get_fanout -from [get_nets n3] -flat]] {}
check_eq "fanout unloaded net n3 cells" [sorted_names [get_fanout -from [get_nets n3] -only_cells]] {}
check_eq "fanout empty -from" [sorted_names [get_fanout -from {} -flat]] {}
check_eq "fanin empty -to pins" [sorted_names [get_fanin -to {} -flat]] {}
check_eq "fanin empty -to cells" [sorted_names [get_fanin -to {} -only_cells]] {}

# 4. Missing required -from / -to flags raise usage errors
set rc [catch { get_fanout } msg]
puts "get_fanout missing -from rc=$rc msg=$msg"
if { $rc == 0 || [string first "Usage: get_fanout" $msg] < 0 } {
  error "expected get_fanout usage error, got rc=$rc msg={$msg}"
}

set rc [catch { get_fanin } msg]
puts "get_fanin missing -to rc=$rc msg=$msg"
if { $rc == 0 || [string first "Usage: get_fanin" $msg] < 0 } {
  error "expected get_fanin usage error, got rc=$rc msg={$msg}"
}
