# read_liberty -skip {ccs internal_power}: table delays unchanged, no CCS, no power.
source ../../test/helpers.tcl

# The same library read twice, in full and skipping, one scene each.
set skip_file [make_result_file asap7_ccsn_skip.lib.gz]
file copy -force ../../test/asap7_ccsn.lib.gz $skip_file
read_liberty ../../test/asap7_ccsn.lib.gz
# library already exists
suppress_msg 1140
read_liberty -skip {ccs internal_power} $skip_file
read_verilog ../../dcalc/test/dcalc_ccs_ceff.v
link_design top
read_spef -name spef ../../dcalc/test/dcalc_ccs_ceff.spef
define_scene full -liberty ../../test/asap7_ccsn.lib.gz -spef spef
define_scene skip -liberty $skip_file -spef spef
set_input_transition 20 [all_inputs]

proc path_report { scene } {
  with_output_to_variable report \
    [list report_checks -unconstrained -scenes $scene -fields {slew cap} -digits 3]
  if { ![string match "*u2/Y*" $report] } {
    puts "FAIL: no path in $scene: $report"
  }
  # Compare the paths, not the scene names.
  return [regsub -line {^Corner: .*$} $report ""]
}

# The default delay calculator does not use CCS data.
set full_table [path_report full]
set skip_table [path_report skip]
puts "dmp_ceff_elmore delays equal: [expr {$full_table eq $skip_table}]"

# ccs_ceff uses the table models for a cell without output_current data.
set_delay_calculator ccs_ceff
set full_ccs [path_report full]
set skip_ccs [path_report skip]
puts "ccs_ceff full read differs from table delays: [expr {$full_ccs ne $full_table}]"
puts "ccs_ceff skipping read equals table delays: [expr {$skip_ccs eq $skip_table}]"
set_delay_calculator dmp_ceff_elmore

# Power needs internal power models.
with_output_to_variable power { report_power -scene full }
puts "report_power -scene full reports: [string match "*Total*" $power]"
if { [catch {report_power -scene skip} msg] } {
  puts "report_power -scene skip: [string map [list $skip_file skip.lib.gz] $msg]"
} else {
  puts "FAIL: report_power -scene skip succeeded"
}

# -skip takes only ccs and internal_power.
if { [catch {read_liberty -skip {ccs power} $skip_file} msg] } {
  puts "read_liberty -skip {ccs power}: $msg"
} else {
  puts "FAIL: read_liberty -skip {ccs power} succeeded"
}
