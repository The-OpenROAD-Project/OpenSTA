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
#include <array>
#include <map>
#include <memory>
#include <optional>
#include <unordered_map>
#include <string>
#include <string_view>
#include <utility>

#include "Delay.hh"
#include "LibertyClass.hh"
#include "NetworkClass.hh"
#include "RiseFallMinMax.hh"
#include "Scene.hh"
#include "SdcClass.hh"
#include "SearchClass.hh"
#include "StaState.hh"

namespace sta {

class Sta;
class LibertyBuilder;

class OutputDelays
{
public:
  OutputDelays();
  TimingSense timingSense() const;

  RiseFallMinMax delays;
  // input edge -> output edge path exists for unateness
  bool rf_path_exists[RiseFall::index_count][RiseFall::index_count];
};

// Clock edges in clock and edge order, so that the arcs made from a
// ClockEdgeDelays do not follow the addresses of the edges.
class ClockEdgeIndexLess
{
public:
  bool operator()(const ClockEdge *clk_edge1,
                  const ClockEdge *clk_edge2) const;
};

using ClockEdgeDelays = std::map<const ClockEdge*, RiseFallMinMax,
                                 ClockEdgeIndexLess>;
using OutputPinDelays = std::map<const Pin *, OutputDelays>;
using InputMargins = std::unordered_map<const Pin *, ClockEdgeDelays>;
using InputOutputDelays = std::unordered_map<const Pin *, OutputPinDelays>;
// An input to an output and its delays, or no input.
using ReducedOutputArc = std::pair<const Pin *, OutputDelays>;

// The inputs a reduced model keeps arcs to an output from: the input
// with the largest delay over both output transitions, and on each
// output transition the input with the largest delay on it.
class ReducedOutput
{
public:
  ReducedOutputArc slowest;
  std::array<ReducedOutputArc, RiseFall::index_count> slowest_rf;
};

using ReducedOutputs = std::unordered_map<const Pin *, ReducedOutput>;

class TableModels;

// The part of an output's gate model table the input to output delay
// does not change, made once per output pin and transition.
struct OutputLoadTable
{
  TableAxisPtr load_axis;
  TableTemplate *model_template{nullptr};
  float drvr_self_delay{0.0};
  FloatSeq gate_delays;
  std::shared_ptr<TableModels> slew_models;
  Slew slew{0.0};
};

class MakeTimingModel : public StaState
{
public:
  MakeTimingModel(std::string_view lib_name,
                  std::string_view cell_name,
                  std::string_view filename,
                  const Scene *scene,
                  bool reduced,
                  Sta *sta);
  ~MakeTimingModel() override;
  LibertyLibrary *makeTimingModel();

private:
  void makeLibrary();
  void makeCell();
  float findArea();
  void makePorts();
  void setConstantOutputs();
  void setPortLimits(const Pin *pin,
                     LibertyPort *lib_port);
  void checkClock(Clock *clk);
  void findTimingFromInputs();
  void findTimingFromInput(const Pin *input_pin);
  void findClkedOutputPaths();
  void findClkTreeDelays();
  void makeClkTreePaths(LibertyPort *lib_port,
                        const MinMax *min_max,
                        TimingSense sense,
                        const ClkDelays &delays);
  void findOutputDelays(const RiseFall *input_rf,
                        const VertexSeq &endpoints,
                        OutputPinDelays &output_pin_delays);
  void makeSetupHoldTimingArcs(const Pin *input_pin,
                               const ClockEdgeDelays &clk_margins);
  void makeInputOutputTimingArcs(const Pin *input_pin,
                                 const OutputPinDelays &output_pin_delays);
  void makeInputOutputTimingArc(const Pin *input_pin,
                                const Pin *output_pin,
                                const OutputDelays &output_delays);
  void makeReducedOutputArcs();
  TimingModel *makeScalarCheckModel(float value,
                                    ScaleFactorType scale_factor_type,
                                    const RiseFall *rf);
  TimingModel *makeGateModelScalar(Delay delay,
                                   Slew slew,
                                   const RiseFall *rf);
  TimingModel *makeGateModelScalar(Delay delay,
                                   const RiseFall *rf);
  TimingModel *makeGateModelTable(const Pin *output_pin,
                                  Delay delay,
                                  const RiseFall *rf);
  const OutputLoadTable &outputLoadTable(const Pin *output_pin,
                                         const RiseFall *rf);
  TableTemplate *ensureTableTemplate(const TableTemplate *drvr_template,
                                     const TableAxisPtr &load_axis);
  const TableAxis *loadCapacitanceAxis(const TableModel *table);
  LibertyPort *modelPort(const Pin *pin);

  void saveSdc();
  void restoreSdc();
  void swapSdcWithBackup();

  std::string lib_name_;
  std::string cell_name_;
  std::string filename_;
  const Scene *scene_{nullptr};
  bool reduced_{false};
  ReducedOutputs reduced_outputs_;
  SceneSet scenes_;
  LibertyLibrary *library_{nullptr};
  LibertyCell *cell_{nullptr};
  const MinMax *min_max_{nullptr};
  LibertyBuilder *lib_builder_{nullptr};
  // Output driver table model template to model template.
  std::map<const TableTemplate*, TableTemplate*> template_map_;
  std::unordered_map<const Pin *, std::array<std::optional<OutputLoadTable>, 2>>
      output_load_tables_;
  int tbl_template_index_{1};
  Sdc *sdc_{nullptr};
  Sdc *sdc_backup_{nullptr};
  Sta *sta_{nullptr};
};

} // namespace sta
