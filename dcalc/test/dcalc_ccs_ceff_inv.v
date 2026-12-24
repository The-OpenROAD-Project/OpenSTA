module top (in, out);
  input in;
  output out;
  wire n1;
  INVx2_ASAP7_75t_R u1 (.A(in), .Y(n1));
  INVx2_ASAP7_75t_R u2 (.A(n1), .Y(out));
endmodule
