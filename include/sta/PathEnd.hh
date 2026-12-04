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

#include <string>

#include "GraphClass.hh"
#include "LibertyClass.hh"
#include "Path.hh"
#include "SdcClass.hh"
#include "SearchClass.hh"
#include "StaState.hh"

namespace sta {

class StaState;
class RiseFall;
class MinMax;
class ReportPath;

// PathEnds represent search endpoints that are either unconstrained
// or constrained by a timing check, output delay, data check,
// or path delay.
//
// Class hierarchy:
// PathEnd (abstract)
//  PathEndUnconstrained
//  PathEndClkConstrained (abstract)
//   PathEndPathDelay (clock is optional)
//   PathEndClkConstrainedMcp (abstract)
//    PathEndCheck
//     PathEndLatchCheck
//    PathEndOutputDelay
//    PathEndGatedClock
//    PathEndDataCheck
//
class PathEnd
{
public:
  enum class Type { unconstrained,
                    check,
                    data_check,
                    latch_check,
                    output_delay,
                    gated_clk,
                    path_delay
  };

  virtual PathEnd *copy() const = 0;
  virtual ~PathEnd() = default;
  void deletePath();
  Path *path() { return path_; }
  const Path *path() const { return path_; }
  virtual void setPath(Path *path);
  Vertex *vertex(const StaState *sta) const;
  const MinMax *minMax(const StaState *sta) const;
  // Synonym for minMax().
  const EarlyLate *pathEarlyLate(const StaState *sta) const;
  virtual const EarlyLate *clkEarlyLate(const StaState *sta) const;
  const RiseFall *transition(const StaState *sta) const;
  virtual void reportShort(const ReportPath *report) const = 0;
  virtual void reportFull(const ReportPath *report) const = 0;
  PathGroup *pathGroup() const { return path_group_; }
  void setPathGroup(PathGroup *path_group);

  // Predicates for PathEnd type.
  // Default methods overridden by respective types.
  [[nodiscard]] virtual bool isUnconstrained() const { return false; }
  [[nodiscard]] virtual bool isCheck() const { return false; }
  [[nodiscard]] virtual bool isDataCheck() const { return false; }
  [[nodiscard]] virtual bool isLatchCheck() const { return false; }
  [[nodiscard]] virtual bool isOutputDelay() const { return false; }
  [[nodiscard]] virtual bool isGatedClock() const { return false; }
  [[nodiscard]] virtual bool isPathDelay() const { return false; }
  virtual Type type() const = 0;
  virtual const char *typeName() const = 0;
  virtual int exceptPathCmp(const PathEnd *path_end,
                            const StaState *sta) const;
  virtual const Arrival &dataArrivalTime(const StaState *sta) const;
  // Arrival time with source clock offset.
  Arrival dataArrivalTimeOffset(const StaState *sta) const;
  virtual Required requiredTime(const StaState *sta) const = 0;
  // Required time with source clock offset.
  virtual Required requiredTimeOffset(const StaState *sta) const;
  virtual ArcDelay margin(const StaState *sta) const = 0;
  virtual float macroClkTreeDelay(const StaState *) const { return 0.0; }
  virtual Slack slack(const StaState *sta) const = 0;
  virtual Slack slackNoCrpr(const StaState *sta) const = 0;
  virtual Arrival borrow(const StaState *sta) const;
  const ClockEdge *sourceClkEdge(const StaState *sta) const;
  // Time offset for the path start so the path begins in the correct
  // source cycle.
  virtual float sourceClkOffset(const StaState *sta) const = 0;
  virtual Delay sourceClkLatency(const StaState *sta) const;
  virtual Delay sourceClkInsertionDelay(const StaState *sta) const;
  virtual Path *targetClkPath();
  virtual const Path *targetClkPath() const;
  virtual const Clock *targetClk(const StaState *sta) const;
  virtual const ClockEdge *targetClkEdge(const StaState *sta) const;
  const RiseFall *targetClkEndTrans(const StaState *sta) const;
  // Target clock with cycle accounting and source clock offsets.
  virtual float targetClkTime(const StaState *sta) const;
  // Time offset for the target clock.
  virtual float targetClkOffset(const StaState *sta) const;
  // Target clock with source clock offset.
  virtual Arrival targetClkArrival(const StaState *sta) const;
  // Target clock tree delay.
  virtual Delay targetClkDelay(const StaState *sta) const;
  virtual Delay targetClkInsertionDelay(const StaState *sta) const;
  // Does NOT include inter-clk uncertainty.
  virtual float targetNonInterClkUncertainty(const StaState *sta) const;
  virtual float interClkUncertainty(const StaState *sta) const;
  // Target clock uncertainty + inter-clk uncertainty.
  virtual float targetClkUncertainty(const StaState *sta) const;
  virtual float targetClkMcpAdjustment(const StaState *sta) const;
  // Target clock path margin (set_path_margin).
  virtual float targetClkPathMargin(const StaState *sta) const;
  virtual bool hasPathMargin() const { return false; }
  virtual PathMargin *pathMargin() const { return nullptr; }
  virtual const TimingRole *checkRole(const StaState *sta) const;
  const TimingRole *checkGenericRole(const StaState *sta) const;
  virtual bool pathDelayMarginIsExternal() const;
  virtual PathDelay *pathDelay() const;
  // This returns the crpr signed with respect to the check type.
  // Positive for setup, negative for hold.
  virtual Crpr checkCrpr(const StaState *sta) const;
  virtual Crpr crpr(const StaState *sta) const;
  virtual MultiCyclePath *multiCyclePath() const;
  virtual TimingArc *checkArc() const { return nullptr; }
  // PathEndDataCheck data clock path.
  virtual const Path *dataClkPath() const { return nullptr; }
  virtual Delay clkSkew(const StaState *sta);
  [[nodiscard]] virtual bool ignoreClkLatency(const StaState *) const { return false; }

