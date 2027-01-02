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
#include <map>
#include <string>
#include <unordered_map>
#include <utility>

#include "Bdd.hh"
#include "Network.hh"
#include "PowerClass.hh"
#include "SdcClass.hh"
#include "StaConfig.hh"  // CUDD
#include "StaState.hh"

struct DdNode;
struct DdManager;

namespace sta {

class Sta;
class Scene;
class PropActivityVisitor;
class BfsFwdIterator;
class Vertex;
class ClkNetwork;

using SeqPin = std::pair<const Instance*, LibertyPort*>;

// ---- OpenROAD fork: clock gated register sampling (begin) ----
// The root drivers of the enables (clock gates, other inputs of cells on
// the clock path and hold inputs) that gate the edges at which a register
// samples its data, and the clock pin they gate: a port, or the output of
// the first clock cell that is not a buffer or a gate (divider, mux,
// macro). Registers with the same clock and a shared enable, or no
// enables, sample at related edges.
// OpenROAD fork: clock gated register sampling.
// BDD variable index -> probability of (previous value, current value).
typedef std::map<unsigned, std::array<std::array<float, 2>, 2>> PwrVarChangeProbs;

struct PwrSampleDomain
{
  const Pin *clock = nullptr;
  std::vector<const Pin*> enables;
  bool operator==(const PwrSampleDomain &other) const = default;
  bool related(const PwrSampleDomain &other) const;
};
// ---- OpenROAD fork: clock gated register sampling (end) ----

class SeqPinHash
{
public:
  SeqPinHash(const Network *network);
  size_t operator()(const SeqPin &pin) const;

private:
  const Network *network_;
};

class SeqPinEqual
{
public:
  bool operator()(const SeqPin &pin1,
		  const SeqPin &pin2) const;
};

using PwrActivityMap = std::unordered_map<const Pin*, PwrActivity>;
using PwrSeqActivityMap = std::unordered_map<SeqPin, PwrActivity,
                                             SeqPinHash, SeqPinEqual>;

// The Power class has access to Sta components directly for
// convenience but also requires access to the Sta class member functions.
class Power : public StaState
{
public:
  Power(StaState *sta);
  void clear();
  // Clear network/graph-dependent state.
  // Preserve set_power_activity annotations.
  void clearNonSdc();
  // Remove the activities of a pin that is about to be deleted.
  void deletePinBefore(const Pin *pin);
  // OpenROAD fork: clear net-inherited SAIF/VCD activity from a load pin
  // about to be disconnected from its net (keeps driver and explicit user
  // activity).
  void disconnectPinBefore(const Pin *pin);
  void activitiesInvalid();
  void reportDesign(const Scene *scene,
                    int digits);
  void reportInsts(const InstanceSeq &insts,
                   const Scene *scene,
                   int digits);
  void reportHighestInsts(size_t count,
                          const Scene *scene,
                          int digits);
  void reportDesignJson(const Scene *scene,
                        int digits);
  void reportInstsJson(const InstanceSeq &insts,
                       const Scene *scene,
                       int digits);
  InstPowers highestInstPowers(size_t count,
                               const Scene *scene);
  InstPowers sortInstsByPower(const InstanceSeq &insts,
                              const Scene *scene);

  void power(const Scene *scene,
	     // Return values.
	     PowerResult &total,
	     PowerResult &sequential,
  	     PowerResult &combinational,
             PowerResult &clock,
	     PowerResult &macro,
	     PowerResult &pad);
  PowerResult power(const Instance *inst,
                    const Scene *scene);

