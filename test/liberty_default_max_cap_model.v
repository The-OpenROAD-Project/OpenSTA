module model(in, ft_in, out, ft_out);
  input in;
  input ft_in;
  output out;
  output ft_out;
  BUFL u1 (.A(in), .Y(out));
  BUF u2 (.A(out), .Y());
  BUF u3 (.A(ft_in), .Y());
  assign ft_out = ft_in;
endmodule
