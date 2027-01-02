# TimingArc CCS waveform queries before any delay calculation has built
# the voltage waveforms.
read_liberty ../../test/asap7_small.lib.gz
set cell [get_lib_cell asap7_small/INVx2_ASAP7_75t_R]
foreach arc [[lindex [$cell timing_arc_sets] 0] timing_arcs] {
  set slew 2e-11
  set cap 1e-15
  puts "[[$arc from] name] [$arc from_edge_name] -> [[$arc to] name] [$arc to_edge_name]"
  puts [format " final_resistance %.4g" [$arc final_resistance]]
  puts [format " time_voltage %.4g" [$arc time_voltage $slew $cap 3e-11]]
  puts [format " time_current %.4g" [$arc time_current $slew $cap 3e-11]]
  puts [format " voltage_time %.4g" [$arc voltage_time $slew $cap 0.35]]
  puts [format " voltage_current %.4g" [$arc voltage_current $slew $cap 0.35]]
  puts " voltage_waveform [llength [$arc voltage_waveform $slew $cap]]"
  puts " voltage_waveform_raw [llength [$arc voltage_waveform_raw $slew $cap]]"
  puts " current_waveform [llength [$arc current_waveform $slew $cap]]"
  puts " current_waveform_raw [llength [$arc current_waveform_raw $slew $cap]]"
  puts " voltage_current_waveform [llength [$arc voltage_current_waveform $slew $cap]]"
}
