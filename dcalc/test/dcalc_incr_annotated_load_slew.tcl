# Annotating a load slew recomputes the load's fanout, not the net's driver.
read_liberty ../../test/asap7_small.lib.gz
read_verilog dcalc_incr_annotated_load_slew.v
link_design top
create_clock -name clk -period 1000
set_input_transition 20 [get_ports in]
set_load 5 [get_nets n1]
sta::find_delays
foreach pin {u2/A u3/A u2/Y} { report_slews -digits 2 [get_pins $pin] }

# Only u2/A and its fanout are visited after the annotation.
sta::set_debug delay_calc 2
set_assigned_transition -max 200 [get_pins u2/A]
sta::find_delays
sta::set_debug delay_calc 0
foreach pin {u2/A u3/A u2/Y} { report_slews -digits 2 [get_pins $pin] }

# The annotation survives a recomputation of the driver.
set_load 20 [get_nets n1]
foreach pin {u2/A u3/A u2/Y} { report_slews -digits 2 [get_pins $pin] }