  void setGlobalActivity(float density,
			 float duty);
  void unsetGlobalActivity();
  void setInputActivity(float density,
			float duty);
  void unsetInputActivity();
  void setInputPortActivity(const Port *input_port,
			    float density,
			    float duty);
  void unsetInputPortActivity(const Port *input_port);
  PwrActivity pinActivity(const Pin *pin,
                          const Scene *scene);
  // OpenROAD fork: power activity simulation. new_input false is for netlist
  // edits that move an existing annotation to another pin; activity
  // simulation results are kept, as for other netlist edits.
  void setUserActivity(const Pin *pin,
		       float density,
		       float duty,
		       PwrActivityOrigin origin,
		       bool new_input = true);
  void unsetUserActivity(const Pin *pin,
                         bool new_input = true);
  bool hasUserActivity(const Pin *pin);
  PwrActivity &userActivity(const Pin *pin);
  void reportActivityAnnotation(bool report_unannotated,
                                bool report_annotated);
  float clockMinPeriod(const Sdc *sdc);
  float clockMinPeriod();
  void powerInvalid();
  // ---- OpenROAD fork: power activity simulation (begin) ----
  // Annotate activities from a random zero-delay simulation of the
  // combinational logic between sources with their formula activities, or
  // (full) of the whole netlist after the settle cycles. A command run reports
  // statistics and simulates clocks with different periods at the fastest
  // period (with a warning); the automatic run in a simulation mode is
  // silent and leaves such designs to the formulas.
  void simulateActivities(const Scene *scene,
                          bool full,
                          int settle_cycles,
                          int cycles,
                          int lanes,
                          uint64_t seed,
                          bool command);
  // Vectorless activities are propagated with per-cell formulas (default)
  // or come from a simulation run before power is reported.
  void setActivityMode(PwrActivityMode mode);
  // ---- OpenROAD fork: power activity simulation (end) ----

protected:
  // ---- OpenROAD fork: power activity simulation ----
  friend class ActivitySim;
  PwrActivity &activity(const Pin *pin);
  bool inClockNetwork(const Instance *inst,
                      const ClkNetwork *clk_network);
  void powerInside(const Instance *hinst,
                   const Scene *scene,
                   PowerResult &result);
  void ensureActivities(const Scene *scene);
  // OpenROAD fork: power activity simulation
  void ensureSimulation(const Scene *scene);
  void propagateRegActivities(BfsFwdIterator &bfs,
                              PropActivityVisitor &visitor);
  void setSeqActivity(const Instance *reg,
		      LibertyPort *output,
		      PwrActivity &activity);
  bool hasSeqActivity(const Instance *reg,
		      LibertyPort *output);
  PwrActivity &seqActivity(const Instance *reg,
                           LibertyPort *output);
  bool hasActivity(const Pin *pin);
  void setActivity(const Pin *pin,
		   PwrActivity &activity);
  PwrActivity findActivity(const Pin *pin);
  void reportPowerRowJson(std::string_view type,
                          const PowerResult &power,
                          int digits,
                          std::string_view eol);
  void reportPowerInstJson(const Instance *inst,
                           const PowerResult &power,
                           int digits);

