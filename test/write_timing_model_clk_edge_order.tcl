# write_timing_model writes a pin's timing groups in the order the
# clocks were made, not the order of the clock edges' addresses.
#
# out is reached from a register on each of three clocks and in is
# checked against each of them. The clock on ck_a is made first,
# deleted and made again last, so the clocks' order is ck_b, ck_c,
# ck_a. An allocator that gives the new clock the memory of the
# deleted one puts ck_a's edges below or above both of the others,
# whichever way its addresses grow, so the address order is not the
# clocks' order.
#
# Passes by exit status.
source helpers.tcl

read_liberty nangate45/Nangate45_typ.lib
read_verilog write_timing_model_clk_edge_order.v
link_design write_timing_model_clk_edge_order

create_clock -name first -period 2 [get_ports ck_a]
create_clock -name b -period 3 [get_ports ck_b]
create_clock -name c -period 5 [get_ports ck_c]
delete_clock [get_clocks first]
create_clock -name a -period 2 [get_ports ck_a]
set_input_transition 0.05 [all_inputs]

set lib [make_result_file write_timing_model_clk_edge_order.lib]
write_timing_model -library_name top -cell_name top $lib

set f [open $lib]
set text [read $f]
close $f

# The related pins of a pin's timing groups of one timing type, in the
# order they are written.
proc related_pins { text pin type } {
  set pin_text [lindex [split [string map [list "pin(\"$pin\")" \x01] $text] \x01] 1]
  set pin_text [lindex [split [string map {"pin(\"" \x01} $pin_text] \x01] 0]
  set related {}
  foreach timing [lrange [split [string map {"timing()" \x02} $pin_text] \x02] 1 end] {
    if { [regexp "timing_type : $type;" $timing] } {
      regexp {related_pin : "([^"]+)";} $timing ignore pin_name
      lappend related $pin_name
    }
  }
  return $related
}

set failed 0
foreach {pin type} {out rising_edge in setup_rising in hold_rising} {
  set related [related_pins $text $pin $type]
  if { $related ne {ck_b ck_c ck_a} } {
    puts "FAIL: $pin $type groups are from \"$related\", expected \"ck_b ck_c ck_a\""
    set failed 1
  }
}
if { !$failed } {
  puts "pass"
}
exit $failed
