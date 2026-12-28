# Verify slew checks skip constant pins (tie cells, propagated constants,
# and set_case_analysis 0/1) while keeping non-constant pins.
source ../../test/helpers.tcl
suppress_msg 1212

read_liberty ../../test/asap7/asap7sc7p5t_SEQ_RVT_FF_nldm_220123.lib
read_liberty ../../test/asap7/asap7sc7p5t_SIMPLE_RVT_FF_nldm_211120.lib.gz
read_liberty ../../test/asap7/asap7sc7p5t_INVBUF_RVT_FF_nldm_220122.lib.gz
read_verilog search_timing_model_constant.v
link_design blk

create_clock -name clk -period 1000 [get_ports clk]
set_input_delay 0 -clock clk [get_ports {d te}]
set_output_delay 0 -clock clk [get_ports {q z0 z1 zand zte}]
set_input_transition 10 [get_ports {d te}]
set_assigned_transition 500 [get_pins {tl/L th/H b0/Y b1/Y a/Y ate/Y}]
set_max_transition 1.0 [current_design]

# Query directly without prior report_checks or clock slew limits
# so checkSlewsPreamble() takes the findDelays() path.
puts "--- tie cells and propagated constants (te unconstrained) ---"
puts "count=[sta::max_slew_violation_count]"
report_check_types -max_slew -digits 2
report_check_types -max_slew -violators -digits 2

puts "--- set_case_analysis 0 on te (propagates through ate) ---"
set_case_analysis 0 [get_ports te]
puts "count=[sta::max_slew_violation_count]"
report_check_types -max_slew -digits 2
report_check_types -max_slew -violators -digits 2

puts "--- set_case_analysis 1 on te (ate/Y stays non-constant) ---"
set_case_analysis 1 [get_ports te]
puts "count=[sta::max_slew_violation_count]"

puts "--- set_case_analysis rising on te (not constant) ---"
set_case_analysis rising [get_ports te]
puts "count=[sta::max_slew_violation_count]"

puts "--- unset_case_analysis on te ---"
unset_case_analysis [get_ports te]
puts "count=[sta::max_slew_violation_count]"

puts "--- with clock data_path slew limit and set_case_analysis 0 ---"
set_max_transition 1.0 -data_path [get_clocks clk]
set_case_analysis 0 [get_ports te]
puts "count=[sta::max_slew_violation_count]"
report_check_types -max_slew -digits 2
