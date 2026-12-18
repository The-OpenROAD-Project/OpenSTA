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

define_cmd_args "write_otd" \
  {[-scene scene] [-objects nets|pins|both] [-coverage inventory|windowed]\
    [-arcs extrema|none] [-window_fields arrival_slew|arrival|none]\
    [-measurements] [-digits digits] [-gzip] [-no_timestamp] filename} \
  -help {Write OTD version 1 timing data in scalar POCV mode. The selected scene must use the same libraries, parasitics, and operating conditions for min and max analysis. A filename ending in `.gz` enables gzip compression. Windows on tri-state-driven nets and their sinks are omitted. A connected hierarchical net is named by its shallowest net path, with ties broken by path name. If a clock has multiple attachment pins, the first pin by path name supplies its source. Arrivals without a launch clock include synthetic unconstrained input arrivals and their downstream data arrivals.} \
  -arg_help {
    -scene {Scene to export. Required if more than one scene is defined.}
    -objects {Object layout recorded in `writer_options`. `nets` writes sole-driver timing and arc observations on nets and identifies their drivers. `pins` writes eligible driver and sink timing on pins and arc observations on driver pins. `both` is the default and places driver windows and arcs on nets and sink windows on pins.}
    -coverage {`inventory` retains objects without windows. `windowed` selects objects with at least one emitted window and drops empty instance groups. In this mode, the remaining object records can change downstream clock classification. The default is `inventory`.}
    -arcs {`extrema` exports the minimum and maximum evaluated delays for each output edge. `none` skips arc collection and output. The default is `extrema`.}
    -window_fields {`arrival_slew` writes arrival and slew values. `arrival` writes arrival values and uses `-` for the four slew fields. `none` suppresses windows and arc observations. The default is `arrival_slew`.}
    -measurements {Include annotated external loads, explicit input drive and source resistance, and the numerical range of computed path slacks per window and transition. This runs required-time analysis when windows are enabled.}
    -digits {Maximum number of fractional digits in window and arc values. The default is 4. The `writer_options` header records the effective precision.}
    -gzip {Require gzip output. The filename must end in .gz.}
    -no_timestamp {Omit the date header.}
    filename {Output filename. A .gz suffix enables gzip compression.}
  }

proc write_otd { args } {
  parse_key_args "write_otd" args \
    keys {-scene -objects -coverage -arcs -window_fields -digits} \
    flags {-measurements -gzip -no_timestamp}
  check_argc_eq1 "write_otd" $args
  set scene [parse_scene keys]
  set filename [file nativename [lindex $args 0]]
  if {[info exists flags(-gzip)] && [file extension $filename] ne ".gz"} {
    sta_error 2734 "write_otd -gzip requires a .gz filename."
  }
  set digits 4
  if {[info exists keys(-digits)]} {
    set digits $keys(-digits)
    check_positive_integer "-digits" $digits
  }
  foreach {option default} {-objects both -coverage inventory -arcs extrema
                            -window_fields arrival_slew} {
    if {![info exists keys($option)]} {
      set keys($option) $default
    }
  }
  write_otd_cmd $filename $scene $digits [info exists flags(-no_timestamp)] \
    $keys(-objects) $keys(-coverage) $keys(-arcs) $keys(-window_fields) \
    [info exists flags(-measurements)]
}

}
