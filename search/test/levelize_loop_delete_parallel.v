module top (in0, out);
  input in0;
  output out;
  wire n1, n2, n3, n4;
  AND2x2_ASAP7_75t_R g1 (.A(in0), .B(n4), .Y(n1));
  BUFx2_ASAP7_75t_R b1 (.A(n1), .Y(n2));
  BUFx2_ASAP7_75t_R b2 (.A(n1), .Y(n3));
  AND2x2_ASAP7_75t_R g2 (.A(n2), .B(n3), .Y(n4));
  assign out = n4;
endmodule
