module sdf_write_cond_order (A0, A1, S, X);
  input A0;
  input A1;
  input S;
  output X;
  sg13g2_mux2_1 u_mux (.A0(A0), .A1(A1), .S(S), .X(X));
endmodule
