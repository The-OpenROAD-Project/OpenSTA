# Test delete_clock invalidation of ClkNetwork, delays, skews, endpoints, and genclks.
read_liberty ../../test/nangate45/Nangate45_typ.lib

proc snap_buffered {} {
  return [list \
    [get_property [get_pins r1/Q] arrival_max_rise] \
    [get_property [get_pins r3/D] slack_max] \
    [get_property [get_pins r3/D] slack_min] \
    [get_property [get_pins icg/E] slack_max]]
}

proc check_eq { label got want } {
  if { $got eq $want } {
    puts "PASS: $label"
  } else {
    puts "FAIL: $label got=$got want=$want"
    exit 1
  }
}

# Reference: single ideal clock clk_fast (default slew 0.0).
read_verilog search_ideal_clk_requireds.v
link_design search_ideal_clk_requireds
create_clock -name clk_fast -period 10 [get_ports clk]
set ref_fast [snap_buffered]
set ref_cg_slack [get_property [get_pins cg/A2] slack_max]

# Add a second clock with larger slew on the same port, query timing and skew,
# then delete clk_slow and verify cached ideal-clock delays and skews refresh.
read_verilog search_ideal_clk_requireds.v
link_design search_ideal_clk_requireds
create_clock -name clk_fast -period 10 [get_ports clk]
create_clock -name clk_slow -period 10 -add [get_ports clk]
set_clock_transition 0.5 [get_clocks clk_slow]
set with_slow [snap_buffered]
if { $with_slow eq $ref_fast } {
  puts "FAIL: clk_slow slew had no effect"
  exit 1
}

# Populate ClkSkews for clk_fast, then delete clk_slow and repeat the identical
# skew query with no intervening report_checks so stale Path* entries would hit.
report_clock_skew -clock clk_fast -setup > /dev/null
puts "--- non-virtual delete_clock ---"
sta::set_debug delay_calc 1
delete_clock [get_clocks clk_slow]
sta::set_debug delay_calc 0
report_clock_skew -clock clk_fast -setup > /dev/null
puts "PASS: post-delete report_clock_skew clean"
check_eq "delete_clock restores clk_fast delays" [snap_buffered] $ref_fast

# Virtual clock deletion does not invalidate delays, and subsequent fanout
# and endpoint queries before timing still find clock-gating endpoints.
read_verilog search_ideal_clk_requireds.v
link_design search_ideal_clk_requireds
create_clock -name clk_fast -period 10 [get_ports clk]
create_clock -name vclk -period 10
sta::is_clock [sta::get_port_pin [get_ports clk]]
puts "--- virtual delete_clock ---"
sta::set_debug delay_calc 1
delete_clock [get_clocks vclk]
sta::set_debug delay_calc 0
set fanout_names {}
foreach p [get_fanout -from [get_pins r2/Q] -endpoints_only] {
  lappend fanout_names [get_full_name $p]
}
check_eq "fanout endpoints include cg/A2" [expr {[lsearch -exact $fanout_names "cg/A2"] >= 0}] 1
create_clock -name vclk2 -period 10
delete_clock [get_clocks vclk2]
check_eq "endpoint_count after virtual delete_clock" [sta::endpoint_count] 12
check_eq "cg/A2 slack matches reference" [get_property [get_pins cg/A2] slack_max] $ref_cg_slack

# Deleting the remaining clock after incremental load change must not
# dereference the freed Clock in ClkNetwork during delay calculation.
set_load -pin_load 0.05 [get_ports out1]
delete_clock [get_clocks clk_fast]
report_checks > /dev/null
puts "PASS: post-delete report_checks clean"

# Deleting a master clock regenerates nested generated clocks from a surviving
# master on the same source pin.
read_verilog search_ideal_clk_requireds.v
link_design search_ideal_clk_requireds
create_clock -name m1 -period 10 [get_ports clk]
create_clock -name m2 -period 15 -add [get_ports clk]
create_generated_clock -name g1 -source [get_ports clk] -master_clock m1 \
  -divide_by 2 [get_pins r1/Q]
create_generated_clock -name g2 -source [get_pins r1/Q] -master_clock g1 \
  -divide_by 2 [get_pins r3/Q]
report_checks > /dev/null
delete_clock [get_clocks m1]
report_checks > /dev/null
check_eq "g1 period after master delete" [format "%.2f" [get_property [get_clocks g1] period]] 30.00
check_eq "g2 period after master delete" [format "%.2f" [get_property [get_clocks g2] period]] 60.00

# Fresh create_clock on an unclocked port does not invalidate cached delays,
# while replacing a non-virtual clock without -add removes the prior clock via
# deletePinClocks, clears ClkSkews, and invalidates cached ideal-clock delays.
read_verilog search_ideal_clk_requireds.v
link_design search_ideal_clk_requireds
report_checks > /dev/null
puts "--- fresh create_clock ---"
sta::set_debug delay_calc 1
create_clock -name clk_a -period 10 [get_ports clk]
sta::set_debug delay_calc 0
set_clock_transition 0.5 [get_clocks clk_a]
report_clock_skew -clock clk_a -setup > /dev/null
set_load -pin_load 0.05 [get_ports out1]
create_clock -name clk_extra -period 10 -add [get_ports clk]
report_clock_skew -clock clk_a -setup > /dev/null
puts "PASS: post-create_clock report_clock_skew clean"
create_clock -name clk_b -period 10 [get_ports clk]
check_eq "replaced clock matches ref_fast" [snap_buffered] $ref_fast

# Deleting a hierarchical-pin clock clears clk_hpin_disables_ without UAF
# and unblocks surviving top-level clocks through the hierarchical pin.
read_verilog search_remove_clock_hier.v
link_design search_remove_clock_hier
create_clock -name clk_top -period 10 [get_ports clk]
create_clock -name clk_sub -period 10 [get_pins u1/clk]
set_output_delay -clock clk_top 1.0 [get_ports {out1 out2}]
report_checks > /dev/null
delete_clock [get_clocks clk_sub]
report_checks > /dev/null
set out1_slack [get_property [get_ports out1] slack_max]
check_eq "out1 clocked by clk_top after clk_sub delete" [expr {$out1_slack < 1e10}] 1

# Deleting a hierarchical instance that drives a hierarchical clock pin and
# supplies a generated clock's -source pin must not re-add freed leaf pins
# to surviving clocks or leave stale delays.
read_verilog search_remove_clock_hier.v
link_design search_remove_clock_delinst
create_clock -name clk_in -period 10 [get_ports clk]
create_clock -name clk_h -period 10 [get_pins u1/clk]
create_generated_clock -name gclk_src -source [get_pins u0/cb2/Z] -divide_by 2 [get_pins r2/CK]
set_clock_transition 0.5 [get_clocks gclk_src]
set_output_delay -clock clk_h 1.0 [get_ports out1]
set_output_delay -clock gclk_src 1.0 [get_ports out2]
report_checks > /dev/null
delete_instance u0
report_checks > /dev/null
puts "PASS: delete_instance with hpin clk and genclk source clean"
