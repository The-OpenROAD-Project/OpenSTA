module search_path_enum_lazy (clk, in1, in2, out1, out2);
  input clk, in1, in2;
  output out1, out2;

  wire clk_root, clk_a, clk_b1, clk_b2, clk_b3, gclk;
  wire q1, q2, q3, q_lat;
  wire q1_d1, q1_d2, d1_m, d3, d3_buf;
  wire lat_d, lat_q, ff_lat_d;
  wire out_m1, out_m2, en_dly, en_out;

  // Asymmetric reconvergent clock tree so ff1->ff3 and ff2->ff3 have
  // different common clock paths (different CRPR).
  CLKBUF_X1 ckb_root (.A(clk), .Z(clk_root));
  CLKBUF_X1 ckb_a1 (.A(clk_root), .Z(clk_a));
  CLKBUF_X1 ckb_b1 (.A(clk_root), .Z(clk_b1));
  CLKBUF_X1 ckb_b2 (.A(clk_b1), .Z(clk_b2));
  CLKBUF_X1 ckb_b3 (.A(clk_b2), .Z(clk_b3));

  DFF_X1 ff1 (.D(in1), .CK(clk_a), .Q(q1));
  DFF_X1 ff2 (.D(in2), .CK(clk_b3), .Q(q2));

  // Reconvergent data paths from ff1 (shallow clk_a, fast & delayed) and
  // ff2 (deep clk_b3, sharing 3 extra clock buffers with ff3) into ff3/D.
  BUF_X1 b_d1a (.A(q1), .Z(q1_d1));
  BUF_X1 b_d1b (.A(q1_d1), .Z(q1_d2));
  OR2_X1 comb_ff1 (.A1(q1), .A2(q1_d2), .ZN(d1_m));
  AND2_X1 comb_ff3 (.A1(d1_m), .A2(q2), .ZN(d3));
  BUF_X1 b_d3 (.A(d3), .Z(d3_buf));
  DFF_X1 ff3 (.D(d3_buf), .CK(clk_b3), .Q(q3));

  // Latch D->Q in path head and latch check endpoint.
  OR2_X1 comb_lat_in (.A1(q1), .A2(q1_d1), .ZN(lat_d));
  DLH_X1 lat1 (.D(lat_d), .G(clk_a), .Q(lat_q));
  OR2_X1 comb_lat_out (.A1(lat_q), .A2(q1_d2), .ZN(ff_lat_d));
  DFF_X1 ff_lat (.D(ff_lat_d), .CK(clk_a), .Q(q_lat));

  // Output-delay endpoint with multiple same-clock reconvergent paths.
  OR2_X1 comb_out1 (.A1(q1), .A2(q1_d1), .ZN(out_m1));
  AND2_X1 comb_out2 (.A1(out_m1), .A2(q1_d2), .ZN(out_m2));
  BUF_X1 b_out1 (.A(out_m2), .Z(out1));

  // Gated-clock check endpoint with reconvergent enable paths.
  BUF_X1 b_en (.A(q1), .Z(en_dly));
  OR2_X1 comb_en (.A1(q1), .A2(en_dly), .ZN(en_out));
  AND2_X1 clk_gate (.A1(clk_a), .A2(en_out), .ZN(gclk));
  DFF_X1 ff_g (.D(q_lat), .CK(gclk), .Q(out2));
endmodule
