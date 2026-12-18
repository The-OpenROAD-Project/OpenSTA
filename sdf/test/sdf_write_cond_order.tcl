# Test write_sdf emits unconditional IOPATH before conditional IOPATHs.
source ../../test/helpers.tcl
read_liberty ../../test/ihp-sg13g2/sg13g2_stdcell_typ_1p50V_25C.lib
read_verilog sdf_write_cond_order.v
link_design sdf_write_cond_order
set_input_transition 0.1 [all_inputs]
set_load 0.02 [all_outputs]
set sdf_out [make_result_file sdf_write_cond_order.sdf]
write_sdf -no_timestamp -no_version -digits 6 $sdf_out
set fp [open $sdf_out r]
puts -nonewline [read $fp]
close $fp
