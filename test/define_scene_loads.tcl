# define_scene preserves port and net loads read into its mode
read_liberty asap7_small.lib.gz
read_verilog reg1_asap7.v
link_design top
read_sdc -mode m1 define_scene_loads.sdc
define_scene s1 -mode m1 -liberty asap7_small
define_scene s2 -mode m1 -liberty asap7_small

set sdc_file "_define_scene_loads_out.sdc"
write_sdc -no_timestamp $sdc_file
set fp [open $sdc_file r]
puts [read $fp]
close $fp
file delete -force $sdc_file
report_net -digits 4 out
report_net -digits 4 u1z
