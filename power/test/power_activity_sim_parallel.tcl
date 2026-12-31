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

foreach {lanes tlist} {64 {3 7} 256 {3 4 7 33 8} 1024 {3 7}} {
  foreach mode {full comb} {
    lassign [run_sim 1 $mode $lanes 32 128] ref_acts ref_pwr
    set nonzero 0
    foreach act $ref_acts {
      if { [lindex $act 0] > 0.0 } { incr nonzero }
    }
    if { $nonzero <= 500 || [lindex $ref_pwr 1] <= 0.0 } {
      error "$mode lanes=$lanes: expected >500 active pins, got $nonzero"
    }
    foreach threads $tlist {
      lassign [run_sim $threads $mode $lanes 32 128] cur_acts cur_pwr
      if { $cur_acts ne $ref_acts || $cur_pwr ne $ref_pwr } {
        error "$mode lanes=$lanes: mismatch at $threads threads vs 1"
      }
    }
    puts "$mode lanes=$lanes ok"
  }
}

# Exercise parallel eval batches, signal WAR (combinational loop), and state
# WAR (buffered-clock clock gates).
set war_v [make_result_file power_activity_sim_war.v]
set out [open $war_v w]
set n 1040
set nin 32
set ports {clk out_loop out_icg}
for { set i 0 } { $i < $nin } { incr i } { lappend ports "ib$i" "ic$i" }
puts $out "module war_par ([join $ports {, }]);"
puts $out "  input clk;"
for { set i 0 } { $i < $nin } { incr i } { puts $out "  input ib$i, ic$i;" }
puts $out "  output out_loop, out_icg;"
puts $out "  wire clk_b;"
puts $out "  BUF_X1 a_clk_buf (.A(clk), .Z(clk_b));"
for { set i 0 } { $i < $n } { incr i } {
  set id [format "%04d" $i]
  set p [expr {$i % $nin}]
  puts $out "  wire fq$i, fd$i, gc$i, sq$i, lb$i, lc$i, la$i;"
  puts $out "  DFF_X1 b_ff_$id (.CK(clk), .D(fd$i), .Q(fq$i));"
  puts $out "  XOR2_X1 b_dx_$id (.A(fq$i), .B(ib$p), .Z(fd$i));"
  puts $out "  CLKGATE_X1 c_icg_$id (.CK(clk_b), .E(fq$i), .GCK(gc$i));"
  puts $out "  DFF_X1 d_sink_$id (.CK(gc$i), .D(ic$p), .Q(sq$i));"
  puts $out "  XOR2_X1 u1_b_$id (.A(lc$i), .B(ib$p), .Z(lb$i));"
  puts $out "  XOR2_X1 u2_c_$id (.A(la$i), .B(ic$p), .Z(lc$i));"
  if { $i < $n - 2 } {
    set a2 "lc[expr {$i + 1}]"
    set a3 "lc[expr {$n - 1}]"
  } elseif { $i == $n - 2 } {
    set a2 "lc[expr {$n - 1}]"
    set a3 "lc0"
  } else {
    set a2 "lc0"
    set a3 "lc[expr {$n - 1}]"
  }
  puts $out "  NAND3_X1 u3_a_$id (.A1(lb$i), .A2($a2), .A3($a3), .ZN(la$i));"
}
puts $out "  BUF_X1 z_out_loop (.A(la0), .Z(out_loop));"
puts $out "  BUF_X1 z_out_icg (.A(sq0), .Z(out_icg));"
puts $out "endmodule"
close $out
read_verilog $war_v
link_design war_par
create_clock -name clk -period 3 [get_ports clk]
set_power_activity -input -activity 0.25
set pins [get_pins -filter "direction == output" -of_objects [get_cells *]]

foreach {lanes tlist} {256 {3 4 7} 1024 {7 33}} {
  foreach mode {full comb} {
    lassign [run_sim 1 $mode $lanes 4 16] ref_acts ref_pwr
    set nonzero 0
    foreach act $ref_acts {
      if { [lindex $act 0] > 0.0 } { incr nonzero }
    }
    if { $nonzero <= 6000 || [lindex $ref_pwr 1] <= 0.0 } {
      error "war_par $mode lanes=$lanes: expected >6000 active pins, \
got $nonzero"
    }
    foreach threads $tlist {
      lassign [run_sim $threads $mode $lanes 4 16] cur_acts cur_pwr
      if { $cur_acts ne $ref_acts || $cur_pwr ne $ref_pwr } {
        error "war_par $mode lanes=$lanes: mismatch at $threads threads vs 1"
      }
    }
    puts "war_par $mode lanes=$lanes ok"
  }
}
