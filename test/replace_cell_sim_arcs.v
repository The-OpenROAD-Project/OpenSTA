module top (a, y);
  input a;
  output y;
  XOR2_COND u1 (.A(a), .B(1'b0), .Y(y));
endmodule
