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
#include <map>
#include <mutex>
#include <vector>

#include "ArcDelayCalc.hh"
#include "GraphClass.hh"
#include "NetworkClass.hh"
#include "SdcClass.hh"
#include "SearchClass.hh"
#include "StaState.hh"

namespace sta {

class DelayCalcObserver;
class MultiDrvrNet;
class FindVertexDelays;
class NetCaps;
class SearchPred;

using MultiDrvrNetMap = std::map<const Vertex*, MultiDrvrNet*>;
using DrvrLoadSlews = std::vector<SlewSeq>;
using RiseFallExists = std::array<bool, RiseFall::index_count>;

// This class traverses the graph calling the arc delay calculator and
// annotating delays on graph edges.
class GraphDelayCalc : public StaState
{
public:
  GraphDelayCalc(StaState *sta);
  ~GraphDelayCalc() override;
  void copyState(const StaState *sta) override;
  // Set the observer for edge delay changes.
  void setObserver(DelayCalcObserver *observer);
  // Invalidate all delays/slews.
  void delaysInvalid();
  void levelsChangedBefore();
  // Invalidate vertex and downstream delays/slews.
  void delayInvalid(Vertex *vertex);
  void delayInvalid(const Pin *pin);
  void deleteVertexBefore(Vertex *vertex);
  void levelChangedBefore(Vertex *vertex);
  // Reset to virgin state.
  void clear();
  void findDelays();
  // Find arc delays and vertex slews thru level.
  void findDelays(Level level);
  // OpenROAD fork: find arc delays and vertex slews from min_level thru level
  // without draining invalid_delays_ below min_level.
  void findDelays(Level min_level,
                  Level level);
  // OpenROAD fork: true when delays have been calculated and not invalidated.
  bool delaysExist() const { return delays_exist_; }
  // Find and annotate drvr_vertex gate and load delays/slews.
  void findDelays(Vertex *drvr_vertex);
  // Returned string is owned by the caller.
  std::string reportDelayCalc(const Edge *edge,
                              const TimingArc *arc,
                              const Scene *scene,
                              const MinMax *min_max,
                              int digits);
  // Percentage (0.0:1.0) change in delay that causes downstream
  // delays to be recomputed during incremental delay calculation.
  float incrementalDelayTolerance();
  void setIncrementalDelayTolerance(float tol);

  float loadCap(const Pin *drvr_pin,
                const Scene *scene,
                const MinMax *min_max) const;
  float loadCap(const Pin *drvr_pin,
                const RiseFall *rf,
                const Scene *scene,
                const MinMax *min_max) const;
  void loadCap(const Pin *drvr_pin,
               const RiseFall *rf,
               const Scene *scene,
                const MinMax *min_max,
               // Return values.
               float &pin_cap,
               float &wire_cap) const;
  void netCaps(const Pin *drvr_pin,
               const RiseFall *rf,
               const Scene *scene,
               const MinMax *min_max,
               // Return values.
               float &pin_cap,
               float &wire_cap,
               float &fanout,
               bool &has_net_load) const;
  void parasiticLoad(const Pin *drvr_pin,
                     const RiseFall *rf,
                     const Scene *scene,
                     const MinMax *min_max,
                     const MultiDrvrNet *multi_drvr,
                     ArcDelayCalc *arc_delay_calc,
                     // Return values.
                     float &cap,
                     const Parasitic *&parasitic) const;
  LoadPinIndexMap makeLoadPinIndexMap(Vertex *drvr_vertex);
  void findDriverArcDelays(Vertex *drvr_vertex,
                           Edge *edge,
                           const TimingArc *arc,
                           const Scene *scene,
                           const MinMax *min_max,
                           ArcDelayCalc *arc_delay_calc);
  // Precedence:
  //  SDF annotation
  //  Liberty port timing group timing_type minimum_period.
  //  Liberty port min_period attribute.
  void minPeriod(const Pin *pin,
                 const Scene *scene,
                 // Return values.
                 float &min_period,
                 bool &exists);

