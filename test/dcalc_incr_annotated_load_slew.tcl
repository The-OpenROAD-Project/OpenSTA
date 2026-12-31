# Annotating a load slew changes the load and its fanout, not the net's
# other loads, and the annotation survives a recomputation of the driver.
read_liberty asap7_small.lib.gz
read_verilog dcalc_incr_annotated_load_slew.v
link_design top
create_clock -name clk -period 1000
set_input_transition 20 [get_ports in]
set_load 5 [get_nets n1]
foreach pin {u2/A u3/A u2/Y} { report_slews -digits 2 [get_pins $pin] }

set_assigned_transition -max 200 [get_pins u2/A]
foreach pin {u2/A u3/A u2/Y} { report_slews -digits 2 [get_pins $pin] }

set_load 20 [get_nets n1]
foreach pin {u2/A u3/A u2/Y} { report_slews -digits 2 [get_pins $pin] }