  static bool less(const PathEnd *path_end1,
                   const PathEnd *path_end2,
                   // Compare slack (if constrained), or arrival when false.
                   bool cmp_slack,
                   const StaState *sta);
  static int cmp(const PathEnd *path_end1,
                 const PathEnd *path_end2,
                 // Compare slack (if constrained), or arrival when false.
                 bool cmp_slack,
                 const StaState *sta);
  static int cmpSlack(const PathEnd *path_end1,
                      const PathEnd *path_end2,
                      const StaState *sta);
  static int cmpArrival(const PathEnd *path_end1,
                        const PathEnd *path_end2,
                        const StaState *sta);
  static int cmpNoCrpr(const PathEnd *path_end1,
                       const PathEnd *path_end2,
                       const StaState *sta);

  // Helper common to multiple PathEnd classes and used
  // externally.
  // Target clock insertion delay + latency.
  static Delay checkTgtClkDelay(const Path *tgt_clk_path,
                                const ClockEdge *tgt_clk_edge,
                                const TimingRole *check_role,
                                const StaState *sta);
  static void checkTgtClkDelay(const Path *tgt_clk_path,
                               const ClockEdge *tgt_clk_edge,
                               const TimingRole *check_role,
                               const StaState *sta,
                               // Return values.
                               Delay &insertion,
                               Delay &latency);
  static float checkClkUncertainty(const ClockEdge *src_clk_edge,
                                   const ClockEdge *tgt_clk_edge,
                                   const Path *tgt_clk_path,
                                   const TimingRole *check_role,
                                   const Sdc *sdc,
                                   // OpenROAD fork: analysis_corner support.
                                   const Scene *scene = nullptr);
  // Non inter-clock uncertainty.
  static float checkTgtClkUncertainty(const Path *tgt_clk_path,
                                      const ClockEdge *tgt_clk_edge,
                                      const TimingRole *check_role,
                                      const StaState *sta,
                                      // OpenROAD fork: analysis_corner support.
                                      const Scene *scene = nullptr);
  static float checkSetupMcpAdjustment(const ClockEdge *src_clk_edge,
                                       const ClockEdge *tgt_clk_edge,
                                       const MultiCyclePath *mcp,
                                       int default_cycles,
                                       Sdc *sdc);

protected:
  PathEnd(Path *path);
  static void checkInterClkUncertainty(const ClockEdge *src_clk_edge,
                                       const ClockEdge *tgt_clk_edge,
                                       const TimingRole *check_role,
                                       const Sdc *sdc,
                                       float &uncertainty,
                                       bool &exists,
                                       // OpenROAD fork: analysis_corner support.
                                       const Scene *scene = nullptr);
  static float outputDelayMargin(OutputDelay *output_delay,
                                 const Path *path,
                                 const StaState *sta);
  static Delay outputDelayTgtClkDelay(const OutputDelay *output_delay,
                                      const Path *path,
                                      const ClockEdge *tgt_clk_edge,
                                      const TimingRole *check_role,
                                      const StaState *sta);
  // returns insertion, latency.
  static std::pair<Delay, Delay>
  outputDelayTgtClkLatencyInsertion(const OutputDelay *output_delay,
                                    const Path *path,
                                    const ClockEdge *tgt_clk_edge,
                                    const TimingRole *check_role,
                                    const StaState *sta);
  static float pathDelaySrcClkOffset(const Path *path,
                                     PathDelay *path_delay,
                                     Arrival src_clk_arrival,
                                     const StaState *sta);
  static bool ignoreClkLatency(const Path *path,
                               PathDelay *path_delay,
                               const StaState *sta);
  virtual int setupDefaultCycles() const { return 1; }