  Slew edgeFromSlew(const Vertex *from_vertex,
                    const RiseFall *from_rf,
                    const Edge *edge,
                    const Scene *scene,
                    const MinMax *min_max);
  Slew edgeFromSlew(const Vertex *from_vertex,
                    const RiseFall *from_rf,
                    const TimingRole *role,
                    const Scene *scene,
                    const MinMax *min_max);
  bool bidirectDrvrSlewFromLoad(const Pin *pin) const;

protected:
  void seedInvalidDelays(Level min_level,
                         Level max_level);
  // OpenROAD fork: enqueue vertex and its multi-driver dcalc driver when
  // incremental delays exist.
  void enqueueDelayVertex(Vertex *vertex,
                          int worker_id = -1);
  void initSlew(Vertex *vertex);
  void seedRootSlew(Vertex *vertex,
                    ArcDelayCalc *arc_delay_calc,
                    int worker_id = -1);
  void seedRootSlews();
  void seedDrvrSlew(Vertex *vertex,
                    ArcDelayCalc *arc_delay_calc);
  void seedNoDrvrSlew(Vertex *drvr_vertex,
                      const Pin *drvr_pin,
                      const RiseFall *rf,
                      const Scene *scene,
                      const MinMax *min_max,
                      ArcDelayCalc *arc_delay_calc);
  void seedNoDrvrCellSlew(Vertex *drvr_vertex,
                          const Pin *drvr_pin,
                          const RiseFall *rf,
                          const InputDrive *drive,
                          const Scene *scene,
                          const MinMax *min_max,
                          ArcDelayCalc *arc_delay_calc);
  void seedLoadSlew(Vertex *vertex);
  void setInputPortWireDelays(Vertex *vertex);
  void findInputDriverDelay(const LibertyCell *drvr_cell,
                            const Pin *drvr_pin,
                            Vertex *drvr_vertex,
                            const RiseFall *rf,
                            const LibertyPort *from_port,
                            const DriveCellSlews *from_slews,
                            const LibertyPort *to_port,
                            const Scene *scene,
                            const MinMax *min_max,
                            ArcDelayCalc *arc_delay_calc);
  LibertyPort *driveCellDefaultFromPort(const LibertyCell *cell,
                                        const LibertyPort *to_port);
  int findPortIndex(const LibertyCell *cell,
                    const LibertyPort *port);
  void findInputArcDelay(const Pin *drvr_pin,
                         Vertex *drvr_vertex,
                         const TimingArc *arc,
                         float from_slew,
                         const Scene *scene,
                         const MinMax *min_max,
                         ArcDelayCalc *arc_delay_calc);
  void findDriverDelays(Vertex *drvr_vertex,
                        ArcDelayCalc *arc_delay_calc,
                        LoadPinIndexMap &load_pin_index_map);
  MultiDrvrNet *multiDrvrNet(const Vertex *drvr_vertex) const;
  MultiDrvrNet *findMultiDrvrNet(Vertex *drvr_vertex);
  MultiDrvrNet *makeMultiDrvrNet(Vertex *drvr_vertex);
  bool hasMultiDrvrs(Vertex *drvr_vertex);
  Vertex *firstLoad(Vertex *drvr_vertex);
  void findDriverDelays1(Vertex *drvr_vertex,
                         MultiDrvrNet *multi_drvr,
                         ArcDelayCalc *arc_delay_calc,
                         const LoadPinIndexMap &load_pin_index_map,
                         RiseFallExists &load_slew_set);
  void initLoadSlews(Vertex *drvr_vertex);
  bool findDriverEdgeDelays(Vertex *drvr_vertex,
                            const MultiDrvrNet *multi_drvr,
                            Edge *edge,
                            ArcDelayCalc *arc_delay_calc,
                            const LoadPinIndexMap &load_pin_index_map,
                            // Return values.
                            RiseFallExists &drvr_slew_set,
                            RiseFallExists &load_slew_set);
  bool findDriverArcDelays(Vertex *drvr_vertex,
                           const MultiDrvrNet *multi_drvr,
                           Edge *edge,
                           const TimingArc *arc,
                           const Scene *scene,
                           const MinMax *min_max,
                           ArcDelayCalc *arc_delay_calc,
                           const LoadPinIndexMap &load_pin_index_map);
  ArcDcalcArgSeq makeDcalcArgs(Vertex *drvr_vertex,
                               const MultiDrvrNet *multi_drvr,
                               Edge *edge,
                               const TimingArc *arc,
                               const Scene *scene,
                               const MinMax *min_max,
                               ArcDelayCalc *arc_delay_calc);
  void findParallelEdge(Vertex *vertex,
                        const TimingArc *drvr_arc,
                        // Return values.
                        Edge *&edge,
                        const TimingArc *&arc);
  void initWireDelays(Vertex *drvr_vertex);
  void initRootSlews(Vertex *vertex);
  void zeroDrvrSlew(Vertex *drvr_vertex,
                    const RiseFall *rf);
  void zeroUnsetLoadSlews(const LoadPinIndexMap &load_pin_index_map,
                          RiseFallExists &load_slew_set);
  void findVertexDelay(Vertex *vertex,
                       ArcDelayCalc *arc_delay_calc,
                       int worker_id = -1);
  DrvrLoadSlews loadSlews(const LoadPinIndexMap &load_pin_index_map);
  void enqueueCheckEdges(Vertex *vertex);
  bool loadSlewChanged(Vertex *load_vertex,
                       DrvrLoadSlews &load_slews_prev,
                       const LoadPinIndexMap &load_pin_index_map);
  bool annotateDelaysSlews(Edge *edge,
                           const TimingArc *arc,
                           ArcDcalcResult &dcalc_result,
                           const LoadPinIndexMap &load_pin_index_map,
                           const Scene *scene,
                           const MinMax *min_max);

