# read_spef with worker threads matches read_spef with one thread
read_liberty ../../test/sky130hd/sky130_fd_sc_hd__tt_025C_1v80.lib
read_verilog ../../examples/gcd_sky130hd.v.gz
link_design gcd
read_sdc ../../examples/gcd_sky130hd.sdc
set_propagated_clock [all_clocks]

proc spef_reports { threads args } {
  sta::set_thread_count $threads
  sta::delete_parasitics
  sta::redirect_string_begin
  read_spef {*}$args ../../examples/gcd_sky130hd.spef.gz
  report_parasitic_annotation -report_unannotated
  set net_names {}
  foreach net [get_nets *] {
    lappend net_names [get_full_name $net]
  }
  foreach net_name [lsort $net_names] {
    report_net -digits 6 $net_name
  }
  report_checks -path_delay min_max -group_path_count 10 -digits 6 \
    -fields {slew cap input_pin}
  return [sta::redirect_string_end]
}

foreach spef_args {{} {-keep_capacitive_coupling} \
                     {-coupling_reduction_factor 0.5} {-reduce} \
                     {-pin_cap_included}} {
  set report1 [spef_reports 1 {*}$spef_args]
  set report4 [spef_reports 4 {*}$spef_args]
  set cmd [string trim "read_spef $spef_args"]
  if { $report1 == $report4 } {
    puts "$cmd: threaded matches"
  } else {
    puts "$cmd: threaded differs"
  }
}
report_checks -digits 6
