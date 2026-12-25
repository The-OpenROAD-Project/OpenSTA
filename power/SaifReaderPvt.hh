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

#pragma once

#include <array>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "NetworkClass.hh"
#include "StaState.hh"
#include "Zlib.hh"

// Header for SaifReader.cc to communicate with SaifLex.cc, SaifParse.cc

// global namespace

namespace sta {

class Sta;
class Sdc;
class Power;
class SaifScanner;

enum class SaifState { T0, T1, TX, TZ, TB, TC, IG };

using SaifStateDurations = std::array<uint64_t, static_cast<int>(SaifState::IG)+1>;

class SaifReader : public StaState
{
public:
  SaifReader(const char *filename,
             const char *scope,
             const Sdc *sdc,
             StaState *sta);
  bool read();

  void setDivider(char divider);
  void setTimescale(uint64_t multiplier,
                    std::string &&units);
  void setDuration(uint64_t duration);
  void instancePush(std::string &&instance_name);
  void instancePop();
  void setNetDurations(std::string &&net_name,
                       const SaifStateDurations &durations);
  const char *filename() { return filename_; }

private:
  // OpenROAD fork: warn on SAIF clock period mismatch / zero transitions.
  void checkClkPeriod(const Pin *pin,
                      double transition_count);
  std::string unescaped(const std::string &token);

  const char *filename_;
  const char *scope_;           // Divider delimited scope to begin annotation.
  const Sdc *sdc_;

  char divider_ = '/';
  char escape_ = '\\';
  double timescale_ = 1.0E-9;  // default units of ns
  int64_t duration_ = 0;

  std::vector<std::string> saif_scope_;   // Scope during parsing.
  size_t in_scope_level_ = 0;
  std::vector<Instance*> path_;      // Path within scope.
  std::set<const Pin*> annotated_pins_;
  static constexpr double sim_clk_period_tolerance_ = .1;
};

} // namespace sta