  Path *path_;
  PathGroup *path_group_{nullptr};
};

class PathEndUnconstrained : public PathEnd
{
public:
  PathEndUnconstrained(Path *path);
  Type type() const override;
  const char *typeName() const override;
  PathEnd *copy() const override;
  void reportShort(const ReportPath *report) const override;
  void reportFull(const ReportPath *report) const override;
  bool isUnconstrained() const override;
  Required requiredTime(const StaState *sta) const override;
  Required requiredTimeOffset(const StaState *sta) const override;
  ArcDelay margin(const StaState *sta) const override;
  Slack slack(const StaState *sta) const override;
  Slack slackNoCrpr(const StaState *sta) const override;
  float sourceClkOffset(const StaState *sta) const override;
};

class PathEndClkConstrained : public PathEnd
{
public:
  float sourceClkOffset(const StaState *sta) const override;
  Delay sourceClkLatency(const StaState *sta) const override;
  Delay sourceClkInsertionDelay(const StaState *sta) const override;
  const Clock *targetClk(const StaState *sta) const override;
  const ClockEdge *targetClkEdge(const StaState *sta) const override;
  Path *targetClkPath() override;
  const Path *targetClkPath() const override;
  float targetClkTime(const StaState *sta) const override;
  float targetClkOffset(const StaState *sta) const override;
  Arrival targetClkArrival(const StaState *sta) const override;
  Delay targetClkDelay(const StaState *sta) const override;
  Delay targetClkInsertionDelay(const StaState *sta) const override;
  float targetNonInterClkUncertainty(const StaState *sta) const override;
  float interClkUncertainty(const StaState *sta) const override;
  float targetClkUncertainty(const StaState *sta) const override;
  float targetClkPathMargin(const StaState *sta) const override;
  bool hasPathMargin() const override { return path_margin_ != nullptr; }
  PathMargin *pathMargin() const override { return path_margin_; }
  Crpr crpr(const StaState *sta) const override;
  Required requiredTime(const StaState *sta) const override;
  Slack slack(const StaState *sta) const override;
  Slack slackNoCrpr(const StaState *sta) const override;
  int exceptPathCmp(const PathEnd *path_end,
                    const StaState *sta) const override;
  void setPath(Path *path) override;

protected:
  PathEndClkConstrained(Path *path,
                        Path *clk_path,
                        PathMargin *path_margin);
  float sourceClkOffset(const ClockEdge *src_clk_edge,
                        const ClockEdge *tgt_clk_edge,
                        const TimingRole *check_role,
                        const StaState *sta) const;
  // Internal to slackNoCrpr.
  virtual Arrival targetClkArrivalNoCrpr(const StaState *sta) const;
  virtual Required requiredTimeNoCrpr(const StaState *sta) const;

