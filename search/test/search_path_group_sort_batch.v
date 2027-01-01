module ff8 (
  input clk,
  input d0, input d1, input d2, input d3,
  input d4, input d5, input d6, input d7,
  output q0
);
  wire q1, q2, q3, q4, q5, q6, q7;
  // Declare in reverse name order so vertex order opposes tie breaks by pin
  // name.
  DFFHQx4_ASAP7_75t_R r7 (.CLK(clk), .D(d7), .Q(q7));
  DFFHQx4_ASAP7_75t_R r6 (.CLK(clk), .D(d6), .Q(q6));
  DFFHQx4_ASAP7_75t_R r5 (.CLK(clk), .D(d5), .Q(q5));
  DFFHQx4_ASAP7_75t_R r4 (.CLK(clk), .D(d4), .Q(q4));
  DFFHQx4_ASAP7_75t_R r3 (.CLK(clk), .D(d3), .Q(q3));
  DFFHQx4_ASAP7_75t_R r2 (.CLK(clk), .D(d2), .Q(q2));
  DFFHQx4_ASAP7_75t_R r1 (.CLK(clk), .D(d1), .Q(q1));
  DFFHQx4_ASAP7_75t_R r0 (.CLK(clk), .D(d0), .Q(q0));
endmodule

module ff64 (
  input clk,
  input d0, input d1, input d2, input d3,
  input d4, input d5, input d6, input d7,
  output q0
);
  wire q1, q2, q3, q4, q5, q6, q7;
  ff8 b7 (.clk(clk), .d0(d0), .d1(d1), .d2(d2), .d3(d3), .d4(d4), .d5(d5), .d6(d6), .d7(d7), .q0(q7));
  ff8 b6 (.clk(clk), .d0(d0), .d1(d1), .d2(d2), .d3(d3), .d4(d4), .d5(d5), .d6(d6), .d7(d7), .q0(q6));
  ff8 b5 (.clk(clk), .d0(d0), .d1(d1), .d2(d2), .d3(d3), .d4(d4), .d5(d5), .d6(d6), .d7(d7), .q0(q5));
  ff8 b4 (.clk(clk), .d0(d0), .d1(d1), .d2(d2), .d3(d3), .d4(d4), .d5(d5), .d6(d6), .d7(d7), .q0(q4));
  ff8 b3 (.clk(clk), .d0(d0), .d1(d1), .d2(d2), .d3(d3), .d4(d4), .d5(d5), .d6(d6), .d7(d7), .q0(q3));
  ff8 b2 (.clk(clk), .d0(d0), .d1(d1), .d2(d2), .d3(d3), .d4(d4), .d5(d5), .d6(d6), .d7(d7), .q0(q2));
  ff8 b1 (.clk(clk), .d0(d0), .d1(d1), .d2(d2), .d3(d3), .d4(d4), .d5(d5), .d6(d6), .d7(d7), .q0(q1));
  ff8 b0 (.clk(clk), .d0(d0), .d1(d1), .d2(d2), .d3(d3), .d4(d4), .d5(d5), .d6(d6), .d7(d7), .q0(q0));
endmodule

