# ccs_ceff and prima stop with an error on a CCS library whose VDD is 0.
source ../../test/helpers.tcl
set stream [open ../../test/asap7_small.lib.gz rb]
set text [zlib gunzip [read $stream]]
close $stream
if { [string first "voltage_map (VDD, 0.7);" $text] < 0 } {
  error "asap7_small.lib.gz has no VDD of 0.7"
}
set text [string map {"voltage_map (VDD, 0.7);" "voltage_map (VDD, 0);"} $text]
set lib [make_result_file asap7_small_vdd_zero.lib]
set stream [open $lib w]
puts -nonewline $stream $text
close $stream
read_liberty $lib
read_verilog dcalc_ccs_ceff_inv.v
link_design top
read_spef -name spef dcalc_ccs_ceff_inv.spef
define_scene s1 -liberty $lib -spef spef
set_input_transition 20 [all_inputs]
foreach calc {ccs_ceff prima} {
  set_delay_calculator $calc
  if { [catch {report_checks -unconstrained -scenes s1} msg] } {
    puts "$calc: $msg"
  } else {
    puts "$calc: no error"
  }
}
