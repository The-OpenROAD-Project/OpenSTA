module search_port_slew_default (clk, in1, in2, out1, out2);
  input clk, in1, in2;
  output out1, out2;
  wire n1;

  DFF_X1 reg1 (.D(in1), .CK(clk), .Q(n1));
  BUF_X1 buf1 (.A(n1), .Z(out1));
  // Feedthrough: no liberty driver on the output port net.
  assign out2 = in2;
endmodule
