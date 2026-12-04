module otd_sink(input a, output y);
  OTD_BUF cell1 (.A(a), .Z(y));
endmodule

module otd_measurements(input [1:0] data, output y, multi);
  wire mid;
  wire undriven;
  OTD_BUF first (.A(data[0]), .Z(mid));
  OTD_BUF last (.A(mid), .Z(y));
  OTD_BUF m1 (.A(data[0]), .Z(multi));
  OTD_BUF m2 (.A(data[1]), .Z(multi));
  otd_sink sink (.a(undriven));
endmodule
