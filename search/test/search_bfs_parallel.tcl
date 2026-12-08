# Verify adaptive per-level BFS work-stealing produces identical timing
# across 1, 4, and 8 threads on a multi-level design (covering serial < 16,
# narrow adaptive 16-63, and wide multi-chunk >= 64 BFS levels).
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
  # Also exercise incremental BFS across narrow and wide levels.
  set_input_delay 1.5 -clock clk [get_ports {req_msg[0]}]
  set wns_incr [sta::worst_slack -max]
  set tns_incr [sta::total_negative_slack -max]
  set_input_delay 1.0 -clock clk [get_ports {req_msg[0]}]
  return [list $wns_max $wns_min $tns_max $tns_min $checks $wns_incr $tns_incr]
}

set ref [snapshot_timing 1]
foreach t {4 8} {
  set cur [snapshot_timing $t]
  if { $cur ne $ref } {
    error "BFS parallel mismatch at $t threads vs 1 thread"
  }
}
puts "bfs_parallel_1t_4t_8t_exact=OK"
