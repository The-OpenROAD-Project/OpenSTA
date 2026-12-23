module top (clk, in1, in2, out1, out2);
  input clk;
  input in1;
  input in2;
  output out1;
  output out2;
  wire n1, n2, n3, n4;

  BUF_X1 buf1 (.A(in1), .Z(n1));
  AND2_X1 and1 (.A1(n1), .A2(in2), .ZN(n4));
  DFF_X1 reg1 (.D(n4), .CK(clk), .Q(out1));
  OR2_X1 or1 (.A1(in2), .A2(n4), .ZN(n2));
  DFF_X1 reg2 (.D(n2), .CK(clk), .Q(out2));
  BUF_X1 dangling_buf (.A(in1), .Z(n3));
endmodule
