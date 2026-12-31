module top (in, out2, out3, out4);
  input in;
  output out2, out3, out4;
  wire n1;
  BUFx2_ASAP7_75t_R u1 (.A(in), .Y(n1));
  INVx2_ASAP7_75t_R u2 (.A(n1), .Y(out2));
  INVx2_ASAP7_75t_R u3 (.A(n1), .Y(out3));
  INVx2_ASAP7_75t_R u4 (.A(n1), .Y(out4));
endmodule
