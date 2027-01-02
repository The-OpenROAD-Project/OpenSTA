// OpenSTA, Static Timing Analyzer
// Copyright (c) 2026, Parallax Software, Inc.
// 
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
// 
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
// 
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.
// 
// The origin of this software must not be misrepresented; you must not
// claim that you wrote the original software.
// 
// Altered source versions must be plainly marked as such, and must not be
// misrepresented as being the original software.
// 
// This notice may not be removed or altered from any source distribution.

%include "stdint.i"

%{
#include "power/Power.hh"

#include "ClkNetwork.hh"
#include "Mode.hh"
#include "Sdc.hh"
#include "Sta.hh"
#include "StringUtil.hh"
#include "power/SaifReader.hh"
#include "power/VcdParse.hh"
#include "power/VcdReader.hh"

using namespace sta;

%}

// Match power/VcdParse.hh vcd_null_time for Tcl defaults.
%constant int64_t vcd_null_time = -1;

%inline %{

void
report_power_design(const Scene *scene,
                    int digits)
{
  Sta *sta = Sta::sta();
  sta->reportPowerDesign(scene, digits);
}

void
report_power_insts(const InstanceSeq insts,
                   const Scene *scene,
                   int digits)
{
  Sta *sta = Sta::sta();
  sta->reportPowerInsts(insts, scene, digits);
}

void
report_power_highest_insts(size_t count,
                           const Scene *scene,
                           int digits)
{
  Sta *sta = Sta::sta();
  sta->reportPowerHighestInsts(count, scene, digits);
}

void
report_power_design_json(const Scene *scene,
                         int digits)
{
  Sta *sta = Sta::sta();
  sta->reportPowerDesignJson(scene, digits);
}

void
report_power_insts_json(const InstanceSeq insts,
                        const Scene *scene,
                        int digits)
{
  Sta *sta = Sta::sta();
  sta->reportPowerInstsJson(insts, scene, digits);
}

void
report_power_highest_insts_json(size_t count,
                                const Scene *scene,
                                int digits)
{
  Sta *sta = Sta::sta();
  sta->reportPowerHighestInstsJson(count, scene, digits);
}

////////////////////////////////////////////////////////////////

static void
pushPowerResultFloats(PowerResult &power,
                      FloatSeq &powers)
{
  powers.push_back(power.internal());
  powers.push_back(power.switching());
  powers.push_back(power.leakage());
  powers.push_back(power.total());
}

// Use lassign to retrieve power values.
FloatSeq
design_power(const Scene *scene)
{
  PowerResult total, sequential, combinational, clock, macro, pad;
  Sta::sta()->power(scene, total, sequential, combinational, clock, macro, pad);
  FloatSeq powers;
  pushPowerResultFloats(total, powers);
  pushPowerResultFloats(sequential, powers);
  pushPowerResultFloats(combinational, powers);
  pushPowerResultFloats(clock, powers);
  pushPowerResultFloats(macro, powers);
  pushPowerResultFloats(pad, powers);
  return powers;
}

FloatSeq
instance_power(Instance *inst,
               const Scene *scene)
{
  Sta *sta = Sta::sta();
  PowerResult power = sta->power(inst, scene);
  FloatSeq powers;
  powers.push_back(power.internal());
  powers.push_back(power.switching());
  powers.push_back(power.leakage());
  powers.push_back(power.total());
  return powers;
}

void
set_power_global_activity(float activity,
                          float duty)
{
  Power *power = Sta::sta()->power();
  power->setGlobalActivity(activity, duty);
}

void
unset_power_global_activity()
{
  Power *power = Sta::sta()->power();
  power->unsetGlobalActivity();
}

void
set_power_input_activity(float activity,
                         float duty)
{
  Power *power = Sta::sta()->power();
  return power->setInputActivity(activity, duty);
}

void
unset_power_input_activity()
{
  Power *power = Sta::sta()->power();
  return power->unsetInputActivity();
}

void
set_power_input_port_activity(const Port *input_port,
                              float activity,
                              float duty)
{
  Power *power = Sta::sta()->power();
  return power->setInputPortActivity(input_port, activity, duty);
}

void
unset_power_input_port_activity(const Port *input_port)
{
  Power *power = Sta::sta()->power();
  return power->unsetInputPortActivity(input_port);
}

void
set_power_pin_activity(const Pin *pin,
                       float activity,
                       float duty)
{
  Power *power = Sta::sta()->power();
  return power->setUserActivity(pin, activity, duty, PwrActivityOrigin::user);
}

void
unset_power_pin_activity(const Pin *pin)
{
  Power *power = Sta::sta()->power();
  return power->unsetUserActivity(pin);
}

float
clock_min_period(const char *mode_name)
{
  Sta *sta = Sta::sta();
  Power *power = sta->power();
  const Mode *mode = sta->findMode(mode_name);
  if (mode)
    return power->clockMinPeriod(mode->sdc());
  else
    return 0.0;
}

////////////////////////////////////////////////////////////////

void
read_vcd_file(const char *filename,
              const char *scope,
              const Mode *mode,
              int64_t begin_time,
              int64_t end_time)
{
  Sta *sta = Sta::sta();
  sta->ensureLibLinked();
  readVcdActivities(filename, scope, mode, begin_time, end_time, sta);
}

////////////////////////////////////////////////////////////////

bool
read_saif_file(const char *filename,
               const char *scope)
{
  Sta *sta = Sta::sta();
  sta->ensureLibLinked();
  return readSaif(filename, scope, sta);
}

// ---- OpenROAD fork: power activity simulation (begin) ----
void
simulate_power_activity_cmd(const Scene *scene,
                            bool full,
                            int settle_cycles,
                            int cycles,
                            int lanes,
                            uint64_t seed)
{
  Sta *sta = Sta::sta();
  sta->ensureLibLinked();
  // As Sta::powerPreamble: the formula activities of the simulation
  // sources use arrivals to find clocking info.
  sta->searchPreamble();
  sta->search()->findAllArrivals();
  scene->mode()->clkNetwork()->ensureClkNetwork();
  sta->power()->simulateActivities(scene, full, settle_cycles, cycles, lanes,
                                   seed,
                                   true);
}

// mode is vectorless, combinational or full (checked by the tcl command).
void
set_power_activity_mode_cmd(const char *mode)
{
  PwrActivityMode activity_mode = stringEq(mode, "combinational")
    ? PwrActivityMode::combinational
    : stringEq(mode, "full") ? PwrActivityMode::full
    : PwrActivityMode::vectorless;
  Sta::sta()->power()->setActivityMode(activity_mode);
}
// ---- OpenROAD fork: power activity simulation (end) ----

void
report_activity_annotation_cmd(bool report_unannotated,
                               bool report_annotated)
{
  Power *power = Sta::sta()->power();
  power->reportActivityAnnotation(report_unannotated,
                                  report_annotated);
}


void
clear_power()
{
  Power *power = Sta::sta()->power();
  power->clear();
}

%} // inline
