# A clock is the counter's only input. No data input seeds its activity.
read_liberty ../../test/nangate45/Nangate45_typ.lib
read_verilog power_vcd_free_run.v
link_design power_vcd_free_run
create_clock -name clk -period 10 [get_ports clk]

# A single annotated register output must also drive its unannotated fanout.
set_power_activity -pins r0/Q -density 0.05 -duty 0.25
foreach pin {r0/Q u0/A u0/ZN} {
  puts "$pin [get_property [get_pins $pin] activity]"
}
unset_power_activity -pins r0/Q

read_saif -scope tb/dut power_vcd_free_run.saif
foreach pin {r0/Q u0/ZN} {
  puts "$pin [get_property [get_pins $pin] activity]"
}

# The zero-delay trace starts at 00 and covers two complete counts.
read_vcd -scope tb/dut power_vcd_free_run.vcd
report_activity_annotation
foreach pin {r0/Q r1/Q u0/ZN u1/Z r0/D r1/D r0/CK} {
  puts "$pin [get_property [get_pins $pin] activity]"
}
report_power
