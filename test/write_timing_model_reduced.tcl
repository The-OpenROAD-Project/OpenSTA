# write_timing_model -reduced keeps one input to output arc per output,
# from the input with the largest delay to it, and every pin, check,
# clock to output arc and clock tree path of the full model, also when
# it writes a .blib.
#
# Passes by exit status.
source helpers.tcl

proc read_file { name } {
  set in [open $name r]
  set text [read $in]
  close $in
  return $text
}

# Each pin("name") group's timing() groups, as "related_pin timing_type".
proc model_arcs { lib_file } {
  set text [read_file $lib_file]
  set arcs [dict create]
  foreach pin_text [lrange [split [string map {"pin(\"" \x01} $text] \x01] 1 end] {
    regexp {^([^"]+)"} $pin_text ignore pin
    dict set arcs $pin {}
    foreach timing [lrange [split [string map {"timing()" \x02} $pin_text] \x02] 1 end] {
      set related ""
      regexp {related_pin : "([^"]+)";} $timing ignore related
      set type combinational
      regexp {timing_type : ([a-z_]+);} $timing ignore type
      dict lappend arcs $pin "$related $type"
    }
  }
  return $arcs
}

proc combinational { pin_arcs } {
  return [lsearch -all -inline -glob $pin_arcs "* combinational"]
}

proc not_combinational { pin_arcs } {
  return [lsort [lsearch -all -inline -not -glob $pin_arcs "* combinational"]]
}

set failed 0
proc fail { msg } {
  puts "FAIL: $msg"
  set ::failed 1
}

read_liberty ../examples/nangate45_typ.lib.gz
read_verilog write_timing_model_reduced.v
link_design top
create_clock -name clk -period 10 [get_ports clk]
set_propagated_clock [all_clocks]
set_input_transition 0.05 [all_inputs]

set full [make_result_file write_timing_model_reduced_full.lib]
set reduced [make_result_file write_timing_model_reduced.lib]
set reduced_blib [make_result_file write_timing_model_reduced.blib]
write_timing_model -library_name full -cell_name full $full
write_timing_model -library_name reduced -cell_name reduced -reduced $reduced
write_timing_model -library_name reduced -cell_name reduced -reduced $reduced_blib
set full_arcs [model_arcs $full]
set reduced_arcs [model_arcs $reduced]

if { [lsort [dict keys $full_arcs]] ne [lsort [dict keys $reduced_arcs]] } {
  fail "pins [dict keys $reduced_arcs], not [dict keys $full_arcs]"
}
dict for {pin pin_arcs} $full_arcs {
  if { [dict exists $reduced_arcs $pin] } {
    set reduced_pin_arcs [dict get $reduced_arcs $pin]
    if { [not_combinational $pin_arcs] ne [not_combinational $reduced_pin_arcs] } {
      fail "$pin has [not_combinational $reduced_pin_arcs],\
            not [not_combinational $pin_arcs]"
    }
    set full_count [llength [combinational $pin_arcs]]
    set reduced_count [llength [combinational $reduced_pin_arcs]]
    if { $reduced_count != min($full_count, 1) } {
      fail "$pin has $reduced_count combinational arcs, full model $full_count"
    }
  }
}

# The design must exercise what is checked.
foreach {pin arc} {out_and "in_slow combinational"
                   out_and "in_fast combinational"
                   out_mix "in_fast combinational"
                   out_mix "clk rising_edge"
                   out_reg "clk rising_edge"
                   in_d "clk setup_rising"
                   in_d "clk hold_rising"
                   clk " min_clock_tree_path"
                   clk " max_clock_tree_path"} {
  if { [lsearch -exact [dict get $full_arcs $pin] $arc] < 0 } {
    fail "full model has no $arc arc on $pin"
  }
}
foreach {pin arc} {out_and "in_slow combinational"
                   out_wire "in_fast combinational"
                   out_mix "in_fast combinational"} {
  if { [combinational [dict get $reduced_arcs $pin]] ne [list $arc] } {
    fail "reduced model arcs to $pin are\
          [combinational [dict get $reduced_arcs $pin]], not $arc"
  }
}

# The .blib holds the same model as the text.
proc read_liberty_new { lib_file } {
  set before [get_libs -quiet *]
  read_liberty $lib_file
  foreach lib [get_libs *] {
    if { $lib ni $before } {
      return $lib
    }
  }
  error "no library read from $lib_file"
}

# write_timing_model left its libraries loaded, so each read makes a
# second one.
suppress_msg 1140
set text_dump [make_result_file write_timing_model_reduced_text.lib]
set blib_dump [make_result_file write_timing_model_reduced_blib.lib]
sta::write_liberty_cmd [read_liberty_new $reduced] $text_dump
sta::write_liberty_cmd [read_liberty_new $reduced_blib] $blib_dump
if { [read_file $text_dump] ne [read_file $blib_dump] } {
  fail "the reduced .blib differs from the reduced text"
}

# Each combinational timing() group's related pin and delay tables on
# pin_name, as "related_pin cell_rise" and "related_pin cell_fall".
proc pin_delay_tables { lib_file pin_name } {
  set text [read_file $lib_file]
  set tables {}
  foreach pin_text [lrange [split [string map {"pin(\"" \x01} $text] \x01] 1 end] {
    regexp {^([^"]+)"} $pin_text ignore pin
    if { $pin eq $pin_name } {
      foreach timing [lrange [split [string map {"timing()" \x02} $pin_text] \x02] 1 end] {
        if { [regexp {timing_type : ([a-z_]+);} $timing ignore type]
             && $type ne "combinational" } {
          continue
        }
        regexp {related_pin : "([^"]+)";} $timing ignore related
        foreach table {cell_rise cell_fall} {
          if { [string first "$table\(" $timing] >= 0 } {
            lappend tables "$related $table"
          }
        }
      }
    }
  }
  return [lsort $tables]
}

# An output whose slowest input reaches it on one transition only keeps
# its drive on both: with in_slow falling only, the reduced model keeps
# in_slow's fall arc to out_and and in_fast's rise arc.
set_false_path -rise_from [get_ports in_slow]
set one_edge_full [make_result_file write_timing_model_reduced_one_edge_full.lib]
set one_edge [make_result_file write_timing_model_reduced_one_edge.lib]
write_timing_model -library_name one_edge_full -cell_name one_edge_full $one_edge_full
write_timing_model -library_name one_edge -cell_name one_edge -reduced $one_edge
set full_tables [pin_delay_tables $one_edge_full out_and]
if { $full_tables ne {{in_fast cell_fall} {in_fast cell_rise} {in_slow cell_fall}} } {
  fail "full model with in_slow falling only has $full_tables on out_and"
}
set reduced_tables [pin_delay_tables $one_edge out_and]
if { $reduced_tables ne {{in_fast cell_rise} {in_slow cell_fall}} } {
  fail "reduced model with in_slow falling only has $reduced_tables on out_and,\
        not {in_fast cell_rise} {in_slow cell_fall}"
}

exit $failed
