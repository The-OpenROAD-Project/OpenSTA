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

#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "NetworkClass.hh"
#include "StaState.hh"
#include "power/SaifReader.hh"

// Header for SaifReader.cc to communicate with SaifLex.cc, SaifParse.cc

// global namespace

namespace sta {

class Sta;
class Power;

class SaifReader : public StaState, public SaifHandler
{
public:
  SaifReader(const char *filename,
             const char *scope,
             StaState *sta);
  bool read();

  void setDivider(char divider) override;
  void setTimescale(uint64_t multiplier,
                    std::string &&units) override;
  void setDuration(uint64_t duration) override;
  void instancePush(std::string &&instance_name,
                    std::string &&module_name) override;
  void instancePop() override;
  void setNetDurations(std::string &&net_name,
                       const SaifStateDurations &durations) override;
  const char *filename() { return filename_; }

private:
  std::string unescaped(const std::string &token);

  const char *filename_;
  const char *scope_;           // Divider delimited scope to begin annotation.

  char divider_ = '/';
  char escape_ = '\\';
  double timescale_ = 1.0E-9;  // default units of ns
  int64_t duration_ = 0;

  std::vector<std::string> saif_scope_;   // Scope during parsing.
  size_t in_scope_level_ = 0;
  std::vector<Instance*> path_;      // Path within scope.
  std::set<const Pin*> annotated_pins_;
};

} // namespace sta
