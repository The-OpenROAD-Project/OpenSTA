set_load -pin_load 5.0 [get_ports out]
set_load -wire_load 2.5 [get_ports out]
set_port_fanout_number 4 [get_ports out]
set_load 1.5 [get_nets u1z]
