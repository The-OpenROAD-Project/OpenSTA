# write_timing_model to a .blib writes the file write_liberty_binary makes of
# the text write_timing_model writes, with write_timing_model recorded as the
# source and no text left behind, and the library read from it matches the
# one read from the text.
source "helpers.tcl"
read_liberty ../examples/nangate45_typ.lib.gz
read_verilog write_timing_model8.v
link_design top
create_clock -name clk -period 10 [get_ports clk]
set_max_delay 3 -from [all_inputs] -to [all_registers]
set_max_delay 4 -from [all_registers] -to [all_outputs]

proc file_bytes { name } {
  set f [open $name rb]
  set bytes [read $f]
  close $f
  return $bytes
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

set text_dir [make_result_file text]
file mkdir $text_dir
# Named so write_liberty_binary records the source write_timing_model does.
set text $text_dir/write_timing_model
set from_text $text_dir/write_timing_model_blib.blib
set direct [make_result_file write_timing_model_blib.blib]
write_timing_model -library_name blib_model $text
write_liberty_binary $text $from_text
write_timing_model -library_name blib_model $direct
puts "source: [dict get [liberty_binary_info $direct] source_file]"
puts "temporary text removed: [expr { ![file exists $direct.tmp] }]"
if { [file_bytes $direct] eq [file_bytes $from_text] } {
  puts "direct .blib matches write_liberty_binary of the text"
} else {
  puts "direct .blib differs from write_liberty_binary of the text"
}

# write_timing_model left blib_model loaded, so both reads make a second one.
suppress_msg 1140
set text_dump [make_result_file write_timing_model_blib_text.lib]
set blib_dump [make_result_file write_timing_model_blib_blib.lib]
sta::write_liberty_cmd [read_liberty_new $text] $text_dump
sta::write_liberty_cmd [read_liberty_new $direct] $blib_dump
diff_files $text_dump $blib_dump
