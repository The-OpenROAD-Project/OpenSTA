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

%{
#include "OtdOptions.hh"
%}

%inline %{

void
write_otd_cmd(std::string filename,
              Scene *scene,
              int digits,
              bool no_timestamp,
              std::string objects,
              std::string coverage,
              std::string arcs,
              std::string window_fields,
              bool measurements)
{
  const sta::OtdOptions options{digits, no_timestamp, objects, coverage, arcs,
                                window_fields, measurements};
  sta::Sta::sta()->writeOtd(filename, scene, options);
}

%} // inline
