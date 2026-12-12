# threaded read_spef ignores *D_NET inside comments and quoted strings
read_liberty ../../test/asap7/asap7sc7p5t_SEQ_RVT_FF_nldm_220123.lib
read_liberty ../../test/asap7/asap7sc7p5t_INVBUF_RVT_FF_nldm_220122.lib.gz
read_liberty ../../test/asap7/asap7sc7p5t_SIMPLE_RVT_FF_nldm_211120.lib.gz
read_liberty ../../test/asap7/asap7sc7p5t_OA_RVT_FF_nldm_211120.lib.gz
read_liberty ../../test/asap7/asap7sc7p5t_AO_RVT_FF_nldm_211120.lib.gz
read_verilog ../../test/reg1_asap7.v
link_design top
create_clock -name clk -period 500 {clk1 clk2 clk3}
set_input_delay -clock clk 1 {in1 in2}
set_output_delay -clock clk 1 [get_ports out]
set_propagated_clock {clk1 clk2 clk3}

proc spef_reports { threads spef } {
  sta::set_thread_count $threads
  sta::delete_parasitics
  sta::redirect_string_begin
  read_spef $spef
  report_parasitic_annotation -report_unannotated
  set net_names {}
  foreach net [get_nets *] {
    lappend net_names [get_full_name $net]
  }
  foreach net_name [lsort $net_names] {
    report_net -digits 6 $net_name
  }
  report_checks -digits 6
  return [sta::redirect_string_end]
}

set report_ref [spef_reports 1 parasitics_coupling_spef.spef]
set report1 [spef_reports 1 parasitics_spef_comments.spef]
set report4 [spef_reports 4 parasitics_spef_comments.spef]
# Warnings differ in file name and line numbers.
proc strip_warnings { report } {
  regsub -all -line {^Warning .*\n} $report "" report
  return $report
}
if { [strip_warnings $report1] == [strip_warnings $report_ref] } {
  puts "comments ignored"
} else {
  puts "comments not ignored"
}
if { $report1 == $report4 } {
  puts "threaded matches"
} else {
  puts "threaded differs"
}
report_net -digits 6 r1q
