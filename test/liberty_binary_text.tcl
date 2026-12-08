# write_liberty_text of a .blib is the library: the library read from the
# text it writes matches the library read from the source .lib.
source helpers.tcl

# Relative, so the "library already exists" warnings are reproducible.
proc result_file { name } {
  file mkdir results
  return results/$name
}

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

proc check_text_equiv { lib_file } {
  set stem [file rootname [file rootname [file tail $lib_file]]]
  set text_dump [result_file ${stem}_text_dump.lib]
  set round_dump [result_file ${stem}_round_dump.lib]
  file mkdir results
  set blib_file results/${stem}_text.blib
  set round_file results/${stem}_round.lib

  set text_lib [read_liberty_new $lib_file]
  sta::write_liberty_cmd $text_lib $text_dump

  write_liberty_binary $lib_file $blib_file
  write_liberty_text $blib_file $round_file
  set round_lib [read_liberty_new $round_file]
  sta::write_liberty_cmd $round_lib $round_dump

  puts "[get_name $text_lib]: [file tail $lib_file] vs $round_file"
  diff_files $text_dump $round_dump
}

check_text_equiv liberty_latch3.lib
check_text_equiv liberty_retain.lib
check_text_equiv non_seq_timing.lib
check_text_equiv asap7_small.lib.gz
check_text_equiv liberty_filter.lib
