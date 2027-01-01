module top (clk, in1, in3, in4, out1, out3, out4, out5, io, io2);
  input clk, in1, in3, in4;
  output out1, out3, out4, out5;
  inout io, io2;
  BUF_X1 b1 (.A(in1), .Z(out1));
  BUF_X1 b3 (.A(in3), .Z(out3));
  DFF_X1 r1 (.D(out3), .CK(clk), .Q(out5));
  BUF_X1 b4 (.A(in4), .Z(io));
  BUF_X1 b5 (.A(io), .Z(out4));
  BUF_X1 z1 (.A(io2), .Z(io2));
endmodule
