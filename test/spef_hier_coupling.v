module sub(input a, output y);
  BUF_X1 u2(.A(a), .Z(y));
endmodule

module top(input in, output out);
  wire n1;
  BUF_X1 u1(.A(in), .Z(n1));
  sub m(.a(n1), .y(out));
endmodule
