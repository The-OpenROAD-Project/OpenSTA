# Test read_spef -keep_capacitive_coupling with an unknown *D_NET.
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
set_input_transition 10 {in1 in2 clk1 clk2 clk3}

puts "--- without -keep_capacitive_coupling ---"
read_spef parasitics_coupling_unknown_net.spef
report_net -digits 4 r1q

puts "--- with -keep_capacitive_coupling ---"
read_spef -replace -keep_capacitive_coupling parasitics_coupling_unknown_net.spef
report_net -digits 4 r1q
report_checks

puts "--- with -keep_capacitive_coupling -reduce ---"
read_spef -replace -keep_capacitive_coupling -reduce parasitics_coupling_unknown_net.spef
report_net -digits 4 r1q
report_checks
