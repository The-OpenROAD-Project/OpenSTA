# Verify PathGroup sort order for latch borrow ties and multiple groups under
# chunked dispatch.
read_liberty asap7_invbuf.lib.gz
read_verilog path_group_sort_batch.v
link_design unconst_top

puts "--- unconstrained_max ---"
report_checks -unconstrained -path_delay max -group_path_count 10 -format end
puts "--- unconstrained_min ---"
report_checks -unconstrained -path_delay min -group_path_count 10 -format end
puts "--- unconstrained_max_top2 ---"
report_checks -unconstrained -path_delay max -group_path_count 2 -format end

read_liberty asap7_seq.lib.gz
read_verilog path_group_sort_batch.v
link_design top

create_clock -name clk -period 180 {clk}
create_clock -name clk_lat -period 1600 -waveform {0 800} {clk_lat}
set_input_delay -clock clk 0 {in}
set_output_delay -clock clk 0 {out}

# Interleave g_a (pushed first) and g_b (pushed second) so sorting across
# groups must reorder.
group_path -name g_a -to [get_pins {g1/b*/r*/D g2/b*/r*/D}]
group_path -name g_b -to [get_pins {g0/b*/r*/D g3/b*/r*/D}]
group_path -name g_lat -to {lat_a/D lat_b/D lat_c/D lat_d/D}

puts "--- single_group_sorted ---"
report_checks -path_group g_a -group_path_count 4 -sort_by_slack -format summary
puts "--- single_group_unsorted ---"
report_checks -path_group g_a -group_path_count 4 -format summary
puts "--- multi_group_sorted ---"
report_checks -path_group {g_a g_b} -group_path_count 4 -sort_by_slack -format summary
puts "--- bounded_top1 ---"
report_checks -path_group g_a -group_path_count 1 -format summary
puts "--- bounded_top3 ---"
report_checks -path_group g_b -group_path_count 3 -format summary
puts "--- inline_single_pin ---"
report_checks -path_group g_b -to g0/b0/r3/D -group_path_count 1 -format summary
puts "--- latch_borrow_ties ---"
report_checks -path_group g_lat -group_path_count 10 -sort_by_slack -format summary
foreach p [find_timing_paths -path_group g_lat -group_path_count 10 -sort_by_slack] {
  puts [format "%s slack=%.4f" [get_full_name [get_property $p endpoint]] [get_property $p slack]]
}
puts "--- hold_min ---"
report_checks -path_delay min -path_group {g_a g_b} -group_path_count 4 -sort_by_slack -format summary

proc collect_all_paths {} {
  set out {}
  foreach p [find_timing_paths -path_delay max -group_path_count 10000 -endpoint_path_count 1 -sort_by_slack] {
    lappend out [format "%s %.6f" [get_full_name [get_property $p endpoint]] [get_property $p slack]]
  }
  return $out
}

sta::set_thread_count 1
set ref_1t [collect_all_paths]
sta::set_thread_count 4
set got_4t [collect_all_paths]
sta::set_thread_count 1
puts "all_count=[llength $ref_1t] mt_match=[expr {$ref_1t eq $got_4t}]"

# Across modes, mode2 has a tighter period and must sort ahead of mode1.
read_verilog path_group_sort_batch.v
link_design top
define_scene sc1 -mode mode1 -liberty {asap7sc7p5t_SEQ_RVT_TT_ccs_220123 asap7sc7p5t_INVBUF_RVT_TT_ccs_211120}
define_scene sc2 -mode mode2 -liberty {asap7sc7p5t_SEQ_RVT_TT_ccs_220123 asap7sc7p5t_INVBUF_RVT_TT_ccs_211120}
set_mode mode1
create_clock -name clk -period 240 {clk}
set_input_delay -clock clk 0 {in}
set_mode mode2
create_clock -name clk -period 150 {clk}
set_input_delay -clock clk 0 {in}
puts "--- multi_mode_sorted ---"
foreach p [find_timing_paths -to {g0/b0/r0/D g0/b0/r1/D} -group_path_count 4 -sort_by_slack] {
  puts [format "%s %.4f" [get_full_name [get_property $p endpoint]] [get_property $p slack]]
}
