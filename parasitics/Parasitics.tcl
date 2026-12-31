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

namespace eval sta {

define_cmd_args "read_spef" \
  {[-name spef_name]
   [-scene scene]\
     [-min]\
     [-max]\
     [-path path]\
     [-pin_cap_included]\
     [-keep_capacitive_coupling]\
     [-coupling_reduction_factor factor]\
     [-reduce]\
     [-replace]\
     filename} \
  -help {The `read_spef` command reads a file of net parasitics in SPEF format. Use the `-report_parasitic_annotation` command to check for nets that are not annotated.

Files compressed with gzip are automatically uncompressed.

Separate min/max parasitics can be annotated for each scene.

```
define_scene scene1
read_spef -scene scene1 -min spef1
read_spef -scene scene1 -max spef2
```

Alternatively, the SPEF files can be read before define_scene and specified to the scene definition.

```
read_spef -name min spef1.spef
read_spef -name max spef2.spef
define_scene scene1 -mode mode1 -spef_min min -spef_max max
```

Coupling capacitors are multiplied by the `-coupling_reduction_factor` when a parasitic network is reduced.

The following SPEF constructs are ignored.

```
*DESIGN_FLOW (all values are ignored)
*S slews
*D driving cell
*I pin capacitances (library cell capacitances are used instead)
*Q r_net load poles
*K r_net load residues
```

If the SPEF file contains triplet values the first value is used.

Parasitic networks (Detailed SPEF/DSPEF) can be annotated on hierarchical blocks using the `-path` argument to specify the instance path to the block. Parasitic networks in the higher level netlist are stitched together at the hierarchical pins of the blocks.

Reading a net that already has a parasitic network adds to the network so that the block and higher level parasitics of a net can be read in any order. Use `-replace` to replace the parasitic network of each net in the file instead, for example to read parasitics that were extracted again.} \
  -arg_help {
    -name {The name of the SPEF parasitics to use for defining scenes. The default is the base name of filename.}
    -scene {Process scene to annotate.}
    -pin_cap_included {SPEF pin capacitances are included (library pin capacitances are not added).}
    -reduce {Reduce parasitic networks to the form used by the current delay calculator.}
    -replace {Replace the parasitic network of each net in the file instead of adding to it.}
    -path {Hierarchical block instance path to annotate with  parasitics.}
    -keep_capacitive_coupling {Keep coupling capacitors in parasitic networks rather than converting them to grounded capacitors.}
    -coupling_reduction_factor {`factor`: Factor to multiply coupling capacitance by when reducing parasitic networks. The default value is 1.0.}
    filename {The name of the parasitics file to read.}
    -min {Annotate minimum parasitics.}
    -max {Annotate maximum parasitics.}
  }

proc_redirect read_spef {
  parse_key_args "read_spef" args \
    keys {-name -path -coupling_reduction_factor -scene} \
    flags {-min -max -increment -pin_cap_included -keep_capacitive_coupling -reduce \
             -replace}

  check_argc_eq1 "read_spef" $args
  set name ""
  if [info exists keys(-name)] {
    set name $keys(-name)
  }
  set instance [top_instance]
  if [info exists keys(-path)] {
    set path $keys(-path)
    set instance [find_instance $path]
    if { $instance == "NULL" } {
      sta_error 276 "path instance '$path' not found."
    }
  }
  set scene [parse_scene_or_null keys]
  set min_max [parse_min_max_all_flags flags]
  set coupling_reduction_factor 1.0
  if [info exists keys(-coupling_reduction_factor)] {
    set coupling_reduction_factor $keys(-coupling_reduction_factor)
    check_positive_float "-coupling_reduction_factor" $coupling_reduction_factor
  }
  set keep_coupling_caps [info exists flags(-keep_capacitive_coupling)]
  set pin_cap_included [info exists flags(-pin_cap_included)]
  set reduce [info exists flags(-reduce)]
  set replace [info exists flags(-replace)]

  set filename [file_tilde_expand [lindex $args 0]]
  return [read_spef_cmd $name $filename $instance $scene $min_max \
            $pin_cap_included $keep_coupling_caps \
            $coupling_reduction_factor $reduce $replace]
}

define_cmd_args "report_parasitic_annotation" {[-name spef_name]\
                                               [-report_unannotated]} \
  -help {Report SPEF parasitic annotation completeness.} \
  -arg_help {
    -report_unannotated {Report unannotated and partially annotated nets.}
    -name {SPEF annotation name from `read_spef -name`.}
  }

proc_redirect report_parasitic_annotation {
  parse_key_args "report_parasitic_annotation" args \
    keys {-name} flags {-report_unannotated}
  check_argc_eq0 "report_parasitic_annotation" $args

  set spef_name ""
  if { [info exists keys(-name)] } {
    set spef_name $keys(-name)
  }
  set report_unannotated [info exists flags(-report_unannotated)]
  report_parasitic_annotation_cmd $spef_name $report_unannotated
}

# set_pi_model [-min] [-max] drvr_pin c2 rpi c1
proc set_pi_model { args } {
  parse_key_args "set_pi_model" args keys {} flags {-max -min}
  check_argc_eq4 "set_pi_model" $args

  set drvr_pin_name [lindex $args 0]

  set c2 [lindex $args 1]
  check_positive_float "c2" $c2
  set c2 [capacitance_ui_sta $c2]

  set rpi [lindex $args 2]
  check_positive_float "Rpi" $rpi
  set rpi [resistance_ui_sta $rpi]

  set c1 [lindex $args 3]
  check_positive_float "c1" $c1
  set c1 [capacitance_ui_sta $c1]

  set min_max [parse_min_max_all_check_flags flags]

  set drvr_pin [get_port_pin_error "drvr_pin" $drvr_pin_name]
  set_pi_model_cmd $drvr_pin "rise" $min_max $c2 $rpi $c1
  set_pi_model_cmd $drvr_pin "fall" $min_max $c2 $rpi $c1
}

# set_elmore [-min] [-max] drvr_pin_name load_pin_name elmore
proc set_elmore { args } {
  parse_key_args "set_elmore" args keys {} flags {-min -max}
  check_argc_eq3  "set_elmore" $args

  set drvr_pin_arg [lindex $args 0]
  set drvr_pin [get_port_pin_error "drvr_pin" $drvr_pin_arg]
  set load_pin_arg [lindex $args 1]
  set load_pin [get_port_pin_error "load_pin" $load_pin_arg]
  set elmore [lindex $args 2]
  check_positive_float "elmore delay" $elmore
  set elmore [time_ui_sta $elmore]
  set min_max [parse_min_max_all_check_flags flags]

  set_elmore_cmd $drvr_pin $load_pin "rise" $min_max $elmore
  set_elmore_cmd $drvr_pin $load_pin "fall" $min_max $elmore
}

# sta namespace end
}
