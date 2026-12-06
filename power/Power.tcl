# OpenSTA, Static Timing Analyzer
# Copyright (c) 2026, Parallax Software, Inc.
# 
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
# 
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
# GNU General Public License for more details.
# 
# You should have received a copy of the GNU General Public License
# along with this program. If not, see <https://www.gnu.org/licenses/>.
# 
# The origin of this software must not be misrepresented; you must not
# claim that you wrote the original software.
# 
# Altered source versions must be plainly marked as such, and must not be
# misrepresented as being the original software.
# 
# This notice may not be removed or altered from any source distribution.

################################################################
#
# Power commands.
#
################################################################

namespace eval sta {

define_cmd_args "report_power" \
  { [-instances instances]\
      [-highest_power_instances count]\
      [-scene scene]\
      [-digits digits]\
      [-format format]\
      [> filename] [>> filename] } \
  -help {The `report_power` command uses static power analysis based on propagated or annotated pin activities in the circuit using Liberty power models. The internal, switching, leakage and total power are reported. Design power is reported separately for combinational, sequential, macro and pad groups. Power values are reported in watts.

The `read_vcd` or `read_saif` commands can be used to read activities from a file based on simulation. If no simulation activities are available, the `set_power_activity` command should be used to set the activity of input ports or pins in the design. The default input activity and duty for inputs are 0.1 and 0.5 respectively. The activities are propagated from annotated input ports or pins through gates and used in the power calculations.

```
Group                  Internal  Switching    Leakage      Total
                          Power      Power      Power      Power
----------------------------------------------------------------
Sequential             3.29e-06   3.41e-08   2.37e-07   3.56e-06  92.4%
Combinational          1.86e-07   3.31e-08   7.51e-08   2.94e-07   7.6%
Macro                  0.00e+00   0.00e+00   0.00e+00   0.00e+00   0.0%
Pad                    0.00e+00   0.00e+00   0.00e+00   0.00e+00   0.0%
---------------------------------------------------------------
Total                  3.48e-06   6.72e-08   3.12e-07   3.86e-06 100.0%
                          90.2%       1.7%       8.1%
```} \
  -arg_help {
    -instances {`instances`: Report the power for each instance of instances. If the instance is hierarchical the total power for the instances inside the hierarchical instance is reported.}
    -highest_power_instances {`count`: Report the power for the count highest power instances.}
    -format {`text`: Print a text table (the default). `json`: Print JSON.}
    -scene default
    -digits default
  }

proc_redirect report_power {
  global sta_report_default_digits

  parse_key_args "report_power" args \
    keys {-instances -highest_power_instances -scene -format -digits}\
    flags {}

  check_argc_eq0 "report_power" $args

  if { ![liberty_libraries_exist] } {
    sta_error 304 "No liberty libraries have been read."
  }
  if { [info exists keys(-digits)] } {
    set digits $keys(-digits)
    check_positive_integer "-digits" $digits
  } else {
    set digits $sta_report_default_digits
  }
  set scene [parse_scene keys]

  if { [info exists keys(-format)] } {
    set format $keys(-format)
    if { $format != "text" && $format != "json" } {
      sta_error 311 "unknown power report -format $format"
    }
  } else {
    set format "text"
  }

  if { [info exists keys(-instances)] } {
    set insts [get_instances_error "-instances" $keys(-instances)]
    if { $format == "json" } {
      report_power_insts_json $insts $scene $digits
    } else {
      report_power_insts $insts $scene $digits
    }
  } elseif { [info exists keys(-highest_power_instances)] } {
    set count $keys(-highest_power_instances)
    check_positive_integer "-highest_power_instances" $count
    set insts [highest_power_instances $count $scene]
    if { $format == "json" } {
      report_power_insts_json $insts $scene $digits
    } else {
      report_power_insts $insts $scene $digits
    }
  } else {
    if { $format == "json" } {
      report_power_design_json $scene $digits
    } else {
      report_power_design $scene $digits
    }
  }
}

proc liberty_libraries_exist {} {
  set lib_iter [liberty_library_iterator]
  set have_liberty 0
  if { [$lib_iter has_next] } {
    set have_liberty 1
  }
  $lib_iter finish
  return $have_liberty
}

################################################################

define_cmd_args "set_power_activity" { [-global]\
                                         [-input]\
                                         [-input_ports ports]\
                                         [-pins pins]\
                                         [-activity activity | -density density]\
                                         [-duty duty]\
                                         [-clock clock]} \
  -help {The `set_power_activity` command is used to set the activity and duty used for power analysis globally or for input ports or pins in the design.

The default input activity for inputs is 0.1 transitions per minimum clock period if a clock is defined or 0.0 if there are no clocks defined. The default input duty is 0.5. This is equivalent to the following command:

```
set_power_activity -input -activity 0.1 -duty 0.5
```} \
  -arg_help {
    -global {Set the activity/duty for all non-clock pins.}
    -input {Set the default input port activity/duty.}
    -input_ports {`input_ports`: Set the input port activity/duty.}
    -pins {`pins`: Set the pin activity/duty.}
    -activity {`activity`: The activity, or number of transitions per clock cycle. If clock is not specified the clock with the minimum period is used. If no clocks are defined an error is reported.}
    -density {`density`: Transitions per library time unit.}
    -duty {`duty`: The duty, or probability the signal is high (0 <= duty <= 1.0). Defaults to 0.5.}
    -clock {`clock`: The clock to use for the period with `-activity`. This option is ignored if `-density` is used.}
  }

proc set_power_activity { args } {
  parse_key_args "set_power_activity" args \
    keys {-input_ports -pins -activity -density -duty -clock} \
    flags {-global -input}

  check_argc_eq0 "set_power_activity" $args
  if { [info exists keys(-activity)] && [info exists keys(-density)] \
         || ![info exists keys(-activity)] && ![info exists keys(-density)] } {
    sta_error 306 "Specify -activity or -density."
  }

  set density 0.0
  if { [info exists keys(-activity)] } {
    set activity $keys(-activity)
    check_positive_float "activity" $activity
    if { [info exists keys(-clock)] } {
      set clk [get_clock_warn "-clock" $keys(-clock)]
    } else {
      set clks [get_clocks]
      if { $clks == {} } {
        sta_error 307 "-activity requires a clock to be defined"
      }
    }
    set density [expr $activity / [clock_min_period [cmd_mode_name]]]
  }

  if { [info exists keys(-density)] } {
    set density $keys(-density)
    check_positive_float "density" $density
    set density [expr $density / [time_ui_sta 1.0]]
    if { [info exists keys(-clock)] } {
      sta_warn 308 "-clock ignored for -density"
    }
  }
  set duty 0.5
  if { [info exists keys(-duty)] } {
    set duty $keys(-duty)
    check_float "duty" $duty
    if { $duty < 0.0 || $duty > 1.0 } {
      sta_error 309 "duty should be 0.0 to 1.0"
    }
  }

  if { [info exists flags(-global)] } {
    set_power_global_activity $density $duty
  }
  if { [info exists flags(-input)] } {
    set_power_input_activity $density $duty
  }
  if { [info exists keys(-input_ports)] } {
    set ports [get_ports_error "input_ports" $keys(-input_ports)]
    foreach port $ports {
      if { [get_property $port "direction"] == "input" } {
        if { [is_clock_src [get_port_pin $port]] } {
          sta_warn 310 "activity cannot be set on clock ports."
        } else {
          set_power_input_port_activity $port $density $duty
        }
      }
    }
  }
  if { [info exists keys(-pins)] } {
    set pins [get_pins $keys(-pins)]
    foreach pin $pins {
      set_power_pin_activity $pin $density $duty
    }
  }
}

################################################################

define_cmd_args "unset_power_activity" { [-global]\
                                           [-input]\
                                           [-input_ports ports]\
                                           [-pins pins]\
                                           [-clock clock]} \
  -help {The unset_power_activity_command is used to undo the effects of the `set_power_activity` command.} \
  -arg_help {
    -global {Unset the activity/duty for all non-clock pins.}
    -input {Unset the default input port activity/duty.}
    -input_ports {`input_ports`: Unset the input port activity/duty.}
    -pins {`pins`: Unset the pin activity/duty.}
    -clock {`clock`: Unset activity associated with this clock.}
  }

proc unset_power_activity { args } {
  parse_key_args "unset_power_activity" args \
    keys {-input_ports -pins -clock} \
    flags {-global -input}

  check_argc_eq0 "unset_power_activity" $args

  if { [info exists flags(-global)] } {
    unset_power_global_activity
  }
  if { [info exists flags(-input)] } {
    unset_power_input_activity
  }
  if { [info exists keys(-input_ports)] } {
    set ports [get_ports_error "input_ports" $keys(-input_ports)]
    foreach port $ports {
      if { [get_property $port "direction"] == "input" } {
        if { [is_clock_src [get_port_pin $port]] } {
          sta_warn 303 "activity cannot be set on clock ports."
        } else {
          unset_power_input_port_activity $port
        }
      }
    }
  }
  if { [info exists keys(-pins)] } {
    set pins [get_pins $keys(-pins)]
    foreach pin $pins {
      unset_power_pin_activity $pin
    }
  }
}

################################################################

define_cmd_args "read_vcd" \
  {[-scope scope] [-mode mode_name] [-begin_time begin_time] [-end_time end_time] filename} \
  -help {The `read_vcd` command reads a VCD (Value Change Dump) file from a Verilog simulation and extracts activities and duty cycles for use in power estimation. A VCD name that matches a net annotates the pins connected to the net. A pin named by its own VCD variable keeps that variable's activity. Files compressed with gzip are supported. Annotated activities are propagated to the fanout of the annotated pins.} \
  -arg_help {
    -scope {The VCD scope of the current design to extract simulation data. Typically the test bench name and design under test instance name. Scope levels are separated with '/'.}
    -mode {Mode to annotate activities.}
    -begin_time {Ignore VCD activity before this time.}
    -end_time {Ignore VCD activity after this time.}
    filename {The name of the VCD file to read.}
  }

proc read_vcd { args } {
  variable vcd_null_time

  parse_key_args "read_vcd" args \
    keys {-scope -mode -begin_time -end_time} flags {}

  check_argc_eq1 "read_vcd" $args
  set filename [file_tilde_expand [lindex $args 0]]
  set scope ""
  if { [info exists keys(-scope)] } {
    set scope $keys(-scope)
  }
  set mode [parse_mode keys]
  set begin_time $vcd_null_time
  if { [info exists keys(-begin_time)] } {
    set begin_time $keys(-begin_time)
  }
  set end_time $vcd_null_time
  if { [info exists keys(-end_time)] } {
    set end_time $keys(-end_time)
  }
  read_vcd_file $filename $scope $mode $begin_time $end_time
}

################################################################

define_cmd_args "read_saif" { [-scope scope] filename } \
  -help {The `read_saif` command reads a SAIF (Switching Activity Interchange Format) file from a Verilog simulation and extracts activities and duty cycles for use in power estimation. A SAIF name that matches a net annotates the pins connected to the net. A name that matches a pin but not a net annotates that pin. Files compressed with gzip are supported. Annotated activities are propagated to the fanout of the annotated pins.} \
  -arg_help {
    -scope {The SAIF scope of the current design to extract simulation data. Typically the test bench name and design under test instance name. Scope levels are separated with '/'.}
    filename {The name of the SAIF file to read.}
  }

proc read_saif { args } {
  parse_key_args "read_saif" args keys {-scope} flags {}

  check_argc_eq1 "read_saif" $args
  set filename [file_tilde_expand [lindex $args 0]]
  set scope ""
  if { [info exists keys(-scope)] } {
    set scope $keys(-scope)
  }
  read_saif_file $filename $scope
}

################################################################

# ---- OpenROAD fork: power activity simulation (begin) ----
define_cmd_args "simulate_power_activity" { [-full] [-cycles cycles] \
                                              [-settle_cycles cycles] [-lanes lanes] \
                                              [-seed seed] } \
  -help {Annotate activities from a random zero-delay simulation. Activities are first propagated with the formulas. Primary inputs and the outputs of registers, latches, clock gates, macros and cells on the clock network then toggle once per clock cycle at most, at that activity, and the combinational cells between them are evaluated each cycle, so reconvergent fanout and correlated cell inputs are seen. With -full, registers, latches and clock gates are simulated too: clocks follow the SDC clocks with a 50% duty cycle (a clock rising at half its period is low then high in each cycle; one rising elsewhere is driven from the start of the period, with a warning), flops capture on their clock edge and the random initial state settles over the settle cycles. Each lane is an independent random copy of the design. The driver of each net is annotated (sources with the activity they were simulated with) and its loads get the driver activity by propagation. The annotations are removed when inputs, clocks or case analysis change, or when power is reported for a scene with other SDC constraints (another mode); set_power_activity_mode combinational or full runs the simulation again instead.} \
  -arg_help {
    -full {Simulate registers, latches and clock gates instead of taking their outputs as sources with the formula activity.}
    -cycles {`cycles`: Number of measured clock cycles. Defaults to 2000.}
    -settle_cycles {`cycles`: With -full, number of clock cycles simulated before counting starts, so the initial state has settled. Defaults to 500.}
    -lanes {`lanes`: Number of independent random copies of the design simulated in parallel, rounded up to a power of two multiple of 64 (at most 1024). Defaults to 256.}
    -seed {`seed`: Random number generator seed, 0 to 2^64-1. Defaults to 1.}
  }

proc simulate_power_activity { args } {
  parse_key_args "simulate_power_activity" args \
    keys {-cycles -settle_cycles -lanes -seed} flags {-full}
  check_argc_eq0 "simulate_power_activity" $args
  set full [info exists flags(-full)]
  set cycles 2000
  if { [info exists keys(-cycles)] } {
    set cycles $keys(-cycles)
    check_cardinal "-cycles" $cycles
  }
  set settle_cycles 500
  if { [info exists keys(-settle_cycles)] } {
    if { !$full } {
      sta_error 313 "simulate_power_activity -settle_cycles requires -full."
    }
    set settle_cycles $keys(-settle_cycles)
    check_positive_integer "-settle_cycles" $settle_cycles
  }
  set lanes 256
  if { [info exists keys(-lanes)] } {
    set lanes $keys(-lanes)
    check_cardinal "-lanes" $lanes
  }
  set seed 1
  if { [info exists keys(-seed)] } {
    set seed $keys(-seed)
    if { !([string is entier -strict $seed] && $seed >= 0 \
           && $seed <= 18446744073709551615) } {
      sta_error 314 "simulate_power_activity -seed '$seed' is not an integer\
        from 0 to 2^64-1."
    }
  }
  simulate_power_activity_cmd [cmd_scene] $full $settle_cycles $cycles $lanes $seed
}

define_cmd_args "set_power_activity_mode" { vectorless|combinational|full } \
  -help {Choose how activities without VCD, SAIF or set_power_activity annotations are found. "vectorless" (the default) propagates activities through each cell with formulas. "combinational" runs a random zero-delay simulation of the combinational logic between registers before power is reported, and "full" simulates the registers, latches and clock gates too (see simulate_power_activity). The simulation runs again whenever clocks, case analysis or input activities change; netlist edits keep its results and new pins are propagated from them. The automatic run uses 1300 cycles and 64 lanes, after 300 settle cycles in full mode. Designs whose clocks have different periods, or no clock, use the formulas (with a warning), as does full mode when a clock rises elsewhere than at the start or the middle of its period. The simulation is run for the SDC constraints (mode) of the reported scene: reporting power for a scene with other constraints runs it again. The mode is reset to vectorless by link_design, like the other power settings.}

proc set_power_activity_mode { args } {
  check_argc_eq1 "set_power_activity_mode" $args
  set mode [lindex $args 0]
  if { $mode == "vectorless" || $mode == "combinational" || $mode == "full" } {
    set_power_activity_mode_cmd $mode
  } else {
    sta_error 312 "set_power_activity_mode must be vectorless, combinational\
      or full."
  }
}
# ---- OpenROAD fork: power activity simulation (end) ----

################################################################

define_cmd_args "report_activity_annotation" { [-report_unannotated] \
                                                 [-report_annotated] } \
  -help {Report a summary of pins that are annotated by `read_vcd`, `read_saif`, `set_power_activity` or the activity simulation (`simulate_power_activity`, `set_power_activity_mode`). Sequential internal pins and hierarchical pins are ignored.} \
  -arg_help {
    -report_unannotated {Report unannotated pins.}
    -report_annotated {Report annotated pins.}
  }

proc_redirect report_activity_annotation {
  parse_key_args "report_activity_annotation" args \
    keys {} flags {-report_unannotated -report_annotated}
  check_argc_eq0 "report_activity_annotation" $args
  set report_unannotated [info exists flags(-report_unannotated)]
  set report_annotated [info exists flags(-report_annotated)];
  report_activity_annotation_cmd $report_unannotated $report_annotated
}

################################################################

proc power_find_nan { } {
  set scene [cmd_scene]
  foreach inst [network_leaf_instances] {
    set power_result [instance_power $inst $scene]
    lassign $power_result internal switching leakage total
    if { [is_nan $internal] || [is_nan $switching] || [is_nan $leakage] } {
      report_line "[get_full_name $inst] $internal $switching $leakage"
      break
    }
  }
}

proc is_nan { str } {
  return  [string match "*NaN" $str]
}

# sta namespace end.
}
