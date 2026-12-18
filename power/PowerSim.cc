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
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.
//
// The origin of this software must not be misrepresented; you must not
// claim that you wrote it. If you use this software in a product, an
// acknowledgment in the product documentation would be
// appreciated but is not required.
//
// Altered source versions must be plainly marked as such, and must not be
// misrepresented as being the original software.
//
// This notice may not be removed or altered from any source distribution.

// ---- OpenROAD fork: power activity simulation (whole file) ----

// Vectorless activities from a random zero-delay simulation. Activities are
// first propagated with the formulas. Each net holds a few 64 bit words, one
// bit per independent random copy (lane) of the design. Reconvergent fanout
// and correlation between the inputs of a cell are seen by the simulation,
// which the formulas, with independent inputs, do not see.
//
// Combinational mode: primary inputs and the outputs of registers, latches,
// clock gates, macros and cells on the clock network are two state
// processes with their formula activity, and the combinational cells
// between them are evaluated once per clock cycle.
//
// Full mode: registers, latches and clock gates are simulated too. Primary
// inputs and macro outputs are the two state processes; clock ports follow
// their clock. Every clock cycle is evaluated as a high phase then a low
// phase so flops capture on a rising edge of their own clock function and
// latches are transparent while enabled. A clock whose waveform rises at
// half its period (an inverted or second phase clock) is low in the first
// phase and high in the second. Clock gate cells are a latch on the enable
// (or any driven test enable), transparent while the clock is low (high
// for negative edge gates).
//
// Toggles and ones counted over the measured cycles annotate the driver of
// each evaluated net; source drivers are annotated with the activity they
// were simulated with, so propagation keeps them at that activity and
// copies driver activity to the loads.

#include <algorithm>
#include <barrier>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>
#ifdef __linux__
#include <sched.h>
#endif

#include "ClkNetwork.hh"
#include "Clock.hh"
#include "DispatchQueue.hh"
#include "Error.hh"
#include "FuncExpr.hh"
#include "Liberty.hh"
#include "Mode.hh"
#include "Network.hh"
#include "PortDirection.hh"
#include "Power.hh"
#include "Report.hh"
#include "Scene.hh"
#include "Sdc.hh"
#include "Sequential.hh"
#include "Transition.hh"
#include "Units.hh"
#include "search/Sim.hh"

namespace sta {

// Helpers private to this file.
namespace {

using Word = uint64_t;

// Portable popcount without depending on -mpopcnt.
inline int
wordOnes(Word x)
{
  return std::popcount(x);
}

enum class TapeOp : uint8_t
{
  sig,
  state,
  state_inv,
  one,
  zero,
  not_,
  and_,
  or_,
  xor_,
  store,
  store_next,
  flop,
  latch,
  clear,
  preset
};

struct TapeInstr
{
  TapeOp op;
  uint32_t arg;
};

// Cell function program; sig and state arguments are renumbered when the
// programs are lowered to the tapes.
using SimProgram = std::vector<TapeInstr>;

enum class SimNodeKind
{
  comb,
  flop,
  latch
};

struct SimOutput
{
  int signal;
  SimProgram func;
};

struct SimNode
{
  SimNodeKind kind = SimNodeKind::comb;
  // Signals that must be evaluated before this node in a phase.
  std::vector<int> deps;
  std::vector<SimOutput> outputs;
  int state = -1;
  // Flop clock, latch enable.
  SimProgram clock;
  // Flop next_state, latch data_in.
  SimProgram next;
  SimProgram clear;
  SimProgram preset;
  // Clear wins when both are asserted (clear_preset_var1 L).
  bool clear_wins = false;
  // States read by the programs of a latch, which follows them in a phase.
  std::vector<int> state_deps;
};

// Two state process driving a source signal.
struct SimSource
{
  int signal;
  float duty;
  float rise;  // P(0 -> 1) per cycle
  float fall;  // P(1 -> 0) per cycle
};

struct BernoulliSpec
{
  uint64_t bits = 0;
  uint8_t start = 0;
  uint8_t end = 0;
  bool all_ones = false;
  int steps() const { return end - start; }
};

// Each bit is 1 with probability prob: 16 bit resolution, 32 bits below
// 1/256 so that rare sources (resets, mode bits) are not rounded away.
static BernoulliSpec
makeBernoulliSpec(float prob)
{
  BernoulliSpec spec;
  if (prob > 0.0F) {
    uint8_t res = prob < 1.0F / 256.0F ? 32 : 16;
    uint64_t scale = static_cast<uint64_t>(1) << res;
    uint64_t bits = prob < 1.0F
      ? static_cast<uint64_t>(
          std::round(static_cast<double>(prob) * static_cast<double>(scale)))
      : scale;
    if (bits >= scale)
      spec.all_ones = true;
    else if (bits > 0) {
      spec.bits = bits;
      spec.start = static_cast<uint8_t>(std::countr_zero(bits));
      spec.end = res;
    }
  }
  return spec;
}

struct ActiveSource
{
  int signal;
  BernoulliSpec rise;
  BernoulliSpec fall;
  // RNG steps before this source in a cycle; word w uses offset
  // rng_offset + w * (rise.steps() + fall.steps()), drawing rise then fall.
  uint64_t rng_offset;
};

class SimRng
{
public:
  static constexpr uint64_t kStep = 0x9e3779b97f4a7c15ULL;

  explicit SimRng(uint64_t seed) : state_(seed) {}
  Word
  next()
  {
    // splitmix64
    uint64_t z = (state_ += kStep);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
  }
  void advance(uint64_t steps) { state_ += steps * kStep; }
  SimRng advanced(uint64_t steps) const { return SimRng(state_ + steps * kStep); }
  Word bernoulli(float prob) { return bernoulli(makeBernoulliSpec(prob)); }
  Word
  bernoulli(const BernoulliSpec &spec)
  {
    Word word = 0;
    if (spec.start < spec.end) {
      // Bits below the lowest set bit only AND into zero.
      for (uint8_t i = spec.start; i < spec.end; i++)
        word = ((spec.bits >> i) & 1) ? (word | next()) : (word & next());
    }
    else if (spec.all_ones)
      word = ~static_cast<Word>(0);
    return word;
  }

private:
  uint64_t state_;
};

size_t
availableCpuCount()
{
#ifdef __linux__
  cpu_set_t cpu_set;
  CPU_ZERO(&cpu_set);
  if (sched_getaffinity(0, sizeof(cpu_set), &cpu_set) == 0) {
    int count = CPU_COUNT(&cpu_set);
    if (count > 0)
      return static_cast<size_t>(count);
  }
#endif
  unsigned int hw = std::thread::hardware_concurrency();
  return hw > 0 ? static_cast<size_t>(hw) : 1;
}

struct SchedBatch
{
  size_t start_instr;
  size_t end_instr;
  bool parallel;
  size_t split_offset;
};

}  // namespace

static bool
isStateWrite(TapeOp op)
{
  return op == TapeOp::flop || op == TapeOp::latch
    || op == TapeOp::clear || op == TapeOp::preset;
}

static void
appendNodeSplits(const size_t *node_ends,
                 size_t n_nodes,
                 size_t start_instr,
                 size_t num_threads,
                 std::vector<size_t> &splits)
{
  size_t end_instr = n_nodes > 0 ? node_ends[n_nodes - 1] : start_instr;
  size_t total = end_instr - start_instr;
  splits.push_back(start_instr);
  for (size_t t = 1; t < num_threads; t++) {
    size_t target = start_instr + (total * t) / num_threads;
    const size_t *it = std::lower_bound(node_ends, node_ends + n_nodes, target);
    splits.push_back(it < node_ends + n_nodes ? *it : end_instr);
  }
  splits.push_back(end_instr);
}

class ActivitySim
{
public:
  ActivitySim(Power *power,
              const Scene *scene,
              bool full,
              int words,
              uint64_t seed,
              bool verbose,
              const StaState *sta);
  void build(const PwrActivity &input_activity,
             float period,
             const std::vector<const Clock *> &clocks);
  void run(int settle_cycles,
           int cycles);
  void annotate(int cycles,
                float period);

private:
  int signal(const Pin *drvr);
  int loadSignal(const Pin *load);
  int sourceSignal(const PwrActivity &activity);
  PwrActivity sourceActivity(const Pin *drvr) const;
  int constOneSignal();
  bool sameActivity(const PwrActivity &activity,
                    const Pin *drvr) const;
  SimProgram compile(const FuncExpr *expr,
                     const Instance *inst,
                     const std::map<const LibertyPort *, int> &states,
                     std::vector<int> *deps);
  void addInstance(const Instance *inst);
  void addCombInstance(const Instance *inst);
  void addClockGate(const Instance *inst,
                    const LibertyCell *cell);
  void addSequential(const Instance *inst,
                     const LibertyCell *cell,
                     const LibertyCell *seq_cell);
  void addSequentialOutputs(const Instance *inst,
                            const LibertyCell *cell,
                            const LibertyCell *seq_cell);
  void addClockSignal(int sig,
                      const Clock *clk);
  void addSource(int sig,
                 const PwrActivity &activity,
                 float period);
  size_t addSequentialNodes(const Instance *inst,
                            const SequentialSeq &seqs,
                            std::map<const LibertyPort *, int> &states);
  void addClocksOnLoads(const std::vector<const Clock *> &clocks);
  void addClocksOnDrivers(const std::vector<const Clock *> &clocks,
                          std::vector<bool> &is_clock);
  void addSources(const std::vector<bool> &is_clock,
                  float period);
  void allocateLanes();
  void reportStats();
  void sortNodes();
  void buildNodeGraph(std::vector<std::vector<int>> &fanout,
                      std::vector<int> &indegree,
                      std::vector<bool> &self_loop);
  void markUnknown();
  std::vector<int> loopNodes(const std::vector<std::vector<int>> &fanout);
  void lower();
  std::vector<int> orderSignals();
  void emitProgram(std::vector<TapeInstr> &tape,
                   const SimProgram &prog,
                   const std::vector<int> &sig_perm,
                   const std::vector<int> &state_perm);
  void lowerNode(const SimNode &node,
                 const std::vector<int> &sig_perm,
                 const std::vector<int> &state_perm);
  void renumberSignals(const std::vector<int> &sig_perm);
  void partitionEvalTape();
  size_t simThreadCount() const;
  void scheduleEvalBatches(size_t num_threads,
                           size_t min_par_instrs,
                           std::vector<SchedBatch> &batches,
                           std::vector<size_t> &eval_splits);
  std::vector<size_t> sourceSplits(size_t num_threads) const;
  std::vector<size_t> signalSplits(size_t num_threads) const;
  template <int W>
  void copyPrev(size_t s_lo,
                size_t s_hi);
  template <int W>
  void updateSources(size_t src_lo,
                     size_t src_hi,
                     const SimRng &cycle_rng);
  template <int W>
  void updateClocks(bool high);
  template <int W>
  void countSignals(size_t s_lo,
                    size_t s_hi);
  template <int W>
  void runTape(const std::vector<TapeInstr> &tape);
  template <int W>
  void runTapeRange(const TapeInstr *begin,
                    const TapeInstr *end,
                    Word *stack_buf);
  template <int W>
  void runEvalBatches(const std::vector<SchedBatch> &batches,
                      const std::vector<size_t> &eval_splits,
                      size_t tid,
                      Word *stack_buf,
                      std::barrier<> &barrier);
  template <int W>
  void runCyclesSerial(int settle_cycles,
                       int cycles,
                       size_t num_threads);
  template <int W>
  void runCyclesParallel(int settle_cycles,
                         int cycles,
                         size_t num_threads,
                         const std::vector<SchedBatch> &batches,
                         const std::vector<size_t> &eval_splits);
  template <int W>
  void runCycles(int settle_cycles,
                 int cycles);
  Word *sig(int index)
  {
    return &signals_[static_cast<size_t>(index) * words_];
  }

