# replace_cell between cells with non-equivalent timing arcs preserves Sim arc annotations
read_liberty replace_cell_sim_arcs.lib
read_verilog replace_cell_sim_arcs.v
link_design top

create_clock -name vclk -period 1
set_input_delay -clock vclk -rise 0.5 [get_ports a]
set_input_delay -clock vclk -fall 0.1 [get_ports a]
set_output_delay -clock vclk 0 [get_ports y]

set y [get_pins u1/Y]
proc y_fall { tag } {
  global y
  puts [format "%-36s u1/Y fall arrival %.3f" $tag \
          [get_property $y arrival_max_fall]]
}

puts "equiv_cells [sta::equiv_cells [get_lib_cells XOR2_COND] [get_lib_cells XOR2_PLAIN]] equiv_cell_timing_arcs [sta::equiv_cell_timing_arcs [get_lib_cells XOR2_COND] [get_lib_cells XOR2_PLAIN]]"
y_fall "XOR2_COND"
replace_cell u1 [get_lib_cells XOR2_PLAIN]
y_fall "XOR2_PLAIN"
replace_cell u1 [get_lib_cells XOR2_COND]
y_fall "XOR2_COND again"
set_case_analysis 0 [get_pins u1/B]
unset_case_analysis [get_pins u1/B]
y_fall "after case analysis reset"
