module feedthrough(input a, output y);
  assign y = a;
endmodule

module child(input a, output y);
  wire mid;
  wire branch_alias;
  OTD_BUF a_buf (.A(a), .Z(mid));
  OTD_INV inv (.A(mid), .ZN(y));
  feedthrough link_alias (.a(y), .y(branch_alias));
  OTD_BUF alias_load (.A(branch_alias));
endmodule

module otd_write(input clk, a, free_in, en, output y, q, z, highz, multi, mux_q);
  wire y_branch;
  wire gclk;
  wire qn;
  wire muxclk;
  child u_child (.a(a), .y(y_branch));
  OTD_BUF y_buf (.A(y_branch), .Z(y));
  OTD_BUF clk_buf (.A(clk), .Z(gclk));
  OTD_FF reg1 (.CK(gclk), .D(y), .Q(q), .QN(qn));
  OTD_BUF tie (.A(1'b0), .Z(z));
  OTD_TRI tbuf (.A(a), .EN(en), .Z(highz));
  OTD_BUF m1 (.A(a), .Z(multi));
  OTD_BUF m2 (.A(free_in), .Z(multi));
  OTD_MUX mux (.A(clk), .B(a), .S(en), .Z(muxclk));
  OTD_FF mux_reg (.CK(muxclk), .D(y), .Q(mux_q));
endmodule