  Power *power_;
  Network *network_;
  Report *report_;
  const Sim *sim_;
  const ClkNetwork *clk_network_;
  // Registers, latches and clock gates are simulated (not sources).
  bool full_;
  int words_;
  bool verbose_;
  SimRng rng_;

  std::unordered_map<const Pin *, int> drvr_signal_;
  std::unordered_map<const Pin *, int> load_signal_;
  // Signals not evaluated from a cell function: sources and clocks.
  std::vector<bool> pinned_;
  // Combinational mode: signals that depend on a source the formulas did
  // not reach, which are left to the formulas.
  std::vector<bool> unknown_;
  int cell_count_ = 0;
  int clock_gate_other_ = 0;
  // Constant 1 for undriven pins tied high, created on first use.
  int const_one_ = -1;
  // Sources for loads without a driver (floating or black box nets).
  std::unordered_map<const Net *, int> undriven_signal_;
  PwrActivity input_activity_;
  float period_ = 0.0;
  std::vector<const Pin *> signal_drvr_;
  std::vector<int8_t> forced_;  // -1 free, 0/1 forced constant
  std::vector<SimNode> nodes_;
  std::vector<int> order_;
  std::vector<SimSource> sources_;
  std::vector<ActiveSource> active_sources_;
  uint64_t rng_steps_per_cycle_ = 0;
  // Full mode: signals that follow the clock phases, and whether they
  // rise in the second phase.
  std::vector<int> clock_signals_;
  std::vector<bool> clock_inverted_;
  int state_count_ = 0;
  int loop_count_ = 0;

