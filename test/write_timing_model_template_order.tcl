# write_timing_model names its table templates and gives them their
# load axis in the order of the outputs' names, not the order of their
# pins' addresses.
#
# The outputs a, b and c are driven by cells with the same driver
# template and different load axes, so the first output visited gives
# template_1 its index_1. That must be a, the first by name. The
# netlist makes a's pin between b's and c's, so if pin addresses follow
# the order the pins are made, upwards or downwards, a's is not the
# lowest and visiting outputs in address order gives template_1 the
# axis of b or c.
#
# Passes by exit status.
source helpers.tcl

read_liberty ../examples/nangate45_typ.lib.gz
read_verilog write_timing_model_template_order.v
link_design write_timing_model_template_order
set lib [make_result_file write_timing_model_template_order.lib]
write_timing_model -library_name top -cell_name top $lib

set f [open $lib]
set text [read $f]
close $f

# The first index_1 of a template, or of a pin's first table.
proc first_index_1 { text start } {
  set i [string first $start $text]
  if { $i < 0 } {
    return ""
  }
  if { [regexp -start $i {index_1\("([^"]*)"\)} $text ignore axis] } {
    return $axis
  }
  return ""
}

set template_axis [first_index_1 $text "lu_table_template(template_1)"]
set failed 0
if { [regexp {template_2} $text] } {
  puts "FAIL: expected one table template"
  set failed 1
}
foreach pin {a b c} {
  set axis($pin) [first_index_1 $text "pin(\"$pin\")"]
  if { $axis($pin) eq "" } {
    puts "FAIL: no index_1 for pin $pin"
    set failed 1
  }
}
if { $template_axis ne $axis(a) } {
  puts "FAIL: template_1 index_1 is \"$template_axis\", expected pin a's \"$axis(a)\""
  set failed 1
}
if { !$failed } {
  puts "pass"
}
exit $failed