  Path *clk_path_;
  PathMargin *path_margin_;
  mutable Crpr crpr_;
  mutable bool crpr_valid_{false};
};

class PathEndClkConstrainedMcp : public PathEndClkConstrained
{
public:
  MultiCyclePath *multiCyclePath() const override { return mcp_; }
  float targetClkMcpAdjustment(const StaState *sta) const override;
  int exceptPathCmp(const PathEnd *path_end,
                    const StaState *sta) const override;

protected:
  PathEndClkConstrainedMcp(Path *path,
                           Path *clk_path,
                           MultiCyclePath *mcp,
                           PathMargin *path_margin);
  float checkMcpAdjustment(const Path *path,
                           const ClockEdge *tgt_clk_edge,
                           const StaState *sta) const;
  void findHoldMcps(const ClockEdge *tgt_clk_edge,
                    const MultiCyclePath *&setup_mcp,
                    const MultiCyclePath *&hold_mcp,
                    const StaState *sta) const;

  MultiCyclePath *mcp_;
};

// Path constrained by timing check.
class PathEndCheck : public PathEndClkConstrainedMcp
{
public:
  PathEndCheck(Path *path,
               TimingArc *check_arc,
               Edge *check_edge,
               Path *clk_path,
               MultiCyclePath *mcp,
               PathMargin *path_margin,
               const StaState *sta);
  PathEnd *copy() const override;
  Type type() const override;
  const char *typeName() const override;
  void reportShort(const ReportPath *report) const override;
  void reportFull(const ReportPath *report) const override;
  bool isCheck() const override { return true; }
  ArcDelay margin(const StaState *sta) const override;
  float macroClkTreeDelay(const StaState *sta) const override;
  const TimingRole *checkRole(const StaState *sta) const override;
  TimingArc *checkArc() const override { return check_arc_; }
  int exceptPathCmp(const PathEnd *path_end,
                    const StaState *sta) const override;
  Delay clkSkew(const StaState *sta) override;

protected:
  Delay sourceClkDelay(const StaState *sta) const;
  Required requiredTimeNoCrpr(const StaState *sta) const override;

