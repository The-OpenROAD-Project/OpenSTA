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

# The sta namespace is used for all commands defined by the sta.
# Use define_cmd_args to define command arguments for the help
# command, and export the command name to the global namespace.
# Global variables must be defined as
#  set global_var init_value
# File local variables must be defined as
#  variable sta_var init_value

namespace eval sta {

# Parse arg_var for keyword/values pairs and flags.
# $key_var(key) -> key_value
# $flag_var(flag) -> 1 if the flag is present
# Keys and flags are removed from arg_var in the caller.
proc parse_key_args { cmd arg_var key_var keys {flag_var ""} {flags {}} \
                        {unknown_key_is_error 1} } {
  upvar 1 $arg_var args
  upvar 1 $key_var key_value
  upvar 1 $flag_var flag_present
  set args_rtn {}
  while { $args != "" } {
    set arg [lindex $args 0]
    if { [is_keyword_arg $arg] } {
      set key_index [lsearch -exact $keys $arg]
      if { $key_index >= 0 } {
        set key $arg
        if { [llength $args] == 1 } {
          sta_error 560 "$cmd $key missing value."
        }
        set key_value($key) [lindex $args 1]
        set args [lrange $args 1 end]
      } else {
        set flag_index [lsearch -exact $flags $arg]
        if { $flag_index >= 0 } {
          set flag_present($arg) 1
        } else {
          # No exact keyword/flag match found.
          # Try finding a keyword/flag that begins with
          # the same substring.
          set wild_arg "${arg}*"
          set key_index [lsearch -glob $keys $wild_arg]
          if { $key_index >= 0 } {
            set key [lindex $keys $key_index]
            if { [llength $args] == 1 } {
              sta_error 561 "$cmd $key missing value."
            }
            set key_value($key) [lindex $args 1]
            set args [lrange $args 1 end]
          } else {
            set flag_index [lsearch -glob $flags $wild_arg]
            if { $flag_index >= 0 } {
              set flag [lindex $flags $flag_index]
              set flag_present($flag) 1
            } elseif { $unknown_key_is_error } {
              sta_error 562 "$cmd $arg is not a known keyword or flag."
            } else {
              lappend args_rtn $arg
            }
          }
        }
      }
    } else {
      lappend args_rtn $arg
    }
    set args [lrange $args 1 end]
  }
  set args $args_rtn
}

# Check for keyword args in arg_var.
proc check_for_key_args { cmd arg_var } {
  upvar 1 $arg_var args
  set args_rtn {}
  while { $args != "" } {
    set arg [lindex $args 0]
    if { [is_keyword_arg $arg] } {
      sta_error 563 "$cmd $arg is not a known keyword or flag."
    } else {
      lappend args_rtn $arg
    }
    set args [lrange $args 1 end]
  }
  set args $args_rtn
}

proc is_keyword_arg { arg } {
  if { [string length $arg] >= 2 \
         && [string index $arg 0] == "-" \
         && [string is alpha [string index $arg 1]] } {
    return 1
  } else {
    return 0
  }
}

################################################################

# Define a procedure that checks the args for redirection using unix
# shell redirection syntax.
# The value of the last expression in the body is returned.
proc proc_redirect { proc_name body } {
  set proc_body [concat "proc $proc_name { args } {" \
                   "global errorCode errorInfo;" \
                   "set redirect \[parse_redirect_args args\];" \
                   "set code \[catch {" $body "} ret \];" \
                   "if {\$redirect} { redirect_file_end };" \
                   "if {\$code == 1} {return -code \$code -errorcode \$errorCode -errorinfo \$errorInfo \$ret} else {return \$ret} }" ]
  eval $proc_body
}

proc parse_redirect_args { arg_var } {
  upvar 1 $arg_var args
  set argc [llength $args]
  if { $argc >= 1 } {
    set last_arg [lindex $args [expr $argc - 1]]
    # arg >>filename
    if { [string range $last_arg 0 1] == ">>" } {
      set redirect_file [file_tilde_expand [string range $last_arg 2 end]]
      set args [lrange $args 0 [expr $argc - 2]]
      redirect_file_append_begin $redirect_file
      return 1
    # arg >filename
    } elseif { [string range $last_arg 0 0] == ">" } {
      set redirect_file [file_tilde_expand [string range $last_arg 1 end]]
      set args [lrange $args 0 [expr $argc - 2]]
      redirect_file_begin $redirect_file
      return 1
    }
  }
  if { $argc >= 2 } {
    set next_last_arg [lindex $args [expr $argc - 2]]
    # arg > filename
    if { $next_last_arg == ">" } {
      set redirect_file [file_tilde_expand [lindex $args end]]
      set args [lrange $args 0 [expr $argc - 3]]
      redirect_file_begin $redirect_file
      return 1
    # arg >> filename
    } elseif { $next_last_arg == ">>" } {
      set redirect_file [file_tilde_expand [lindex $args end]]
      set args [lrange $args 0 [expr $argc - 3]]
      redirect_file_append_begin $redirect_file
      return 1
    }
  }
  return 0
}

################################################################

proc define_cmd_args { cmd arglist args } {
  variable cmd_args
  variable cmd_help
  variable cmd_arg_help

  set cmd_args($cmd) $arglist
  parse_key_args "define_cmd_args" args keys {-help -arg_help} flags {}
  if { [info exists keys(-help)] } {
    set cmd_help($cmd) $keys(-help)
  }
  if { [info exists keys(-arg_help)] } {
    set cmd_arg_help($cmd) $keys(-arg_help)
  }
  namespace export $cmd
}

# Hidden commands are exported to the global namespace but are not
# shown by the "help" command.
proc define_hidden_cmd_args { cmd arglist } {
  namespace export $cmd
}

# Shared option descriptions. An -arg_help value of "default" uses the
# description stored here. A command that needs different text supplies it.
proc define_common_arg_help { help_dict } {
  variable common_arg_help

  foreach {opt text} $help_dict {
    dict set common_arg_help $opt $text
  }
}

proc define_var_help { var values help } {
  variable var_values
  variable var_help

  set var_values($var) $values
  set var_help($var) $help
}

proc cmd_help_text { cmd } {
  variable cmd_help

  if { [info exists cmd_help($cmd)] } {
    return $cmd_help($cmd)
  }
  return ""
}

proc cmd_arg_help_lookup { help_dict opt } {
  if { $help_dict == {} } {
    return ""
  }
  if { [dict exists $help_dict $opt] } {
    return [dict get $help_dict $opt]
  }
  dict for {key text} $help_dict {
    if { [lsearch -exact [split $key "|"] $opt] >= 0 } {
      return $text
    }
  }
  return ""
}

# Longest name in a |-separated option group (-e|-echo -> -echo).
proc cmd_opt_group_canonical { alts } {
  set best ""
  foreach alt $alts {
    if { [string length $alt] > [string length $best] } {
      set best $alt
    }
  }
  return $best
}

# True when shorter names are prefixes of the longest (-thr of -through).
proc cmd_opt_group_is_aliases { alts } {
  set canon [cmd_opt_group_canonical $alts]
  foreach alt $alts {
    if { $alt == $canon } {
      continue
    }
    if { ![string equal -length [string length $alt] $alt $canon] } {
      return 0
    }
  }
  return 1
}

proc cmd_arg_help_group_canonical { arglist opt } {
  foreach match [regexp -all -inline -- \
                   {-[-a-zA-Z0-9_]+(?:\|-[-a-zA-Z0-9_]+)+} $arglist] {
    set alts [split $match "|"]
    if { [lsearch -exact $alts $opt] >= 0 \
           && [cmd_opt_group_is_aliases $alts] } {
      return [cmd_opt_group_canonical $alts]
    }
  }
  return $opt
}

proc cmd_arg_help_text { cmd opt } {
  variable cmd_arg_help
  variable cmd_args
  variable common_arg_help

  set cmd_dict {}
  if { [info exists cmd_arg_help($cmd)] } {
    set cmd_dict $cmd_arg_help($cmd)
  }
  set text [cmd_arg_help_lookup $cmd_dict $opt]
  if { $text == "" && [info exists cmd_args($cmd)] } {
    set canon [cmd_arg_help_group_canonical $cmd_args($cmd) $opt]
    if { $canon != $opt } {
      set text [cmd_arg_help_lookup $cmd_dict $canon]
    }
  }
  if { $text == "default" } {
    set text ""
    if { [info exists common_arg_help] } {
      set text [cmd_arg_help_lookup $common_arg_help $opt]
      if { $text == "" && [info exists cmd_args($cmd)] } {
        set canon [cmd_arg_help_group_canonical $cmd_args($cmd) $opt]
        if { $canon != $opt } {
          set text [cmd_arg_help_lookup $common_arg_help $canon]
        }
      }
    }
  }
  return $text
}

proc cmd_synopsis_options { arglist } {
  set grouped {}
  set opts {}
  foreach match [regexp -all -inline -- \
                   {-[-a-zA-Z0-9_]+(?:\|-[-a-zA-Z0-9_]+)+} $arglist] {
    set alts [split $match "|"]
    if { ![cmd_opt_group_is_aliases $alts] } {
      continue
    }
    foreach alt $alts {
      lappend grouped $alt
    }
    set canon [cmd_opt_group_canonical $alts]
    if { [lsearch -exact $opts $canon] < 0 } {
      lappend opts $canon
    }
  }
  foreach match [regexp -all -inline -- {-[a-zA-Z][a-zA-Z0-9_]*} $arglist] {
    if { [lsearch -exact $grouped $match] >= 0 } {
      continue
    }
    if { [lsearch -exact $opts $match] < 0 } {
      lappend opts $match
    }
  }
  return $opts
}

proc var_help_text { var } {
  variable var_help

  if { [info exists var_help($var)] } {
    return $var_help($var)
  }
  return ""
}

proc var_help_values { var } {
  variable var_values

  if { [info exists var_values($var)] } {
    return $var_values($var)
  }
  return ""
}

# "Optional Upvar"
# If $other_var is not empty, the upvar is executed.
# Otherwise, $my_var is set to empty.
proc upvar_opt { level other_var my_var } {
  if { $other_var != "" } {
    uplevel 1 "upvar $level $other_var $my_var"
  } else {
    uplevel 1 "set $my_var \"\""
  }
}

################################################################

proc sta_warn { msg_id msg } {
  if { [sdc_filename] != "" } {
    report_file_warn $msg_id [file tail [sdc_filename]] [sdc_file_line] $msg
  } else {
    report_warn $msg_id $msg
  }
}

proc sta_error { msg_id msg } {
  if { ! [is_suppressed $msg_id] } {
    if { [sdc_filename] != "" } {
      error "Error $msg_id: [file tail [sdc_filename]] line [sdc_file_line], $msg"
    } else {
      error "Error $msg_id: $msg"
    }
  }
}

proc sdc_filename {} {
  return [info script]
}

proc sdc_file_line { } {
  variable cmd_start_line
  for { set fr [info frame] } { $fr >= 0 } { incr fr -1 } {
    set type [dict get [info frame $fr] type]
    if { $type == "source" } {
      return [dict get [info frame $fr] line]
    }
    if { $type == "proc" \
           && [lindex [dict get [info frame $fr] cmd] 0] == "include_file" } {
      return $cmd_start_line
    }
  }
  return 1
}

proc sta_warn_error { msg_id warn_error msg } {
  if { $warn_error == "warn" } {
    sta_warn $msg_id $msg
  } else {
    sta_error $msg_id $msg
  }
}

define_cmd_args "suppress_msg" msg_ids \
  -help {The `suppress_msg` command suppresses specified error/warning messages by ID. The list of message IDs can be found in `doc/Messages.md`.} \
  -arg_help {
    msg_ids {A list of error/warning message IDs to suppress.}
  }

proc suppress_msg { args } {
  foreach msg_id $args {
    check_integer "msg_id" $msg_id
    suppress_msg_id $msg_id
  }
}

define_cmd_args "unsuppress_msg" msg_ids \
  -help {The `unsuppress_msg` command removes suppressions for the specified error/warning messages by ID. The list of message IDs can be found in `doc/Messages.md`.} \
  -arg_help {
    msg_ids {A list of error/warning message IDs to unsuppress.}
  }

proc unsuppress_msg { args } {
  foreach msg_id $args {
    check_integer "msg_id" $msg_id
    unsuppress_msg_id $msg_id
  }
}

# Defined by StaTcl.i
define_cmd_args "elapsed_run_time" {} \
  -help {Returns the total clock run time in seconds as a float.}
define_cmd_args "user_run_time" {} \
  -help {Returns the total user cpu run time in seconds as a float.}

# Write run time statistics to filename.
proc write_stats { filename } {
  if { ![catch {open $filename w} stream] } {
    puts $stream "[elapsed_run_time] [user_run_time] [memory_usage]"
    close $stream
  }
}

################################################################

# Begin/end logging all output to a file.
define_cmd_args "log_begin" { filename } \
  -help {The `log_begin` command copies all subsequent command output to a file until `log_end` is called.} \
  -arg_help {
    filename {The log file to write.}
  }

proc log_begin { filename } {
  log_begin_cmd [file_tilde_expand $filename]
}

# Defined by StaTcl.i
define_cmd_args "log_end" {} \
  -help {The `log_end` command stops copying command output to a file started with `log_begin`.}

# set_debug is NOT in the global namespace
# because it isn't intended for nosy users.

################################################################

proc check_argc_eq0 { cmd arglist } {
  if { $arglist != {} } {
    sta_error 564 "$cmd positional arguments not supported."
  }
}

proc check_argc_eq1 { cmd arglist } {
  if { [llength $arglist] != 1 } {
    sta_error 565 "$cmd requires one positional argument."
  }
}

proc check_argc_eq0or1 { cmd arglist } {
  set argc [llength $arglist]
  if { $argc != 0 && $argc != 1 } {
    sta_error 566 "$cmd requires zero or one positional arguments."
  }
}

proc check_argc_eq2 { cmd arglist } {
  if { [llength $arglist] != 2 } {
    sta_error 567 "$cmd requires two positional arguments."
  }
}

proc check_argc_eq1or2 { cmd arglist } {
  set argc [llength $arglist]
  if { $argc != 1 && $argc != 2 } {
    sta_error 568 "$cmd requires one or two positional arguments."
  }
}

proc check_argc_eq3 { cmd arglist } {
  if { [llength $arglist] != 3 } {
    sta_error 569 "$cmd requires three positional arguments."
  }
}

proc check_argc_eq4 { cmd arglist } {
  if { [llength $arglist] != 4 } {
    sta_error 570 "$cmd requires four positional arguments."
  }
}

################################################################

proc check_float { cmd_arg arg } {
  if {![string is double $arg]} {
    sta_error 571 "$cmd_arg '$arg' is not a float."
  }
}

proc check_positive_float { cmd_arg arg } {
  if {!([string is double $arg] && $arg >= 0.0)} {
    sta_error 572 "$cmd_arg '$arg' is not a positive float."
  }
}

proc check_integer { cmd_arg arg } {
  if {!([string is integer $arg])} {
    sta_error 573 "$cmd_arg '$arg' is not an integer."
  }
}

proc check_positive_integer { cmd_arg arg } {
  if {!([string is integer $arg] && $arg >= 0)} {
    sta_error 574 "$cmd_arg '$arg' is not a positive integer."
  }
}

proc check_cardinal { cmd_arg arg } {
  if {!([string is integer $arg] && $arg >= 1)} {
    sta_error 575 "$cmd_arg '$arg' is not an integer greater than or equal to one."
  }
}

proc check_percent { cmd_arg arg } {
  if {!([string is double $arg] && $arg >= 0.0 && $arg <= 100.0)} {
    sta_error 576 "$cmd_arg '$arg' is not between 0 and 100."
  }
}

################################################################

set ::sta_continue_on_error 0

define_cmd_args "include" \
  {[-e|-echo] [-v|-verbose] filename [> filename] [>> filename]} \
  -help {Read STA/SDC/Tcl commands from filename.

The `include` command stops and reports any errors encountered while reading a file unless `sta_continue_on_error` is 1.} \
  -arg_help {
    -echo|-e {Print each command before evaluating it.}
    -verbose|-v {Print each command before evaluating it as well as the result it returns.}
    filename {The name of the file containing commands to read.}
    > {Redirect command output to log_filename.}
    >> {Redirect command output and append log_filename.}
  }

# Tcl "source" command analog to support -echo and -verbose return values.
proc_redirect include  {
  parse_key_args "include" args keys {-encoding} flags {-e -echo -v -verbose}
  if { [llength $args] != 1 } {
    cmd_usage_error "include"
  }
  set echo [expr [info exists flags(-echo)] || [info exists flags(-e)]]
  set verbose [expr [info exists flags(-verbose)] || [info exists flags(-v)]]
  set filename [file_tilde_expand [lindex $args 0]]
  # Re-raise with the included command's traceback so $errorInfo is not
  # dominated by include_file's own stack frames. Use error (not
  # return -code error) so proc_redirect's catch sees code 1.
  if { [catch {include_file $filename $echo $verbose} result] } {
    variable include_error_info
    if { [info exists include_error_info] } {
      set traceback $include_error_info
      unset include_error_info
      error $result $traceback
    }
    error $result $::errorInfo
  }
}

# Drop the uplevel frames include_file itself adds to the end of a traceback.
proc trim_traceback { traceback } {
  set last [string last "\n    (\"uplevel\" body line " $traceback]
  if { $last != -1 } {
    return [string range $traceback 0 [expr { $last - 1 }]]
  }
  return $traceback
}

proc include_file { filename echo verbose } {
  global sta_continue_on_error
  variable include_line
  variable cmd_start_line
  variable include_error_info

  unset -nocomplain include_error_info
  set prev_filename [info script]
  if { [info exists include_line] } {
    set prev_line $include_line
  }
  if { [info exists cmd_start_line] } {
    set prev_cmd_start_line $cmd_start_line
  }
  try {
    # set filename/line for sta_warn/error
    info script $filename
    set include_line 1
    set cmd_start_line 1
    if [catch {open $filename r} stream] {
      sta_error 340 "cannot open '$filename'."
    } else {
      if { [file extension $filename] == ".gz" } {
        if { [info commands zlib] == "" } {
          sta_error 339 "tcl version > 8.6 required for zlib support."
        }
        zlib push gunzip $stream
      }
      set cmd ""
      set error {}
      set error_traceback {}
      while {![eof $stream]} {
        gets $stream line
        if { $line != "" } {
          if {$echo} {
            report_line $line
          }
        }
        if { $cmd == "" } {
          set cmd_start_line $include_line
          set check_complete 1
        }
        append cmd $line "\n"
        if { [string index $line end] == "\\" } {
          set check_complete 1
        } elseif { ($check_complete || [regexp {[\]\})"]} $line]) \
                     && [info complete $cmd] } {
          set error {}
          set error_traceback {}
          set error_code [catch {uplevel \#0 $cmd} result error_options]
          # cmd consumed
          set cmd ""
          # Flush results printed outside tcl to stdout/stderr.
          fflush
          switch $error_code {
            0 { if { $verbose && $result != "" } { report_line $result } }
            1 {
              set error $result
              # -errorinfo is the error message followed by the traceback.
              set error_traceback [trim_traceback [dict get $error_options -errorinfo]]
            }
            2 { set error {invoked "return" outside of a proc.} }
            3 { set error {invoked "break" outside of a loop.} }
            4 { set error {invoked "continue" outside of a loop.} }
          }
          if { $error != {} } {
            if { $sta_continue_on_error } {
              # Only prepend error message with file/line once.
              if { [string first "Error" $error] == 0 } {
                report_line $error
              } else {
                report_line "Error: [file tail $filename], $cmd_start_line $error"
              }
              set error {}
              set error_traceback {}
            } else {
              break
            }
          }
        } else {
          set check_complete 0
        }
        incr include_line
      }
      close $stream
      if { $cmd != {} } {
        sta_error 341 "incomplete command at end of file, starting on line $cmd_start_line."
      }
      if { $error != {} } {
        # Only prepend error message with file/line once.
        # Pass the failing command's traceback so puts $errorInfo shows
        # the call stack inside the included file.
        if { [string first "Error" $error] != 0 } {
          set error "Error: [file tail $filename], $cmd_start_line $error"
        }
        if { $error_traceback != {} } {
          set include_error_info $error_traceback
          error $error $error_traceback
        } else {
          error $error
        }
      }
    }
  } finally {
    if { $prev_filename != "" } {
      info script $prev_filename
    }
    if { [info exists prev_line] } {
      set include_line $prev_line
    } else {
      unset include_line
    }
    if { [info exists prev_cmd_start_line] } {
      set cmd_start_line $prev_cmd_start_line
    } else {
      unset -nocomplain cmd_start_line
    }
  }
}

define_common_arg_help {
  -rise {Restrict the command to rising transitions.}
  -fall {Restrict the command to falling transitions.}
  -min {Apply to minimum (hold) analysis.}
  -max {Apply to maximum (setup) analysis.}
  -setup {Apply to setup checks.}
  -hold {Apply to hold checks.}
  -digits {Number of digits to print after the decimal point. The default value is the variable sta_report_default_digits.}
  -nocase {Case-insensitive matching. Only valid with `-regexp`.}
  -quiet {Do not report an error if no objects match.}
  -regexp {Match patterns as regular expressions.}
  -comment {Comment string saved with the constraint.}
  -rise_from {Restrict `-from` to rising transitions.}
  -fall_from {Restrict `-from` to falling transitions.}
  -rise_through {Restrict `-through` to rising transitions.}
  -fall_through {Restrict `-through` to falling transitions.}
  -rise_to {Restrict `-to` to rising transitions.}
  -fall_to {Restrict `-to` to falling transitions.}
  -all {Apply to all matching objects.}
  -early {Apply to early (min path) values.}
  -late {Apply to late (max path) values.}
  -scene {Restrict the command to one scene.}
  -scenes {Restrict the command to one or more scenes.}
  -report_variance {Include delay distribution variance in the report.}
  -report_annotated {Report objects that are annotated.}
  -no_line_splits {Do not split long lines into multiple lines.}
  -min_coupling_sum_ratio  {The minimum ratio of total coupling capaictance for all aggressor nets to victim net capacitance. Nets with less than this capacitance ratio are not annotated. The default value is sta::min_coupling_sum_ratio_default, or .7.}
  -min_coupling_ratio {The minimum ratio of aggressor coupling capaictance to victim net capacitance. Nets with less than this capacitance ratio are not annotated. The default value is sta::min_coupling_ratio_default, or .1.}
}

# Unique command abbreviation visible to the caller of the unknown handler.
# These handlers run in sta::, so a bare [info commands] matches internal
# procs the caller cannot invoke. Expanding one of those and eval'ing it in
# the caller's frame misses again and re-enters unknown in a loop.
# uplevel 2 is the frame that invoked the unknown handler.
proc find_cmd_abbrev { name } {
  global errorCode

  set ret [catch {set cmds [uplevel 2 [list info commands $name*]]} msg]
  if { [string equal $name "::"] } {
    set name ""
  }
  if { $ret != 0 } {
    return -code $ret -errorcode $errorCode \
      "Error in unknown while checking if \"$name\"\
       is a unique command abbreviation: $msg."
  }
  # Drop matches created by glob metacharacters in $name.
  if { $name != "" } {
    set matches {}
    foreach cmd $cmds {
      if { [string first $name $cmd] == 0 } {
        lappend matches $cmd
      }
    }
    set cmds $matches
  }
  if { [llength $cmds] == 1 } {
    set cmd [lindex $cmds 0]
    if { [uplevel 2 [list namespace which -command $cmd]] != "" } {
      return $cmd
    }
  } elseif { [llength $cmds] > 1 } {
    if { [string equal $name ""] } {
      return -code error "Empty command name \"\""
    } else {
      return -code error \
        "Ambiguous command name \"$name\": [lsort $cmds]."
    }
  }
  return ""
}

# Unknown proc handler for command interpreter.
# Bus signal names like foo[2] or bar[31:0] use brackets that
# look like "eval" to TCL. Catch the numeric "function" with the
# namespace's unknown handler and return the value instead of an error.
proc sta_cmd_unknown { args } {
  global errorCode errorInfo

  set name [lindex $args 0]
  if { [llength $args] == 1 && [sta::is_bus_subscript $args] } {
    sta::sta_warn 336 "bus subscripts will require quoting with {}'s in a future release."
    return "\[$args\]"
  }

  # Command name abbreviation support.
  set ret [catch {set abbrev [find_cmd_abbrev $name]} msg]
  if { $ret != 0 } {
    return -code $ret -errorcode $errorCode $msg
  }
  if { $abbrev != "" } {
    sta::sta_warn 337 "command abbreviation will not be supported in a future release."
    return [uplevel 1 [lreplace $args 0 0 $abbrev]]
  }
  return [uplevel 1 [list ::unknown {*}$args]]
}

proc file_tilde_expand { path } {
  if {[llength [info commands ::tcl::file::tildeexpand]]} {
    # tcl9
    return [file tildeexpand $path]
  } else {
    # tcl8 does not have  'file tildeexpand'.
    if { ![string match "~*" $path] } {
      return $path
    }
    # Preserve trailing slash if present, since [file normalize] strips it
    # on non-root paths
    set has_slash [string match "*/" $path]
    set expanded [file normalize $path]
    if { $has_slash && ![string match "*/" $expanded] } {
      append expanded "/"
    }
    return $expanded
  }
}
  
# sta namespace end
}

namespace unknown sta::sta_cmd_unknown