  bool annotateDelaySlew(Edge *edge,
                         const TimingArc *arc,
                         const ArcDelay &gate_delay,
                         const Slew &gate_slew,
                         const Scene *scene,
                         const MinMax *min_max);
  // Write slew, using an Sdc annotated slew when one is recorded.
  void annotateVertexSlew(Vertex *vertex,
                          const RiseFall *rf,
                          const Scene *scene,
                          const MinMax *min_max,
                          const Slew &slew);
  bool annotatedSlew(const Vertex *vertex,
                     const RiseFall *rf,
                     const Scene *scene,
                     const MinMax *min_max,
                     Slew &slew) const;
  bool annotatedArcDelay(const Edge *edge,
                         const TimingArc *arc,
                         const Scene *scene,
                         const MinMax *min_max,
                         ArcDelay &delay) const;
  void annotateLoadDelays(Vertex *drvr_vertex,
                          const RiseFall *drvr_rf,
                          ArcDcalcResult &dcalc_result,
                          const LoadPinIndexMap &load_pin_index_map,
                          const ArcDelay &extra_delay,
                          bool merge,
                          const Scene *scene,
                          const MinMax *min_max);
  void annotateLoadDelaySlew(Vertex *drvr_vertex,
                             Edge *wire_edge,
                             const Delay &wire_delay,
                             Vertex *load_vertex,
                             const Slew &load_slew,
                             bool merge,
                             const RiseFall *drvr_rf,
                             const Scene *scene,
                             const MinMax *min_max);
  void findLatchEdgeDelays(Edge *edge);
  void findCheckEdgeDelays(Edge *edge,
                           ArcDelayCalc *arc_delay_calc);
  void deleteMultiDrvrNet(Vertex *vertex);
  void deleteMultiDrvrNets();
  Slew checkEdgeClkSlew(const Vertex *from_vertex,
                        const RiseFall *from_rf,
                        const Scene *scene,
                        const MinMax *min_max);
  float loadCap(const Pin *drvr_pin,
                const RiseFall *rf,
                const Scene *scene,
                const MinMax *min_max,
                ArcDelayCalc *arc_delay_calc) const;
  void parasiticLoad(const Pin *drvr_pin,
                     const RiseFall *rf,
                     const Scene *scene,
                     const MinMax *min_max,
                     const MultiDrvrNet *multi_drvr,
                     ArcDelayCalc *arc_delay_calc,
                     // Return values.
                     float &pin_cap,
                     float &wire_cap,
                     const Parasitic *&parasitic) const;
  void netCaps(const Pin *drvr_pin,
               const RiseFall *rf,
               const Scene *scene,
               const MinMax *min_max,
               const MultiDrvrNet *multi_drvr,
               // Return values.
               float &pin_cap,
               float &wire_cap,
               float &fanout,
               bool &has_net_load) const;

  // Observer for edge delay changes.
  DelayCalcObserver *observer_{nullptr};
  bool delays_seeded_{false};
  bool delays_exist_{false};
  // Vertices with invalid -to delays.
  VertexSet invalid_delays_;
  // Timing check edges with invalid delays.
  EdgeSet invalid_check_edges_;
  // Latch D->Q edges with invalid delays.
  EdgeSet invalid_latch_edges_;
  // shared by invalid_check_edges_ and invalid_latch_edges_
  std::mutex invalid_edge_lock_;
  SearchPred *search_pred_;
  SearchPred *search_non_latch_pred_;
  BfsFwdIterator *iter_;
  MultiDrvrNetMap multi_drvr_net_map_;
  std::mutex multi_drvr_lock_;
  // Percentage (0.0:1.0) change in delay that causes downstream
  // delays to be recomputed during incremental delay calculation.
  float incremental_delay_tolerance_{0.0};

  friend class FindVertexDelays;
  friend class MultiDrvrNet;
};

// Abstract base class for edge delay change observer.
class DelayCalcObserver
{
public:
  virtual ~DelayCalcObserver() = default;
  virtual void delayChangedFrom(Vertex *vertex) = 0;
  virtual void delayChangedTo(Vertex *vertex) = 0;
  virtual void checkDelayChangedTo(Vertex *vertex) = 0;
  // Called after delays or slews are recalculated.
  virtual void delaysChanged() = 0;
};

// Nets with multiple drivers (tristate, bidirect or output).
// Cache net caps to prevent N^2 net pin walk.
class MultiDrvrNet
{
public:
  VertexSeq &drvrs() { return drvrs_; }
  const VertexSeq &drvrs() const { return drvrs_; }
  Vertex *dcalcDrvr() const { return dcalc_drvr_; }
  void setDcalcDrvr(Vertex *drvr);
  bool parallelGates(const Network *network) const;
  void netCaps(const RiseFall *rf,
               const Scene *scene,
               const MinMax *min_max,
               // Return values.
               float &pin_cap,
               float &wire_cap,
               float &fanout,
               bool &has_net_load) const;
  void findCaps(const StaState *sta);

private:
  VertexSeq drvrs_;
  // Driver that triggers delay calculation for all the drivers on the net.
  Vertex *dcalc_drvr_{nullptr};
  // [drvr_rf->index][dcalc_ap->index]
  std::vector<NetCaps> net_caps_;

};

} // namespace sta