module top (input clk, input clk_lat, input in, output out);
  wire s0, sl0;
  wire b0, b1, b2, b3, b4, b5, b6, b7;
  wire lb0, lb1, lb2, lb3, lb4, lb5, lb6, lb7;
  wire gq0, gq1, gq2, gq3, gq4;
  wire lat_a_q, lat_b_q, lat_c_q, lat_d_q;
  wire lat_a_c, lat_b_c, lat_c_c, lat_d_c;

  DFFHQx4_ASAP7_75t_R src_ff (.CLK(clk), .D(in), .Q(s0));
  BUFx2_ASAP7_75t_R buf0 (.A(s0), .Y(b0));
  BUFx2_ASAP7_75t_R buf1 (.A(b0), .Y(b1));
  BUFx2_ASAP7_75t_R buf2 (.A(b1), .Y(b2));
  BUFx2_ASAP7_75t_R buf3 (.A(b2), .Y(b3));
  BUFx2_ASAP7_75t_R buf4 (.A(b3), .Y(b4));
  BUFx2_ASAP7_75t_R buf5 (.A(b4), .Y(b5));
  BUFx2_ASAP7_75t_R buf6 (.A(b5), .Y(b6));
  BUFx2_ASAP7_75t_R buf7 (.A(b6), .Y(b7));

  DFFHQx4_ASAP7_75t_R src_lff (.CLK(clk_lat), .D(in), .Q(sl0));
  BUFx2_ASAP7_75t_R lbuf0 (.A(sl0), .Y(lb0));
  BUFx2_ASAP7_75t_R lbuf1 (.A(lb0), .Y(lb1));
  BUFx2_ASAP7_75t_R lbuf2 (.A(lb1), .Y(lb2));
  BUFx2_ASAP7_75t_R lbuf3 (.A(lb2), .Y(lb3));
  BUFx2_ASAP7_75t_R lbuf4 (.A(lb3), .Y(lb4));
  BUFx2_ASAP7_75t_R lbuf5 (.A(lb4), .Y(lb5));
  BUFx2_ASAP7_75t_R lbuf6 (.A(lb5), .Y(lb6));
  BUFx2_ASAP7_75t_R lbuf7 (.A(lb6), .Y(lb7));

  // 264 flip-flops exceed the threshold of 256 endpoints for parallel dispatch.
  ff8 g4 (.clk(clk), .d0(b0), .d1(b1), .d2(b2), .d3(b3), .d4(b4), .d5(b5), .d6(b6), .d7(b7), .q0(gq4));
  ff64 g3 (.clk(clk), .d0(b0), .d1(b1), .d2(b2), .d3(b3), .d4(b4), .d5(b5), .d6(b6), .d7(b7), .q0(gq3));
  ff64 g2 (.clk(clk), .d0(b0), .d1(b1), .d2(b2), .d3(b3), .d4(b4), .d5(b5), .d6(b6), .d7(b7), .q0(gq2));
  ff64 g1 (.clk(clk), .d0(b0), .d1(b1), .d2(b2), .d3(b3), .d4(b4), .d5(b5), .d6(b6), .d7(b7), .q0(gq1));
  ff64 g0 (.clk(clk), .d0(b0), .d1(b1), .d2(b2), .d3(b3), .d4(b4), .d5(b5), .d6(b6), .d7(b7), .q0(gq0));

  // Latches borrow at zero slack. lat_d precedes lat_b to test tie breaks.
  DHLx1_ASAP7_75t_R lat_c (.CLK(clk_lat), .D(lb3), .Q(lat_c_q));
  DFFHQx4_ASAP7_75t_R lat_c_ff (.CLK(clk_lat), .D(lat_c_q), .Q(lat_c_c));
  DHLx1_ASAP7_75t_R lat_a (.CLK(clk_lat), .D(lb5), .Q(lat_a_q));
  DFFHQx4_ASAP7_75t_R lat_a_ff (.CLK(clk_lat), .D(lat_a_q), .Q(lat_a_c));
  DHLx1_ASAP7_75t_R lat_d (.CLK(clk_lat), .D(lb7), .Q(lat_d_q));
  DFFHQx4_ASAP7_75t_R lat_d_ff (.CLK(clk_lat), .D(lat_d_q), .Q(lat_d_c));
  DHLx1_ASAP7_75t_R lat_b (.CLK(clk_lat), .D(lb7), .Q(lat_b_q));
  DFFHQx4_ASAP7_75t_R lat_b_ff (.CLK(clk_lat), .D(lat_b_q), .Q(lat_b_c));

  BUFx2_ASAP7_75t_R out_buf (.A(gq0), .Y(out));
endmodule

module unconst_top (input in, output o0, output o1, output o2, output o3, output o4);
  wire u0, u1, u2, u3;
  BUFx2_ASAP7_75t_R ub0 (.A(in), .Y(u0));
  BUFx2_ASAP7_75t_R ub1 (.A(u0), .Y(u1));
  BUFx2_ASAP7_75t_R ub2 (.A(u1), .Y(u2));
  BUFx2_ASAP7_75t_R ub3 (.A(u2), .Y(u3));
  // o4 precedes o1 with identical arrival to test unconstrained tie breaks.
  BUFx2_ASAP7_75t_R ob4 (.A(u1), .Y(o4));
  BUFx2_ASAP7_75t_R ob0 (.A(u0), .Y(o0));
  BUFx2_ASAP7_75t_R ob1 (.A(u1), .Y(o1));
  BUFx2_ASAP7_75t_R ob2 (.A(u3), .Y(o2));
  BUFx2_ASAP7_75t_R ob3 (.A(u2), .Y(o3));
endmodule
