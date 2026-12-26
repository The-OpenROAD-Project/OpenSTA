# Test include_file warning filename and line tracking at include boundaries.
read_liberty liberty_include_file_outer.lib
set names {}
foreach cell [get_lib_cells inc_outer/*] {
  lappend names [get_full_name $cell]
}
foreach name [lsort $names] {
  puts $name
}
