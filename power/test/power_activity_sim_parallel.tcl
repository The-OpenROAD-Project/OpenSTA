# Verify parallel ActivitySim matches single-thread results.
read_liberty ../../test/nangate45/Nangate45_typ.lib
read_verilog power_mult16.v
link_design mult
create_clock -name clk -period 3 [get_ports clk]
set_power_activity -input -activity 0.1

set pins [get_pins -of_objects [get_cells *]]

proc run_sim { threads mode lanes } {
  sta::set_thread_count $threads
  if { $mode eq "full" } {
    simulate_power_activity -full -settle_cycles 64 -cycles 256 -lanes $lanes \
      -seed 1
  } else {
    simulate_power_activity -cycles 256 -lanes $lanes -seed 1
  }
  set acts [lmap p $::pins { get_property $p activity }]
  return [list $acts [sta::design_power [sta::cmd_scene]]]
}

foreach lanes {64 256 1024} {
  foreach mode {full comb} {
    lassign [run_sim 1 $mode $lanes] ref_acts ref_pwr
    set nonzero 0
    foreach act $ref_acts {
      if { [lindex $act 0] > 0.0 } { incr nonzero }
    }
    if { $nonzero <= 500 || [lindex $ref_pwr 1] <= 0.0 } {
      error "$mode lanes=$lanes: expected >500 active pins, got $nonzero"
    }
    foreach threads {3 4 5 7 8 33 8} {
      lassign [run_sim $threads $mode $lanes] cur_acts cur_pwr
      if { $cur_acts ne $ref_acts || $cur_pwr ne $ref_pwr } {
        error "$mode lanes=$lanes: mismatch at $threads threads vs 1"
      }
    }
    puts "$mode lanes=$lanes ok"
  }
}
