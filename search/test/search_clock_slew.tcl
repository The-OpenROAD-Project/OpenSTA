# Test that set_clock_transition and unset_clock_transition after delay
# calculation invalidate cached ideal-clock register and check delays.
read_liberty ../../test/nangate45/Nangate45_typ.lib

proc snap_buffered {} {
  return [list \
    [get_property [get_pins r1/Q] arrival_max_rise] \
    [get_property [get_pins r3/D] slack_max] \
    [get_property [get_pins r3/D] slack_min] \
    [get_property [get_pins icg/E] slack_max]]
}

proc check_eq { label got want } {
  if { $got eq $want } {
    puts "PASS: $label"
  } else {
    puts "FAIL: $label got=$got want=$want"
    exit 1
  }
}

# Buffered ideal clock: fresh reference with slew set before delay calc.
read_verilog search_ideal_clk_requireds.v
link_design search_ideal_clk_requireds
create_clock -name clk -period 10 [get_ports clk]
set_clock_transition 0.5 [get_clocks clk]
set buf_fresh [snap_buffered]

# Buffered ideal clock: query before set and before unset.
read_verilog search_ideal_clk_requireds.v
link_design search_ideal_clk_requireds
create_clock -name clk -period 10 [get_ports clk]
set buf_zero [snap_buffered]
if { $buf_zero eq $buf_fresh } {
  puts "FAIL: buffered slew had no effect"
  exit 1
}
puts "--- buffered set_clock_transition ---"
sta::set_debug delay_calc 1
set_clock_transition 0.5 [get_clocks clk]
sta::set_debug delay_calc 0
check_eq "buffered set matches fresh" [snap_buffered] $buf_fresh
report_check_types -min_pulse_width -digits 4

unset_clock_transition [get_clocks clk]
check_eq "buffered unset matches zero" [snap_buffered] $buf_zero

# Virtual clock: unset_clock_transition does not invalidate delays.
create_clock -name vclk -period 10
puts "--- virtual unset_clock_transition ---"
sta::set_debug delay_calc 1
unset_clock_transition [get_clocks vclk]
sta::set_debug delay_calc 0

# Propagated clock on a driven port ignores set_clock_transition.
set_propagated_clock [get_clocks clk]
set prop_zero [snap_buffered]
set_clock_transition 0.5 [get_clocks clk]
check_eq "propagated set unchanged" [snap_buffered] $prop_zero

# Generated clock on an internal driver pin (no downstream clock buffers).
proc snap_genclk {} {
  return [list \
    [get_property [get_pins reg2/D] slack_max] \
    [get_property [get_pins reg2/D] slack_min]]
}

read_verilog search_genclk.v
link_design search_genclk
create_clock -name clk -period 10 [get_ports clk]
create_generated_clock -name gclk -source [get_ports clk] -divide_by 2 \
  [get_pins div_reg/Q]
set_clock_transition 0.5 [get_clocks gclk]
set gen_fresh [snap_genclk]

read_verilog search_genclk.v
link_design search_genclk
create_clock -name clk -period 10 [get_ports clk]
create_generated_clock -name gclk -source [get_ports clk] -divide_by 2 \
  [get_pins div_reg/Q]
set gen_zero [snap_genclk]
if { $gen_zero eq $gen_fresh } {
  puts "FAIL: generated clock slew had no effect"
  exit 1
}
set_clock_transition 0.5 [get_clocks gclk]
check_eq "genclk set matches fresh" [snap_genclk] $gen_fresh
unset_clock_transition [get_clocks gclk]
check_eq "genclk unset matches zero" [snap_genclk] $gen_zero
