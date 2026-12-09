// out is reached from registers on three clocks, and in is checked
// against the same three.
module write_timing_model_clk_edge_order (ck_a, ck_b, ck_c, in, out);
  input ck_a, ck_b, ck_c, in;
  output out;
  wire q_a, q_b, q_c;

  DFF_X1 ff_a (.D(in), .CK(ck_a), .Q(q_a));
  DFF_X1 ff_b (.D(in), .CK(ck_b), .Q(q_b));
  DFF_X1 ff_c (.D(in), .CK(ck_c), .Q(q_c));
  AND3_X1 and1 (.A1(q_a), .A2(q_b), .A3(q_c), .ZN(out));
endmodule
