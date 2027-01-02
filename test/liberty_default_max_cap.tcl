# liberty default_max_capacitance applies to output pins without max_capacitance
source helpers.tcl
read_liberty liberty_default_max_cap.lib
read_verilog liberty_default_max_cap.v
link_design top
set_load 0.08 [get_ports out]
report_check_types -max_capacitance -verbose
set_load 0.01 [get_ports out]
report_check_types -min_capacitance -verbose
report_check_types -max_capacitance -min_capacitance
report_check_types -max_capacitance -min_capacitance -violators

proc model_max_cap { model pin } {
  set stream [open $model r]
  set text [read $stream]
  close $stream
  if { [regexp [format {pin\("%s"\) \{[^\}]*?max_capacitance : ([0-9.]+);} $pin] \
          $text ignore limit] } {
    return $limit
  }
  return "none"
}

read_verilog liberty_default_max_cap_model.v
link_design model
set model [make_result_file liberty_default_max_cap_model.lib]
write_timing_model $model
foreach pin {out ft_out} {
  puts "model $pin max_capacitance: [model_max_cap $model $pin]"
}
