// Ports, nets and instances are declared in an order that is not the
// order of their names.
module sdc_write_order (clk, z_in, m_in, a_in, z_out, m_out, a_out);
  input clk, z_in, m_in, a_in;
  output z_out, m_out, a_out;
  wire z_net, m_net, a_net;

  BUF_X1 z_buf (.A(z_in), .Z(z_net));
  BUF_X2 m_buf (.A(m_in), .Z(m_net));
  BUF_X4 a_buf (.A(a_in), .Z(a_net));
  DFF_X1 z_reg (.D(z_net), .CK(clk), .Q(z_out));
  DFF_X1 m_reg (.D(m_net), .CK(clk), .Q(m_out));
  DFF_X1 a_reg (.D(a_net), .CK(clk), .Q(a_out));
endmodule
