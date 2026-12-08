# Generators for write_timing_model tests of blocks where every input
# reaches every output.

# A NAND/NOR tree reduces in0..in<n_in-1> to one net that buffers or
# inverters of several strengths drive to out0..out<n_out-1>. A flop
# on the tree gives the model setup, hold and clock arcs.
proc write_wide_verilog { file n_in n_out } {
  set f [open $file w]
  set ports {clk}
  for {set i 0} {$i < $n_in} {incr i} { lappend ports in$i }
  for {set j 0} {$j < $n_out} {incr j} { lappend ports out$j }
  lappend ports q
  puts $f "module wide ([join $ports {, }]);"
  puts $f "  input clk;"
  for {set i 0} {$i < $n_in} {incr i} { puts $f "  input in$i;" }
  for {set j 0} {$j < $n_out} {incr j} { puts $f "  output out$j;" }
  puts $f "  output q;"
  set level {}
  for {set i 0} {$i < $n_in} {incr i} { lappend level in$i }
  set g 0
  while {[llength $level] > 1} {
    set next {}
    foreach {a b} $level {
      if {$b eq ""} {
        lappend next $a
        continue
      }
      puts $f "  wire n$g;"
      set cell [expr {$g % 2 ? "NAND2_X1" : "NOR2_X1"}]
      puts $f "  $cell g$g (.A1($a), .A2($b), .ZN(n$g));"
      lappend next n$g
      incr g
    }
    set level $next
  }
  set root [lindex $level 0]
  set drivers {{BUF_X1 Z} {BUF_X2 Z} {INV_X1 ZN} {BUF_X4 Z} {INV_X2 ZN}}
  for {set j 0} {$j < $n_out} {incr j} {
    lassign [lindex $drivers [expr {$j % [llength $drivers]}]] cell z
    puts $f "  $cell o$j (.A($root), .$z\(out$j));"
  }
  puts $f "  DFF_X1 r (.D($root), .CK(clk), .Q(q));"
  puts $f "endmodule"
  close $f
}

# A top that instantiates cells cell1 and cell2, both with the ports of
# write_wide_verilog, on shared inputs. cell1's outputs are a<j>, cell2's
# b<j>.
proc write_wide_pair_verilog { file n_in n_out cell1 cell2 } {
  set f [open $file w]
  set ports {clk}
  for {set i 0} {$i < $n_in} {incr i} { lappend ports in$i }
  for {set j 0} {$j < $n_out} {incr j} { lappend ports a$j b$j }
  lappend ports qa qb
  puts $f "module pair ([join $ports {, }]);"
  puts $f "  input clk;"
  for {set i 0} {$i < $n_in} {incr i} { puts $f "  input in$i;" }
  for {set j 0} {$j < $n_out} {incr j} { puts $f "  output a$j, b$j;" }
  puts $f "  output qa, qb;"
  foreach cell [list $cell1 $cell2] inst {u1 u2} prefix {a b} {
    set conns [list ".clk(clk)" ".q(q$prefix)"]
    for {set i 0} {$i < $n_in} {incr i} { lappend conns ".in$i\(in$i)" }
    for {set j 0} {$j < $n_out} {incr j} { lappend conns ".out$j\($prefix$j)" }
    puts $f "  $cell $inst ([join $conns {, }]);"
  }
  puts $f "endmodule"
  close $f
}

# Run body in the caller's scope with its output in var_name.
proc capture_output { var_name body } {
  upvar 1 $var_name var
  sta::redirect_string_begin
  set code [catch { uplevel 1 $body } result]
  set var [sta::redirect_string_end]
  if { $code } {
    error $result
  }
}

# write_timing_model makes the model's library, so a model is read back
# under another library name.
proc rename_library { lib_file lib_name } {
  set in [open $lib_file r]
  set text [read $in]
  close $in
  regsub {library[[:space:]]*\([^)]+\)} $text "library ($lib_name)" text
  set out [open $lib_file w]
  puts -nonewline $out $text
  close $out
}
