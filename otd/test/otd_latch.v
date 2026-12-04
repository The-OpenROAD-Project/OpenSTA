module otd_latch(input clk, data_in, output y);
  wire q;
  OTD_LATCH latch1 (.D(data_in), .G(clk), .Q(q));
  OTD_LATCH latch2 (.D(q), .G(clk), .Q(y));
endmodule
