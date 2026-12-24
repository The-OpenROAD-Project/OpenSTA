module search_port_slew_driver_limit (clk, in1, out1, out2);
  input clk, in1;
  output out1, out2;
  wire n1;

  sky130_fd_sc_hd__dfxtp_1 reg1 (.D(in1), .CLK(clk), .Q(n1));
  // buf_8 Z has max_transition 7.65, looser than default_max_transition 1.5.
  sky130_fd_sc_hd__buf_8 buf8 (.A(n1), .X(out1));
  // buf_1 X has max_transition 1.51, close to the default.
  sky130_fd_sc_hd__buf_1 buf1 (.A(n1), .X(out2));
endmodule
