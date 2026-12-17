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

# Liberty commands.

namespace eval sta {

define_cmd_args "read_liberty" \
  {[-min] [-max] [-infer_latches] [-filter interface|drive|full] filename} \
  -help {The `read_liberty` command reads a Liberty format library file. The first library that is read sets the units used by SDC/Tcl commands and reporting. The include_file attribute is supported.

Liberty `generated_clock` groups are installed as generated clocks when the design is linked with `link_design`.

Some Liberty libraries do not include latch groups for cells that describe transparent latches. In that situation the `-infer_latches` command flag can be used to infer the latches. The timing arcs required for a latch to be inferred should look like the following:

```
cell (inferred_latch) {
  pin(D) {
    direction : input ;
    timing () {
      related_pin : "E" ;
      timing_type : setup_falling ;
    }
    timing () {
      related_pin : "E" ;
      timing_type : hold_falling ;
    }
  }
  pin(E) {
    direction : input;
  }
  pin(Q) {
    direction : output ;
    timing () {
      related_pin : "D" ;
    }
    timing () {
      related_pin : "E" ;
      timing_type : rising_edge ;
    }
  }
}
```

In this example a positive level-sensitive latch is inferred.

Files compressed with gzip are automatically uncompressed.} \
  -arg_help {
    -min {Use the library for min-delay (hold) analysis.}
    -max {Use the library for max-delay (setup) analysis.}
    filename {The Liberty file name to read.}
    -infer_latches {Infer latches from timing arcs when the Liberty file has no latch groups.}
    -filter {Read only part of the library, dropping the rest as it is parsed. `interface` keeps the cells, buses, bundles and pins with their attributes (direction, capacitance, area, ...) and drops every timing, timing check, power and current group. `drive` adds the timing groups that are not combinational (checks, clock-to-output arcs, clock tree paths) and, of a pin's combinational arcs, one for each related_pin, timing_type and timing_sense: the unconditional arc (no `when` or `mode`), or every conditional arc when there is none, so no path is lost. Both drop the power, current, noise and receiver capacitance groups, wherever they are in the library. `full`, the default, reads everything.}
  }

proc_redirect read_liberty {
  parse_key_args "read_liberty" args keys {-filter} \
    flags {-infer_latches}
  check_argc_eq1 "read_liberty" $args

  set filename [file_tilde_expand [lindex $args 0]]
  set infer_latches [info exists flags(-infer_latches)]
  set filter ""
  if { [info exists keys(-filter)] } {
    set filter $keys(-filter)
  }
  read_liberty_cmd $filename $infer_latches $filter
}

# for regression testing
proc write_liberty { args } {
  check_argc_eq2 "write_liberty" $args

  set library [get_liberty_error "library" [lindex $args 0]]
  set filename [file_tilde_expand [lindex $args 1]]
  write_liberty_cmd $library $filename
}

# ---- OpenROAD fork: binary liberty support (begin) ----
define_cmd_args "write_liberty_binary" {in_filename out_filename} \
  -help {Translate a Liberty format library file into a binary liberty (.blib) file.

The input file is parsed but not loaded as a library. The `read_liberty` command loads a .blib file faster than the text format.

Files compressed with gzip are automatically uncompressed.} \
  -arg_help {
    in_filename {The Liberty file name to read.}
    out_filename {The binary liberty file name to write. `read_liberty` recognizes binary liberty files by their contents.}
  }

proc write_liberty_binary { args } {
  check_argc_eq2 "write_liberty_binary" $args
  set in_filename [file nativename [lindex $args 0]]
  set out_filename [file nativename [lindex $args 1]]
  write_liberty_binary_cmd $in_filename $out_filename
}

define_cmd_args "write_liberty_text" \
  {[-filter interface|drive|full] in_filename out_filename} \
  -help {Write a Liberty or binary liberty (.blib) file as Liberty text, as it is parsed, without loading it as a library.

Files compressed with gzip are automatically uncompressed.} \
  -arg_help {
    -filter {What to keep, as for `read_liberty -filter`. `full`, the default, keeps everything.}
    in_filename {The Liberty or binary liberty file name to read.}
    out_filename {The Liberty file name to write.}
  }

proc write_liberty_text { args } {
  parse_key_args "write_liberty_text" args keys {-filter} flags {}
  check_argc_eq2 "write_liberty_text" $args
  set filter ""
  if { [info exists keys(-filter)] } {
    set filter $keys(-filter)
  }
  set in_filename [file nativename [lindex $args 0]]
  set out_filename [file nativename [lindex $args 1]]
  write_liberty_text_cmd $in_filename $out_filename $filter
}

define_cmd_args "liberty_binary_info" {filename} \
  -help {Report where a binary liberty (.blib) file came from.

Returns a dict with the format `version`, the recorded source filename (`source_file`) and the FNV-1a 64-bit hash of that file's bytes as stored on disk, as 16 hex digits (`source_hash`).

New files store only the source basename, without directory components, for reproducible output across checkouts. Older files may contain an absolute source path. A file written by `write_timing_model` records `write_timing_model` as its source, with the hash of the Liberty text it converted; the text is not kept.} \
  -arg_help {
    filename {The binary liberty file name.}
  }

proc liberty_binary_info { args } {
  check_argc_eq1 "liberty_binary_info" $args
  set filename [file nativename [lindex $args 0]]
  lassign [liberty_binary_header_cmd $filename] version source_file source_hash
  return [dict create version $version source_file $source_file \
    source_hash $source_hash]
}
# ---- OpenROAD fork: binary liberty support (end) ----

################################################################

define_cmd_args "report_lib_cell" {cell_name [> filename] [>> filename]} \
  -help {Describe the liberty library cell cell_name.} \
  -arg_help {
    cell_name {The name of a library cell.}
  }

proc_redirect report_lib_cell {
  check_argc_eq1 "report_lib_cell" $args
  set arg [lindex $args 0]
  set cell [get_lib_cell_warn "lib_cell" $arg]
  set scene [cmd_scene]
  if { $cell != "NULL" } {
    report_lib_cell_ $cell $scene
  }
}

proc report_lib_cell_ { cell scene } {
  global sta_report_default_digits

  set lib [$cell liberty_library]
  report_line "Cell [get_name $cell]"
  report_line "Library [get_name $lib]"
  set filename [liberty_cell_property $cell "filename"]
  if { $filename != "" } {
    report_line "File $filename"
  }
  report_lib_ports $cell $scene
  report_timing_arcs $cell
}

proc report_lib_ports { cell scene } {
  set iter [$cell liberty_port_iterator]
  while {[$iter has_next]} {
    set port [$iter next]
    if { [$port is_bus] || [$port is_bundle] } {
      report_lib_port $port $scene
      set member_iter [$port member_iterator]
      while { [$member_iter has_next] } {
        set port [$member_iter next]
        report_lib_port $port $scene
      }
      $member_iter finish
    } elseif { ![$port is_bundle_member] && ![$port is_bus_bit] } {
      report_lib_port $port $scene
    }
  }
  $iter finish
}

proc report_lib_port { port scene } {
  global sta_report_default_digits

  if { [$port is_bus] } {
    set port_name [$port bus_name]
  } else {
    set port_name [get_name $port]
  }
  set indent ""
  if { [$port is_bundle_member] || [$port is_bus_bit] } {
    set indent "  "
  }
  set enable [$port tristate_enable]
  if { $enable != "" } {
    set enable " enable=$enable"
  }
  set func [$port function]
  if { $func != "" } {
    set func " function=$func"
  }
  report_line " ${indent}$port_name [liberty_port_direction $port]$enable$func[port_capacitance_str $port $scene $sta_report_default_digits]"
}

proc report_timing_arcs { cell } {
  set timing_arcs [$cell timing_arc_sets]
  if { [llength $timing_arcs] > 0 } {
    puts ""
    puts "Timing arcs"
    foreach timing_arc $timing_arcs {
      puts " [$timing_arc to_string]"
      puts "  [$timing_arc role]"
      set when [$timing_arc when]
      if { $when != "" } {
        puts "  when $when"
      }
      foreach arc [$timing_arc timing_arcs] {
        puts "  [$arc from_edge] -> [$arc to_edge]"
      }
    }
  }
}

# sta namespace end
}
