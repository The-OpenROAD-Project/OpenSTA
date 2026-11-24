# Check OTD export scope, window selection, and measurement omission.
source ../../test/helpers.tcl
read_liberty otd_fixture.lib
read_verilog otd_write.v
link_design otd_write
create_clock -name ref -period 2
set_input_delay -clock ref 0.5 [get_ports a]
set_input_transition 0.1 [get_ports a]

set filename [make_result_file otd_scope.otd]
write_otd -objects both -coverage windowed -arcs none -window_fields arrival \
  -no_timestamp $filename
set stream [open $filename r]
set data [read $stream]
close $stream
set scope {export_scope views=nets,pins selection=windowed}
append scope { window_sites=net_driver,pin_sink slew=omitted arcs=none}
if {[string first "$scope\n" $data] < 0} {
  error "Expected interoperable coverage metadata"
}
set options {writer_options digits=4 objects=both coverage=windowed}
append options { arcs=none window_fields=arrival measurements=off}
if {[string first "$options\n" $data] < 0} {
  error "Expected effective OpenSTA export settings"
}
if {[regexp -line {^a |^slew_thresholds } $data]} {
  error "Expected no arc observations or slew threshold metadata"
}
set prior ""
set windows 0
foreach line [split $data "\n"] {
  set type [lindex $line 0]
  if {$prior eq "object" && $type ne "w"} {
    error "Found an object with no timing window"
  }
  if {$prior eq "instance" && $type ne "p"} {
    error "Found an empty instance group"
  }
  set prior ""
  switch $type {
    n - p {set prior object}
    i {set prior instance}
    w {
      incr windows
      if {[lrange $line 8 11] ne "- - - -"} {
        error "The four positional slew fields must be present and unspecified"
      }
    }
  }
}
if {$windows == 0} {
  error "Expected some arrival windows"
}

write_otd -objects pins -window_fields none -no_timestamp $filename
set stream [open $filename r]
set data [read $stream]
close $stream
if {![regexp -line {^export_scope views=pins window_sites=none arcs=none$} $data]
    || ![regexp -line {^end 0 [1-9][0-9]* 0$} $data]
    || [regexp -line {^[nwa] } $data]} {
  error "Expected a pin inventory with no timing windows"
}
write_otd -coverage windowed -window_fields none -no_timestamp $filename
set stream [open $filename r]
set data [read $stream]
close $stream
if {![regexp -line {^end 0 0 0$} $data] || [regexp -line {^[nipwa] } $data]} {
  error "Expected an empty windowed file with windows disabled"
}
foreach option {-coverage -arcs -window_fields} {
  if {![catch {write_otd $option invalid $filename} message]
      || ![string match "*$option must be*" $message]} {
    error "Expected validation for $option"
  }
}
puts "OTD export scope verified"
