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

#include <map>
#include <string>
#include <string_view>
#include <unordered_map>

#include "NetworkClass.hh"
#include "ParasiticsClass.hh"
#include "StaState.hh"
#include "StringUtil.hh"
#include "Zlib.hh"

namespace sta {

class Report;
class MinMaxAll;
class SpefRspfPi;
class SpefTriple;
class Scene;
class SpefScanner;

using SpefNameMap = std::map<int, std::string>;
using SpefInstanceMap = std::unordered_map<std::string_view, Instance*>;
using SpefNetMap = std::unordered_map<std::string_view, Net*>;

class SpefReader : public StaState
{
public:
  SpefReader(std::string_view filename,
             Instance *instance,
             bool pin_cap_included,
             bool keep_coupling_caps,
             float coupling_cap_factor,
             bool reduce,
             bool replace,
             const Scene *scene,
             const MinMaxAll *min_max,
             Parasitics *parasitics,
             StaState *sta);
  ~SpefReader() override = default;
  bool read();
  char divider() const { return divider_; }
  void setDivider(char divider);
  char delimiter() const { return delimiter_; }
  void setDelimiter(char delimiter);
  std::string_view filename() const { return filename_; }
  // Translate from spf/spef namespace to sta namespace.
  std::string translated(std::string_view spef_name);
  void setBusBrackets(char left,
                      char right);
  void setTimeScale(float scale,
                    std::string_view units);
  void setCapScale(float scale,
                   std::string_view units);
  void setResScale(float scale,
                   std::string_view units);
  void setInductScale(float scale,
                      std::string_view units);
  void makeNameMapEntry(std::string_view index,
                        std::string_view name);
  std::string_view nameMapLookup(std::string_view name);
  void setDesignFlow(StringSeq *flow_keys);
  Pin *findPin(std::string_view name);
  Net *findNet(std::string_view name);
  void rspfBegin(Net *net,
                 SpefTriple *total_cap);
  void rspfFinish();
  void rspfDrvrBegin(Pin *drvr_pin,
                     SpefRspfPi *pi);
  void rspfLoad(Pin *load_pin,
                SpefTriple *rc);
  void rspfDrvrFinish();
  void dspfBegin(Net *net,
                 SpefTriple *total_cap);
  void dspfFinish();
  void makeCapacitor(uint32_t id,
                     std::string_view node_name,
                     SpefTriple *cap);
  void makeCapacitor(uint32_t id,
                     std::string_view node_name1,
                     std::string_view node_name2,
                     SpefTriple *cap);
  void makeResistor(uint32_t id,
                    std::string_view node_name1,
                    std::string_view node_name2,
                    SpefTriple *res);
  const PortDirection *portDirection(std::string_view spef_dir);
  int warnLine() const;
  template <typename... Args>
  void warn(int id,
            std::string_view fmt,
            Args &&...args)
  {
    report_->fileWarn(id, filename_, warnLine(), fmt,
                     std::forward<Args>(args)...);
  }

private:
  Pin *findPinRelative(std::string_view name);
  Pin *findPortPinRelative(std::string_view name);
  Net *findNetRelative(std::string_view name);
  Instance *findInstanceRelative(std::string_view name);
  Instance *findInstanceMapped(std::string_view mapped_name,
                               std::string_view name);
  Net *findNetMapped(std::string_view mapped_name,
                     std::string_view name);
  std::string stripped(std::string_view spef_name) const;
  ParasiticNode *findParasiticNode(std::string_view name,
                                   bool local_only);
  bool connectedToNet(const ParasiticNode *node) const;
  const Net *dspefNet(const Net *net);

  std::string_view filename_;
  SpefScanner *scanner_{nullptr};
  Instance *instance_{nullptr};
  bool pin_cap_included_{false};
  bool keep_coupling_caps_{false};
  float coupling_cap_factor_{1.0};
  bool reduce_{false};
  bool replace_{false};
  const Scene *scene_{nullptr};
  const MinMaxAll *min_max_{nullptr};
  // Normally no need to keep device names.
  char divider_{'\0'};
  char delimiter_{'\0'};
  char bus_brkt_left_{'\0'};
  char bus_brkt_right_{'\0'};
  Net *net_{nullptr};
  NetSet connected_nets_;

  int triple_index_{0};
  float time_scale_{1.0};
  float cap_scale_{1.0};
  float res_scale_{1.0};
  float induct_scale_{1.0};
  SpefNameMap name_map_;
  SpefInstanceMap mapped_instances_;
  SpefNetMap mapped_nets_;
  StringSeq design_flow_;
  Parasitics *parasitics_{nullptr};
  Parasitic *parasitic_{nullptr};
};

class SpefTriple
{
public:
  explicit SpefTriple(float value);
  SpefTriple(float value1,
             float value2,
             float value3);
  float value(int index) const;
  bool isTriple() const { return is_triple_; }

private:
  float values_[3];
  bool is_triple_;
};

class SpefRspfPi
{
public:
  SpefRspfPi(SpefTriple *c2, SpefTriple *r1, SpefTriple *c1);
  ~SpefRspfPi();
  SpefTriple *c2() { return c2_; }
  SpefTriple *r1() { return r1_; }
  SpefTriple *c1() { return c1_; }

private:
  SpefTriple *c2_;
  SpefTriple *r1_;
  SpefTriple *c1_;
};

} // namespace sta
