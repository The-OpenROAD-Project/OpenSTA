# write_timing_model names its table templates by the outputs' names,
# not by the order their pins were made. Two netlists that differ only
# in the order of the output ports in the module header give the same
# templates and the same timing on every pin. The outputs are driven by
# cells with different load axes, so the first output visited decides
# template_1's index_1.
#
# Passes by exit status.
source helpers.tcl

read_liberty ../examples/nangate45_typ.lib.gz

proc write_netlist { file module outputs } {
  set f [open $file w]
  puts $f "module $module (a, [join $outputs {, }]);"
  puts $f "  input a;"
  puts $f "  output y, z;"
  puts $f "  BUF_X4 u1 (.A(a), .Z(y));"
  puts $f "  BUF_X1 u2 (.A(a), .Z(z));"
  puts $f "endmodule"
  close $f
}

# The model's text outside the pin groups, and each pin group by name.
proc model_parts { lib_file } {
  set f [open $lib_file]
  set text [read $f]
  close $f
  set outside ""
  set pins [dict create]
  set pin ""
  foreach line [split $text "\n"] {
    if { $pin eq "" && [regexp {^    pin\("([^"]+)"\) \{$} $line ignore name] } {
      set pin $name
      dict set pins $pin ""
    }
    if { $pin eq "" } {
      append outside "$line\n"
    } else {
      dict append pins $pin "$line\n"
      if { $line eq "    \}" } {
        set pin ""
      }
    }
  }
  return [list $outside $pins]
}

set parts {}
foreach {name outputs} {yz {y z} zy {z y}} {
  set verilog [make_result_file write_timing_model_template_order_$name.v]
  write_netlist $verilog top_$name $outputs
  read_verilog $verilog
  link_design top_$name
  set lib [make_result_file write_timing_model_template_order_$name.lib]
  write_timing_model -library_name top -cell_name top $lib
  lappend parts [model_parts $lib]
}

lassign $parts yz zy
lassign $yz yz_outside yz_pins
lassign $zy zy_outside zy_pins
set failed 0
if { [dict size $yz_pins] != 3 } {
  puts "FAIL: expected pins a, y and z, got [dict keys $yz_pins]"
  set failed 1
}
if { $yz_outside ne $zy_outside } {
  puts "FAIL: the models differ outside their pins:\n$yz_outside---\n$zy_outside"
  set failed 1
}
foreach pin [lsort [dict keys $yz_pins]] {
  if { ![dict exists $zy_pins $pin]
       || [dict get $yz_pins $pin] ne [dict get $zy_pins $pin] } {
    puts "FAIL: pin $pin differs between the two port orders"
    set failed 1
  }
}
if { !$failed } {
  puts "pass"
}
exit $failed
