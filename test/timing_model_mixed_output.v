// out mixes a register (ff1/Q) with an input (in_last) in one cone,
// and in_last also reaches a latch. in_last is the last input port.
// ff2 is on the inverted clk, so in_a has setup/hold checks on both
// edges of clk; ff3 is on a second clock. io is a bidirect port that
// meets in_a at out_io.
module timing_model_mixed_output (clk, clk2, in_a, in_b, io, out, out2,
                                  out_io, out_lat, in_last);
  input clk, clk2, in_a, in_b, in_last;
  inout io;
  output out, out2, out_io, out_lat;
  wire clk_n, q1, q2, q3;

  INV_X1 ckinv (.A(clk), .ZN(clk_n));
  DFF_X1 ff1 (.D(in_a), .CK(clk), .Q(q1));
  DFF_X1 ff2 (.D(in_a), .CK(clk_n), .Q(q2));
  DFF_X1 ff3 (.D(in_b), .CK(clk2), .Q(q3));
  AND2_X1 and1 (.A1(q1), .A2(in_last), .ZN(out));
  AND2_X1 and2 (.A1(q2), .A2(q3), .ZN(out2));
  TBUF_X1 iodrv (.A(q2), .EN(in_b), .Z(io));
  AND2_X1 and3 (.A1(io), .A2(in_a), .ZN(out_io));
  DLH_X1 lat (.D(in_last), .G(clk), .Q(out_lat));
endmodule
