# read_liberty -filter and write_liberty_text -filter keep the same view
# of a library, from text and from binary liberty.
source helpers.tcl

# Relative, so the "library already exists" warnings are reproducible.
proc result_file { name } {
  file mkdir results
  return results/$name
}

proc read_liberty_new { args } {
  set before [get_libs -quiet *]
  read_liberty {*}$args
  foreach lib [get_libs *] {
    if { $lib ni $before } {
      return $lib
    }
  }
  error "no library read from $args"
}

file mkdir results
set blib results/liberty_filter.blib
write_liberty_binary liberty_filter.lib $blib

foreach filter {drive interface} {
  set from_text [result_file liberty_filter_${filter}.lib]
  set from_blib [result_file liberty_filter_${filter}_blib.lib]
  write_liberty_text -filter $filter liberty_filter.lib $from_text
  write_liberty_text -filter $filter $blib $from_blib
  puts "$filter view:"
  report_file $from_text
  puts "$filter view from text vs binary liberty:"
  diff_files $from_text $from_blib

  # The library read with -filter is the library read from the view.
  set view_dump [result_file liberty_filter_${filter}_view_dump.lib]
  set read_dump [result_file liberty_filter_${filter}_read_dump.lib]
  set blib_dump [result_file liberty_filter_${filter}_blib_dump.lib]
  sta::write_liberty_cmd [read_liberty_new $from_text] $view_dump
  sta::write_liberty_cmd [read_liberty_new -filter $filter liberty_filter.lib] \
    $read_dump
  sta::write_liberty_cmd [read_liberty_new -filter $filter $blib] $blib_dump
  puts "read_liberty -filter $filter vs the view:"
  diff_files $view_dump $read_dump
  puts "read_liberty -filter $filter of binary liberty vs the view:"
  diff_files $view_dump $blib_dump
}

# Defines, an empty string and a quoted variable name are written as
# parsed, from text and from binary liberty.
set full_text [result_file liberty_filter_full.lib]
set full_blib [result_file liberty_filter_full_blib.lib]
write_liberty_text liberty_filter.lib $full_text
write_liberty_text $blib $full_blib
puts "full view from text vs binary liberty:"
diff_files $full_text $full_blib
set stream [open $full_text r]
foreach line [split [read $stream] "\n"] {
  if { [regexp {define|"k process note"|date|cell_note} $line] } {
    puts $line
  }
}
close $stream
set full_dump [result_file liberty_filter_full_dump.lib]
sta::write_liberty_cmd [read_liberty_new $full_text] $full_dump
puts "full view reads back"

# A file whose root group is one a filter drops or holds is kept.
foreach {filter root} {interface internal_power drive timing} {
  set root_file [result_file liberty_filter_root_$root.lib]
  set stream [open $root_file w]
  puts $stream "$root () {\n  timing_type : combinational;\n}"
  close $stream
  set root_text [result_file liberty_filter_root_${root}_$filter.lib]
  write_liberty_text -filter $filter $root_file $root_text
  puts "$filter view of a $root root group:"
  report_file $root_text
}

catch { read_liberty -filter timing liberty_filter.lib } result
puts $result
