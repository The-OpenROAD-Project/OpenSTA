# The state of a scan flop, whose sequentials are in the cell and again in
# its test cell, takes the activity of an annotated Q as a plain flop does:
# Q_N and the when conditions on the state follow the annotation (0.2 per
# cycle, duty 0.7), not the formula value from D (0.5).
source ../../test/helpers.tcl
read_liberty ../../test/sky130hd/sky130_fd_sc_hd__tt_025C_1v80.lib

set verilog [make_result_file power_scan_state_activity.v]
set stream [open $verilog w]
puts $stream {module top (clk, d, sd, se, q, qn, pq, pqn);
  input clk, d, sd, se;
  output q, qn, pq, pqn;
  sky130_fd_sc_hd__sdfxbp_1 s (.CLK(clk), .D(d), .SCD(sd), .SCE(se),
                                .Q(q), .Q_N(qn));
  sky130_fd_sc_hd__dfxbp_1 p (.CLK(clk), .D(d), .Q(pq), .Q_N(pqn));
endmodule}
close $stream
read_verilog $verilog
link_design top

set_cmd_units -time ns
create_clock -name clk -period 1 [get_ports clk]
set_power_activity -input_ports [get_ports {d sd}] -density 0.5 -duty 0.5
set_power_activity -input_ports [get_ports se] -density 0 -duty 0

proc show { pin } {
  lassign [get_property [get_pins $pin] activity] density duty origin
  puts [format "%-6s toggles/cycle %.3f duty %.3f %s" \
          $pin [expr {$density * 1e-9}] $duty $origin]
}
set pins {s/Q s/Q_N p/Q p/Q_N}
puts "Formulas."
foreach pin $pins { show $pin }
puts "Q annotated."
set_power_activity -pins [get_pins {s/Q p/Q}] -density 0.2 -duty 0.3
foreach pin $pins { show $pin }