  TimingArc *check_arc_;
  Edge *check_edge_;
};

// PathEndClkConstrained::clk_path_ is the latch enable.
class PathEndLatchCheck : public PathEndCheck
{
public:
  PathEndLatchCheck(Path *path,
                    TimingArc *check_arc,
                    Edge *check_edge,
                    Path *disable_path,
                    MultiCyclePath *mcp,
                    PathMargin *path_margin,
                    PathDelay *path_delay,
                    const StaState *sta);
  Type type() const override;
  const char *typeName() const override;
  float sourceClkOffset(const StaState *sta) const override;
  bool isCheck() const override { return false; }
  bool isLatchCheck() const override { return true; }
  PathDelay *pathDelay() const override { return path_delay_; }
  PathEnd *copy() const override;
  Path *latchDisable();
  const Path *latchDisable() const;
  void reportShort(const ReportPath *report) const override;
  void reportFull(const ReportPath *report) const override;
  const TimingRole *checkRole(const StaState *sta) const override;
  Required requiredTime(const StaState *sta) const override;
  Arrival borrow(const StaState *sta) const override;
  float targetClkTime(const StaState *sta) const override;
  float targetClkOffset(const StaState *sta) const override;
  Arrival targetClkWidth(const StaState *sta) const;
  int exceptPathCmp(const PathEnd *path_end,
                    const StaState *sta) const override;
  void latchRequired(const StaState *sta,
                     // Return values.
                     Required &required,
                     Delay &borrow,
                     Arrival &adjusted_data_arrival,
                     Delay &time_given_to_startpoint) const;
  void latchBorrowInfo(const StaState *sta,
                       // Return values.
                       float &nom_pulse_width,
                       Delay &open_latency,
                       Delay &latency_diff,
                       float &open_uncertainty,
                       Crpr &open_crpr,
                       Crpr &crpr_diff,
                       Delay &max_borrow,
                       bool &borrow_limit_exists) const;
  bool ignoreClkLatency(const StaState *sta) const override;

protected:
  Path *disable_path_;
  PathDelay *path_delay_;
  // Source clk arrival for set_max_delay -ignore_clk_latency.
  Arrival src_clk_arrival_;
};

// Path constrained by an output delay.
// If there is a reference pin, clk_path_ is the reference pin clock.
// If there is a path delay PathEndPathDelay is used instead of this.
class PathEndOutputDelay : public PathEndClkConstrainedMcp
{
public:
  PathEndOutputDelay(OutputDelay *output_delay,
                     Path *path,
                     Path *clk_path,
                     MultiCyclePath *mcp,
                     PathMargin *path_margin,
                     const StaState *sta);
  PathEnd *copy() const override;
  Type type() const override;
  const char *typeName() const override;
  void reportShort(const ReportPath *report) const override;
  void reportFull(const ReportPath *report) const override;
  bool isOutputDelay() const override { return true; }
  ArcDelay margin(const StaState *sta) const override;
  const TimingRole *checkRole(const StaState *sta) const override;
  const ClockEdge *targetClkEdge(const StaState *sta) const override;
  Delay targetClkDelay(const StaState *sta) const override;
  Delay targetClkInsertionDelay(const StaState *sta) const override;
  Crpr crpr(const StaState *sta) const override;
  int exceptPathCmp(const PathEnd *path_end,
                    const StaState *sta) const override;

protected:
  Arrival targetClkArrivalNoCrpr(const StaState *sta) const override;
  Arrival tgtClkDelay(const ClockEdge *tgt_clk_edge,
                      const TimingRole *check_role,
                      const StaState *sta) const;
  void tgtClkDelay(const ClockEdge *tgt_clk_edge,
                   const TimingRole *check_role,
                   const StaState *sta,
                   // Return values.
                   Arrival &insertion,
                   Arrival &latency) const;

  OutputDelay *output_delay_;
};

// Clock path constrained clock gating signal.
class PathEndGatedClock : public PathEndClkConstrainedMcp
{
public:
  PathEndGatedClock(Path *gating_ref,
                    Path *clk_path,
                    const TimingRole *check_role,
                    MultiCyclePath *mcp,
                    PathMargin *path_margin,
                    ArcDelay margin,
                    const StaState *sta);
  PathEnd *copy() const override;
  Type type() const override;
  const char *typeName() const override;
  void reportShort(const ReportPath *report) const override;
  void reportFull(const ReportPath *report) const override;
  bool isGatedClock() const override { return true; }
  ArcDelay margin(const StaState *) const override { return margin_; }
  const TimingRole *checkRole(const StaState *sta) const override;
  int exceptPathCmp(const PathEnd *path_end,
                    const StaState *sta) const override;

protected:
  const TimingRole *check_role_;
  ArcDelay margin_;
};

class PathEndDataCheck : public PathEndClkConstrainedMcp
{
public:
  PathEndDataCheck(DataCheck *check,
                   Path *data_path,
                   Path *data_clk_path,
                   MultiCyclePath *mcp,
                   PathMargin *path_margin,
                   const StaState *sta);
  PathEnd *copy() const override;
  Type type() const override;
  const char *typeName() const override;
  void reportShort(const ReportPath *report) const override;
  void reportFull(const ReportPath *report) const override;
  bool isDataCheck() const override { return true; }
  const ClockEdge *targetClkEdge(const StaState *sta) const override;
  const TimingRole *checkRole(const StaState *sta) const override;
  ArcDelay margin(const StaState *sta) const override;
  int exceptPathCmp(const PathEnd *path_end,
                    const StaState *sta) const override;
  const Path *dataClkPath() const override { return data_clk_path_; }

protected:
  Path *clkPath(Path *path,
                const StaState *sta);
  Arrival requiredTimeNoCrpr(const StaState *sta) const override;
  // setup uses zero cycle default
  int setupDefaultCycles() const override { return 0; }

