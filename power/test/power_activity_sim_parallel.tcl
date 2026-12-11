# Verify parallel ActivitySim matches single-thread results.
source ../../test/helpers.tcl
read_liberty ../../test/nangate45/Nangate45_typ.lib
read_verilog power_mult16.v
link_design mult
create_clock -name clk -period 3 [get_ports clk]
set_power_activity -input -activity 0.1

set pins [get_pins -of_objects [get_cells *]]

proc run_sim { threads mode lanes settle cycles } {
  sta::set_thread_count $threads
  if { $mode eq "full" } {
    simulate_power_activity -full -settle_cycles $settle -cycles $cycles \
      -lanes $lanes -seed 1
  } else {
    simulate_power_activity -cycles $cycles -lanes $lanes -seed 1
  }
  set acts [lmap p $::pins { get_property $p activity }]
  return [list $acts [sta::design_power [sta::cmd_scene]]]
}

foreach lanes {64 256 1024} {
  foreach mode {full comb} {
    lassign [run_sim 1 $mode $lanes 64 256] ref_acts ref_pwr
    set nonzero 0
    foreach act $ref_acts {
      if { [lindex $act 0] > 0.0 } { incr nonzero }
    }
    if { $nonzero <= 500 || [lindex $ref_pwr 1] <= 0.0 } {
      error "$mode lanes=$lanes: expected >500 active pins, got $nonzero"
    }
    foreach threads {3 4 5 7 8 33 8} {
      lassign [run_sim $threads $mode $lanes 64 256] cur_acts cur_pwr
      if { $cur_acts ne $ref_acts || $cur_pwr ne $ref_pwr } {
        error "$mode lanes=$lanes: mismatch at $threads threads vs 1"
      }
    }
    puts "$mode lanes=$lanes ok"
  }
}

# Exercise parallel eval_tape batches (>2048 instructions per batch) with 6x mult.
set mult6_v [make_result_file power_mult16_x6.v]
set out [open $mult6_v w]
set ports {clk}
for { set k 0 } { $k < 6 } { incr k } {
  for { set i 0 } { $i < 16 } { incr i } {
    lappend ports "a${k}_${i}" "b${k}_${i}"
  }
  for { set i 0 } { $i < 32 } { incr i } { lappend ports "y${k}_${i}" }
}
puts $out "module mult6 ([join $ports {, }]);"
puts $out "  input clk;"
for { set k 0 } { $k < 6 } { incr k } {
  for { set i 0 } { $i < 16 } { incr i } {
    puts $out "  input a${k}_${i}, b${k}_${i};"
  }
  for { set i 0 } { $i < 32 } { incr i } { puts $out "  output y${k}_${i};" }
  set conns {.clk(clk)}
  for { set i 0 } { $i < 16 } { incr i } {
    lappend conns ".a${i}(a${k}_${i})" ".b${i}(b${k}_${i})"
  }
  for { set i 0 } { $i < 32 } { incr i } { lappend conns ".y${i}(y${k}_${i})" }
  puts $out "  mult u${k} ([join $conns {, }]);"
}
puts $out "endmodule"
close $out
read_verilog power_mult16.v
read_verilog $mult6_v
link_design mult6
create_clock -name clk -period 3 [get_ports clk]
set_power_activity -input -activity 0.1
set pins [get_pins -of_objects [get_cells -hierarchical *]]

foreach lanes {64 256} {
  foreach mode {full comb} {
    lassign [run_sim 1 $mode $lanes 8 32] ref_acts ref_pwr
    set nonzero 0
    foreach act $ref_acts {
      if { [lindex $act 0] > 0.0 } { incr nonzero }
    }
    if { $nonzero <= 3000 || [lindex $ref_pwr 1] <= 0.0 } {
      error "mult6 $mode lanes=$lanes: expected >3000 active pins, got $nonzero"
    }
    foreach threads {3 4 5 7 8 33} {
      lassign [run_sim $threads $mode $lanes 8 32] cur_acts cur_pwr
      if { $cur_acts ne $ref_acts || $cur_pwr ne $ref_pwr } {
        error "mult6 $mode lanes=$lanes: mismatch at $threads threads vs 1"
      }
    }
    puts "mult6 $mode lanes=$lanes ok"
  }
}