  std::vector<Word> signals_;
  std::vector<Word> prev_signals_;
  std::vector<Word> states_;
  std::vector<Word> next_states_;  // flop next_state sampled at phase start
  std::vector<Word> prev_clocks_;  // flop clock function in previous phase
  std::vector<Word> stack_;
  std::vector<TapeInstr> eval_tape_;
  std::vector<TapeInstr> next_tape_;
  std::vector<size_t> eval_batch_ends_;
  std::vector<size_t> eval_node_ends_;
  size_t max_stack_ = 1;
  std::vector<uint64_t> toggles_;
  std::vector<uint64_t> ones_;
};

ActivitySim::ActivitySim(Power *power,
                         const Scene *scene,
                         bool full,
                         int words,
                         uint64_t seed,
                         bool verbose,
                         const StaState *sta) :
  power_(power),
  network_(sta->network()),
  report_(sta->report()),
  sim_(scene->mode()->sim()),
  clk_network_(scene->mode()->clkNetwork()),
  full_(full),
  words_(words),
  verbose_(verbose),
  rng_(seed)
{
  // Signal 0 is the constant 0 for undriven pins.
  signal_drvr_.push_back(nullptr);
  forced_.push_back(0);
  pinned_.push_back(false);
}

// Driver signals are sources until addInstance evaluates them.
int
ActivitySim::signal(const Pin *drvr)
{
  auto itr = drvr_signal_.find(drvr);
  if (itr != drvr_signal_.end())
    return itr->second;
  int index = signal_drvr_.size();
  drvr_signal_[drvr] = index;
  signal_drvr_.push_back(drvr);
  LogicValue value = sim_->simValue(drvr);
  forced_.push_back(value == LogicValue::zero ? 0
                    : value == LogicValue::one ? 1 : -1);
  pinned_.push_back(true);
  return index;
}

int
ActivitySim::loadSignal(const Pin *load)
{
  auto itr = load_signal_.find(load);
  if (itr != load_signal_.end())
    return itr->second;
  PinSet *drvrs = network_->drivers(load);
  const Pin *drvr = (drvrs && !drvrs->empty()) ? *drvrs->begin() : nullptr;
  const PwrActivityMap &user_activity = power_->user_activity_map_;
  auto user = user_activity.find(load);
  // Constants on the load itself (case analysis, set_logic, tie cells
  // without a driver cell such as Verilog 1'b1).
  LogicValue value = sim_->simValue(load);
  int sig = 0;
  if (value == LogicValue::zero)
    sig = 0;
  else if (value == LogicValue::one)
    sig = constOneSignal();
  else if (user != user_activity.end()
           && !sameActivity(user->second, drvr)
           && !(full_ && clk_network_->isClock(load)))
    // Annotated apart from its driver (set_power_activity -pins on a load).
    // read_vcd and read_saif annotate a whole net alike. In full mode, clock
    // loads follow the clock network even when annotated (saif, vcd, or
    // user), matching formula mode.
    sig = sourceSignal(user->second);
  else if (drvr)
    sig = signal(drvr);
  else {
    // Floating or driven by a black box: the default input activity, as
    // the formulas seed it.
    const Net *net = network_->net(load);
    if (net) {
      // One source for the whole flat net across hierarchy.
      net = network_->highestConnectedNet(net);
      auto itr = undriven_signal_.find(net);
      if (itr == undriven_signal_.end())
        itr = undriven_signal_.emplace(net, sourceSignal(input_activity_)).first;
      sig = itr->second;
    }
    else
      sig = sourceSignal(input_activity_);
  }
  load_signal_[load] = sig;
  return sig;
}

bool
ActivitySim::sameActivity(const PwrActivity &activity,
                          const Pin *drvr) const
{
  if (drvr == nullptr)
    return false;
  const PwrActivityMap &user_activity = power_->user_activity_map_;
  auto itr = user_activity.find(drvr);
  return itr != user_activity.end()
    && itr->second.density() == activity.density()
    && itr->second.duty() == activity.duty();
}

// Drivers that are not evaluated are sources with their propagated
// activity. In full mode they are primary inputs, macro outputs and
// annotated pins, which the formulas seed from the same values.
PwrActivity
ActivitySim::sourceActivity(const Pin *drvr) const
{
  PwrActivity activity;
  if (full_)
    activity = power_->hasUserActivity(drvr)
      ? power_->userActivity(drvr) : input_activity_;
  else
    activity = power_->findActivity(drvr);
  return activity;
}

// A signal without a driver pin, driven as a source with activity.
int
ActivitySim::sourceSignal(const PwrActivity &activity)
{
  int sig = signal_drvr_.size();
  signal_drvr_.push_back(nullptr);
  forced_.push_back(-1);
  pinned_.push_back(true);
  addSource(sig, activity, period_);
  return sig;
}

int
ActivitySim::constOneSignal()
{
  if (const_one_ < 0) {
    const_one_ = sourceSignal(PwrActivity(0.0, 1.0,
                                          PwrActivityOrigin::constant));
    forced_[const_one_] = 1;
  }
  return const_one_;
}

SimProgram
ActivitySim::compile(const FuncExpr *expr,
                     const Instance *inst,
                     const std::map<const LibertyPort *, int> &states,
                     std::vector<int> *deps)
{
  SimProgram prog;
  size_t depth = 0;
  size_t max_depth = 0;
  auto push = [&](TapeInstr instr) {
    prog.push_back(instr);
    depth++;
    max_depth = std::max(max_depth, depth);
  };
  std::function<void(const FuncExpr *)> walk = [&](const FuncExpr *expr) {
    switch (expr->op()) {
    case FuncExpr::Op::port: {
      LibertyPort *port = expr->port();
      auto state_itr = states.find(port);
      if (state_itr != states.end()) {
        int state_index = state_itr->second;
        push({state_index < 0 ? TapeOp::state_inv : TapeOp::state,
              static_cast<uint32_t>(state_index < 0 ? -state_index - 1
                                    : state_index)});
      }
      else {
        const Pin *pin = network_->findPin(inst, port);
        int sig = pin ? loadSignal(pin) : 0;
        push({TapeOp::sig, static_cast<uint32_t>(sig)});
        if (deps)
          deps->push_back(sig);
      }
      break;
    }
    case FuncExpr::Op::not_:
      walk(expr->left());
      prog.push_back({TapeOp::not_, 0});
      break;
    case FuncExpr::Op::and_:
    case FuncExpr::Op::or_:
    case FuncExpr::Op::xor_:
      walk(expr->left());
      walk(expr->right());
      prog.push_back({expr->op() == FuncExpr::Op::and_ ? TapeOp::and_
                      : expr->op() == FuncExpr::Op::or_ ? TapeOp::or_
                      : TapeOp::xor_, 0});
      depth--;
      break;
    case FuncExpr::Op::one:
      push({TapeOp::one, 0});
      break;
    case FuncExpr::Op::zero:
    default:
      push({TapeOp::zero, 0});
      break;
    }
  };
  if (expr)
    walk(expr);
  else
    push({TapeOp::zero, 0});
  max_stack_ = std::max(max_stack_, max_depth);
  return prog;
}

// Combinational cells are evaluated in both modes. Registers, latches and
// clock gates are evaluated in full mode and stay sources in combinational
// mode, as do macros and outputs annotated by the user. In combinational
// mode outputs on the clock network stay sources too.
void
ActivitySim::addInstance(const Instance *inst)
{
  LibertyCell *cell = network_->libertyCell(inst);
  if (cell) {
    const LibertyCell *test_cell = cell->testCell();
    const LibertyCell *seq_cell = !cell->sequentials().empty() ? cell
      : (test_cell && !test_cell->sequentials().empty()) ? test_cell
      : nullptr;
    if (cell->isClockGate()) {
      if (full_)
        addClockGate(inst, cell);
    }
    else if (seq_cell) {
      if (full_)
        addSequential(inst, cell, seq_cell);
      else
        addSequentialOutputs(inst, cell, seq_cell);
    }
    else
      addCombInstance(inst);
  }
}

void
ActivitySim::addCombInstance(const Instance *inst)
{
  SimNode node;
  std::map<const LibertyPort *, int> no_states;
  InstancePinIterator *pin_iter = network_->pinIterator(inst);
  while (pin_iter->hasNext()) {
    const Pin *pin = pin_iter->next();
    LibertyPort *port = network_->libertyPort(pin);
    // Full mode evaluates the clock network from the clock sources, so an
    // annotated (vcd, saif) clock pin is not a random source there.
    bool clock = clk_network_->isClock(pin);
    if (network_->direction(pin)->isAnyOutput() && port && port->function()
        && (full_ ? (clock || !power_->hasUserActivity(pin))
                  : (!clock && !power_->hasUserActivity(pin)))) {
      int sig = signal(pin);
      pinned_[sig] = false;
      node.outputs.push_back({sig, compile(port->function(), inst, no_states,
                                           &node.deps)});
    }
  }
  delete pin_iter;
  if (!node.outputs.empty()) {
    nodes_.push_back(std::move(node));
    cell_count_++;
  }
}

// A latch on the enable, transparent while the clock is low (high for
// negative edge gates). The gate is enabled when the enable or any driven
// or constant test enable is 1 (undriven test pins are ignored, as in
// Power::clockGateTestDuty and Sim::clockGateOutValue).
void
ActivitySim::addClockGate(const Instance *inst,
                          const LibertyCell *cell)
{
  const Pin *enable = nullptr, *clk = nullptr, *gclk = nullptr;
  power_->clockGatePins(inst, enable, clk, gclk);
  if (clk && gclk) {
    bool negedge = cell->isClockGateLatchNegedge();
    if (cell->isClockGateOther())
      clock_gate_other_++;
    SimNode node;
    node.kind = SimNodeKind::latch;
    node.state = state_count_++;
    int clk_sig = loadSignal(clk);
    node.clock = {{TapeOp::sig, static_cast<uint32_t>(clk_sig)}};
    if (!negedge)
      node.clock.push_back({TapeOp::not_, 0});
    node.deps.push_back(clk_sig);
    if (enable) {
      int enable_sig = loadSignal(enable);
      node.next = {{TapeOp::sig, static_cast<uint32_t>(enable_sig)}};
      node.deps.push_back(enable_sig);
    }
    else
      node.next = {{TapeOp::one, 0}};
    InstancePinIterator *pin_iter = network_->pinIterator(inst);
    while (pin_iter->hasNext()) {
      const Pin *pin = pin_iter->next();
      const LibertyPort *port = network_->libertyPort(pin);
      if (port && port->isClockGateTest()) {
        PinSet *drvrs = network_->drivers(pin);
        if ((drvrs && !drvrs->empty())
            || sim_->simValue(pin) != LogicValue::unknown) {
          int test_sig = loadSignal(pin);
          node.next.push_back({TapeOp::sig, static_cast<uint32_t>(test_sig)});
          node.next.push_back({TapeOp::or_, 0});
          node.deps.push_back(test_sig);
          max_stack_ = std::max<size_t>(max_stack_, 2);
        }
      }
    }
    delete pin_iter;
    // Positive edge: GCLK = CLK & latched enable. Negative edge:
    // GCLK = CLK | !latched enable. GCLK is a separate node that reads
    // the latch without depending on its update: while the latch is
    // transparent the clock alone sets GCLK, so enable logic fed by
    // registers on GCLK is not a loop.
    uint32_t st = node.state;
    SimNode gate;
    gate.deps.push_back(clk_sig);
    int gclk_sig = signal(gclk);
    pinned_[gclk_sig] = false;
    gate.outputs.push_back({gclk_sig,
                            {{TapeOp::sig, static_cast<uint32_t>(clk_sig)},
                             {negedge ? TapeOp::state_inv : TapeOp::state, st},
                             {negedge ? TapeOp::or_ : TapeOp::and_, 0}}});
    max_stack_ = std::max<size_t>(max_stack_, 2);
    nodes_.push_back(std::move(node));
    nodes_.push_back(std::move(gate));
    cell_count_++;
  }
}

// One node per sequential; state ports map to their state index (negative,
// offset by one, for the inverted output). Returns the first node.
size_t
ActivitySim::addSequentialNodes(const Instance *inst,
                                const SequentialSeq &seqs,
                                // Return value.
                                std::map<const LibertyPort *, int> &states)
{
  int first_state = state_count_;
  state_count_ += seqs.size();
  for (size_t i = 0; i < seqs.size(); i++) {
    const Sequential &seq = seqs[i];
    int index = first_state + i;
    if (seq.output())
      states[seq.output()] = index;
    if (seq.outputInv())
      states[seq.outputInv()] = -index - 1;
  }
  size_t first_node = nodes_.size();
  for (size_t i = 0; i < seqs.size(); i++) {
    const Sequential &seq = seqs[i];
    SimNode node;
    node.kind = seq.isRegister() ? SimNodeKind::flop : SimNodeKind::latch;
    node.state = first_state + i;
    // Flops depend on their clock and async controls; latches also on
    // their data.
    node.clock = compile(seq.clock(), inst, states, &node.deps);
    node.next = compile(seq.data(), inst, states,
                        seq.isLatch() ? &node.deps : nullptr);
    if (seq.clear())
      node.clear = compile(seq.clear(), inst, states, &node.deps);
    if (seq.preset())
      node.preset = compile(seq.preset(), inst, states, &node.deps);
    node.clear_wins = seq.clearPresetOutput() == LogicValue::zero;
    if (seq.isLatch()) {
      for (const SimProgram *prog : {&node.clock, &node.next, &node.clear,
                                     &node.preset})
        for (const TapeInstr &instr : *prog)
          if (instr.op == TapeOp::state || instr.op == TapeOp::state_inv)
            node.state_deps.push_back(instr.arg);
    }
    nodes_.push_back(std::move(node));
  }
  return first_node;
}

// Outputs go to the node of the state their function reads. Outputs
// without a function stay sources, like macro outputs.
void
ActivitySim::addSequential(const Instance *inst,
                           const LibertyCell *cell,
                           const LibertyCell *seq_cell)
{
  const SequentialSeq &seqs = seq_cell->sequentials();
  std::map<const LibertyPort *, int> states;
  size_t first_node = addSequentialNodes(inst, seqs, states);
  InstancePinIterator *pin_iter = network_->pinIterator(inst);
  while (pin_iter->hasNext()) {
    const Pin *pin = pin_iter->next();
    LibertyPort *port = network_->libertyPort(pin);
    // An annotated output on the clock network (a divider) is simulated,
    // as in addCombInstance, so the flops it clocks see a clock.
    if (network_->direction(pin)->isAnyOutput() && port
        && (clk_network_->isClock(pin) || !power_->hasUserActivity(pin))) {
      const LibertyPort *sport = seq_cell == cell
        ? port : seq_cell->findLibertyPort(port->name());
      FuncExpr *func = sport ? sport->function() : nullptr;
      if (func) {
        size_t owner = first_node;
        for (size_t i = 0; i < seqs.size(); i++) {
          const Sequential &seq = seqs[i];
          if ((seq.output() && func->hasPort(seq.output()))
              || (seq.outputInv() && func->hasPort(seq.outputInv())))
            owner = first_node + i;
        }
        SimNode &node = nodes_[owner];
        int sig = signal(pin);
        pinned_[sig] = false;
        node.outputs.push_back({sig, compile(func, inst, states, &node.deps)});
        if (node.kind == SimNodeKind::latch) {
          for (const TapeInstr &instr : node.outputs.back().func)
            if (instr.op == TapeOp::state || instr.op == TapeOp::state_inv)
              node.state_deps.push_back(instr.arg);
        }
      }
    }
  }
  delete pin_iter;
  cell_count_++;
}

// Combinational mode: the outputs of a sequential cell are sources at
// their formula activity. An output that is the inverse of another (Q_N
// of Q) follows it instead, so logic that uses both sees one signal.
void
ActivitySim::addSequentialOutputs(const Instance *inst,
                                  const LibertyCell *cell,
                                  const LibertyCell *seq_cell)
{
  for (const Sequential &seq : seq_cell->sequentials()) {
    const Pin *out_pin = nullptr;
    const Pin *inv_pin = nullptr;
    InstancePinIterator *pin_iter = network_->pinIterator(inst);
    while (pin_iter->hasNext()) {
      const Pin *pin = pin_iter->next();
      const LibertyPort *port = network_->libertyPort(pin);
      if (port && network_->direction(pin)->isAnyOutput()) {
        const LibertyPort *sport = seq_cell == cell
          ? port : seq_cell->findLibertyPort(port->name());
        const FuncExpr *func = sport ? sport->function() : nullptr;
        if (func && func->op() == FuncExpr::Op::port) {
          if (func->port() == seq.output())
            out_pin = pin;
          else if (func->port() == seq.outputInv()
                   && !power_->hasUserActivity(pin))
            inv_pin = pin;
        }
      }
    }
    delete pin_iter;
    if (out_pin && inv_pin) {
      int out_sig = signal(out_pin);
      int inv_sig = signal(inv_pin);
      pinned_[inv_sig] = false;
      SimNode node;
      node.deps.push_back(out_sig);
      node.outputs.push_back({inv_sig, {{TapeOp::sig,
                                         static_cast<uint32_t>(out_sig)},
                                        {TapeOp::not_, 0}}});
      max_stack_ = std::max<size_t>(max_stack_, 1);
      nodes_.push_back(std::move(node));
    }
  }
}

// The phase of a clock's rising edge in the simulated cycle: 0 at the
// start of its period, 1 at the middle (an inverted or second phase
// clock), -1 elsewhere.
static int
clockRisePhase(const Clock *clk)
{
  const ClockEdge *rise = clk->waveformValid()
    ? clk->edge(RiseFall::rise()) : nullptr;
  float period = clk->period();
  if (rise == nullptr || period <= 0.0)
    return 0;
  float frac = rise->time() / period;
  frac -= std::floor(frac);
  constexpr float tol = 1e-3;
  if (frac < tol || frac > 1.0F - tol)
    return 0;
  if (std::abs(frac - 0.5F) < tol)
    return 1;
  return -1;
}

void
ActivitySim::addClockSignal(int sig,
                            const Clock *clk)
{
  clock_signals_.push_back(sig);
  clock_inverted_.push_back(clockRisePhase(clk) == 1);
}

void
ActivitySim::addSource(int sig,
                       const PwrActivity &activity,
                       float period)
{
  float duty = std::clamp(activity.duty(), 0.0F, 1.0F);
  float change = std::min(activity.density() * period,
                          2.0F * std::min(duty, 1.0F - duty));
  float rise = duty < 1.0 ? change / (2.0F * (1.0F - duty)) : 0.0F;
  float fall = duty > 0.0 ? change / (2.0F * duty) : 0.0F;
  sources_.push_back({sig, duty, rise, fall});
}

// Full mode: a clock defined on a cell input pin drives only that pin; the
// other loads of its net keep the driver.
void
ActivitySim::addClocksOnLoads(const std::vector<const Clock *> &clocks)
{
  for (const Clock *clk : clocks) {
    for (const Pin *pin : clk->leafPins()) {
      if (!network_->isDriver(pin) && network_->isLoad(pin)
          && !load_signal_.contains(pin)
          && sim_->simValue(pin) == LogicValue::unknown) {
        int sig = signal_drvr_.size();
        signal_drvr_.push_back(nullptr);
        forced_.push_back(-1);
        pinned_.push_back(true);
        load_signal_[pin] = sig;
        addClockSignal(sig, clk);
      }
    }
  }
}

// Full mode: clocks drive the net of each driver source pin (port or cell
// output).
void
ActivitySim::addClocksOnDrivers(const std::vector<const Clock *> &clocks,
                                // Return value.
                                std::vector<bool> &is_clock)
{
  for (const Clock *clk : clocks) {
    for (const Pin *pin : clk->leafPins()) {
      auto itr = drvr_signal_.find(pin);
      if (itr != drvr_signal_.end() && !is_clock[itr->second]
          && forced_[itr->second] < 0) {
        int sig = itr->second;
        pinned_[sig] = true;
        is_clock[sig] = true;
        addClockSignal(sig, clk);
      }
    }
  }
}

// The pinned signals that are not clocks are sources.
void
ActivitySim::addSources(const std::vector<bool> &is_clock,
                        float period)
{
  unknown_.assign(signal_drvr_.size(), false);
  for (size_t sig = 1; sig < signal_drvr_.size(); sig++) {
    const Pin *drvr = signal_drvr_[sig];
    if (pinned_[sig] && drvr && !is_clock[sig]) {
      PwrActivity activity = sourceActivity(drvr);
      unknown_[sig] = activity.origin() == PwrActivityOrigin::unknown
        && forced_[sig] < 0;
      addSource(sig, activity, period);
    }
  }
}

// The lane words, with random states and source values.
void
ActivitySim::allocateLanes()
{
  size_t signal_count = signal_drvr_.size();
  signals_.assign(signal_count * words_, 0);
  prev_signals_.assign(signal_count * words_, 0);
  states_.resize(state_count_ * words_);
  for (Word &word : states_)
    word = rng_.next();
  next_states_.assign(state_count_ * words_, 0);
  // No flop sees a clock edge in the settle before the first cycle.
  prev_clocks_.assign(state_count_ * words_, ~Word(0));
  // Two programs can be stacked (clock and data of a latch).
  stack_.assign((max_stack_ + 2) * words_, 0);
  toggles_.assign(signal_count, 0);
  ones_.assign(signal_count, 0);
  active_sources_.clear();
  active_sources_.reserve(sources_.size());
  uint64_t rng_offset = 0;
  for (const SimSource &source : sources_) {
    Word *value = sig(source.signal);
    int8_t forced = forced_[source.signal];
    for (int w = 0; w < words_; w++)
      value[w] = forced >= 0 ? (forced ? ~Word(0) : Word(0))
                             : rng_.bernoulli(source.duty);
    if (forced < 0) {
      BernoulliSpec rise = makeBernoulliSpec(source.rise);
      BernoulliSpec fall = makeBernoulliSpec(source.fall);
      if (rise.steps() > 0 || fall.steps() > 0 || rise.all_ones
          || fall.all_ones) {
        active_sources_.push_back({.signal = source.signal,
                                   .rise = rise,
                                   .fall = fall,
                                   .rng_offset = rng_offset});
        rng_offset += static_cast<uint64_t>(words_)
          * (rise.steps() + fall.steps());
      }
    }
  }
  rng_steps_per_cycle_ = rng_offset;
}

void
ActivitySim::reportStats()
{
  size_t signal_count = signal_drvr_.size();
  if (verbose_) {
    if (full_)
      report_->report("Simulation: {} cells {} sequential states {} sources "
                      "{} signals, {} lanes.",
                      cell_count_, state_count_, sources_.size(),
                      signal_count, words_ * 64);
    else
      report_->report("Simulation: {} combinational cells {} sources "
                      "{} signals, {} lanes.",
                      cell_count_, sources_.size(), signal_count, words_ * 64);
  }
  if (loop_count_ > 0)
    report_->warn(2410, "{} cells in combinational loops are evaluated in "
                  "netlist order.", loop_count_);
  if (clock_gate_other_ > 0)
    report_->warn(2413, "{} clock gate cells of type other are simulated as "
                  "positive edge clock gates.", clock_gate_other_);
}

void
ActivitySim::build(const PwrActivity &input_activity,
                   float period,
                   const std::vector<const Clock *> &clocks)
{
  input_activity_ = input_activity;
  period_ = period;
  if (full_)
    addClocksOnLoads(clocks);
  LeafInstanceIterator *inst_iter = network_->leafInstanceIterator();
  while (inst_iter->hasNext())
    addInstance(inst_iter->next());
  delete inst_iter;
  std::vector<bool> is_clock(signal_drvr_.size(), false);
  if (full_)
    addClocksOnDrivers(clocks, is_clock);
  addSources(is_clock, period);
  sortNodes();
  markUnknown();
  lower();
  allocateLanes();
  reportStats();
}

// Node dependency graph: the fanout and in-degree of each node, and the
// nodes that read their own outputs.
void
ActivitySim::buildNodeGraph(std::vector<std::vector<int>> &fanout,
                            std::vector<int> &indegree,
                            std::vector<bool> &self_loop)
{
  // Signal -> producing node.
  std::vector<int> producer(signal_drvr_.size(), -1);
  for (size_t i = 0; i < nodes_.size(); i++)
    for (const SimOutput &output : nodes_[i].outputs)
      if (!pinned_[output.signal])
        producer[output.signal] = i;
  // State -> owning node, for latches that read a state in the same cell.
  std::vector<int> state_owner(state_count_, -1);
  for (size_t i = 0; i < nodes_.size(); i++)
    if (nodes_[i].state >= 0)
      state_owner[nodes_[i].state] = i;
  for (size_t i = 0; i < nodes_.size(); i++) {
    std::vector<int> &deps = nodes_[i].deps;
    std::sort(deps.begin(), deps.end());
    deps.erase(std::unique(deps.begin(), deps.end()), deps.end());
    std::vector<int> from_nodes;
    for (int sig : deps)
      from_nodes.push_back(producer[sig]);
    // A latch reads its own state to hold it.
    for (int state : nodes_[i].state_deps)
      if (state_owner[state] != static_cast<int>(i))
        from_nodes.push_back(state_owner[state]);
    std::sort(from_nodes.begin(), from_nodes.end());
    from_nodes.erase(std::unique(from_nodes.begin(), from_nodes.end()),
                     from_nodes.end());
    for (int from : from_nodes) {
      if (from >= 0 && from != static_cast<int>(i)) {
        fanout[from].push_back(i);
        indegree[i]++;
      }
      else if (from == static_cast<int>(i))
        self_loop[i] = true;
    }
  }
}

void
ActivitySim::sortNodes()
{
  std::vector<int> indegree(nodes_.size(), 0);
  std::vector<std::vector<int>> fanout(nodes_.size());
  std::vector<bool> self_loop(nodes_.size(), false);
  buildNodeGraph(fanout, indegree, self_loop);
  std::vector<int> loop_nodes = loopNodes(fanout);
  for (int node : loop_nodes)
    self_loop[node] = false;
  loop_count_ = loop_nodes.size()
    + std::count(self_loop.begin(), self_loop.end(), true);
  order_.clear();
  std::vector<bool> placed(nodes_.size(), false);
  for (size_t i = 0; i < nodes_.size(); i++)
    if (indegree[i] == 0) {
      order_.push_back(i);
      placed[i] = true;
    }
  size_t k = 0;
  size_t next_loop = 0;
  while (order_.size() < nodes_.size() || k < order_.size()) {
    for (; k < order_.size(); k++)
      for (int to : fanout[order_[k]])
        if (--indegree[to] == 0 && !placed[to]) {
          order_.push_back(to);
          placed[to] = true;
        }
    if (order_.size() < nodes_.size()) {
      // Break the first unsorted combinational loop at one of its cells and
      // continue the sort.
      while (placed[loop_nodes[next_loop]])
        next_loop++;
      int node = loop_nodes[next_loop];
      order_.push_back(node);
      placed[node] = true;
    }
  }
}

// A cell with an unknown input has an unknown output. The loop is for
// combinational loops, which the node order breaks.
void
ActivitySim::markUnknown()
{
  bool changed = true;
  while (changed) {
    changed = false;
    for (int n : order_) {
      const SimNode &node = nodes_[n];
      bool unknown = false;
      for (int dep : node.deps)
        unknown |= unknown_[dep];
      if (unknown) {
        for (const SimOutput &output : node.outputs)
          if (!unknown_[output.signal] && forced_[output.signal] < 0
              && !pinned_[output.signal]) {
            unknown_[output.signal] = true;
            changed = true;
          }
      }
    }
  }
}

// Tarjan's strongly connected components, iterative.
struct TarjanState
{
  std::vector<int> index;
  std::vector<int> low;
  std::vector<int> comp;
  std::vector<int> comp_size;
  std::vector<bool> on_stack;
  std::vector<int> stack;
  std::vector<std::pair<int, size_t>> calls;  // node, next fanout
  int next_index = 0;
};

// Visit the nodes reachable from root that have no index yet.
static void
tarjanVisit(size_t root,
            const std::vector<std::vector<int>> &fanout,
            TarjanState &tarjan)
{
  tarjan.index[root] = tarjan.low[root] = tarjan.next_index++;
  tarjan.stack.push_back(root);
  tarjan.on_stack[root] = true;
  tarjan.calls.emplace_back(root, 0);
  while (!tarjan.calls.empty()) {
    int v = tarjan.calls.back().first;
    size_t edge = tarjan.calls.back().second;
    if (edge < fanout[v].size()) {
      int w = fanout[v][edge];
      tarjan.calls.back().second = edge + 1;
      if (tarjan.index[w] < 0) {
        tarjan.index[w] = tarjan.low[w] = tarjan.next_index++;
        tarjan.stack.push_back(w);
        tarjan.on_stack[w] = true;
        tarjan.calls.emplace_back(w, 0);
      }
      else if (tarjan.on_stack[w])
        tarjan.low[v] = std::min(tarjan.low[v], tarjan.index[w]);
    }
    else {
      tarjan.calls.pop_back();
      if (!tarjan.calls.empty()) {
        int u = tarjan.calls.back().first;
        tarjan.low[u] = std::min(tarjan.low[u], tarjan.low[v]);
      }
      if (tarjan.low[v] == tarjan.index[v]) {
        int c = tarjan.comp_size.size();
        int size = 0;
        int w;
        do {
          w = tarjan.stack.back();
          tarjan.stack.pop_back();
          tarjan.on_stack[w] = false;
          tarjan.comp[w] = c;
          size++;
        } while (w != v);
        tarjan.comp_size.push_back(size);
      }
    }
  }
}

// Cells on combinational loops (strongly connected components with more
// than one cell), loops upstream first.
std::vector<int>
ActivitySim::loopNodes(const std::vector<std::vector<int>> &fanout)
{
  size_t node_count = fanout.size();
  TarjanState tarjan;
  tarjan.index.assign(node_count, -1);
  tarjan.low.assign(node_count, 0);
  tarjan.comp.assign(node_count, -1);
  tarjan.on_stack.assign(node_count, false);
  for (size_t root = 0; root < node_count; root++)
    if (tarjan.index[root] < 0)
      tarjanVisit(root, fanout, tarjan);
  // Tarjan finds downstream components first.
  std::vector<int> loop_nodes;
  for (size_t i = 0; i < node_count; i++)
    if (tarjan.comp_size[tarjan.comp[i]] > 1)
      loop_nodes.push_back(i);
  std::stable_sort(loop_nodes.begin(), loop_nodes.end(),
                   [&](int a, int b) { return tarjan.comp[a] > tarjan.comp[b]; });
  return loop_nodes;
}

// Signal numbers in evaluation order: the constant, the sources, the
// clocks, then the node outputs in sorted order.
std::vector<int>
ActivitySim::orderSignals()
{
  size_t signal_count = signal_drvr_.size();
  std::vector<int> sig_perm(signal_count, -1);
  int next_sig = 0;
  auto mapSig = [&](int old) {
    if (sig_perm[old] < 0)
      sig_perm[old] = next_sig++;
  };
  mapSig(0);
  for (const SimSource &source : sources_)
    mapSig(source.signal);
  for (int clk_sig : clock_signals_)
    mapSig(clk_sig);
  for (int n : order_)
    for (const SimOutput &output : nodes_[n].outputs)
      mapSig(output.signal);
  for (size_t old = 0; old < signal_count; old++)
    mapSig(old);
  return sig_perm;
}

// Append prog to tape with its signals and states renumbered.
void
ActivitySim::emitProgram(std::vector<TapeInstr> &tape,
                         const SimProgram &prog,
                         const std::vector<int> &sig_perm,
                         const std::vector<int> &state_perm)
{
  for (TapeInstr instr : prog) {
    if (instr.op == TapeOp::sig)
      instr.arg = sig_perm[instr.arg];
    else if (instr.op == TapeOp::state || instr.op == TapeOp::state_inv)
      instr.arg = state_perm[instr.arg];
    tape.push_back(instr);
  }
}

// The state update and the outputs of one node.
void
ActivitySim::lowerNode(const SimNode &node,
                       const std::vector<int> &sig_perm,
                       const std::vector<int> &state_perm)
{
  uint32_t st = node.state >= 0 ? state_perm[node.state] : 0;
  switch (node.kind) {
  case SimNodeKind::comb:
    break;
  case SimNodeKind::flop:
    emitProgram(eval_tape_, node.clock, sig_perm, state_perm);
    eval_tape_.push_back({TapeOp::flop, st});
    emitProgram(next_tape_, node.next, sig_perm, state_perm);
    next_tape_.push_back({TapeOp::store_next, st});
    break;
  case SimNodeKind::latch:
    emitProgram(eval_tape_, node.clock, sig_perm, state_perm);
    emitProgram(eval_tape_, node.next, sig_perm, state_perm);
    eval_tape_.push_back({TapeOp::latch, st});
    break;
  }
  // The last of clear and preset wins.
  for (bool clear : {!node.clear_wins, node.clear_wins}) {
    if (clear && !node.clear.empty()) {
      emitProgram(eval_tape_, node.clear, sig_perm, state_perm);
      eval_tape_.push_back({TapeOp::clear, st});
    }
    else if (!clear && !node.preset.empty()) {
      emitProgram(eval_tape_, node.preset, sig_perm, state_perm);
      eval_tape_.push_back({TapeOp::preset, st});
    }
  }
  for (const SimOutput &output : node.outputs) {
    // Clock source pins on cell outputs follow the clock instead.
    if (!pinned_[output.signal]) {
      int8_t forced = forced_[output.signal];
      if (forced >= 0)
        eval_tape_.push_back({forced ? TapeOp::one : TapeOp::zero, 0});
      else
        emitProgram(eval_tape_, output.func, sig_perm, state_perm);
      eval_tape_.push_back({TapeOp::store,
                            static_cast<uint32_t>(sig_perm[output.signal])});
    }
  }
}

// Renumber the per-signal tables.
void
ActivitySim::renumberSignals(const std::vector<int> &sig_perm)
{
  size_t signal_count = signal_drvr_.size();
  std::vector<const Pin *> drvrs(signal_count);
  std::vector<int8_t> forced(signal_count);
  std::vector<bool> pinned(signal_count);
  std::vector<bool> unknown(signal_count);
  for (size_t old = 0; old < signal_count; old++) {
    drvrs[sig_perm[old]] = signal_drvr_[old];
    forced[sig_perm[old]] = forced_[old];
    pinned[sig_perm[old]] = pinned_[old];
    unknown[sig_perm[old]] = unknown_[old];
  }
  signal_drvr_ = std::move(drvrs);
  forced_ = std::move(forced);
  pinned_ = std::move(pinned);
  unknown_ = std::move(unknown);
  for (SimSource &source : sources_)
    source.signal = sig_perm[source.signal];
  for (int &clk_sig : clock_signals_)
    clk_sig = sig_perm[clk_sig];
}

// Lowered eval_tape_ nodes within each batch run concurrently across workers.
// Partitioning them into hazard-free batches preserves evaluation order.
void
ActivitySim::partitionEvalTape()
{
  std::vector<int> sig_rd(signal_drvr_.size(), 0);
  std::vector<int> sig_wr(signal_drvr_.size(), 0);
  std::vector<int> st_rd(state_count_, 0);
  std::vector<int> st_wr(state_count_, 0);
  int cur_batch = 1;
  eval_batch_ends_.clear();
  size_t ev_start = 0;
  for (size_t node_idx = 0; node_idx < eval_node_ends_.size(); node_idx++) {
    size_t ev_end = eval_node_ends_[node_idx];
    bool hazard = false;
    for (size_t i = ev_start; i < ev_end && !hazard; i++) {
      const TapeInstr &in = eval_tape_[i];
      if (in.op == TapeOp::sig)
        hazard = sig_wr[in.arg] == cur_batch;
      else if (in.op == TapeOp::store)
        hazard = sig_rd[in.arg] == cur_batch || sig_wr[in.arg] == cur_batch;
      else if (in.op == TapeOp::state || in.op == TapeOp::state_inv)
        hazard = st_wr[in.arg] == cur_batch;
      else if (isStateWrite(in.op))
        hazard = st_rd[in.arg] == cur_batch || st_wr[in.arg] == cur_batch;
    }
    if (hazard) {
      eval_batch_ends_.push_back(node_idx);
      cur_batch++;
    }
    for (size_t i = ev_start; i < ev_end; i++) {
      const TapeInstr &in = eval_tape_[i];
      if (in.op == TapeOp::sig)
        sig_rd[in.arg] = cur_batch;
      else if (in.op == TapeOp::store)
        sig_wr[in.arg] = cur_batch;
      else if (in.op == TapeOp::state || in.op == TapeOp::state_inv)
        st_rd[in.arg] = cur_batch;
      else if (isStateWrite(in.op)) {
        st_rd[in.arg] = cur_batch;
        st_wr[in.arg] = cur_batch;
      }
    }
    ev_start = ev_end;
  }
  if (!eval_node_ends_.empty())
    eval_batch_ends_.push_back(eval_node_ends_.size());
}

// Lower the sorted nodes to flat instruction tapes with signals and states
// renumbered in evaluation order, so a phase streams through memory.
void
ActivitySim::lower()
{
  std::vector<int> sig_perm = orderSignals();
  // Each state belongs to one node.
  std::vector<int> state_perm(state_count_, -1);
  int next_state = 0;
  for (int n : order_)
    if (nodes_[n].state >= 0)
      state_perm[nodes_[n].state] = next_state++;
  bool track_nodes = power_->thread_count_ > 1;
  eval_node_ends_.clear();
  for (int n : order_) {
    size_t ev_start = eval_tape_.size();
    lowerNode(nodes_[n], sig_perm, state_perm);
    if (track_nodes && eval_tape_.size() > ev_start)
      eval_node_ends_.push_back(eval_tape_.size());
  }
  renumberSignals(sig_perm);
  nodes_ = {};
  drvr_signal_ = {};
  load_signal_ = {};
}

// Word operations of the tape interpreter on the W words of the lanes.
// The stack grows upwards; top is the next free slot.
template <int W>
static inline void
pushWords(Word *&top,
          const Word *src)
{
  for (int w = 0; w < W; w++)
    top[w] = src[w];
  top += W;
}

template <int W>
static inline void
pushInvWords(Word *&top,
             const Word *src)
{
  for (int w = 0; w < W; w++)
    top[w] = ~src[w];
  top += W;
}

template <int W>
static inline void
pushConstWords(Word *&top,
               Word value)
{
  for (int w = 0; w < W; w++)
    top[w] = value;
  top += W;
}

template <int W>
static inline void
popWords(Word *&top,
         Word *dst)
{
  top -= W;
  for (int w = 0; w < W; w++)
    dst[w] = top[w];
}

// Capture next on a rising edge of the clock function on the stack.
template <int W>
static inline void
updateFlop(Word *&top,
           Word *st,
           Word *prev,
           const Word *next)
{
  top -= W;
  for (int w = 0; w < W; w++) {
    Word rise = top[w] & ~prev[w];
    st[w] = (rise & next[w]) | (st[w] & ~rise);
    prev[w] = top[w];
  }
}

// Stack: enable, data.
template <int W>
static inline void
updateLatch(Word *&top,
            Word *st)
{
  top -= 2 * W;
  const Word *en = top;
  const Word *data = top + W;
  for (int w = 0; w < W; w++)
    st[w] = (en[w] & data[w]) | (st[w] & ~en[w]);
}

template <int W>
void
ActivitySim::runTape(const std::vector<TapeInstr> &tape)
{
  Word *sigs = signals_.data();
  Word *sts = states_.data();
  Word *nexts = next_states_.data();
  Word *prevs = prev_clocks_.data();
  // top is the next free stack slot; the operands are below it.
  Word *top = stack_.data();
  for (const TapeInstr &instr : tape) {
    const size_t off = static_cast<size_t>(instr.arg) * W;
    switch (instr.op) {
    case TapeOp::sig:
      pushWords<W>(top, sigs + off);
      break;
    case TapeOp::state:
      pushWords<W>(top, sts + off);
      break;
    case TapeOp::state_inv:
      pushInvWords<W>(top, sts + off);
      break;
    case TapeOp::one:
      pushConstWords<W>(top, ~Word(0));
      break;
    case TapeOp::zero:
      pushConstWords<W>(top, Word(0));
      break;
    case TapeOp::not_:
      for (int w = 0; w < W; w++)
        top[w - W] = ~top[w - W];
      break;
    case TapeOp::and_:
      top -= W;
      for (int w = 0; w < W; w++)
        top[w - W] &= top[w];
      break;
    case TapeOp::or_:
      top -= W;
      for (int w = 0; w < W; w++)
        top[w - W] |= top[w];
      break;
    case TapeOp::xor_:
      top -= W;
      for (int w = 0; w < W; w++)
        top[w - W] ^= top[w];
      break;
    case TapeOp::store:
      popWords<W>(top, sigs + off);
      break;
    case TapeOp::store_next:
      popWords<W>(top, nexts + off);
      break;
    case TapeOp::flop:
      updateFlop<W>(top, sts + off, prevs + off, nexts + off);
      break;
    case TapeOp::latch:
      updateLatch<W>(top, sts + off);
      break;
    case TapeOp::clear:
      top -= W;
      for (int w = 0; w < W; w++)
        sts[off + w] &= ~top[w];
      break;
    case TapeOp::preset:
      top -= W;
      for (int w = 0; w < W; w++)
        sts[off + w] |= top[w];
      break;
    }
  }
}

template <int W>
void
ActivitySim::runTapeRange(const TapeInstr *begin,
                          const TapeInstr *end,
                          Word *stack_buf)
{
  Word *sigs = signals_.data();
  Word *sts = states_.data();
  Word *nexts = next_states_.data();
  Word *prevs = prev_clocks_.data();
  // top is the next free stack slot; the operands are below it.
  Word *top = stack_buf;
  for (const TapeInstr *it = begin; it != end; ++it) {
    const TapeInstr &instr = *it;
    const size_t off = static_cast<size_t>(instr.arg) * W;
    switch (instr.op) {
    case TapeOp::sig:
      pushWords<W>(top, sigs + off);
      break;
    case TapeOp::state:
      pushWords<W>(top, sts + off);
      break;
    case TapeOp::state_inv:
      pushInvWords<W>(top, sts + off);
      break;
    case TapeOp::one:
      pushConstWords<W>(top, ~Word{0});
      break;
    case TapeOp::zero:
      pushConstWords<W>(top, Word{0});
      break;
    case TapeOp::not_:
      for (int w = 0; w < W; w++)
        top[w - W] = ~top[w - W];
      break;
    case TapeOp::and_:
      top -= W;
      for (int w = 0; w < W; w++)
        top[w - W] &= top[w];
      break;
    case TapeOp::or_:
      top -= W;
      for (int w = 0; w < W; w++)
        top[w - W] |= top[w];
      break;
    case TapeOp::xor_:
      top -= W;
      for (int w = 0; w < W; w++)
        top[w - W] ^= top[w];
      break;
    case TapeOp::store:
      popWords<W>(top, sigs + off);
      break;
    case TapeOp::store_next:
      popWords<W>(top, nexts + off);
      break;
    case TapeOp::flop:
      updateFlop<W>(top, sts + off, prevs + off, nexts + off);
      break;
    case TapeOp::latch:
      updateLatch<W>(top, sts + off);
      break;
    case TapeOp::clear:
      top -= W;
      for (int w = 0; w < W; w++)
        sts[off + w] &= ~top[w];
      break;
    case TapeOp::preset:
      top -= W;
      for (int w = 0; w < W; w++)
        sts[off + w] |= top[w];
      break;
    }
  }
}

size_t
ActivitySim::simThreadCount() const
{
  size_t signal_count = signal_drvr_.size();
  DispatchQueue *queue = power_->dispatch_queue_;
  if (!queue || power_->thread_count_ <= 1 || queue->getThreadCount() == 0
      || (active_sources_.size() < 64 && signal_count < 512))
    return 1;
  size_t work_threads = std::max(active_sources_.size() / 8,
                                 signal_count / 256);
  // Cap workers by usable CPUs and work size so waiting threads don't
  // oversubscribe, and at 32 to bound barrier cost.
  size_t num_threads = std::min<size_t>({power_->thread_count_,
                                         queue->getThreadCount() + 1,
                                         availableCpuCount(),
                                         work_threads,
                                         32});
  return std::max<size_t>(1, num_threads);
}

void
ActivitySim::scheduleEvalBatches(size_t num_threads,
                                 size_t min_par_instrs,
                                 std::vector<SchedBatch> &batches,
                                 std::vector<size_t> &eval_splits)
{
  batches.clear();
  eval_splits.clear();
  if (num_threads > 1 && eval_tape_.size() >= min_par_instrs) {
    partitionEvalTape();
    size_t par_instrs = 0;
    size_t prev_node = 0;
    for (size_t end_node : eval_batch_ends_) {
      size_t start_instr = prev_node > 0 ? eval_node_ends_[prev_node - 1] : 0;
      size_t end_instr = eval_node_ends_[end_node - 1];
      if (end_instr - start_instr >= min_par_instrs) {
        size_t off = eval_splits.size();
        appendNodeSplits(eval_node_ends_.data() + prev_node,
                         end_node - prev_node,
                         start_instr,
                         num_threads,
                         eval_splits);
        batches.push_back({.start_instr = start_instr,
                           .end_instr = end_instr,
                           .parallel = true,
                           .split_offset = off});
        par_instrs += end_instr - start_instr;
      }
      else if (!batches.empty() && !batches.back().parallel)
        batches.back().end_instr = end_instr;
      else
        batches.push_back({.start_instr = start_instr,
                           .end_instr = end_instr,
                           .parallel = false,
                           .split_offset = 0});
      prev_node = end_node;
    }
    if (par_instrs * 3 < eval_tape_.size()) {
      batches.clear();
      eval_splits.clear();
    }
  }
}

std::vector<size_t>
ActivitySim::sourceSplits(size_t num_threads) const
{
  std::vector<size_t> splits(num_threads + 1, 0);
  splits[num_threads] = active_sources_.size();
  for (size_t t = 1; t < num_threads; t++) {
    if (rng_steps_per_cycle_ > 0) {
      uint64_t target = rng_steps_per_cycle_ * t / num_threads;
      auto it = std::ranges::lower_bound(active_sources_, target, {},
                                         &ActiveSource::rng_offset);
      splits[t] = static_cast<size_t>(it - active_sources_.begin());
    }
    else
      splits[t] = (active_sources_.size() * t) / num_threads;
  }
  return splits;
}

std::vector<size_t>
ActivitySim::signalSplits(size_t num_threads) const
{
  size_t signal_count = signal_drvr_.size();
  size_t first_sig = std::min<size_t>(1, signal_count);
  std::vector<size_t> splits(num_threads + 1, first_sig);
  splits[num_threads] = signal_count;
  for (size_t t = 1; t < num_threads; t++) {
    size_t pos = first_sig + ((signal_count - first_sig) * t) / num_threads;
    pos = std::min(signal_count, (pos + 7) & ~static_cast<size_t>(7));
    splits[t] = std::max(splits[t - 1], pos);
  }
  return splits;
}

template <int W>
void
ActivitySim::copyPrev(size_t s_lo,
                      size_t s_hi)
{
  if (s_lo < s_hi)
    std::copy(signals_.data() + s_lo * W,
              signals_.data() + s_hi * W,
              prev_signals_.data() + s_lo * W);
}

template <int W>
void
ActivitySim::updateSources(size_t src_lo,
                           size_t src_hi,
                           const SimRng &cycle_rng)
{
  if (src_lo >= src_hi)
    return;
  SimRng rng = cycle_rng.advanced(active_sources_[src_lo].rng_offset);
  for (size_t i = src_lo; i < src_hi; i++) {
    const ActiveSource &source = active_sources_[i];
    Word *value = sig(source.signal);
    for (int w = 0; w < W; w++) {
      Word rise = rng.bernoulli(source.rise);
      Word fall = rng.bernoulli(source.fall);
      value[w] = (value[w] & ~fall) | (~value[w] & rise);
    }
  }
}

template <int W>
void
ActivitySim::updateClocks(bool high)
{
  for (size_t c = 0; c < clock_signals_.size(); c++) {
    Word *value = sig(clock_signals_[c]);
    Word clk = high != clock_inverted_[c] ? ~Word{0} : Word{0};
    for (int w = 0; w < W; w++)
      value[w] = clk;
  }
}

template <int W>
void
ActivitySim::countSignals(size_t s_lo,
                          size_t s_hi)
{
  if (s_lo >= s_hi)
    return;
  Word *value = signals_.data() + s_lo * W;
  Word *prev = prev_signals_.data() + s_lo * W;
  for (size_t s = s_lo; s < s_hi; s++) {
    uint64_t tog = 0;
    uint64_t one = 0;
    for (int w = 0; w < W; w++) {
      tog += wordOnes(value[w] ^ prev[w]);
      one += wordOnes(value[w]);
      prev[w] = value[w];
    }
    toggles_[s] += tog;
    ones_[s] += one;
    value += W;
    prev += W;
  }
}

template <int W>
void
ActivitySim::runEvalBatches(const std::vector<SchedBatch> &batches,
                            const std::vector<size_t> &eval_splits,
                            size_t tid,
                            Word *stack_buf,
                            std::barrier<> &barrier)
{
  const TapeInstr *eval_data = eval_tape_.data();
  for (const SchedBatch &b : batches) {
    size_t lo = b.parallel
      ? eval_splits[b.split_offset + tid] : b.start_instr;
    size_t hi = b.parallel
      ? eval_splits[b.split_offset + tid + 1] : b.end_instr;
    if ((b.parallel || tid == 0) && lo < hi)
      runTapeRange<W>(eval_data + lo, eval_data + hi, stack_buf);
    barrier.arrive_and_wait();
  }
}

template <int W>
void
ActivitySim::runCyclesSerial(int settle_cycles,
                             int cycles,
                             size_t num_threads)
{
  int phases = full_ ? 2 : 1;
  bool parallel = num_threads > 1;
  std::vector<size_t> src_splits = sourceSplits(num_threads);
  std::vector<size_t> cnt_splits = signalSplits(num_threads);
  const SimRng init_rng = rng_;
  std::barrier<> barrier(static_cast<std::ptrdiff_t>(num_threads));
  auto sync = [&] {
    if (parallel)
      barrier.arrive_and_wait();
  };
  auto worker = [&](size_t tid) {
    SimRng cycle_rng = init_rng;
    size_t src_lo = src_splits[tid];
    size_t src_hi = src_splits[tid + 1];
    size_t s_lo = cnt_splits[tid];
    size_t s_hi = cnt_splits[tid + 1];
    // Settle before the first edge with the clock low.
    if (tid == 0)
      runTape<W>(eval_tape_);
    sync();
    if (settle_cycles == 0)
      copyPrev<W>(s_lo, s_hi);
    for (int cycle = 0; cycle < settle_cycles + cycles; cycle++) {
      bool count = cycle >= settle_cycles;
      for (int phase = 0; phase < phases; phase++) {
        bool high = phase == 0;
        // Flops capture the next_state of the settled previous phase.
        if (tid == 0)
          runTape<W>(next_tape_);
        sync();
        if (high) {
          updateSources<W>(src_lo, src_hi, cycle_rng);
          cycle_rng.advance(rng_steps_per_cycle_);
        }
        if (tid == 0)
          updateClocks<W>(high);
        if (high && !active_sources_.empty())
          sync();
        if (tid == 0)
          runTape<W>(eval_tape_);
        sync();
        if (count)
          countSignals<W>(s_lo, s_hi);
        else if (cycle == settle_cycles - 1 && phase == phases - 1)
          // Counting starts from the last settle phase.
          copyPrev<W>(s_lo, s_hi);
      }
    }
    if (tid == 0)
      rng_ = cycle_rng;
  };
  DispatchQueue *queue = power_->dispatch_queue_;
  for (size_t tid = 1; tid < num_threads; tid++)
    queue->dispatch([&worker, tid](int) { worker(tid); });
  worker(0);
  if (parallel)
    queue->finishTasks();
}

template <int W>
void
ActivitySim::runCyclesParallel(int settle_cycles,
                               int cycles,
                               size_t num_threads,
                               const std::vector<SchedBatch> &batches,
                               const std::vector<size_t> &eval_splits)
{
  int phases = full_ ? 2 : 1;
  std::vector<size_t> src_splits = sourceSplits(num_threads);
  std::vector<size_t> cnt_splits = signalSplits(num_threads);
  bool par_eval_first = batches[0].parallel;
  const SimRng init_rng = rng_;
  std::barrier<> barrier(static_cast<std::ptrdiff_t>(num_threads));
  auto worker = [&](size_t tid) {
    std::vector<Word> local_stack;
    Word *stack_buf = stack_.data();
    if (tid > 0) {
      local_stack.assign(stack_.size(), 0);
      stack_buf = local_stack.data();
    }
    SimRng cycle_rng = init_rng;
    size_t src_lo = src_splits[tid];
    size_t src_hi = src_splits[tid + 1];
    size_t s_lo = cnt_splits[tid];
    size_t s_hi = cnt_splits[tid + 1];
    // Settle before the first edge with the clock low.
    runEvalBatches<W>(batches, eval_splits, tid, stack_buf, barrier);
    if (settle_cycles == 0)
      copyPrev<W>(s_lo, s_hi);
    for (int cycle = 0; cycle < settle_cycles + cycles; cycle++) {
      bool count = cycle >= settle_cycles;
      for (int phase = 0; phase < phases; phase++) {
        bool high = phase == 0;
        // Flops capture the next_state of the settled previous phase.
        if (tid == 0)
          runTapeRange<W>(next_tape_.data(),
                          next_tape_.data() + next_tape_.size(),
                          stack_buf);
        barrier.arrive_and_wait();
        if (high) {
          updateSources<W>(src_lo, src_hi, cycle_rng);
          cycle_rng.advance(rng_steps_per_cycle_);
        }
        if (tid == 0)
          updateClocks<W>(high);
        if ((high && !active_sources_.empty())
            || (!clock_signals_.empty() && par_eval_first))
          barrier.arrive_and_wait();
        runEvalBatches<W>(batches, eval_splits, tid, stack_buf, barrier);
        if (count)
          countSignals<W>(s_lo, s_hi);
        else if (cycle == settle_cycles - 1 && phase == phases - 1)
          // Counting starts from the last settle phase.
          copyPrev<W>(s_lo, s_hi);
      }
    }
    if (tid == 0)
      rng_ = cycle_rng;
  };
  DispatchQueue *queue = power_->dispatch_queue_;
  for (size_t tid = 1; tid < num_threads; tid++)
    queue->dispatch([&worker, tid](int) { worker(tid); });
  worker(0);
  queue->finishTasks();
}

// Sources change once per cycle, in the high phase. Full mode evaluates a
// high and a low clock phase per cycle; combinational mode has no clocks
// and evaluates once per cycle. Sources start in their stationary
// distribution, so combinational mode needs no settle cycles.
template <int W>
void
ActivitySim::runCycles(int settle_cycles,
                       int cycles)
{
  size_t num_threads = simThreadCount();
  std::vector<SchedBatch> batches;
  std::vector<size_t> eval_splits;
  if (num_threads > 1) {
    size_t min_par_word_ops = std::max<size_t>(16384, num_threads * 2048);
    size_t min_par_instrs = (min_par_word_ops + W - 1) / W;
    scheduleEvalBatches(num_threads, min_par_instrs, batches, eval_splits);
  }
  if (!batches.empty())
    runCyclesParallel<W>(settle_cycles, cycles, num_threads,
                         batches, eval_splits);
  else
    runCyclesSerial<W>(settle_cycles, cycles, num_threads);
}

void
ActivitySim::run(int settle_cycles,
                 int cycles)
{
  // words_ is 1, 2, 4, 8 or 16 (Power::simulateActivities).
  switch (words_) {
  case 1: runCycles<1>(settle_cycles, cycles); break;
  case 2: runCycles<2>(settle_cycles, cycles); break;
  case 4: runCycles<4>(settle_cycles, cycles); break;
  case 8: runCycles<8>(settle_cycles, cycles); break;
  case 16: runCycles<16>(settle_cycles, cycles); break;
  default: criticalError(2418, "unsupported lane count");
  }
  // Only the counts are needed to annotate.
  signals_ = {};
  prev_signals_ = {};
  states_ = {};
  next_states_ = {};
  prev_clocks_ = {};
  stack_ = {};
  eval_tape_ = {};
  next_tape_ = {};
  eval_batch_ends_ = {};
  eval_node_ends_ = {};
  active_sources_ = {};
}

void
ActivitySim::annotate(int cycles,
                      float period)
{
  double samples = static_cast<double>(cycles) * words_ * 64;
  // Ones are counted in every phase.
  double phase_samples = full_ ? 2.0 * samples : samples;
  PwrActivityMap &user_activity = power_->user_activity_map_;
  user_activity.reserve(user_activity.size() + signal_drvr_.size());
  size_t annotated = 0;
  for (size_t s = 1; s < signal_drvr_.size(); s++) {
    const Pin *drvr = signal_drvr_[s];
    // Primary inputs keep their set or default activity, clock sources (in
    // combinational mode the whole clock network) their clock activity,
    // constants their value and unknown signals are left to the formulas.
    if (drvr && !network_->isTopLevelPort(drvr) && forced_[s] < 0
        && !(pinned_[s] && clk_network_->isClock(drvr)) && !unknown_[s]) {
      // Sources keep the activity they were simulated with.
      PwrActivity activity = pinned_[s]
        ? sourceActivity(drvr)
        : PwrActivity(toggles_[s] / samples / period,
                      ones_[s] / phase_samples,
                      PwrActivityOrigin::simulation);
      activity.setOrigin(PwrActivityOrigin::simulation);
      // Keep set_power_activity, read_saif and read_vcd annotations.
      annotated += user_activity.try_emplace(drvr, activity).second;
    }
  }
  power_->propagationInvalid();
  if (verbose_)
    report_->report("Simulation annotated {} pins.", annotated);
}

// A clock whose source pin another listed clock drives with a waveform
// rising at the other phase of the period, or null.
static const Clock *
conflictingWaveformClock(const std::vector<const Clock *> &clocks)
{
  std::map<const Pin *, int> pin_phases;
  for (const Clock *clk : clocks) {
    const int phase = std::max(clockRisePhase(clk), 0);
    for (const Pin *pin : clk->leafPins()) {
      auto [itr, inserted] = pin_phases.emplace(pin, phase);
      if (!inserted && itr->second != phase)
        return clk;
    }
  }
  return nullptr;
}

void
Power::simulateActivities(const Scene *scene,
                          bool full,
                          int settle_cycles,
                          int cycles,
                          int lanes,
                          uint64_t seed,
                          bool command)
{
  clearActivitySimResults();
  activity_sim_valid_ = true;
  activity_sim_mode_ = scene->mode();
  std::vector<const Clock *> clocks;
  float period = findSimulationClocks(scene, full, command, clocks);
  if (period == 0.0 || !checkSimulationClocks(clocks, period, full, command))
    return;
  PwrActivity input_activity = input_activity_;
  if (input_activity.origin() == PwrActivityOrigin::unknown) {
    // As ensureActivities seeds it, so inputs match their propagated values.
    float min_period = clockMinPeriod(scene->mode()->sdc());
    if (min_period == 0.0)
      min_period = units_->timeUnit()->scale();
    input_activity.set(0.1 / min_period, 0.5, PwrActivityOrigin::input);
  }
  // Combinational mode sources take their activity from the formulas. The
  // simulation is valid, so this does not simulate again.
  if (!full)
    ensureActivities(scene);
  // 64, 128, 256, 512 or 1024 lanes.
  int words = 1;
  while (words * 64 < lanes && words < 16)
    words *= 2;
  ActivitySim sim(this, scene, full, words, seed, command, this);
  sim.build(input_activity, period, clocks);
  sim.run(full ? settle_cycles : 0, cycles);
  sim.annotate(cycles, period);
}

// Clocks with source pins and the simulation period (the fastest), or 0
// without a clock (warned). Generated clocks on cells with a function
// (dividers, clock gates) are derived from the design logic in full mode,
// so their period does not matter; those on macro outputs (PLLs), ports or
// undriven nets do. Combinational mode samples once per period, so a
// derived clock faster than the fastest clock counts there.
float
Power::findSimulationClocks(const Scene *scene,
                            bool full,
                            bool command,
                            // Return value.
                            std::vector<const Clock *> &clocks)
{
  const Sdc *sdc = scene->mode()->sdc();
  std::vector<const Clock *> derived_clocks;
  float period = 0.0;
  for (const Clock *clk : sdc->clocks()) {
    if (!clk->isVirtual() && !clk->leafPins().empty() && clk->period() > 0.0) {
      if (clk->isGenerated() && simulatedClockSource(clk))
        derived_clocks.push_back(clk);
      else {
        clocks.push_back(clk);
        if (period == 0.0 || clk->period() < period)
          period = clk->period();
      }
    }
  }
  if (!full) {
    for (const Clock *clk : derived_clocks) {
      if (period == 0.0 || clk->period() < period) {
        clocks.push_back(clk);
        period = clk->period();
      }
    }
  }
  if (period == 0.0) {
    // Without a clock the activities are propagated with formulas.
    if (command)
      report_->warn(2411, "power activity simulation needs a clock with a "
                    "source pin.");
    else if (!activity_sim_fallback_warned_) {
      report_->warn(2414, "power activity simulation needs a clock with a "
                    "source pin; activities are propagated with formulas.");
      activity_sim_fallback_warned_ = true;
    }
  }
  return period;
}

// False when the automatic run leaves the clocks to the formulas (warned
// once): different periods, or in full mode a waveform rising elsewhere
// than at the start or the middle of the period, or clocks on one source
// pin with different waveforms. The command simulates them with a warning.
bool
Power::checkSimulationClocks(const std::vector<const Clock *> &clocks,
                             float period,
                             bool full,
                             bool command)
{
  for (const Clock *clk : clocks) {
    if (clk->period() != period) {
      // Clocks with different periods are not simulated yet. The default
      // (automatic) run leaves activities to the formulas instead.
      if (!command) {
        if (!activity_sim_fallback_warned_) {
          report_->warn(2415, "power activity simulation does not support "
                        "clocks with different periods; activities are "
                        "propagated with formulas.");
          activity_sim_fallback_warned_ = true;
        }
        return false;
      }
      report_->warn(2412, "clock {} period differs from the fastest clock; "
                    "simulation runs all clocks at the fastest period.",
                    clk->name());
    }
    if (full && clockRisePhase(clk) < 0) {
      // Only waveforms rising at the start or the middle of the period
      // are simulated. The default run leaves activities to the formulas.
      if (!command) {
        if (!activity_sim_fallback_warned_) {
          report_->warn(2416, "power activity simulation does not support "
                        "clocks that rise elsewhere than at the start or "
                        "the middle of their period; activities are "
                        "propagated with formulas.");
          activity_sim_fallback_warned_ = true;
        }
        return false;
      }
      report_->warn(2417, "clock {} rises elsewhere than at the start or "
                    "the middle of its period; simulation drives it from "
                    "the start.", clk->name());
    }
  }
  if (full) {
    // A source pin takes the waveform of its first clock.
    const Clock *clk = conflictingWaveformClock(clocks);
    if (clk) {
      if (!command) {
        if (!activity_sim_fallback_warned_) {
          report_->warn(2419, "power activity simulation does not support "
                        "clocks on one source pin with different waveforms; "
                        "activities are propagated with formulas.");
          activity_sim_fallback_warned_ = true;
        }
        return false;
      }
      report_->warn(2420, "clock {} shares its source pin with a clock of "
                    "another waveform; simulation drives the pin with the "
                    "first clock's waveform.", clk->name());
    }
  }
  return true;
}

bool
Power::simulatedClockSource(const Clock *clk)
{
  bool simulated = !clk->leafPins().empty();
  for (const Pin *pin : clk->leafPins()) {
    const Pin *drvr = pin;
    if (!network_->isDriver(pin)) {
      PinSet *drvrs = network_->drivers(pin);
      drvr = (drvrs && !drvrs->empty()) ? *drvrs->begin() : nullptr;
    }
    // An annotated driver (vcd, saif) with a function is simulated too, as
    // the other annotated pins on the clock network are in full mode.
    bool pin_simulated = false;
    if (drvr && !network_->isTopLevelPort(drvr)) {
      const LibertyCell *cell = network_->libertyCell(network_->instance(drvr));
      const LibertyPort *port = network_->libertyPort(drvr);
      const LibertyCell *test_cell = cell ? cell->testCell() : nullptr;
      const LibertyPort *test_port = (test_cell && port)
        ? test_cell->findLibertyPort(port->name()) : nullptr;
      pin_simulated = cell && (cell->isClockGate() || (port && port->function())
                               || (test_port && test_port->function()));
    }
    simulated &= pin_simulated;
  }
  return simulated;
}

void
Power::clearActivitySimResults()
{
  std::erase_if(user_activity_map_, [](const auto &pin_activity) {
    return pin_activity.second.origin() == PwrActivityOrigin::simulation;
  });
  propagationInvalid();
}

void
Power::setActivityMode(PwrActivityMode mode)
{
  if (mode != activity_mode_) {
    activity_mode_ = mode;
    activitiesInvalid();
  }
}

}  // namespace sta

// ---- OpenROAD fork: power activity simulation (end) ----
