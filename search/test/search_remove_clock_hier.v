module sub (clk, d, q);
  input clk, d;
  output q;
  DFF_X1 r1 (.D(d), .CK(clk), .Q(q));
endmodule

module clksrc (clk_in, c1, c2);
  input clk_in;
  output c1, c2;
  BUF_X1 cb1 (.A(clk_in), .Z(c1));
  BUF_X1 cb2 (.A(clk_in), .Z(c2));
endmodule

module search_remove_clock_hier (clk, in1, in2, out1, out2);
  input clk, in1, in2;
  output out1, out2;
  sub u1 (.clk(clk), .d(in1), .q(out1));
  DFF_X1 r2 (.D(in2), .CK(clk), .Q(out2));
endmodule

module search_remove_clock_delinst (clk, in1, in2, out1, out2);
  input clk, in1, in2;
  output out1, out2;
  wire c1, c2;
  clksrc u0 (.clk_in(clk), .c1(c1), .c2(c2));
  sub u1 (.clk(c1), .d(in1), .q(out1));
  DFF_X1 r2 (.D(in2), .CK(c2), .Q(out2));
endmodule
