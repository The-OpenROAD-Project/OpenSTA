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
#include <string>

namespace sta {

class Report;
class StaState;

enum class SaifState { T0, T1, TX, TZ, TB, TC, IG };

using SaifStateDurations = std::array<uint64_t, static_cast<int>(SaifState::IG)+1>;

bool
readSaif(const char *filename,
         const char *scope,
         StaState *sta);

// Abstract class for parseSaif callbacks.
class SaifHandler
{
public:
  virtual ~SaifHandler() = default;
  virtual void setDivider(char divider) = 0;
  virtual void setTimescale(uint64_t multiplier,
                            std::string &&units) = 0;
  virtual void setDuration(uint64_t duration) = 0;
  // module_name is empty when the INSTANCE has no module name.
  virtual void instancePush(std::string &&instance_name,
                            std::string &&module_name) = 0;
  virtual void instancePop() = 0;
  virtual void setNetDurations(std::string &&net_name,
                               const SaifStateDurations &durations) = 0;
};

// Stream a SAIF file (gzip or plain) through handler.
// Return false on a syntax error, which is already reported.
// Throw FileNotReadable if the file cannot be opened.
bool
parseSaif(const char *filename,
          SaifHandler *handler,
          Report *report);

} // namespace sta
