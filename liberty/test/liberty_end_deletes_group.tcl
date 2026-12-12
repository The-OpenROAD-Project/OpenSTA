# The end visitors of timing, cell, scaled_cell and library groups delete
# the group; LibertyReader::end must not read the group after its visitor.
# A use after free here shows under ASan or valgrind.
source ../../test/helpers.tcl

read_liberty liberty_end_deletes_group.lib

foreach cell_name {INV NAND2 BUF4} {
  set cell [get_lib_cell end_deletes_group/$cell_name]
  set arc_count 0
  foreach arc_set [$cell timing_arc_sets] {
    incr arc_count [llength [$arc_set timing_arcs]]
  }
  puts "$cell_name timing arcs: $arc_count"
}