  void ensureInstPowers();
  void findInstPowers();
  // Optional out_caps holds precomputed output load caps in pinIterator order;
  // optional bdd_mgr supplies a worker-owned BDD manager instead of bdd_.
  PowerResult power(const Instance *inst,
                    LibertyCell *cell,
                    const Scene *scene,
                    const float *out_caps = nullptr,
                    Bdd *bdd_mgr = nullptr);
  void findInternalPower(const Instance *inst,
                         LibertyCell *cell,
                         const Scene *scene,
                         // Return values.
                         PowerResult &result,
                         const float *out_caps = nullptr,
                         Bdd *bdd_mgr = nullptr);
  void findInputInternalPower(const Pin *to_pin,
			      LibertyPort *to_port,
			      const Instance *inst,
			      LibertyCell *cell,
			      PwrActivity &to_activity,
			      float load_cap,
                              const Scene *scene,
			      // Return values.
			      PowerResult &result,
			      Bdd *bdd_mgr = nullptr);
  void findOutputInternalPower(const LibertyPort *to_port,
			       const Instance *inst,
			       LibertyCell *cell,
			       PwrActivity &to_activity,
			       float load_cap,
                               const Scene *scene,
			       // Return values.
			       PowerResult &result,
			       Bdd *bdd_mgr = nullptr);
  void findLeakagePower(const Instance *inst,
			LibertyCell *cell,
                        const Scene *scene,
			// Return values.
			PowerResult &result,
			Bdd *bdd_mgr = nullptr);
  void findSwitchingPower(const Instance *inst,
                          LibertyCell *cell,
                          const Scene *scene,
                          // Return values.
                          PowerResult &result,
                          const float *out_caps = nullptr);
  float getSlew(Vertex *vertex,
                const RiseFall *rf,
                const Scene *scene);
  // Average rise/fall slew of pin in the current scene (getSlew). Ideal
  // clocks use their ideal slew, not the unbuffered graph slew.
  float getAvgRfSlew(const Pin *pin);
  const Clock *findInstClk(const Instance *inst);
  const Clock *findClk(const Pin *to_pin);
  float clockDuty(const Clock *clk);
  PwrActivity findSeqActivity(const Instance *inst,
			      LibertyPort *port);
  float portVoltage(LibertyCell *cell,
		    const LibertyPort *port,
                    const Scene *scene,
                    const MinMax *min_max);
  float pgPortVoltage(LibertyCell *cell,
		      const LibertyPort *pg_port,
                      const Scene *scene,
                      const MinMax *min_max);
  void seedActivities(BfsFwdIterator &bfs);
  void seedRegOutputActivities(const Instance *reg,
			       const Sequential &seq,
			       LibertyPort *output,
			       bool invert);
  void seedRegOutputActivities(const Instance *inst,
			       BfsFwdIterator &bfs);
  void seedRegOutputActivities(const Instance *inst,
                               const LibertyCell *test_cell,
                               const SequentialSeq &seqs,
                               BfsFwdIterator &bfs);
  void seedClkGateOutputActivities(const Instance *inst,
                                   BfsFwdIterator &bfs);
  PwrActivity evalActivity(FuncExpr *expr,
			   const Instance *inst);
  PwrActivity evalActivity(FuncExpr *expr,
			   const Instance *inst,
			   const LibertyPort *cofactor_port,
			   bool cofactor_positive);
  float findInputDuty(const Instance *inst,
		      FuncExpr *func,
		      const InternalPower *pwr,
		      Bdd *bdd_mgr = nullptr);
  float evalDiffDuty(FuncExpr *expr,
                     LibertyPort *from_port,
                     FuncExpr *when,
                     const Instance *inst,
                     Bdd *bdd_mgr = nullptr);
  // OpenROAD fork: clock gated register sampling.
  bool evalBddChangeProbs(const std::vector<std::pair<DdNode *, DdNode *>> &pairs,
                          const Instance *inst,
                          float sample_period,
                          // Return values.
                          std::vector<float> &probs,
                          float &period);
  bool evalVarChangeProbs(const Instance *inst,
                          float sample_period,
                          // Return values.
                          PwrVarChangeProbs &var_probs,
                          float &period);
  bool evalBddChangeDensity(DdNode *bdd,
                            const Instance *inst,
                            // Return value.
                            float &density);
  // OpenROAD fork: clock gated register sampling.
  float regClkPeriod(const Instance *reg,
                     const Sequential &seq);
  float launchClkPeriod(const Pin *pin);
  float maxPropagatedDensity(const Pin *pin);
  void seedFuncLessOutputActivities(BfsFwdIterator &bfs);
  // OpenROAD fork: power activity simulation
  void seedSimulationActivities(BfsFwdIterator &bfs);
  const Pin *annotatedStatePin(const Instance *reg,
                               const LibertyPort *state,
                               // Return value.
                               bool &invert);
  bool seedAnnotatedRegOutput(const Instance *reg,
                              const Sequential &seq,
                              LibertyPort *output,
                              bool invert);
  // OpenROAD fork: clock gated register sampling.
  static float sampledChange(float change,
                             float duty,
                             float p,
                             bool synchronous);
  bool stateInNextState(const Sequential &seq);
  void stateNextCofactors(const Sequential &seq,
                          DdNode *bdd,
                          // Return values.
                          DdNode *state_next[2]);
  float dataPeriod(const Instance *reg,
                   const FuncExpr *data,
                   float period);
  const Pin *netDriver(const Pin *pin);
  bool combInputs(const Pin *drvr,
                  // Return value.
                  PinSeq &inputs);
  void clockDomain(const Pin *clk_pin,
                   // Return value.
                   PwrSampleDomain &domain);
  void rootDrivers(const Pin *pin,
                   // Return value.
                   std::vector<const Pin*> &roots);
  const PwrSampleDomain &regSampleDomain(const Instance *reg,
                                         const Sequential &seq);
  const std::vector<PwrSampleDomain> &driverSampleDomains(const Pin *drvr,
                                                          int depth);
  bool dataInSampleDomain(const Instance *reg,
                          const Sequential &seq);
  void evalRegOutputActivity(const Instance *reg,
                             const Sequential &seq,
                             float in_density,
                             float in_duty,
                             float clk_density,
                             // Return values.
                             float &out_density,
                             float &out_duty);
  float evalRegLoadDensity(const Instance *reg,
                           DdNode *state_next[2],
                           float clk_density,
                           float period,
                           float data_period,
                           bool same_domain);
  bool evalRegHoldActivity(const Instance *reg,
                           const Sequential &seq,
                           float clk_density,
                           float period,
                           float data_period,
                           bool same_domain,
                           // Return values.
                           float &density,
                           float &duty);
  LibertyPort *findLinkPort(const LibertyCell *cell,
                            const LibertyPort *scene_port);
  Pin *findLinkPin(const Instance *inst,
                   const LibertyPort *scene_port);
  // Probability that any clock gate test enable of inst is 1.
  float clockGateTestDuty(const Instance *inst);
  void clockGatePins(const Instance *inst,
                     // Return values.
                     const Pin *&enable,
                     const Pin *&clk,
                     const Pin *&gclk) const;
  float evalBddActivity(DdNode *bdd,
                        const Instance *inst);
  float evalBddDuty(DdNode *bdd,
                    const Instance *inst,
                    Bdd *bdd_mgr = nullptr);
  // Probability that a when condition is true. Output pins are replaced by
  // their functions so conditions such as "!A & Y" on an inverter are not
  // evaluated as if A and Y were independent.
  float whenDuty(FuncExpr *when,
                 const Instance *inst,
                 Bdd *bdd_mgr = nullptr);
  // Referenced BDD of a when condition with output pins replaced by their
  // functions. The caller dereferences it and clears the BDD variable map.
  DdNode *whenBdd(FuncExpr *when,
                  const Instance *inst,
                  Bdd *bdd_mgr = nullptr);
  size_t pinCount();

private:
  const Scene *scene_{nullptr};
  // Port/pin activities set by set_pin_activity.
  // set_pin_activity -global
  PwrActivity global_activity_;
  // set_pin_activity -input
  PwrActivity input_activity_;
  // set_pin_activity -input_ports -pins
  PwrActivityMap user_activity_map_;
  // Propagated activities.
  PwrActivityMap activity_map_;
  PwrSeqActivityMap seq_activity_map_{100,
                                        SeqPinHash(network_),
                                        SeqPinEqual()};
  bool activities_valid_{false};
  // ---- OpenROAD fork: power activity simulation (begin) ----
  PwrActivityMode activity_mode_{PwrActivityMode::vectorless};
  // The simulation annotations match the current inputs and SDC.
  bool activity_sim_valid_{false};
  const Mode *activity_sim_mode_{nullptr};
  bool activity_sim_fallback_warned_{false};
  // Automatic run in a simulation mode (shorter than the command defaults).
  static constexpr int activity_sim_settle_cycles_ = 300;
  static constexpr int activity_sim_cycles_ = 1300;
  static constexpr int activity_sim_lanes_ = 64;
  static constexpr uint64_t activity_sim_seed_ = 1;
  void clearActivitySimResults();
  // A generated clock whose source pin is driven by a cell with a function
  // or a clock gate, so it comes from the design logic.
  bool simulatedClockSource(const Clock *clk);
  float findSimulationClocks(const Scene *scene,
                             bool full,
                             bool command,
                             // Return value.
                             std::vector<const Clock *> &clocks);
  bool checkSimulationClocks(const std::vector<const Clock *> &clocks,
                             float period,
                             bool full,
                             bool command);
  // Activities must be propagated again; the simulation is still valid.
  void propagationInvalid();
  // ---- OpenROAD fork: power activity simulation (end) ----
  Bdd bdd_;
  std::map<const Instance*, PowerResult, InstanceIdLess> instance_powers_{
      InstanceIdLess(network_)};
  bool instance_powers_valid_{false};

  static constexpr int max_activity_passes_ = 50;
  // OpenROAD fork: clock gated register sampling.
  std::map<std::pair<const Instance*, const Sequential*>, PwrSampleDomain>
    reg_domain_cache_;
  std::unordered_map<const Pin*, std::vector<PwrSampleDomain>>
    drvr_domains_cache_;
  std::unordered_map<const Pin*, float> launch_period_cache_;
  // OpenROAD fork: clock gated register sampling. 0.0 for no clock.
  std::unordered_map<const Pin*, float> data_clk_period_cache_;
  bool convergence_warned_{false};
  bool slew_limit_warned_{false};

  friend class PropActivityVisitor;
};

} // namespace sta
