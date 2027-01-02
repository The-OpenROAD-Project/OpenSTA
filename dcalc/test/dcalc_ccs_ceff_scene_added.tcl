# ccs_ceff on a scene defined after ccs_ceff has run on another scene.
source ../../test/helpers.tcl
set lib2 [make_result_file asap7_small_copy.lib.gz]
file copy -force ../../test/asap7_small.lib.gz $lib2
read_liberty ../../test/asap7_small.lib.gz
# library already exists
suppress_msg 1140
read_liberty $lib2
read_verilog dcalc_ccs_ceff_inv.v
link_design top
read_spef -name spef dcalc_ccs_ceff_inv.spef
define_scene s1 -liberty ../../test/asap7_small.lib.gz -spef spef
set_input_transition 20 [all_inputs]
set_delay_calculator ccs_ceff
report_checks -unconstrained -scenes s1 -fields {slew cap} -digits 3
define_scene s2 -liberty $lib2 -spef spef
set_input_transition 20 [all_inputs]
report_checks -unconstrained -scenes s2 -fields {slew cap} -digits 3
