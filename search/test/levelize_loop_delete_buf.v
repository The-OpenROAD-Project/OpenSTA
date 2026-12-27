module top (in0, out);
  input in0;
  output out;
  wire n1, n2;
  BUFx2_ASAP7_75t_R b1 (.A(n1), .Y(n2));
  AND2x2_ASAP7_75t_R g1 (.A(in0), .B(n2), .Y(n1));
  assign out = n2;
endmodule
