# OpenSTA, Static Timing Analyzer
# Copyright (c) 2025, Parallax Software, Inc.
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
# 
# The origin of this software must not be misrepresented; you must not
# claim that you wrote the original software.
# 
# Altered source versions must be plainly marked as such, and must not be
# misrepresented as being the original software.
# 
# This notice may not be removed or altered from any source distribution.

# Regression variables.

# Application program to run tests on.
set app "sta"
set app_path [file join $sta_dir "build" $app]
# Application options.
set app_options "-no_init -no_splash -exit"
# Log files for each test are placed in result_dir.
set result_dir [file join $test_dir "results"]
# Collective diffs.
set diff_file [file join $result_dir "diffs"]
# File containing list of failed tests.
set failure_file [file join $result_dir "failures"]
# Use the DIFF_OPTIONS envar to change the diff options
# (Solaris diff doesn't support this envar)
set diff_options "-c"
if [info exists env(DIFF_OPTIONS)] {
  set diff_options $env(DIFF_OPTIONS)
}

set valgrind_suppress [file join $test_dir valgrind.suppress]
set valgrind_options "--num-callers=20 --leak-check=full --show-leak-kinds=all --leak-resolution=high --suppressions=$valgrind_suppress"
if { [exec "uname"] == "Darwin" } {
  append valgrind_options " --dsymutil=yes"
}

################################################################

# Record a test in the regression suite.
proc record_test { test cmd_dir } {
  global cmd_dirs test_groups
  set cmd_dirs($test) $cmd_dir
  lappend test_groups(all) $test
  return $test
}

proc define_test_group { name tests } {
  global test_groups
  set test_groups($name) $tests
}

proc group_tests { name } {
  global test_groups
  return $test_groups($name)
}

# Clear the test lists.
proc clear_tests {} {
  global test_groups
  unset test_groups
}

proc list_delete { list delete } {
  set result {}
  foreach item $list {
    if { [lsearch $delete $item] == -1 } {
      lappend result $item
    }
  }
  return $result
}

################################################################

# Record tests in $STA/test.
proc record_public_tests { tests } {
  global sta_dir cmd_dirs test_groups test_dir
  set public_dir [file join $sta_dir "test"]
  foreach test $tests {
    if { [string index $test 0] != "#" } {
      record_test $test $public_dir
      # sync pvt/test okfiles to sta/test
      set public_ok [file join $public_dir $test.ok]
      if { [file exists $public_ok] } {
        file copy -force $public_ok [file join $test_dir $test.ok]
      }
    }
  }
  define_test_group public $tests
}

# Record tests in the $STA/examples directory.
proc record_example_tests { tests } {
  global test_dir test_groups
  set example_dir [file join $test_dir ".." "examples"]
  foreach test $tests {
    # Prune commented tests from the list.
    if { [string index $test 0] != "#" } {
      record_test $test $example_dir
    }
  }
  define_test_group examples $tests
}

################################################################

# Regression test lists.

# Record tests in sta/examples
record_example_tests {
  delay_calc
  min_max_delays
  mcmm3
  multi_corner
  power
  power_vcd
  sdf_delays
  spef_parasitics
}

record_public_tests {
  bidirect_pad_fanout
  clock_delete_inst
  dcalc_cond_disabled_slew
  dcalc_incr_annotated_load_slew
  dcalc_incr_out_to_out_arc
  define_scene_conflicting_args
  define_scene_loads
  disable_clock_gating_check_cell
  disable_clock_gating_check_deprecated
  disable_clock_gating_check_inst
  disable_clock_gating_check_pin
  disable_clock_gating_check_port
  disable_clock_gating_check_sdc
  disable_timing_load_slew
  disconnect_mcp_pin
  dmp_two_pole_reduce
  equiv_cells_ff_latch
  genclk
  genclk_edges_redefine
  genclk_timing
  get_filter
  get_is_buffer
  get_is_memory
  get_lib_pins_of_objects
  get_noargs
  get_property_arrival_first
  get_property_is_clock
  get_scenes
  get_objrefs
  include_error_line
  input_delay_ref_pin_rebuild
  levelize_loop_cut_move
  liberty_arcs_one2one_1
  liberty_arcs_one2one_2
  liberty_backslash_eol
  liberty_binary
  liberty_binary_detect
  liberty_binary_equiv
  liberty_binary_errors
  liberty_binary_lines
  liberty_binary_scenes
  liberty_binary_source
  liberty_binary_timing
  liberty_ccsn
  liberty_default_max_cap
  liberty_float_as_str
  liberty_latch3
  liberty_write_escaped_names
  liberty_malformed_ports
  liberty_retain
  make_concrete_parasitics_leak
  max_power_area
  multicycle_path_through_list
  noise_case
  non_seq_timing
  package_require
  parasitic_network_new_net
  path_delay_to_sets
  path_group_names
  port_delay_delete_inst
  port_delay_hier_pin
  power_network_changed
  power_json
  power_activity_cases
  power_enable_flop
  power_pin_delete
  power_clock_gate_test_enable
  power_delay_change
  power_leakage_when_output
  power_slew_limit
  prima3
  prima10
  prima_singular
  read_saif_escaped_divider
  read_saif_null_instance
  read_spef_twice
  report_checks_sorted
  report_checks_src_attr
  report_checks_summary_fields
  report_json1
  report_json2
  sdc_hpin_delete
  sdc_move_constraints
  sdc_move_hpin
  sdc_net_delete
  sdc_pin_delete
  sdc_write_rise_fall_min_max
  set_max_time_borrow_pg_pin
  set_path_margin1
  set_path_margin2
  set_path_margin3
  set_path_margin4
  set_path_margin5
  set_path_margin6
  sim_incr_const_func_drvr
  slash_port_test
  spef_escaped_names
  spef_hier_coupling
  spef_hier_reduce
  sta_cmd_unknown
  suppress_msg
  swig_seq_double_free
  swig_seq_leak
  unset_path_exceptions
  user_properties
  vcd_begin_end_time
  verilog_assign_alias_loop
  verilog_attribute
  verilog_bus_port_connect
  verilog_port_bundle_find_pin
  verilog_port_bundle_ordered
  verilog_port_concat
  verilog_input_alias
  verilog_input_alias_shared_inputs
  verilog_input_alias_supplies
  verilog_wor
  verilog_wand
  verilog_port_assign
  verilog_signed
  verilog_unsized_constant
  verilog_well_supplies
  verilog_specify
  verilog_write_escape
  verilog_write_gzip
  verilog_unconnected_hpin
  wireload_before_link
  write_path_spice_arc_sense
  write_path_spice_async_set_reset
  write_timing_model7
  write_timing_model8
  write_timing_model9
  write_timing_model_blib
}

define_test_group fast [group_tests all]
