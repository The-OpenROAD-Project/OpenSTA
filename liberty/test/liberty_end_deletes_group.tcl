# The end visitors of timing, cell, scaled_cell and library groups delete
# the group; LibertyReader::end must not read the group after its visitor.
# A use after free here shows under ASan or valgrind.
source ../../test/helpers.tcl

read_liberty liberty_end_deletes_group.lib

foreach cell_name {INV NAND2 BUF4 BUSPINS} {
  report_lib_cell end_deletes_group/$cell_name
}
