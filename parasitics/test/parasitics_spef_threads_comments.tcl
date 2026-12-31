# threaded read_spef with comments, quoted strings and syntax errors
source ../../test/helpers.tcl
read_liberty ../../test/sky130hd/sky130_fd_sc_hd__tt_025C_1v80.lib
read_verilog ../../examples/gcd_sky130hd.v.gz
link_design gcd
read_sdc ../../examples/gcd_sky130hd.sdc
set_propagated_clock [all_clocks]

set stream [open ../../examples/gcd_sky130hd.spef.gz rb]
zlib push gunzip $stream
set spef_text [read $stream]
close $stream

proc spef_reports { threads spef } {
  sta::set_thread_count $threads
  sta::delete_parasitics
  sta::redirect_string_begin
  if { [catch {read_spef $spef} msg] } {
    puts "read_spef failed: $msg"
  }
  report_parasitic_annotation -report_unannotated
  set net_names {}
  foreach net [get_nets *] {
    lappend net_names [get_full_name $net]
  }
  foreach net_name [lsort $net_names] {
    report_net -digits 6 $net_name
  }
  report_checks -path_delay min_max -group_path_count 10 -digits 6
  return [sta::redirect_string_end]
}

# Write the gcd SPEF with the first match of pattern replaced.
proc write_variant { name pattern replacement } {
  global spef_text
  set first [string first $pattern $spef_text]
  if { $first == -1 } {
    error "$pattern not found"
  }
  set last [expr $first + [string length $pattern] - 1]
  set text [string replace $spef_text $first $last $replacement]
  set spef [make_result_file parasitics_spef_threads_$name.spef]
  set stream [open $spef w]
  puts -nonewline $stream $text
  close $stream
  return $spef
}

set fake_nets "\n*D_NET fake 1.0\n*CONN\n*END\n\"*D_NET quoted 1.0\n"
set string_nets "flow\n*D_NET fake 1.0\n*CONN\n*END\n"
set long_comment "/* mid file[string repeat $fake_nets 400] */"
# The first net ends with "32.1327 \n*END" and the next net starts
# with "*D_NET *2".
set variants [list \
  end_comment "\n*END\n" "\n*END/* c$fake_nets*/\n" \
  number_comment "32.1327 " "32.1327/* c$fake_nets*/ " \
  name_comment "*I *505:D I" "*I *505:D/* c$fake_nets*/ I" \
  adjacent_comments "\n*END\n" "\n*END\n/* a *//* c$fake_nets*/\n" \
  header_string "\"PIN_CAP NONE\"" "\"PIN_CAP NONE\" \"$string_nets\"" \
  mid_comment "\n*D_NET *150 " "\n$long_comment\n*D_NET *150 " \
  mid_error "\n*D_NET *200 " "\n*D_NET *200 *CONN *CONN " \
]

set report_ref [spef_reports 1 ../../examples/gcd_sky130hd.spef.gz]
foreach {name pattern replacement} $variants {
  set spef [write_variant $name $pattern $replacement]
  set report1 [spef_reports 1 $spef]
  set report4 [spef_reports 4 $spef]
  set result $name
  if { $report1 == $report_ref } {
    append result ": matches original"
  }
  if { $report1 == $report4 } {
    append result ": threaded matches"
  } else {
    append result ": threaded differs"
  }
  puts $result
  foreach line [split $report4 "\n"] {
    if { [string match "read_spef failed:*" $line] } {
      regsub {[^ ]*/parasitics_spef_threads_} $line {} line
      puts "  $line"
    }
  }
}
