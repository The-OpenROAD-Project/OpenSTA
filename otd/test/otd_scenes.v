module otd_scenes(input a, b, c, corner_in, output y, corner_out);
  OTD_OR4 reconvergent (.A1(a), .A2(b), .A3(c), .A4(y), .ZN(y));
  OTD_BUF corner_buf (.A(corner_in), .Z(corner_out));
endmodule
