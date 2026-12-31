// The outputs a, b and c share one driver template, Timing_7_7, but
// each driver has its own load axis. a comes first by name and is
// neither the first nor the last port in the header, so its pin is
// made neither first nor last.
module write_timing_model_template_order (in, b, a, c);
  input in;
  output a, b, c;
  BUF_X2 u_a (.A(in), .Z(a));
  BUF_X1 u_b (.A(in), .Z(b));
  BUF_X4 u_c (.A(in), .Z(c));
endmodule
