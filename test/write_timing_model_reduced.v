// write_timing_model -reduced: outputs reached from several inputs.
//  in_slow -> 3 buffers -> and1 -> out_and   the slowest input to out_and
//  in_fast -> and1 -> out_and
//  in_fast -> out_wire                       an input wired to an output
//  in_d -> r1/D, r1/Q -> and2 -> out_mix     a register and an input
//  in_fast -> and2 -> out_mix
//  r2/Q -> out_reg                           clock to output only
// clk reaches the registers through a buffer, so the model has clock
// tree paths. in_fast comes before in_slow in port order, so the slow
// input's arc replaces the fast one's.
module top (clk, in_fast, in_slow, in_d, out_and, out_wire, out_mix, out_reg);
  input clk, in_fast, in_slow, in_d;
  output out_and, out_wire, out_mix, out_reg;
  wire clk_buf, s1, s2, s3, q1;
  BUF_X1 ckbuf (.A(clk), .Z(clk_buf));
  BUF_X1 b1 (.A(in_slow), .Z(s1));
  BUF_X1 b2 (.A(s1), .Z(s2));
  BUF_X1 b3 (.A(s2), .Z(s3));
  AND2_X1 and1 (.A1(s3), .A2(in_fast), .ZN(out_and));
  assign out_wire = in_fast;
  DFF_X1 r1 (.D(in_d), .CK(clk_buf), .Q(q1));
  AND2_X1 and2 (.A1(q1), .A2(in_fast), .ZN(out_mix));
  DFF_X1 r2 (.D(in_d), .CK(clk_buf), .Q(out_reg));
endmodule
