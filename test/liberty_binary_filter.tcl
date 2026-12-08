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

catch { read_liberty -filter timing liberty_filter.lib } result
puts $result
