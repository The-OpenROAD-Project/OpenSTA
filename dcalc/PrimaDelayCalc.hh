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

#include <Eigen/LU>
#include <Eigen/SparseCore>
#include <Eigen/SparseLU>
#include <array>
#include <limits>
#include <map>
#include <vector>

#include "ArcDcalcWaveforms.hh"
#include "LumpedCapDelayCalc.hh"
#include "Parasitics.hh"

namespace sta {

class ArcDelayCalc;
class StaState;
class Scene;

using PinNodeMap = std::map<const Pin*, size_t, PinIdLess>;
using NodeIndexMap = std::map<const ParasiticNode*, size_t, ParasiticNodeLess>;
using PortIndexMap = std::map<const Pin*, size_t>;
using MatrixSd = Eigen::SparseMatrix<double>;
using PinLMap = std::map<const Pin*, Eigen::VectorXd, PinIdLess>;
using WatchPinValuesMap = std::map<const Pin*, FloatSeq, PinIdLess>;
using ParasiticNodeSet = std::set<ParasiticNode*>;

using Waveform = Table;

ArcDelayCalc *
makePrimaDelayCalc(StaState *sta);

class PrimaDelayCalc : public DelayCalcBase,
                       public ArcDcalcWaveforms
{
public:
  PrimaDelayCalc(StaState *sta);
  PrimaDelayCalc(const PrimaDelayCalc &dcalc);
  ~PrimaDelayCalc() override;
  ArcDelayCalc *copy() override;
  void copyState(const StaState *sta) override;
  void clear() override;
  std::string_view name() const override { return "prima"; }
  // Prima reduced eqn order per gate.
  size_t primaReduceOrder() const { return prima_gate_order_; }
  // Prima reduced eqn order per gate.
  void setPrimaReduceOrder(size_t order);
  Parasitic *findParasitic(const Pin *drvr_pin,
                           const RiseFall *rf,
                           const Scene *scene,
                           const MinMax *min_max) override;
  bool reduceSupported() const override { return false; }
  Parasitic *reduceParasitic(const Parasitic *parasitic_network,
                             const Pin *drvr_pin,
                             const RiseFall *rf,
                             const Scene *scene,
                             const MinMax *min_max) override;
  ArcDcalcResult inputPortDelay(const Pin *drvr_pin,
                                float in_slew,
                                const RiseFall *rf,
                                const Parasitic *parasitic,
                                const LoadPinIndexMap &load_pin_index_map,
                                const Scene *scene,
                                const MinMax *min_max) override;
  ArcDcalcResult gateDelay(const Pin *drvr_pin,
                           const TimingArc *arc,
                           const Slew &in_slew,
                           float load_cap,
                           const Parasitic *parasitic,
                           const LoadPinIndexMap &load_pin_index_map,
                           const Scene *scene,
                           const MinMax *min_max) override;
  ArcDcalcResultSeq gateDelays(ArcDcalcArgSeq &dcalc_args,
                               const LoadPinIndexMap &load_pin_index_map,
                               const Scene *scene,
                               const MinMax *min_max) override;
  std::string reportGateDelay(const Pin *drvr_pin,
                              const TimingArc *arc,
                              const Slew &in_slew,
                              float load_cap,
                              const Parasitic *parasitic,
                              const LoadPinIndexMap &load_pin_index_map,
                              const Scene *scene,
                              const MinMax *min_max,
                              int digits) override;
  bool checkArgs(ArcDcalcArgSeq &dcalc_args,
                 const Scene *scene,
                 const MinMax *min_max);
  std::string failureReason();

  // Record waveform for drvr/load pin.
  void watchPin(const Pin *pin) override;
  void clearWatchPins() override;
  PinSeq watchPins() const override;
  Waveform watchWaveform(const Pin *pin) override;

protected:
  void delaySlewPocv(ArcDcalcArg &dcalc_arg,
                     size_t drvr_idx,
                     ArcDelay &gate_delay,
                     Slew &drvr_slew);
  ArcDcalcResultSeq tableDcalcResults();
  void simulate();
  void simulate1(const MatrixSd &G,
                 const MatrixSd &C,
                 const Eigen::MatrixXd &B,
                 const Eigen::VectorXd &x_init,
                 const Eigen::MatrixXd &x_to_v,
                 size_t order);
  float maxParasiticPathResistance(const ArcDcalcArg &dcalc_arg);
  float parasiticDFS(ParasiticNode *node,
                     const ParasiticResistor *from_res,
                     ParasiticNodeResistorMap &resistor_map,
                     ParasiticNodeSet &visited_nodes);
  float driverResistance(const ArcDcalcArg &dcalc_arg);
  enum class DrvrRegion {
    hold_before,
    hold_after,
    time_current,
    volt_current
  };
  struct DrvrIv {
    double i = 0.0;
    double gm = 0.0;
    DrvrRegion region = DrvrRegion::time_current;
    // Key for reusing an evaluation within one step.
    double time = 0.0;
    double ceff = 0.0;
    double v = 0.0;
    bool gm_valid = false;
    bool valid = false;
  };
  // need_gm is false when the caller only uses i (the Ceff update).
  DrvrIv driverCurrent(size_t drvr_idx,
                       double time,
                       double v,
                       bool need_gm);
  // u_ is the Norton constant I(V*) - gm*V*.
  // Returns true when any driver conductance is nonzero, so the step is
  // repeated at the solved voltage.
  bool linearizeDrivers(double time,
                        const Eigen::VectorXd &v_lin);
  // Factor G + c*C once per c. Driver gm is a rank-1 update solved with
  // the Sherman-Morrison-Woodbury formula, so the march does not refactor.
  void ensureMarch(const MatrixSd &G,
                   const MatrixSd &C,
                   const Eigen::MatrixXd &x_to_v,
                   double c_coeff,
                   size_t order);
  void formMarchHistory(const MatrixSd &C,
                        const Eigen::VectorXd &x_prev1,
                        const Eigen::VectorXd &x_prev2,
                        double c_coeff,
                        bool bdf2);
  void solveMarch(Eigen::VectorXd &x);
  void integrateStep(const MatrixSd &G,
                     const MatrixSd &C,
                     const Eigen::MatrixXd &B,
                     const Eigen::MatrixXd &x_to_v,
                     double time,
                     double c_coeff,
                     bool bdf2,
                     const Eigen::VectorXd &x_prev1,
                     const Eigen::VectorXd &x_prev2,
                     Eigen::VectorXd &x);
  void updateCeffIdrvr(double time);
  void findDriverNodeCaps();
  float holdResistanceBefore(const ArcDcalcArg &dcalc_arg);
  float holdResistanceAfter(OutputWaveforms *output_waveform);
  void initSim();
  void findLoads();
  void findNodeCount();
  void placeNode(ParasiticNode *node,
                 size_t index);
  void setOrder();
  void initCeffIdrvr();
  void setXinit();
  std::pair<size_t, bool> nodeIndex(const ParasiticNode *node);
  void stampEqns();
  void stampDriver(const ArcDcalcArg &dcalc_arg,
                   size_t drvr_idx);
  void stampResistors(const Parasitic *parasitic);
  void stampCapacitors(const Parasitic *parasitic,
                       const ArcDcalcArg &dcalc_arg,
                       NetSet &drvr_nets);
  float pinCapacitance(const Pin *pin,
                       const RiseFall *rf,
                       bool includes_pin_caps);

  void stampConductance(size_t n1,
                        double g);
  void stampConductance(size_t n1,
                        size_t n2,
                        double g);
  void stampCapacitance(size_t n1,
                        double cap);
  void stampCapacitance(size_t n1,
                        size_t n2,
                        double cap);
  void measureThresholds(double time);
  double voltage(const Pin *pin);
  double voltage(size_t node_idx);
  double voltagePrev1(size_t node_idx);
  double voltagePrev2(size_t node_idx);
  bool loadWaveformsFinished();
  ArcDcalcResultSeq dcalcResults();

  void recordWaveformStep(double time);
  void makeWaveforms(const Pin *in_pin,
                     const RiseFall *in_rf,
                     const Pin *drvr_pin,
                     const RiseFall *drvr_rf,
                     const Pin *load_pin,
                     const Scene *scene,
                     const MinMax *min_max);
  void primaReduce();
  void primaReduce2();

  void reportMatrix(std::string_view name,
                    MatrixSd &matrix);
  void reportMatrix(std::string_view name,
                    Eigen::MatrixXd &matrix);
  void reportMatrix(std::string_view name,
                    Eigen::VectorXd &matrix);
  void reportVector(std::string_view name,
                    std::vector<double> &matrix);
  void reportMatrix(MatrixSd &matrix);
  void reportMatrix(Eigen::MatrixXd &matrix);
  void reportMatrix(Eigen::VectorXd &matrix);
  void reportVector(std::vector<double> &matrix);

  ArcDcalcArgSeq *dcalc_args_{nullptr};
  ArcDcalcArg *drvr_arg_{nullptr};
  size_t drvr_count_{0};
  float load_cap_{0.0};
  const Scene *scene_{nullptr};
  const MinMax *min_max_{nullptr};
  Parasitics *parasitics_{nullptr};
  const Parasitic *parasitic_network_{nullptr};
  const RiseFall *drvr_rf_{nullptr};
  const LoadPinIndexMap *load_pin_index_map_{nullptr};

  PinNodeMap pin_node_map_;     // Parasitic pin -> array index
  NodeIndexMap node_index_map_; // Parasitic node -> array index
  std::vector<OutputWaveforms*> output_waveforms_;
  double resistance_sum_{0.0};
  
  float coupling_cap_multiplier_{0.0};
  
  size_t node_count_{0};        // Parasitic network node count
  size_t port_count_{0};        // aka drvr_count_
  size_t order_{0};             // node_count_ + port_count_

  // MNA node eqns
  // G*x(t) + C*x'(t) = B*u(t)
  MatrixSd G_;
  MatrixSd C_;
  Eigen::MatrixXd B_;
  Eigen::VectorXd x_init_;
  Eigen::VectorXd u_;

  static constexpr size_t prima_gate_order_default_{3};
  // Prima reduced MNA eqn order per gate.
  size_t prima_gate_order_{prima_gate_order_default_};
  // Prima reduced MNA eqn order.
  size_t prima_order_{0};
  Eigen::MatrixXd Vq_;
  MatrixSd Gq_;
  MatrixSd Cq_;
  Eigen::MatrixXd Bq_;
  Eigen::VectorXd xq_init_;

  // Node voltages.
  Eigen::VectorXd v_;                  // voltage[node_idx]
  Eigen::VectorXd v_prev1_;
  Eigen::VectorXd v_prev2_;

  // Indexed by driver index.
  std::vector<double> ceff_;
  // Grounded capacitance on the driver node. Floor for the Ceff update.
  std::vector<double> drvr_node_cap_;
  // Ceff at Vth
  std::vector<double> ceff_vth_;
  std::vector<double> drvr_current_;
  std::vector<DrvrIv> drvr_iv_;
  std::vector<size_t> drvr_node_idx_;
  std::vector<double> waveform_begin_;
  std::vector<double> waveform_end_;

  double time_begin_{0.0};
  double time_end_{0.0};
  double time_step_{0.0};
  double time_step_prev_{0.0};

  // Time-march factorization of A0 = G + c*C. Rebuilt when c changes
  // (backward Euler, then BDF2). Driver gm is applied in solveMarch.
  // Reduced order is 3 per driver. Above this, factor A0 once and apply
  // gm with Sherman-Morrison-Woodbury. At or below it, stamp gm into a
  // stack copy of A0 and factor that; a sparse refactor per Newton step
  // is what made stiff nets slow.
  static constexpr size_t stack_march_limit_ = 16;
  static constexpr size_t dense_march_limit_ = 128;
  // Column-major G+c*C and C for orders that factor on the stack.
  std::array<double, stack_march_limit_ * stack_march_limit_> march_a0_s_{};
  std::array<double, stack_march_limit_ * stack_march_limit_> march_c_s_{};
  bool march_ready_ = false;
  bool march_dense_ = true;
  double march_c_coeff_ = 0.0;
  size_t march_order_ = 0;
  Eigen::MatrixXd march_C_;
  Eigen::MatrixXd march_a0_;
  Eigen::PartialPivLU<Eigen::MatrixXd> march_lu_;
  Eigen::SparseLU<MatrixSd> march_solver_;
  // Column i is the reduced-basis row of driver i, and A0^{-1} times that.
  Eigen::MatrixXd march_w_;
  Eigen::MatrixXd march_p_;
  Eigen::VectorXd march_rhs_;
  Eigen::VectorXd march_hist_;
  Eigen::VectorXd march_dx_;
  Eigen::VectorXd march_z_;
  Eigen::VectorXd march_v_lin_;
  Eigen::MatrixXd march_m_;
  Eigen::VectorXd march_alpha_;
  std::vector<size_t> march_active_;

  // Waveform recording.
  WatchPinValuesMap watch_pin_values_;
  FloatSeq times_;

  float vdd_{0.0};
  float vth_{0.0};
  float vl_{0.0};
  float vh_{0.0};

  static constexpr size_t threshold_vl = 0;
  static constexpr size_t threshold_vth = 1;
  static constexpr size_t threshold_vh = 2;
  static constexpr size_t measure_threshold_count_ = 3;
  // Crossing time recorded when a threshold is not reached.
  static constexpr double unset_value_ = std::numeric_limits<double>::quiet_NaN();
  using ThresholdTimes = std::array<double, measure_threshold_count_>;
  // Vl Vth Vh
  ThresholdTimes measure_thresholds_{};
  // Indexed by node number.
  std::vector<ThresholdTimes> threshold_times_;

  // Delay calculator to use when ccs waveforms are missing from liberty.
  ArcDelayCalc *table_dcalc_{nullptr};

  std::string failure_reason_;
  ArcDcalcArg *failure_arg_{nullptr};

  using ArcDelayCalc::reduceParasitic;
};

} // namespace sta
