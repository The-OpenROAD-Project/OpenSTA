# write_sdc writes the constraints of each kind sorted by the name of
# their object, so the file is the same from one run to the next. They
# are kept in maps ordered by the address of the object, which depends
# on the allocator and on the order the objects were made in.
# Each kind is set on three objects, not in the order of their names.
source ../../test/helpers.tcl

read_liberty ../../test/nangate45/Nangate45_typ.lib
read_verilog sdc_write_order.v
link_design sdc_write_order

foreach name {z m a} {
  create_clock -name ${name}_clk -period 10 -add [get_ports clk]
}

foreach name {z m a} {
  set_clock_uncertainty 0.1 [get_pins ${name}_reg/CK]

  set_timing_derate -net_delay -early 0.9 [get_nets ${name}_net]
  set_timing_derate -cell_delay -early 0.9 [get_cells ${name}_buf]

  set_voltage 1.1 -object_list [get_nets ${name}_net]

  set_min_pulse_width 0.5 [get_pins ${name}_reg/CK]
  set_min_pulse_width 0.5 [get_cells ${name}_reg]
  set_min_pulse_width 0.5 [get_clocks ${name}_clk]

  set_max_time_borrow 0.2 [get_pins ${name}_reg/D]
  set_max_time_borrow 0.2 [get_cells ${name}_reg]
  set_max_time_borrow 0.2 [get_clocks ${name}_clk]

  set_min_capacitance 0.01 [get_ports ${name}_out]
  set_max_capacitance 0.2 [get_ports ${name}_out]
  set_min_capacitance 0.01 [get_pins ${name}_buf/Z]
  set_max_capacitance 0.2 [get_pins ${name}_buf/Z]
}

foreach lib_cell {BUF_X4 BUF_X1 BUF_X2} {
  set_timing_derate -cell_delay -early 0.9 \
    [get_lib_cells NangateOpenCellLibrary/$lib_cell]
}

set sdc_file [make_result_file sdc_write_order.sdc]
write_sdc -no_timestamp $sdc_file
report_file $sdc_file
