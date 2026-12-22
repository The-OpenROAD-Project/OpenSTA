# define_scene preserves port and net loads read into its mode
source helpers.tcl

read_liberty asap7_small.lib.gz
read_verilog reg1_asap7.v
link_design top
read_sdc -mode m1 define_scene_loads.sdc
define_scene s1 -mode m1 -liberty asap7_small
define_scene s2 -mode m1 -liberty asap7_small

set sdc_file [make_result_file define_scene_loads.sdc]
write_sdc -no_timestamp $sdc_file
report_file $sdc_file

assert_file_contains $sdc_file {set_load -pin_load 5.0000 [get_ports {out}]}
assert_file_contains $sdc_file {set_load -wire_load 2.5000 [get_ports {out}]}
assert_file_contains $sdc_file {set_port_fanout_number 4 [get_ports {out}]}
assert_file_contains $sdc_file {set_load  1.5000 [get_nets {u1z}]}

set net_file [make_result_file define_scene_loads_net.txt]
sta::redirect_file_begin $net_file
report_net -digits 4 out
report_net -digits 4 u1z
sta::redirect_file_end
report_file $net_file

assert_file_contains $net_file {Pin capacitance: 5.0000}
assert_file_contains $net_file {Wire capacitance: 2.5000}
assert_file_contains $net_file {Total capacitance: 7.5000}
assert_file_contains $net_file {Wire capacitance: 1.5000}
