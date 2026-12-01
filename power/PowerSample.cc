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

// OpenROAD fork: clock gated register sampling. The sample domains of
// registers (clock and enables) used by the register activity formulas
// in Power.cc, and the sampling of a two state data process at enabled
// clock edges.

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include "ClkNetwork.hh"
#include "Clock.hh"
#include "FuncExpr.hh"
#include "Liberty.hh"
#include "Mode.hh"
#include "Network.hh"
#include "PortDirection.hh"
#include "Power.hh"
#include "Scene.hh"
#include "Sequential.hh"
#include "cudd.h"
#include "search/Sim.hh"

namespace sta {

// Period of the fastest clock on the clock pin of reg, zero if none.
float
Power::regClkPeriod(const Instance *reg,
                    const Sequential &seq)
{
  float period = 0.0;
  FuncExpr *clk_func = seq.clock();
  if (clk_func && clk_func->op() == FuncExpr::Op::not_)
    clk_func = clk_func->left();
  if (clk_func && clk_func->op() == FuncExpr::Op::port) {
    const Pin *clk_pin = network_->findPin(reg, clk_func->port());
    const ClockSet *clks = clk_pin
      ? scene_->mode()->clkNetwork()->clocks(clk_pin) : nullptr;
    if (clks) {
      for (const Clock *clk : *clks)
        if (period == 0.0 || clk->period() < period)
          period = clk->period();
    }
  }
  return period;
}

// True if next_state refers to the register's own state.
bool
Power::stateInNextState(const Sequential &seq)
{
  FuncExpr *data = seq.data();
  LibertyPort *iq = seq.output();
  LibertyPort *iqn = seq.outputInv();
  return data
    && ((iq && data->hasPort(iq)) || (iqn && data->hasPort(iqn)));
}

// Cofactors of the next_state bdd with the state 0 and 1 (referenced).
void
Power::stateNextCofactors(const Sequential &seq,
                          DdNode *bdd,
                          // Return values.
                          DdNode *state_next[2])
{
  DdManager *mgr = bdd_.cuddMgr();
  LibertyPort *iq = seq.output();
  LibertyPort *iqn = seq.outputInv();
  for (int value : {0, 1}) {
    DdNode *node = bdd;
    Cudd_Ref(node);
    for (const auto &[port, port_value] : {std::pair(iq, value),
                                           std::pair(iqn, 1 - value)}) {
      DdNode *var = port ? bdd_.findNode(port) : nullptr;
      if (var) {
        DdNode *cofactor = Cudd_bddCompose(mgr, node,
                                           port_value ? Cudd_ReadOne(mgr)
                                                      : Cudd_ReadLogicZero(mgr),
                                           Cudd_NodeReadIndex(var));
        Cudd_Ref(cofactor);
        Cudd_RecursiveDeref(mgr, node);
        node = cofactor;
      }
    }
    state_next[value] = node;
  }
}

// Period of the fastest clock launching the inputs of data, at most period.
float
Power::dataPeriod(const Instance *reg,
                  const FuncExpr *data,
                  float period)
{
  float data_period = period;
  if (data) {
    for (const LibertyPort *port : data->ports()) {
      const Pin *pin = port->direction()->isInternal()
        ? nullptr : network_->findPin(reg, port);
      if (pin) {
        auto cache_itr = data_clk_period_cache_.find(pin);
        if (cache_itr == data_clk_period_cache_.end()) {
          const Clock *clk = findClk(pin);
          cache_itr = data_clk_period_cache_.emplace(pin, clk ? clk->period()
                                                     : 0.0).first;
        }
        float clk_period = cache_itr->second;
        if (clk_period > 0.0 && clk_period < data_period)
          data_period = clk_period;
      }
    }
  }
  return data_period;
}

// Registers sample at related edges when they have the same clock and a
// shared enable, or no enables.
bool
PwrSampleDomain::related(const PwrSampleDomain &other) const
{
  bool shared = enables.empty() && other.enables.empty();
  for (const Pin *enable : enables)
    shared |= std::find(other.enables.begin(), other.enables.end(), enable)
      != other.enables.end();
  // An unresolved (null) clock relates to nothing.
  return clock && clock == other.clock && shared;
}

// Driver of pin, or null.
const Pin *
Power::netDriver(const Pin *pin)
{
  const Pin *drvr = pin;
  if (!network_->isDriver(pin)) {
    PinSet *drvrs = network_->drivers(pin);
    drvr = (drvrs && !drvrs->empty()) ? *drvrs->begin() : nullptr;
  }
  return drvr;
}

// Input pins of the driver's cell, for a combinational cell. Returns
// false for a sequential cell, clock gate or macro.
bool
Power::combInputs(const Pin *drvr,
                  // Return value.
                  PinSeq &inputs)
{
  const Instance *inst = network_->instance(drvr);
  const LibertyCell *cell = network_->libertyCell(inst);
  bool comb = cell && cell->sequentials().empty() && !cell->isMacro()
    && !cell->isClockGate()
    && (cell->testCell() == nullptr
        || cell->testCell()->sequentials().empty());
  if (comb) {
    InstancePinIterator *pin_iter = network_->pinIterator(inst);
    while (pin_iter->hasNext()) {
      const Pin *pin = pin_iter->next();
      if (network_->direction(pin)->isAnyInput())
        inputs.push_back(pin);
    }
    delete pin_iter;
  }
  return comb;
}

// The sample domain of a clock pin: the root drivers of the enables of
// the clock gates driving it through clock buffers and of the other inputs
// of combinational cells on the way, and the clock pin at the end of the
// walk: a port, or the output of the first cell with several clock inputs,
// a sequential cell (divider) or a macro. Test enables are left out: a
// scan enable shared by every clock gate would relate every gated
// register (it still opens the gates, in the gated clock activity).
void
Power::clockDomain(const Pin *clk_pin,
                   // Return value.
                   PwrSampleDomain &domain)
{
  const ClkNetwork *clk_network = scene_->mode()->clkNetwork();
  const Pin *pin = clk_pin;
  bool done = false;
  for (int depth = 0; pin && !done && depth < 1000; depth++) {
    const Pin *drvr = netDriver(pin);
    if (drvr == nullptr || network_->isTopLevelPort(drvr)) {
      domain.clock = drvr;
      done = true;
    }
    else {
      const Instance *inst = network_->instance(drvr);
      const LibertyCell *cell = network_->libertyCell(inst);
      if (cell && cell->isClockGate()) {
        const Pin *enable, *clk, *gclk;
        clockGatePins(inst, enable, clk, gclk);
        if (enable)
          rootDrivers(enable, domain.enables);
        pin = clk;
        done = clk == nullptr;
      }
      else {
        PinSeq inputs;
        combInputs(drvr, inputs);
        const Pin *clk_input = nullptr;
        int clk_inputs = 0;
        for (const Pin *input : inputs) {
          if (clk_network->isClock(input)) {
            clk_input = input;
            clk_inputs++;
          }
        }
        if (clk_inputs == 1) {
          // A clock gated by a combinational cell (and, or, mux).
          for (const Pin *input : inputs) {
            if (input != clk_input)
              rootDrivers(input, domain.enables);
          }
          pin = clk_input;
        }
        else {
          domain.clock = drvr;
          done = true;
        }
      }
    }
  }
}

// The drivers of pin through combinational logic: ports, sequential and
// macro outputs and clock pins (at most 64, deeper logic is cut off).
// Constants (tie cells, case analysis) enable nothing and are left out,
// so a tie cell shared by many enables does not relate their registers.
void
Power::rootDrivers(const Pin *pin,
                   // Return value.
                   std::vector<const Pin*> &roots)
{
  const ClkNetwork *clk_network = scene_->mode()->clkNetwork();
  const Sim *sim = scene_->mode()->sim();
  std::vector<const Pin*> pending{netDriver(pin)};
  std::vector<const Pin*> visited;
  while (!pending.empty() && roots.size() < 64) {
    const Pin *drvr = pending.back();
    pending.pop_back();
    if (drvr && std::find(visited.begin(), visited.end(), drvr)
        == visited.end()) {
      visited.push_back(drvr);
      PinSeq inputs;
      bool comb = false;
      if (!network_->isTopLevelPort(drvr) && !clk_network->isClock(drvr))
        comb = combInputs(drvr, inputs);
      bool constant = sim->simValue(drvr) != LogicValue::unknown
        || (comb && inputs.empty());
      if (constant)
        continue;
      if (inputs.empty())
        roots.push_back(drvr);
      else {
        for (const Pin *input : inputs)
          pending.push_back(netDriver(input));
      }
    }
  }
}

// The clock domain of a register and the root drivers of the inputs that
// hold its state, which together enable its sampling edges.
const PwrSampleDomain &
Power::regSampleDomain(const Instance *reg,
                       const Sequential &seq)
{
  const auto key = std::pair(reg, &seq);
  auto itr = reg_domain_cache_.find(key);
  if (itr == reg_domain_cache_.end()) {
    PwrSampleDomain domain;
    FuncExpr *clk_func = seq.clock();
    if (clk_func && clk_func->op() == FuncExpr::Op::not_)
      clk_func = clk_func->left();
    if (clk_func && clk_func->op() == FuncExpr::Op::port) {
      const Pin *clk_pin = network_->findPin(reg, clk_func->port());
      if (clk_pin)
        clockDomain(clk_pin, domain);
    }
    if (stateInNextState(seq)) {
      DdManager *mgr = bdd_.cuddMgr();
      DdNode *bdd = bdd_.funcBdd(seq.data());
      DdNode *state_next[2];
      stateNextCofactors(seq, bdd, state_next);
      DdNode *hold = Cudd_bddAnd(mgr, Cudd_Not(state_next[0]),
                                 state_next[1]);
      Cudd_Ref(hold);
      int *support = Cudd_SupportIndex(mgr, hold);
      for (const auto [port, var_node] : bdd_.portVarMap()) {
        if (support && support[Cudd_NodeReadIndex(var_node)]
            && !port->direction()->isInternal()) {
          const Pin *pin = network_->findPin(reg, port);
          if (pin)
            rootDrivers(pin, domain.enables);
        }
      }
      if (support)
        free(support);
      Cudd_RecursiveDeref(mgr, hold);
      Cudd_RecursiveDeref(mgr, state_next[0]);
      Cudd_RecursiveDeref(mgr, state_next[1]);
      Cudd_RecursiveDeref(mgr, bdd);
      bdd_.clearVarMap();
    }
    std::sort(domain.enables.begin(), domain.enables.end());
    domain.enables.erase(std::unique(domain.enables.begin(),
                                     domain.enables.end()),
                         domain.enables.end());
    itr = reg_domain_cache_.emplace(key, std::move(domain)).first;
  }
  return itr->second;
}

// The sequential of a cell whose state the output port function reads,
// or the first.
static const Sequential &
outputSequential(const LibertyCell *seq_cell,
                 const LibertyPort *port)
{
  const SequentialSeq &seqs = seq_cell->sequentials();
  const FuncExpr *func = port ? port->function() : nullptr;
  if (func) {
    for (const Sequential &seq : seqs) {
      if ((seq.output() && func->hasPort(seq.output()))
          || (seq.outputInv() && func->hasPort(seq.outputInv())))
        return seq;
    }
  }
  return seqs[0];
}

// Sample domains of the registers that launch the driver's net through
// combinational logic (at most 64; deeper logic than 1000 levels is cut
// off).
const std::vector<PwrSampleDomain> &
Power::driverSampleDomains(const Pin *drvr,
                           int depth)
{
  // The cutoff is not cached, so a shallower path to the driver still sees
  // its domains.
  if (depth >= 1000) {
    static const std::vector<PwrSampleDomain> none;
    return none;
  }
  auto itr = drvr_domains_cache_.find(drvr);
  if (itr == drvr_domains_cache_.end()) {
    // Combinational loops end at the entry made here.
    drvr_domains_cache_[drvr] = {};
    std::vector<PwrSampleDomain> domains;
    if (drvr && !network_->isTopLevelPort(drvr)
        && !scene_->mode()->clkNetwork()->isClock(drvr)) {
      const Instance *inst = network_->instance(drvr);
      const LibertyCell *cell = network_->libertyCell(inst);
      const LibertyCell *seq_cell = nullptr;
      if (cell && !cell->sequentials().empty())
        seq_cell = cell;
      else if (cell && cell->testCell()
               && !cell->testCell()->sequentials().empty())
        seq_cell = cell->testCell();
      if (seq_cell) {
        const LibertyPort *port = network_->libertyPort(drvr);
        if (port && seq_cell != cell)
          port = seq_cell->findLibertyPort(port->name());
        domains.push_back(regSampleDomain(inst,
                                          outputSequential(seq_cell, port)));
      }
      else {
        PinSeq inputs;
        combInputs(drvr, inputs);
        for (const Pin *input : inputs) {
          for (const PwrSampleDomain &domain
                 : driverSampleDomains(netDriver(input), depth + 1)) {
            if (domains.size() < 64
                && std::find(domains.begin(), domains.end(), domain)
                == domains.end())
              domains.push_back(domain);
          }
        }
      }
    }
    itr = drvr_domains_cache_.find(drvr);
    itr->second = std::move(domains);
  }
  return itr->second;
}

// True if a register with a related sample domain launches the data.
bool
Power::dataInSampleDomain(const Instance *reg,
                          const Sequential &seq)
{
  bool same = false;
  if (seq.data()) {
    const PwrSampleDomain &domain = regSampleDomain(reg, seq);
    for (const LibertyPort *port : seq.data()->ports()) {
      const Pin *pin = port->direction()->isInternal()
        ? nullptr : network_->findPin(reg, port);
      if (pin) {
        for (const PwrSampleDomain &launch_domain
               : driverSampleDomains(netDriver(pin), 0))
          same |= launch_domain.related(domain);
      }
    }
  }
  return same;
}

// Probability that a two state Markov input (change changes per clock
// period, duty) differs between two samples, when each clock period has a
// sample with probability p. The input changes seen between two samples
// are those of a random input, 2 * duty * (1 - duty), times a factor
// that depends on how random the input is (u = 1, at most 2 for an input
// that changes every period). The samples are random too, which errs
// high for an enable with long idle gaps. A synchronous input changes
// only at the sampled edges, so every change is seen.
float
Power::sampledChange(float change,
                     float duty,
                     float p,
                     bool synchronous)
{
  float random_change = 2.0F * duty * (1.0F - duty);
  float sampled = 0.0;
  if (change > 0.0 && random_change > 0.0) {
    if (synchronous)
      sampled = p > 0.0 ? std::min(change / p,
                                   2.0F * std::min(duty, 1.0F - duty))
                        : 0.0F;
    else {
      float u = change / random_change;
      sampled = change / (p + (1.0F - p) * u);
    }
  }
  return sampled;
}

}  // namespace sta
