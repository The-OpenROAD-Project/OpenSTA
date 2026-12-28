# Verify LibertyReader and LibertyWriter preserve the retention_cell attribute
source "helpers.tcl"
read_liberty liberty_retention_cell.lib
set lib_file [make_result_file "liberty_retention_cell.lib"]
sta::write_liberty [get_libs test_retention_cell] $lib_file
report_file $lib_file
