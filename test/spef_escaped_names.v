module sub (A, Y);
  input A;
  output Y;

  BUFx2_ASAP7_75t_R b1 (.A(A), .Y(Y));
endmodule // sub

module top (in1, out);
  input in1;
  output out;
  wire [0:0] c;
  wire \c[0] , \x\y ;

  BUFx2_ASAP7_75t_R \u.1  (.A(in1), .Y(c[0]));
  BUFx2_ASAP7_75t_R u2 (.A(c[0]), .Y(\c[0] ));
  sub \h/1  (.A(\c[0] ), .Y(\x\y ));
  BUFx2_ASAP7_75t_R u3 (.A(\x\y ), .Y(out));
endmodule // top