  Path *data_clk_path_;
  DataCheck *check_;
};

// Path constrained by set_min/max_delay.
// "Clocked" when path delay ends at timing check pin.
// May end at output with set_output_delay.
class PathEndPathDelay : public PathEndClkConstrained
{
public:
  // Vanilla path delay.
  PathEndPathDelay(PathDelay *path_delay,
                   Path *path,
                   const StaState *sta);
  // Path delay to timing check.
  PathEndPathDelay(PathDelay *path_delay,
                   Path *path,
                   Path *clk_path,
                   TimingArc *check_arc,
                   Edge *check_edge,
                   const StaState *sta);
  // Path delay to output with set_output_delay.
  PathEndPathDelay(PathDelay *path_delay,
                   Path *path,
                   OutputDelay *output_delay,
                   const StaState *sta);
  PathEnd *copy() const override;
  Type type() const override;
  const char *typeName() const override;
  void reportShort(const ReportPath *report) const override;
  void reportFull(const ReportPath *report) const override;
  bool isPathDelay() const override { return true; }
  const TimingRole *checkRole(const StaState *sta) const override;
  bool pathDelayMarginIsExternal() const override;
  PathDelay *pathDelay() const override { return path_delay_; }
  ArcDelay margin(const StaState *sta) const override;
  float sourceClkOffset(const StaState *sta) const override;
  const ClockEdge *targetClkEdge(const StaState *sta) const override;
  float targetClkTime(const StaState *sta) const override;
  float targetClkOffset(const StaState *sta) const override;
  Delay targetClkDelay(const StaState *sta) const override;
  TimingArc *checkArc() const override { return check_arc_; }
  Required requiredTime(const StaState *sta) const override;
  Required requiredTimeNoCrpr(const StaState *sta) const override;
  int exceptPathCmp(const PathEnd *path_end,
                    const StaState *sta) const override;
  [[nodiscard]] bool hasOutputDelay() const { return output_delay_ != nullptr; }
  bool ignoreClkLatency(const StaState *sta) const override;

protected:
  Arrival targetClkArrivalNoCrpr(const StaState *sta) const override;
  void findSrcClkArrival(const StaState *sta);

  PathDelay *path_delay_;
  TimingArc *check_arc_;
  Edge *check_edge_;
  // Output delay is nullptr when there is no output delay at the endpoint.
  OutputDelay *output_delay_;
  // Source clk arrival for set_min/max_delay -ignore_clk_latency.
  Arrival src_clk_arrival_;
};

////////////////////////////////////////////////////////////////

// Compare slack or arrival for unconstrained path ends and pin names,
// transitions along the source path.
class PathEndLess
{
public:
  PathEndLess(bool cmp_slack,
              const StaState *sta);
  bool operator()(const PathEnd *path_end1,
                  const PathEnd *path_end2) const;

protected:
  bool cmp_slack_;
  const StaState *sta_;
};

// Compare slack or arrival for unconstrained path ends.
class PathEndSlackLess
{
public:
  PathEndSlackLess(bool cmp_slack,
                   const StaState *sta);
  bool operator()(const PathEnd *path_end1,
                  const PathEnd *path_end2) const;

protected:
  bool cmp_slack_;
  const StaState *sta_;
};

class PathEndNoCrprLess
{
public:
  PathEndNoCrprLess(const StaState *sta);
  bool operator()(const PathEnd *path_end1,
                  const PathEnd *path_end2) const;

protected:
  const StaState *sta_;
};

} // namespace sta
