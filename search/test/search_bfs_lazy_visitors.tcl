# Verify lazy-allocated parallel BFS visitors produce identical timing across
# 1, 4, and 8 threads for both wide-level full updates (visitors lazily
# allocated) and narrow incremental updates (levels < thread_count run
# serially without allocating visitors).
read_liberty ../../examples/sky130hd_tt.lib.gz
read_verilog ../../examples/gcd_sky130hd.v.gz
link_design gcd
read_sdc ../../examples/gcd_sky130hd.sdc
read_spef ../../examples/gcd_sky130hd.spef.gz

proc snapshot_timing { threads } {
  sta::set_thread_count $threads
  sta::find_timing -full_update
  set wns_max [sta::worst_slack -max]
  set wns_min [sta::worst_slack -min]
  set tns_max [sta::total_negative_slack -max]
  set tns_min [sta::total_negative_slack -min]
  sta::redirect_string_begin
  report_checks -path_delay max -group_path_count 50 -format end -digits 6
  report_checks -path_delay min -group_path_count 50 -format end -digits 6
  set checks [sta::redirect_string_end]
  # Narrow incremental cone (triggers serial-only visitParallel path).
  set_input_delay 4.8 -clock clk [get_ports {req_msg[0]}]
  set wns_incr [sta::worst_slack -max]
  set tns_incr [sta::total_negative_slack -max]
  if { $wns_incr >= $wns_max } {
    error "Incremental update did not propagate ($wns_incr vs $wns_max)"
  }
  set_input_delay 1.0 -clock clk [get_ports {req_msg[0]}]
  return [list $wns_max $wns_min $tns_max $tns_min $checks $wns_incr $tns_incr]
}

set ref [snapshot_timing 1]
foreach t {4 8} {
  set cur [snapshot_timing $t]
  if { $cur ne $ref } {
    error "Lazy BFS parallel mismatch at $t threads vs 1 thread"
  }
}
puts "bfs_lazy_visitors_1t_4t_8t_exact=OK"
