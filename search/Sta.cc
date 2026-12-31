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

#include "Sta.hh"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#include "ArcDelayCalc.hh"
#include "CheckCapacitances.hh"
#include "CheckFanouts.hh"
#include "CheckMaxSkews.hh"
#include "CheckMinPeriods.hh"
#include "CheckMinPulseWidths.hh"
#include "CheckSlews.hh"
#include "CheckTiming.hh"
#include "CircuitSim.hh"
#include "ClkInfo.hh"
#include "ClkLatency.hh"
#include "ClkNetwork.hh"
#include "ClkSkew.hh"
#include "ContainerHelpers.hh"
#include "Debug.hh"
#include "Delay.hh"
#include "DelayCalc.hh"
#include "DelayNormal.hh"
#include "DelayScalar.hh"
#include "DelaySkewNormal.hh"
#include "DispatchQueue.hh"
#include "EquivCells.hh"
#include "ExceptionPath.hh"
#include "FindRegister.hh"
#include "Format.hh"
#include "FuncExpr.hh"
#include "Fuzzy.hh"
#include "Genclks.hh"
#include "Graph.hh"
#include "GraphClass.hh"
#include "GraphCmp.hh"
#include "GraphDelayCalc.hh"
#include "Latches.hh"
#include "Levelize.hh"
#include "Liberty.hh"
#include "LibertyClass.hh"
#include "LibertyGenClk.hh"
#include "LibertyWriter.hh"
#include "liberty/LibertyBinaryWriter.hh"
#include "Machine.hh"
#include "ConcreteNetwork.hh"
#include "MakeConcreteNetwork.hh"
#include "MakeTimingModel.hh"
#include "MinMax.hh"
#include "Mode.hh"
#include "Network.hh"
#include "NetworkClass.hh"
#include "Parasitics.hh"
#include "PathExpanded.hh"
#include "PathGroup.hh"
#include "PatternMatch.hh"
#include "PocvMode.hh"
#include "PortDirection.hh"
#include "PowerClass.hh"
#include "Property.hh"
#include "ReportPath.hh"
#include "ReportTcl.hh"
#include "RiseFallMinMaxDelay.hh"
#include "Scene.hh"
#include "Sdc.hh"
#include "SdcClass.hh"
#include "SdcNetwork.hh"
#include "Search.hh"
#include "SearchClass.hh"
#include "SearchPred.hh"
#include "Sim.hh"
#include "Stats.hh"
#include "StringUtil.hh"
#include "TagGroup.hh"
#include "TimingArc.hh"
#include "TimingRole.hh"
#include "Units.hh"
#include "Variables.hh"
#include "VerilogReader.hh"
#include "VisitPathEnds.hh"
#include "Wireload.hh"
#include "dcalc/DelayNoise.hh"
#include "liberty/LibertyReader.hh"
#include "parasitics/ConcreteParasitics.hh"
#include "parasitics/ReportParasiticAnnotation.hh"
#include "parasitics/SpefReader.hh"
#include "power/Power.hh"
#include "sdc/WriteSdc.hh"
#include "sdf/SdfReader.hh"
#include "sdf/SdfWriter.hh"
#include "spice/WriteGateGnuplot.hh"
#include "spice/WriteGateSpice.hh"
#include "spice/WritePathGnuplot.hh"
#include "spice/WritePathSpice.hh"

namespace sta {

static bool
libertyPortCapsEqual(const LibertyPort *port1,
                     const LibertyPort *port2);
static bool
hasDisabledArcs(Edge *edge,
                const Mode *mode);
static bool
hasLibertyGenClks(Network *network);
static InstanceSet
pinInstances(PinSet &pins,
             const Network *network);

////////////////////////////////////////////////////////////////
//
// Observers are used to propagate updates from a component
// to other components.
//
////////////////////////////////////////////////////////////////

// When an incremental change is made the delay calculation
// changes downstream.  This invalidates the required times
// for all vertices upstream of the changes.
class StaDelayCalcObserver : public DelayCalcObserver
{
public:
  StaDelayCalcObserver(Search *search,
                       Power *power);
  void delayChangedFrom(Vertex *vertex) override;
  void delayChangedTo(Vertex *vertex) override;
  void checkDelayChangedTo(Vertex *vertex) override;
  void delaysChanged() override;

private:
  Search *search_;
  Power *power_;
};

StaDelayCalcObserver::StaDelayCalcObserver(Search *search,
                                           Power *power) :
  search_(search),
  power_(power)
{
}

void
StaDelayCalcObserver::delayChangedFrom(Vertex *vertex)
{
  search_->requiredInvalid(vertex);
}

void
StaDelayCalcObserver::delayChangedTo(Vertex *vertex)
{
  search_->arrivalInvalid(vertex);
}

void
StaDelayCalcObserver::checkDelayChangedTo(Vertex *vertex)
{
  search_->requiredInvalid(vertex);
}

// Power depends on slews and load capacitances.
void
StaDelayCalcObserver::delaysChanged()
{
  power_->powerInvalid();
}

////////////////////////////////////////////////////////////////

class StaSimObserver : public SimObserver
{
public:
  StaSimObserver(StaState *sta);
  void valueChangeAfter(const Pin *pin) override;
  void faninEdgesChangeAfter(const Pin *pin) override;
  void fanoutEdgesChangeAfter(const Pin *pin) override;
};

StaSimObserver::StaSimObserver(StaState *sta) :
  SimObserver(sta)
{
}

// When pins with constant values are incrementally connected to a net
// the downstream delays and arrivals will not be updated (removed)
// because the search predicate does not search through constants.
// This observer makes sure the delays and arrivals are invalidated.
void
StaSimObserver::valueChangeAfter(const Pin *pin)
{
  graph_delay_calc_->delayInvalid(pin);
  Vertex *vertex = graph_->pinDrvrVertex(pin);
  if (vertex) {
    search_->arrivalInvalid(vertex);
    search_->requiredInvalid(vertex);
    search_->endpointInvalid(vertex);
  }
}

void
StaSimObserver::faninEdgesChangeAfter(const Pin *pin)
{
  Vertex *vertex = graph_->pinDrvrVertex(pin);
  search_->arrivalInvalid(vertex);
  search_->endpointInvalid(vertex);
}

void
StaSimObserver::fanoutEdgesChangeAfter(const Pin *pin)
{
  Vertex *vertex = graph_->pinDrvrVertex(pin);
  search_->requiredInvalid(vertex);
  search_->endpointInvalid(vertex);
}

////////////////////////////////////////////////////////////////

StaLevelizeObserver::StaLevelizeObserver(Search *search,
                                         GraphDelayCalc *graph_delay_calc) :
  search_(search),
  graph_delay_calc_(graph_delay_calc)
{
}

void
StaLevelizeObserver::levelsChangedBefore()
{
  search_->levelsChangedBefore();
  graph_delay_calc_->levelsChangedBefore();
}

void
StaLevelizeObserver::levelChangedBefore(Vertex *vertex)
{
  search_->levelChangedBefore(vertex);
  graph_delay_calc_->levelChangedBefore(vertex);
}

////////////////////////////////////////////////////////////////

void
initSta()
{
  initElapsedTime();
  initLiberty();
  initDelayConstants();
  registerDelayCalcs();
  initPathSenseThru();
}

void
deleteAllMemory()
{
  Sta *sta = Sta::sta();
  if (sta) {
    delete sta;
    Sta::setSta(nullptr);
  }
  deleteDelayCalcs();
  deleteLiberty();
}

////////////////////////////////////////////////////////////////

void
Sta::makeComponents()
{
  makeVariables();
  makeProperties();
  makeReport();
  makeDebug();
  makeUnits();
  makeNetwork();
  makeLevelize();
  makeDefaultScene();
  makeArcDelayCalc();
  makeGraphDelayCalc();
  makeSearch();
  makeLatches();
  makeSdcNetwork();
  makeReportPath();
  makePower();
  makeClkSkews();
  makeCheckTiming();
  delay_ops_ = new DelayOpsScalar();
  makeDelayNoise();

  setCmdNamespace1(CmdNamespace::sdc);
  setThreadCount1(defaultThreadCount());
  updateComponentsState();

  makeObservers();

  // ---- OpenROAD fork: analysis_corner support (begin) ----
  defineAnalysisCornerProperties(this);
  // ---- OpenROAD fork: analysis_corner support (end) ----
}

void
Sta::makeObservers()
{
  graph_delay_calc_->setObserver(new StaDelayCalcObserver(search_, power_));
  for (Mode *mode : modes_)
    mode->sim()->setObserver(new StaSimObserver(this));
  levelize_->setObserver(new StaLevelizeObserver(search_, graph_delay_calc_));
}

int
Sta::defaultThreadCount() const
{
  return 1;
}

void
Sta::setThreadCount(int thread_count)
{
  setThreadCount1(thread_count);
  updateComponentsState();
}

void
Sta::setThreadCount1(int thread_count)
{
  thread_count_ = thread_count;
  if (dispatch_queue_)
    dispatch_queue_->setThreadCount(thread_count);
  else if (thread_count > 1)
    dispatch_queue_ = new DispatchQueue(thread_count);
}

void
Sta::updateComponentsState()
{
  network_->copyState(this);
  cmd_network_->copyState(this);
  sdc_network_->copyState(this);
  if (graph_)
    graph_->copyState(this);
  for (Mode *mode : modes_)
    mode->copyState(this);
  levelize_->copyState(this);
  arc_delay_calc_->copyState(this);
  search_->copyState(this);
  latches_->copyState(this);
  graph_delay_calc_->copyState(this);
  delay_noise_->copyState(this);
  report_path_->copyState(this);
  check_timing_->copyState(this);
  clk_skews_->copyState(this);
  power_->copyState(this);
}

void
Sta::makeReport()
{
  report_ = new ReportTcl();
}

void
Sta::makeDebug()
{
  debug_ = new Debug(report_);
}

void
Sta::makeUnits()
{
  units_ = new Units();
}

void
Sta::makeNetwork()
{
  network_ = makeConcreteNetwork();
}

void
Sta::makeLevelize()
{
  levelize_ = new Levelize(this);
}

void
Sta::makeArcDelayCalc()
{
  arc_delay_calc_ = makeDelayCalc("dmp_ceff_elmore", this);
}

void
Sta::makeGraphDelayCalc()
{
  graph_delay_calc_ = new GraphDelayCalc(this);
}

void
Sta::makeSearch()
{
  search_ = new Search(this);
}

void
Sta::makeLatches()
{
  latches_ = new Latches(this);
}

void
Sta::makeSdcNetwork()
{
  sdc_network_ = sta::makeSdcNetwork(network_);
}

void
Sta::makeCheckTiming()
{
  check_timing_ = new CheckTiming(this);
}

void
Sta::makeCheckSlews()
{
  check_slews_ = new CheckSlews(this);
}

void
Sta::makeCheckFanouts()
{
  check_fanouts_ = new CheckFanouts(this);
}

void
Sta::makeCheckCapacitances()
{
  check_capacitances_ = new CheckCapacitances(this);
}

void
Sta::makeCheckMinPulseWidths()
{
  check_min_pulse_widths_ = new CheckMinPulseWidths(this);
}

void
Sta::makeCheckMinPeriods()
{
  check_min_periods_ = new CheckMinPeriods(this);
}

void
Sta::makeCheckMaxSkews()
{
  check_max_skews_ = new CheckMaxSkews(this);
}

void
Sta::makeReportPath()
{
  report_path_ = new ReportPath(this);
}

void
Sta::makePower()
{
  power_ = new Power(this);
}

void
Sta::makeVariables()
{
  variables_ = new Variables();
}

void
Sta::makeProperties()
{
  properties_ = new Properties(this);
}

void
Sta::makeDelayNoise()
{
  delay_noise_ = new DelayNoise(this);
}

void
Sta::setSta(Sta *sta)
{
  sta_ = sta;
}

Sta *
Sta::sta()
{
  return sta_;
}

Sta::~Sta()
{
  // Verilog modules refer to the network in the sta so it has
  // to deleted before the network.
  delete verilog_reader_;
  // Delete "top down" to minimize chance of referencing deleted memory.
  delete check_slews_;
  delete check_fanouts_;
  delete check_capacitances_;
  delete check_min_pulse_widths_;
  delete check_min_periods_;
  delete check_max_skews_;
  delete clk_skews_;
  delete check_timing_;
  delete report_path_;
  // Sdc references search filter, so delete search first.
  delete search_;
  delete latches_;
  delete arc_delay_calc_;
  delete graph_delay_calc_;
  delete levelize_;
  delete graph_;
  delete sdc_network_;
  delete network_;
  delete debug_;
  delete units_;
  delete report_;
  delete power_;
  delete delay_noise_;
  delete equiv_cells_;
  delete dispatch_queue_;
  delete variables_;
  delete properties_;
  delete delay_ops_;
  deleteContents(parasitics_name_map_);
  deleteContents(modes_);
  deleteContents(scenes_);
  // ---- OpenROAD fork: analysis_corner support (begin) ----
  deleteAnalysisCorners();
  // ---- OpenROAD fork: analysis_corner support (end) ----
}

void
Sta::clear()
{
  clearNonSdc();
  power_->clear();
  arc_delay_calc_->clear();
  delay_noise_->clear();
  for (Mode *mode : modes_)
    mode->sdc()->clear();
  // ---- OpenROAD fork: analysis_corner support (begin) ----
  for (Mode *mode : modes_)
    mode->clearCornerSdcs();
  // The mode Sdc clear above deleted all Clock objects.
  purgeCornerClkUncertainties(nullptr);
  // ---- OpenROAD fork: analysis_corner support (end) ----
}

void
Sta::clearNonSdc()
{
  // Sdc holds search filter, so clear search first.
  levelize_->clear();
  deleteParasitics();
  graph_delay_calc_->clear();
  if (check_min_pulse_widths_)
    check_min_pulse_widths_->clear();
  if (check_min_periods_)
    check_min_periods_->clear();
  clk_skews_->clear();

  // scenes are NOT cleared because they are used to index liberty files.
  for (Mode *mode : modes_) {
    mode->clkNetwork()->clkPinsInvalid();
    mode->sim()->clear();
    // ref_pin edges are owned by the graph deleted below; force a rebuild.
    mode->sdc()->inputDelayRefPinEdgesInvalid();
    // ---- OpenROAD fork: analysis_corner support (begin) ----
    for (const auto [corner, corner_sdc] : mode->cornerSdcs())
      corner_sdc->inputDelayRefPinEdgesInvalid();
    // ---- OpenROAD fork: analysis_corner support (end) ----
  }
  search_->clear();

  delete graph_;
  graph_ = nullptr;
  current_instance_ = nullptr;
  // Notify components that graph is toast.
  updateComponentsState();
}

Sdc *
Sta::cmdSdc() const
{
  return cmd_mode_->sdc();
}

void
Sta::setCmdMode(std::string_view mode_name)
{
  Mode *mode = findKey(mode_name_map_, std::string(mode_name));
  if (mode) {
    // Sync scene with mode. Note that multiple scenes can share a mode.
    Scene *mode_scene = nullptr;
    for (Scene *scene : scenes_) {
      if (scene->mode() == mode) {
        if (mode_scene) {
          report_->warn(1556, "multiple scenes reference mode {}", mode_name);
          break;
        }
        mode_scene = scene;
      }
    }
    if (mode_scene)
      cmd_scene_ = mode_scene;
    cmd_mode_ = mode;
  }
  else {
    const Mode *mode_default = findMode("default");
    if (mode_default && modes_.size() == 1) {
      bool scene_refs_mode_default = false;
      for (Scene *scene : scenes_) {
        if (scene->mode() == mode_default
            && scene->name() != "default") {
          report_->warn(1562, "Scene {} references default mode.", scene->name());
          scene_refs_mode_default = true;
        }
      }
      if (!scene_refs_mode_default) {
        // No need for default mode if one is defined and no scene references it.
        delete modes_[0];
        mode_name_map_.clear();
        modes_.clear();
      }
    }
    Mode *mode = makeMode(mode_name);
    cmd_mode_ = mode;

    if (scenes_.size() == 1 && scenes_[0]->name() == "default")
      scenes_[0]->setMode(mode);
    updateComponentsState();
  }
}

Mode *
Sta::makeMode(std::string_view mode_name)
{
  Mode *mode = new Mode(mode_name, mode_name_map_.size(), this);
  mode_name_map_[std::string(mode_name)] = mode;
  modes_.push_back(mode);
  mode->sim()->setMode(mode);
  mode->sim()->setObserver(new StaSimObserver(this));
  return mode;
}

Mode *
Sta::findMode(std::string_view mode_name) const
{
  return findStringKey(mode_name_map_, mode_name);
}

ModeSeq
Sta::findModes(const std::string &name) const
{
  ModeSeq matches;
  PatternMatch pattern(name);
  for (Mode *mode : modes_) {
    if (pattern.match(mode->name()))
      matches.push_back(mode);
  }
  return matches;
}

void
Sta::networkChanged()
{
  clear();
}

void
Sta::networkChangedNonSdc()
{
  clearNonSdc();
  power_->clearNonSdc();
}

void
Sta::setTclInterp(Tcl_Interp *interp)
{
  tcl_interp_ = interp;
  report_->setTclInterp(interp);
}

Tcl_Interp *
Sta::tclInterp()
{
  return tcl_interp_;
}

CmdNamespace
Sta::cmdNamespace()
{
  return cmd_namespace_;
}

void
Sta::setCmdNamespace(CmdNamespace namespc)
{
  setCmdNamespace1(namespc);
  updateComponentsState();
}

void
Sta::setCmdNamespace1(CmdNamespace namespc)
{
  cmd_namespace_ = namespc;
  switch (cmd_namespace_) {
    case CmdNamespace::sta:
      cmd_network_ = network_;
      break;
    case CmdNamespace::sdc:
      cmd_network_ = sdc_network_;
      break;
  }
}

Instance *
Sta::currentInstance() const
{
  if (current_instance_ == nullptr)
    return network_->topInstance();
  else
    return current_instance_;
}

void
Sta::setCurrentInstance(Instance *inst)
{
  current_instance_ = inst;
}

////////////////////////////////////////////////////////////////

LibertyLibrary *
Sta::readLiberty(std::string_view filename,
                 bool infer_latches)
{
  Stats stats(debug_, report_);
  LibertyLibrary *library = readLibertyFile(filename, infer_latches);
  stats.report("Read liberty");
  return library;
}

LibertyLibrary *
Sta::readLibertyFile(std::string_view filename,
                     bool infer_latches)
{
  LibertyLibrary *liberty = sta::readLibertyFile(filename, infer_latches, network_);
  if (liberty)
    readLibertyFinish(liberty);
  return liberty;
}

LibertyLibrarySeq
Sta::readLibertyFiles(const StringSeq &filenames,
                      bool infer_latches)
{
  LibertyLibrarySeq libraries;
  ConcreteNetwork *network = dynamic_cast<ConcreteNetwork*>(network_);
  LibertyPrivateReadSeq reads(filenames.size());
  size_t private_count = 0;
  // Debug output of reads on several threads would interleave.
  if (network
      && debug_->statsLevel() == 0
      && !debug_->check("liberty", 1)
      && !debug_->check("liberty_latch", 1)) {
    for (size_t i = 0; i < filenames.size(); i++) {
      if (isLibertyBinaryFile(filenames[i])) {
        reads[i] = std::make_unique<LibertyPrivateRead>(filenames[i],
                                                        infer_latches,
                                                        debug_);
        private_count++;
      }
    }
  }
  size_t thread_count = std::min(threadCount(), private_count);
  if (thread_count < 2) {
    for (const std::string &filename : filenames)
      libraries.push_back(readLiberty(filename, infer_latches));
  }
  else
    readLibertyFilesParallel(filenames, infer_latches, reads, thread_count, network,
                             libraries);
  return libraries;
}

void
Sta::readLibertyFilesParallel(const StringSeq &filenames,
                              bool infer_latches,
                              LibertyPrivateReadSeq &reads,
                              size_t thread_count,
                              ConcreteNetwork *network,
                              LibertyLibrarySeq &libraries)
{
  std::mutex lock;
  std::condition_variable parsed;
  std::vector<bool> done(filenames.size(), false);
  std::atomic<size_t> next{0};
  std::atomic<bool> stop{false};
  auto parse = [&]() {
    for (size_t i = next++; i < reads.size() && !stop; i = next++) {
      if (reads[i]) {
        reads[i]->parse();
        std::lock_guard<std::mutex> guard(lock);
        done[i] = true;
        parsed.notify_all();
      }
    }
  };
  std::vector<std::thread> threads;
  for (size_t t = 0; t < thread_count; t++)
    threads.emplace_back(parse);
  auto join = [&]() {
    stop = true;
    for (std::thread &thread : threads)
      thread.join();
  };
  try {
    for (size_t i = 0; i < filenames.size(); i++) {
      LibertyLibrary *library = nullptr;
      if (reads[i]) {
        {
          std::unique_lock<std::mutex> guard(lock);
          parsed.wait(guard, [&] { return done[i]; });
        }
        library = reads[i]->finish(network, report_);
        reads[i].reset();
      }
      if (library)
        readLibertyFinish(library);
      else
        library = readLiberty(filenames[i], infer_latches);
      libraries.push_back(library);
    }
  }
  catch (...) {
    join();
    throw;
  }
  join();
}

void
Sta::readLibertyFinish(LibertyLibrary *liberty)
{
  if (cmd_scene_->name() == "default") {
    for (const MinMax *min_max : MinMax::range())
      cmd_scene_->addLiberty(liberty, min_max);
    LibertyLibrary::makeSceneMap(liberty, cmd_scene_, MinMaxAll::minMax(),
                                 network_, report_);
  }
  network_->readLibertyAfter(liberty);
  // The default library is the first library read.
  // This corresponds to a link_path of '*'.
  if (network_->defaultLibertyLibrary() == nullptr) {
    network_->setDefaultLibertyLibrary(liberty);
    // Set units from default (first) library.
    *units_ = *liberty->units();
  }
}

bool
Sta::readVerilog(std::string_view filename)
{
  NetworkReader *network = networkReader();
  if (network) {
    if (verilog_reader_ == nullptr)
      verilog_reader_ = new VerilogReader(network);
    readNetlistBefore();
    return verilog_reader_->read(filename);
  }
  else
    return false;
}

void
Sta::readNetlistBefore()
{
  clear();
  properties_->clearUserPropertyValues();
  NetworkReader *network_reader = networkReader();
  if (network_reader)
    network_reader->readNetlistBefore();
}

bool
Sta::linkDesign(const char *top_cell_name,
                bool make_black_boxes)
{
  clear();
  Stats stats(debug_, report_);
  bool status = network_->linkNetwork(top_cell_name, make_black_boxes, report_);
  stats.report("Link");
  return status;
}

////////////////////////////////////////////////////////////////

bool 
Sta::readSdf(std::string_view filename,
             std::string_view path,
             Scene *scene,
             bool unescaped_dividers,
             bool incremental_only,
             MinMaxAll *cond_use)
{
  ensureLibLinked();
  ensureGraph();
  bool success = sta::readSdf(filename, path, scene, unescaped_dividers,
                              incremental_only, cond_use, this);
  search_->arrivalsInvalid();
  return success;
}

////////////////////////////////////////////////////////////////

void
Sta::setDebugLevel(const char *what,
                   int level)
{
  debug_->setLevel(what, level);
}

////////////////////////////////////////////////////////////////

void
Sta::setAnalysisType(AnalysisType analysis_type,
                     Sdc *sdc)
{
  if (analysis_type != sdc->analysisType()) {
    sdc->setAnalysisType(analysis_type);
    delaysInvalid();
    search_->deletePathGroups();
    if (graph_)
      graph_->delayCountChanged();
  }
}

OperatingConditions *
Sta::operatingConditions(const MinMax *min_max,
                         const Sdc *sdc) const
{
  return sdc->operatingConditions(min_max);
}

void
Sta::setOperatingConditions(OperatingConditions *op_cond,
                            const MinMaxAll *min_max,
                            Sdc *sdc)
{
  sdc->setOperatingConditions(op_cond, min_max);
  delaysInvalid();
}

const Pvt *
Sta::pvt(Instance *inst,
         const MinMax *min_max,
         Sdc *sdc)
{
  return sdc->pvt(inst, min_max);
}

void
Sta::setPvt(Instance *inst,
            const MinMaxAll *min_max,
            float process,
            float voltage,
            float temperature,
            Sdc *sdc)
{
  Pvt pvt(process, voltage, temperature);
  setPvt(inst, min_max, pvt, sdc);
}

void
Sta::setPvt(const Instance *inst,
            const MinMaxAll *min_max,
            const Pvt &pvt,
            Sdc *sdc)
{
  sdc->setPvt(inst, min_max, pvt);
  delaysInvalidFrom(inst);
}

void
Sta::setVoltage(const MinMax *min_max,
                float voltage,
                Sdc *sdc)
{
  sdc->setVoltage(min_max, voltage);
}

void
Sta::setVoltage(const Net *net,
                const MinMax *min_max,
                float voltage,
                Sdc *sdc)
{
  sdc->setVoltage(net, min_max, voltage);
}

void
Sta::setTimingDerate(TimingDerateType type,
                     PathClkOrData clk_data,
                     const RiseFallBoth *rf,
                     const EarlyLate *early_late,
                     float derate,
                     Sdc *sdc)
{
  sdc->setTimingDerate(type, clk_data, rf, early_late, derate);
  // Delay calculation results are still valid.
  // The search derates delays while finding arrival times.
  search_->arrivalsInvalid();
}

void
Sta::setTimingDerate(const Net *net,
                     PathClkOrData clk_data,
                     const RiseFallBoth *rf,
                     const EarlyLate *early_late,
                     float derate,
                     Sdc *sdc)
{
  sdc->setTimingDerate(net, clk_data, rf, early_late, derate);
  // Delay calculation results are still valid.
  // The search derates delays while finding arrival times.
  search_->arrivalsInvalid();
}

void
Sta::setTimingDerate(const Instance *inst,
                     TimingDerateCellType type,
                     PathClkOrData clk_data,
                     const RiseFallBoth *rf,
                     const EarlyLate *early_late,
                     float derate,
                     Sdc *sdc)
{
  sdc->setTimingDerate(inst, type, clk_data, rf, early_late, derate);
  // Delay calculation results are still valid.
  // The search derates delays while finding arrival times.
  search_->arrivalsInvalid();
}

void
Sta::setTimingDerate(const LibertyCell *cell,
                     TimingDerateCellType type,
                     PathClkOrData clk_data,
                     const RiseFallBoth *rf,
                     const EarlyLate *early_late,
                     float derate,
                     Sdc *sdc)
{
  sdc->setTimingDerate(cell, type, clk_data, rf, early_late, derate);
  // Delay calculation results are still valid.
  // The search derates delays while finding arrival times.
  search_->arrivalsInvalid();
}

void
Sta::unsetTimingDerate(Sdc *sdc)
{
  sdc->unsetTimingDerate();
  // Delay calculation results are still valid.
  // The search derates delays while finding arrival times.
  search_->arrivalsInvalid();
}

void
Sta::setInputSlew(const Port *port,
                  const RiseFallBoth *rf,
                  const MinMaxAll *min_max,
                  float slew,
                  Sdc *sdc)
{
  sdc->setInputSlew(port, rf, min_max, slew);
  delaysInvalidFrom(port);
}

void
Sta::setDriveCell(const LibertyLibrary *library,
                  const LibertyCell *cell,
                  const Port *port,
                  const LibertyPort *from_port,
                  const DriveCellSlews &from_slews,
                  const LibertyPort *to_port,
                  const RiseFallBoth *rf,
                  const MinMaxAll *min_max,
                  Sdc *sdc)
{
  sdc->setDriveCell(library, cell, port, from_port, from_slews, to_port, rf,
                    min_max);
  delaysInvalidFrom(port);
}

void
Sta::setDriveResistance(const Port *port,
                        const RiseFallBoth *rf,
                        const MinMaxAll *min_max,
                        float res,
                        Sdc *sdc)
{
  sdc->setDriveResistance(port, rf, min_max, res);
  delaysInvalidFrom(port);
}

void
Sta::setLatchBorrowLimit(const Pin *pin,
                         float limit,
                         Sdc *sdc)
{
  sdc->setLatchBorrowLimit(pin, limit);
  const Instance *inst = network_->instance(pin);
  search_->arrivalInvalid(inst);
  search_->requiredInvalid(inst);
}

void
Sta::setLatchBorrowLimit(const Instance *inst,
                         float limit,
                         Sdc *sdc)
{
  sdc->setLatchBorrowLimit(inst, limit);
  search_->arrivalInvalid(inst);
  search_->requiredInvalid(inst);
}

void
Sta::setLatchBorrowLimit(const Clock *clk,
                         float limit,
                         Sdc *sdc)
{
  sdc->setLatchBorrowLimit(clk, limit);
  search_->arrivalsInvalid();
}

void
Sta::setMinPulseWidth(const RiseFallBoth *rf,
                      float min_width,
                      Sdc *sdc)
{
  sdc->setMinPulseWidth(rf, min_width);
}

void
Sta::setMinPulseWidth(const Pin *pin,
                      const RiseFallBoth *rf,
                      float min_width,
                      Sdc *sdc)
{
  sdc->setMinPulseWidth(pin, rf, min_width);
}

void
Sta::setMinPulseWidth(const Instance *inst,
                      const RiseFallBoth *rf,
                      float min_width,
                      Sdc *sdc)
{
  sdc->setMinPulseWidth(inst, rf, min_width);
}

void
Sta::setMinPulseWidth(const Clock *clk,
                      const RiseFallBoth *rf,
                      float min_width,
                      Sdc *sdc)
{
  sdc->setMinPulseWidth(clk, rf, min_width);
}

void
Sta::setWireloadMode(WireloadMode mode,
                     Sdc *sdc)
{
  sdc->setWireloadMode(mode);
  delaysInvalid();
}

void
Sta::setWireload(Wireload *wireload,
                 const MinMaxAll *min_max,
                 Sdc *sdc)
{
  sdc->setWireload(wireload, min_max);
  delaysInvalid();
}

void
Sta::setWireloadSelection(WireloadSelection *selection,
                          const MinMaxAll *min_max,
                          Sdc *sdc)
{
  sdc->setWireloadSelection(selection, min_max);
  delaysInvalid();
}

void
Sta::setSlewLimit(Clock *clk,
                  const RiseFallBoth *rf,
                  PathClkOrData clk_data,
                  const MinMax *min_max,
                  float slew,
                  Sdc *sdc)
{
  sdc->setSlewLimit(clk, rf, clk_data, min_max, slew);
}

void
Sta::setSlewLimit(Port *port,
                  const MinMax *min_max,
                  float slew,
                  Sdc *sdc)
{
  sdc->setSlewLimit(port, min_max, slew);
}

void
Sta::setSlewLimit(Cell *cell,
                  const MinMax *min_max,
                  float slew,
                  Sdc *sdc)
{
  sdc->setSlewLimit(cell, min_max, slew);
}

void
Sta::setCapacitanceLimit(Cell *cell,
                         const MinMax *min_max,
                         float cap,
                         Sdc *sdc)
{
  sdc->setCapacitanceLimit(cell, min_max, cap);
}

void
Sta::setCapacitanceLimit(Port *port,
                         const MinMax *min_max,
                         float cap,
                         Sdc *sdc)
{
  sdc->setCapacitanceLimit(port, min_max, cap);
}

void
Sta::setCapacitanceLimit(Pin *pin,
                         const MinMax *min_max,
                         float cap,
                         Sdc *sdc)
{
  sdc->setCapacitanceLimit(pin, min_max, cap);
}

void
Sta::setFanoutLimit(Cell *cell,
                    const MinMax *min_max,
                    float fanout,
                    Sdc *sdc)
{
  sdc->setFanoutLimit(cell, min_max, fanout);
}

void
Sta::setFanoutLimit(Port *port,
                    const MinMax *min_max,
                    float fanout,
                    Sdc *sdc)
{
  sdc->setFanoutLimit(port, min_max, fanout);
}

void
Sta::setMaxArea(float area,
                Sdc *sdc)
{
  sdc->setMaxArea(area);
}

float
Sta::maxArea(const Sdc *sdc) const
{
  return sdc->maxArea();
}

void
Sta::setMaxDynamicPower(float power,
                        Sdc *sdc)
{
  sdc->setMaxDynamicPower(power);
}

float
Sta::maxDynamicPower(const Sdc *sdc) const
{
  return sdc->maxDynamicPower();
}

void
Sta::setMaxLeakagePower(float power,
                        Sdc *sdc)
{
  sdc->setMaxLeakagePower(power);
}

float
Sta::maxLeakagePower(const Sdc *sdc) const
{
  return sdc->maxLeakagePower();
}

void
Sta::makeClock(std::string_view name,
               const PinSet &pins,
               bool add_to_pins,
               float period,
               const FloatSeq &waveform,
               std::string_view comment,
               const Mode *mode)
{
  Clock *clk = mode->sdc()->makeClock(name, pins, add_to_pins, period,
                                      waveform, comment);
  update_genclks_ = true;
  search_->arrivalsInvalid();
  power_->activitiesInvalid();
  mode->clkNetwork()->clkPinsInvalid();
  makeLibertyGeneratedClocks(clk, mode);
}

void
Sta::makeGeneratedClock(std::string_view name,
                        const PinSet &pins,
                        bool add_to_pins,
                        Pin *src_pin,
                        Clock *master_clk,
                        int divide_by,
                        int multiply_by,
                        float duty_cycle,
                        bool invert,
                        bool combinational,
                        const IntSeq &edges,
                        const FloatSeq &edge_shifts,
                        std::string_view comment,
                        const Mode *mode)
{
  Clock *clk = mode->sdc()->makeGeneratedClock(name, pins, add_to_pins, src_pin,
                                               master_clk, divide_by,
                                               multiply_by, duty_cycle, invert,
                                               combinational, edges,
                                               edge_shifts, comment);
  update_genclks_ = true;
  search_->arrivalsInvalid();
  power_->activitiesInvalid();
  mode->clkNetwork()->clkPinsInvalid();
  makeLibertyGeneratedClocks(clk, mode);
}

void
Sta::removeClock(Clock *clk,
                 Sdc *sdc)
{
  sdc->removeClock(clk);
  search_->arrivalsInvalid();
  power_->activitiesInvalid();
}

bool
Sta::isClockSrc(const Pin *pin,
                const Sdc *sdc) const
{
  return sdc->isClock(pin);
}

void
Sta::setPropagatedClock(Clock *clk,
                        const Mode *mode)
{
  mode->sdc()->setPropagatedClock(clk);
  delaysInvalid();
  mode->clkNetwork()->clkPinsInvalid();
}

void
Sta::removePropagatedClock(Clock *clk,
                           const Mode *mode)
{
  mode->sdc()->removePropagatedClock(clk);
  delaysInvalid();
  mode->clkNetwork()->clkPinsInvalid();
}

void
Sta::setPropagatedClock(Pin *pin,
                        const Mode *mode)
{
  mode->sdc()->setPropagatedClock(pin);
  delaysInvalid();
  mode->clkNetwork()->clkPinsInvalid();
}

void
Sta::removePropagatedClock(Pin *pin,
                           const Mode *mode)
{
  mode->sdc()->removePropagatedClock(pin);
  delaysInvalid();
  mode->clkNetwork()->clkPinsInvalid();
}

void
Sta::setClockSlew(Clock *clk,
                  const RiseFallBoth *rf,
                  const MinMaxAll *min_max,
                  float slew,
                  Sdc *sdc)
{
  sdc->setClockSlew(clk, rf, min_max, slew);
  clockSlewChanged(clk);
}

void
Sta::removeClockSlew(Clock *clk,
                     Sdc *sdc)
{
  sdc->removeClockSlew(clk);
  clockSlewChanged(clk);
}

void
Sta::clockSlewChanged(Clock *clk)
{
  if (!clk->isVirtual())
    delaysInvalid();
}

static bool
isLeafRegClkLatencySafe(const Pin *pin,
                        const Sdc *sdc,
                        const StaState *sta)
{
  bool sdc_is_mode_primary = false;
  bool unsafe = false;
  for (const Mode *mode : sta->modes()) {
    const Sdc *mode_sdc = mode->sdc();
    if (mode_sdc == sdc)
      sdc_is_mode_primary = true;
    if (mode_sdc->isLeafPinClock(pin)
        || mode_sdc->isPropagatedClock(pin)
        || mode_sdc->haveOutputDelayRefPins())
      unsafe = true;
    // OpenROAD fork: analysis_corner support (corner overlay SDCs).
    for (const auto &entry : mode->cornerSdcs()) {
      if (entry.second->haveInputDelayRefPins()
          || entry.second->haveOutputDelayRefPins())
        unsafe = true;
    }
    for (const Clock *clk : mode_sdc->clocks()) {
      if (clk->isGenerated())
        unsafe = true;
    }
  }
  return sdc_is_mode_primary && !unsafe;
}

// OpenROAD fork: helper for clockLatencyChanged fanin invalidation.
static bool
hasPropagatedClkPath(Vertex *vertex,
                     const StaState *sta)
{
  bool propagated = false;
  VertexPathIterator path_iter(vertex, sta);
  while (path_iter.hasNext() && !propagated) {
    const ClkInfo *clk_info = path_iter.next()->clkInfo(sta);
    if (clk_info && clk_info->isPropagated())
      propagated = true;
  }
  return propagated;
}

// Cap tag_next_ relative to the full-search baseline so repeated latency
// updates and filter tag churn reclaim tags well below tag_index_max.
static constexpr TagIndex incr_clk_latency_tag_floor = 4096;
static constexpr TagIndex incr_clk_latency_tag_ceiling = 1 << 20;
static constexpr TagIndex incr_clk_latency_tag_mult = 16;

static TagIndex
incrClkLatencyTagLimit(const Search *search)
{
  const TagIndex base = search->fullSearchTagNext();
  const TagIndex scaled =
      (base > incr_clk_latency_tag_ceiling / incr_clk_latency_tag_mult)
          ? incr_clk_latency_tag_ceiling
          : base * incr_clk_latency_tag_mult;
  return std::clamp(scaled, incr_clk_latency_tag_floor,
                    incr_clk_latency_tag_ceiling);
}

static void
clockLatencyChanged(const Pin *pin,
                    bool safe_mode_sdc,
                    const StaState *sta)
{
  Graph *graph = sta->graph();
  const Network *network = sta->network();
  Search *search = sta->search();
  Vertex *leaf_reg_clk = nullptr;
  if (pin != nullptr
      && safe_mode_sdc
      && graph != nullptr
      && !network->isHierarchical(pin)) {
    Vertex *vertex = graph->pinLoadVertex(pin);
    if (vertex != nullptr && vertex->isRegClk()) {
      bool leaf_reg_clk_only = true;
      VertexOutEdgeIterator edge_iter(vertex, graph);
      while (edge_iter.hasNext() && leaf_reg_clk_only) {
        const TimingRole *role = edge_iter.next()->role();
        if (role != TimingRole::regClkToQ() && !role->isTimingCheck())
          leaf_reg_clk_only = false;
      }
      if (leaf_reg_clk_only)
        leaf_reg_clk = vertex;
    }
  }
  // Fall back to full invalidation when a propagated clock pin becomes ideal,
  // because ideal reg clk pins stop required propagation and a later
  // requiredsInvalid() would leave upstream clock-network requireds stale.
  if (leaf_reg_clk != nullptr
      && !hasPropagatedClkPath(leaf_reg_clk, sta)
      && search->tagNext() < incrClkLatencyTagLimit(search)) {
    // Cached path groups hold pre-latency slacks and arrivals.
    search->deletePathGroups();
    search->arrivalInvalid(leaf_reg_clk);
  }
  else
    search->arrivalsInvalid();
}

void
Sta::setClockLatency(Clock *clk,
                     Pin *pin,
                     const RiseFallBoth *rf,
                     const MinMaxAll *min_max,
                     float delay,
                     Sdc *sdc)
{
  // Must run before sdc->setClockLatency(), which clears
  // set_propagated_clock on pin.
  const bool safe = pin != nullptr && isLeafRegClkLatencySafe(pin, sdc, this);
  sdc->setClockLatency(clk, pin, rf, min_max, delay);
  clockLatencyChanged(pin, safe, this);
}

void
Sta::removeClockLatency(const Clock *clk,
                        const Pin *pin,
                        Sdc *sdc)
{
  // Evaluate before mutating sdc, matching setClockLatency().
  const bool safe = pin != nullptr && isLeafRegClkLatencySafe(pin, sdc, this);
  sdc->removeClockLatency(clk, pin);
  clockLatencyChanged(pin, safe, this);
}

void
Sta::setClockInsertion(const Clock *clk,
                       const Pin *pin,
                       const RiseFallBoth *rf,
                       const MinMaxAll *min_max,
                       const EarlyLateAll *early_late,
                       float delay,
                       Sdc *sdc)
{
  sdc->setClockInsertion(clk, pin, rf, min_max, early_late, delay);
  search_->arrivalsInvalid();
}

void
Sta::removeClockInsertion(const Clock *clk,
                          const Pin *pin,
                          Sdc *sdc)
{
  sdc->removeClockInsertion(clk, pin);
  search_->arrivalsInvalid();
}

void
Sta::setClockUncertainty(Clock *clk,
                         const SetupHoldAll *setup_hold,
                         float uncertainty)
{
  clk->setUncertainty(setup_hold, uncertainty);
  search_->arrivalsInvalid();
}

void
Sta::removeClockUncertainty(Clock *clk,
                            const SetupHoldAll *setup_hold)
{
  clk->removeUncertainty(setup_hold);
  search_->arrivalsInvalid();
}

void
Sta::setClockUncertainty(Pin *pin,
                         const SetupHoldAll *setup_hold,
                         float uncertainty,
                         Sdc *sdc)
{
  sdc->setClockUncertainty(pin, setup_hold, uncertainty);
  search_->arrivalsInvalid();
}

void
Sta::removeClockUncertainty(Pin *pin,
                            const SetupHoldAll *setup_hold,
                            Sdc *sdc)
{
  sdc->removeClockUncertainty(pin, setup_hold);
  search_->arrivalsInvalid();
}

void
Sta::setClockUncertainty(Clock *from_clk,
                         const RiseFallBoth *from_rf,
                         Clock *to_clk,
                         const RiseFallBoth *to_rf,
                         const SetupHoldAll *setup_hold,
                         float uncertainty,
                         Sdc *sdc)
{
  sdc->setClockUncertainty(from_clk, from_rf, to_clk, to_rf, setup_hold,
                           uncertainty);
  search_->arrivalsInvalid();
}

void
Sta::removeClockUncertainty(Clock *from_clk,
                            const RiseFallBoth *from_rf,
                            Clock *to_clk,
                            const RiseFallBoth *to_rf,
                            const SetupHoldAll *setup_hold,
                            Sdc *sdc)
{
  sdc->removeClockUncertainty(from_clk, from_rf, to_clk, to_rf, setup_hold);
  search_->arrivalsInvalid();
}

ClockGroups *
Sta::makeClockGroups(std::string_view name,
                     bool logically_exclusive,
                     bool physically_exclusive,
                     bool asynchronous,
                     bool allow_paths,
                     std::string_view comment,
                     Sdc *sdc)
{
  ClockGroups *groups = sdc->makeClockGroups(name, logically_exclusive,
                                             physically_exclusive,
                                             asynchronous, allow_paths,
                                             comment);
  search_->requiredsInvalid();
  return groups;
}

void
Sta::removeClockGroupsLogicallyExclusive(Sdc *sdc)
{
  sdc->removeClockGroupsLogicallyExclusive();
  search_->requiredsInvalid();
}

void
Sta::removeClockGroupsLogicallyExclusive(const std::string &name,
                                         Sdc *sdc)
{
  sdc->removeClockGroupsLogicallyExclusive(name);
  search_->requiredsInvalid();
}

void
Sta::removeClockGroupsPhysicallyExclusive(Sdc *sdc)
{
  sdc->removeClockGroupsPhysicallyExclusive();
  search_->requiredsInvalid();
}

void
Sta::removeClockGroupsPhysicallyExclusive(const std::string &name,
                                          Sdc *sdc)
{
  sdc->removeClockGroupsPhysicallyExclusive(name);
  search_->requiredsInvalid();
}

void
Sta::removeClockGroupsAsynchronous(Sdc *sdc)
{
  sdc->removeClockGroupsAsynchronous();
  search_->requiredsInvalid();
}

void
Sta::removeClockGroupsAsynchronous(const std::string &name,
                                   Sdc *sdc)
{
  sdc->removeClockGroupsAsynchronous(name);
  search_->requiredsInvalid();
}

void
Sta::makeClockGroup(ClockGroups *clk_groups,
                    ClockSet *clks,
                    Sdc *sdc)
{
  sdc->makeClockGroup(clk_groups, clks);
}

void
Sta::setClockSense(PinSet *pins,
                   ClockSet *clks,
                   ClockSense sense,
                   Sdc *sdc)
{
  sdc->setClockSense(pins, clks, sense);
  search_->arrivalsInvalid();
}

////////////////////////////////////////////////////////////////

void
Sta::setClockGatingCheck(const RiseFallBoth *rf,
                         const SetupHold *setup_hold,
                         float margin,
                         Sdc *sdc)
{
  sdc->setClockGatingCheck(rf, setup_hold, margin);
  search_->arrivalsInvalid();
}

void
Sta::setClockGatingCheck(Clock *clk,
                         const RiseFallBoth *rf,
                         const SetupHold *setup_hold,
                         float margin,
                         Sdc *sdc)
{
  sdc->setClockGatingCheck(clk, rf, setup_hold, margin);
  search_->arrivalsInvalid();
}

void
Sta::setClockGatingCheck(Instance *inst,
                         const RiseFallBoth *rf,
                         const SetupHold *setup_hold,
                         float margin,
                         LogicValue active_value,
                         Sdc *sdc)
{
  sdc->setClockGatingCheck(inst, rf, setup_hold, margin, active_value);
  search_->arrivalsInvalid();
}

void
Sta::setClockGatingCheck(Pin *pin,
                         const RiseFallBoth *rf,
                         const SetupHold *setup_hold,
                         float margin,
                         LogicValue active_value,
                         Sdc *sdc)
{
  sdc->setClockGatingCheck(pin, rf, setup_hold, margin, active_value);
  search_->arrivalsInvalid();
}

void
Sta::setDataCheck(Pin *from,
                  const RiseFallBoth *from_rf,
                  Pin *to,
                  const RiseFallBoth *to_rf,
                  Clock *clk,
                  const SetupHoldAll *setup_hold,
                  float margin,
                  Sdc *sdc)
{
  sdc->setDataCheck(from, from_rf, to, to_rf, clk, setup_hold, margin);
  search_->requiredInvalid(to);
}

void
Sta::removeDataCheck(Pin *from,
                     const RiseFallBoth *from_rf,
                     Pin *to,
                     const RiseFallBoth *to_rf,
                     Clock *clk,
                     const SetupHoldAll *setup_hold,
                     Sdc *sdc)
{
  sdc->removeDataCheck(from, from_rf, to, to_rf, clk, setup_hold);
  search_->requiredInvalid(to);
}

////////////////////////////////////////////////////////////////

void
Sta::disable(Pin *pin,
             Sdc *sdc)
{
  sdc->disable(pin);
  graph_delay_calc_->delayInvalid(pin);
  search_->arrivalsInvalid();
}

void
Sta::removeDisable(Pin *pin,
                   Sdc *sdc)
{
  sdc->removeDisable(pin);
  disableAfter();
  graph_delay_calc_->delayInvalid(pin);
  search_->arrivalsInvalid();
}

void
Sta::disable(Instance *inst,
             LibertyPort *from,
             LibertyPort *to,
             Sdc *sdc)
{
  sdc->disable(inst, from, to);
  if (from) {
    Pin *from_pin = network_->findPin(inst, from);
    graph_delay_calc_->delayInvalid(from_pin);
  }
  if (to) {
    Pin *to_pin = network_->findPin(inst, to);
    graph_delay_calc_->delayInvalid(to_pin);
  }
  if (from == nullptr && to == nullptr) {
    InstancePinIterator *pin_iter = network_->pinIterator(inst);
    while (pin_iter->hasNext()) {
      Pin *pin = pin_iter->next();
      graph_delay_calc_->delayInvalid(pin);
    }
    delete pin_iter;
  }
  search_->arrivalsInvalid();
}

void
Sta::removeDisable(Instance *inst,
                   LibertyPort *from,
                   LibertyPort *to,
                   Sdc *sdc)
{
  sdc->removeDisable(inst, from, to);
  if (from) {
    Pin *from_pin = network_->findPin(inst, from);
    graph_delay_calc_->delayInvalid(from_pin);
  }
  if (to) {
    Pin *to_pin = network_->findPin(inst, to);
    graph_delay_calc_->delayInvalid(to_pin);
  }
  if (from == nullptr && to == nullptr) {
    InstancePinIterator *pin_iter = network_->pinIterator(inst);
    while (pin_iter->hasNext()) {
      Pin *pin = pin_iter->next();
      graph_delay_calc_->delayInvalid(pin);
    }
    delete pin_iter;
  }
  search_->arrivalsInvalid();
}

void
Sta::disable(LibertyCell *cell,
             LibertyPort *from,
             LibertyPort *to,
             Sdc *sdc)
{
  sdc->disable(cell, from, to);
  disableAfter();
}

void
Sta::removeDisable(LibertyCell *cell,
                   LibertyPort *from,
                   LibertyPort *to,
                   Sdc *sdc)
{
  sdc->removeDisable(cell, from, to);
  disableAfter();
}

void
Sta::disable(LibertyPort *port,
             Sdc *sdc)
{
  sdc->disable(port);
  disableAfter();
}

void
Sta::removeDisable(LibertyPort *port,
                   Sdc *sdc)
{
  sdc->removeDisable(port);
  disableAfter();
}

void
Sta::disable(Port *port,
             Sdc *sdc)
{
  sdc->disable(port);
  disableAfter();
}

void
Sta::removeDisable(Port *port,
                   Sdc *sdc)
{
  sdc->removeDisable(port);
  disableAfter();
}

void
Sta::disable(Edge *edge,
             Sdc *sdc)
{
  sdc->disable(edge);
  disableAfter();
}

void
Sta::removeDisable(Edge *edge,
                   Sdc *sdc)
{
  sdc->removeDisable(edge);
  disableAfter();
}

void
Sta::disable(TimingArcSet *arc_set,
             Sdc *sdc)
{
  sdc->disable(arc_set);
  disableAfter();
}

void
Sta::removeDisable(TimingArcSet *arc_set,
                   Sdc *sdc)
{
  sdc->removeDisable(arc_set);
  disableAfter();
}

void
Sta::disableAfter()
{
  delaysInvalid();
}

////////////////////////////////////////////////////////////////

EdgeSeq
Sta::disabledEdges(const Mode *mode)
{
  const Sdc *sdc = mode->sdc();
  ensureLevelized();
  EdgeSeq disabled_edges;
  VertexIterator vertex_iter(graph_);
  while (vertex_iter.hasNext()) {
    Vertex *vertex = vertex_iter.next();
    VertexOutEdgeIterator edge_iter(vertex, graph_);
    while (edge_iter.hasNext()) {
      Edge *edge = edge_iter.next();
      if (isDisabledConstant(edge, mode)
          || isDisabledCondDefault(edge)
          || isDisabledConstraint(edge, sdc)
          || edge->isDisabledLoop()
          || isDisabledPresetClr(edge))
        disabled_edges.push_back(edge);
    }
  }
  return disabled_edges;
}

EdgeSeq
Sta::disabledEdgesSorted(const Mode *mode)
{
  EdgeSeq disabled_edges = disabledEdges(mode);
  sortEdges(&disabled_edges, network_, graph_);
  return disabled_edges;
}

bool
Sta::isDisabledConstraint(Edge *edge,
                          const Sdc *sdc)
{
  Pin *from_pin = edge->from(graph_)->pin();
  Pin *to_pin = edge->to(graph_)->pin();
  return sdc->isDisabledConstraint(from_pin)
    || sdc->isDisabledConstraint(to_pin)
    || sdc->isDisabledConstraint(edge);
}

bool
Sta::isConstant(const Pin *pin,
                const Mode *mode) const
{
  Sim *sim = mode->sim();
  sim->ensureConstantsPropagated();
  return sim->isConstant(pin);
}

bool
Sta::isDisabledConstant(Edge *edge,
                        const Mode *mode)
{
  Sim *sim = mode->sim();
  sim->ensureConstantsPropagated();
  const TimingRole *role = edge->role();
  Vertex *from_vertex = edge->from(graph_);
  Pin *from_pin = from_vertex->pin();
  Vertex *to_vertex = edge->to(graph_);
  Pin *to_pin = to_vertex->pin();
  const Instance *inst = network_->instance(from_pin);
  return sim->isConstant(from_vertex) || sim->isConstant(to_vertex)
      || (!role->isWire()
          && (sim->isDisabledCond(edge, inst, from_pin, to_pin)
              || sim->isDisabledMode(edge, inst) || hasDisabledArcs(edge, mode)));
}

static bool
hasDisabledArcs(Edge *edge,
                const Mode *mode)
{
  TimingArcSet *arc_set = edge->timingArcSet();
  for (TimingArc *arc : arc_set->arcs()) {
    if (!searchThru(edge, arc, mode))
      return true;
  }
  return false;
}

bool
Sta::isDisabledLoop(Edge *edge) const
{
  return levelize_->isDisabledLoop(edge);
}

PinSet
Sta::disabledConstantPins(Edge *edge,
                          const Mode *mode)
{
  Sim *sim = mode->sim();
  sim->ensureConstantsPropagated();
  PinSet pins(network_);
  Vertex *from_vertex = edge->from(graph_);
  Pin *from_pin = from_vertex->pin();
  Vertex *to_vertex = edge->to(graph_);
  const Pin *to_pin = to_vertex->pin();
  if (sim->isConstant(from_vertex))
    pins.insert(from_pin);
  if (edge->role()->isWire()) {
    if (sim->isConstant(to_vertex))
      pins.insert(to_pin);
  }
  else {
    const Instance *inst = network_->instance(to_pin);
    bool is_disabled;
    FuncExpr *disable_cond;
    sim->isDisabledCond(edge, inst, from_pin, to_pin, is_disabled, disable_cond);
    if (is_disabled)
      exprConstantPins(disable_cond, inst, mode, pins);
    sim->isDisabledMode(edge, inst, is_disabled, disable_cond);
    if (is_disabled)
      exprConstantPins(disable_cond, inst, mode, pins);
    if (hasDisabledArcs(edge, mode)) {
      LibertyPort *to_port = network_->libertyPort(to_pin);
      if (to_port) {
        FuncExpr *func = to_port->function();
        if (func && sim->functionSense(inst, from_pin, to_pin) != edge->sense())
          exprConstantPins(func, inst, mode, pins);
      }
    }
  }
  return pins;
}

TimingSense
Sta::simTimingSense(Edge *edge,
                    const Mode *mode)
{
  Pin *from_pin = edge->from(graph_)->pin();
  Pin *to_pin = edge->to(graph_)->pin();
  Instance *inst = network_->instance(from_pin);
  return mode->sim()->functionSense(inst, from_pin, to_pin);
}

void
Sta::exprConstantPins(FuncExpr *expr,
                      const Instance *inst,
                      const Mode *mode,
                      // Return value.
                      PinSet &pins)
{
  LibertyPortSet ports = expr->ports();
  for (LibertyPort *port : ports) {
    Pin *pin = network_->findPin(inst, port);
    if (pin) {
      LogicValue value = mode->sim()->simValue(pin);
      if (value != LogicValue::unknown)
        pins.insert(pin);
    }
  }
}

bool
Sta::isDisabledPresetClr(Edge *edge) const
{
  return !variables_->presetClrArcsEnabled()
      && edge->role() == TimingRole::regSetClr();
}

void
Sta::disableClockGatingCheck(Instance *inst,
                             Sdc *sdc)
{
  sdc->disableClockGatingCheck(inst);
  search_->endpointsInvalid();
}

void
Sta::disableClockGatingCheck(Pin *pin,
                             Sdc *sdc)
{
  sdc->disableClockGatingCheck(pin);
  search_->endpointsInvalid();
}

void
Sta::disableClockGatingCheck(LibertyCell *cell,
                             Sdc *sdc)
{
  sdc->disableClockGatingCheck(cell);
  search_->endpointsInvalid();
}

void
Sta::removeDisableClockGatingCheck(Instance *inst,
                                   Sdc *sdc)
{
  sdc->removeDisableClockGatingCheck(inst);
  search_->endpointsInvalid();
}

void
Sta::removeDisableClockGatingCheck(Pin *pin,
                                   Sdc *sdc)
{
  sdc->removeDisableClockGatingCheck(pin);
  search_->endpointsInvalid();
}

void
Sta::removeDisableClockGatingCheck(LibertyCell *cell,
                                   Sdc *sdc)
{
  sdc->removeDisableClockGatingCheck(cell);
  search_->endpointsInvalid();
}

void
Sta::setLogicValue(Pin *pin,
                   LogicValue value,
                   Mode *mode)
{
  mode->sdc()->setLogicValue(pin, value);
  mode->sim()->constantsInvalid();
  // Constants disable edges which isolate downstream vertices of the
  // graph from the delay calculator's BFS search.  This means that
  // simply invaldating the delays downstream from the constant pin
  // fails.  This could be more incremental if the graph delay
  // calculator searched thru disabled edges but ignored their
  // results.
  delaysInvalid();
  power_->activitiesInvalid();
}

void
Sta::setCaseAnalysis(Pin *pin,
                     LogicValue value,
                     Mode *mode)
{
  // Levelization respects constant disabled edges.
  mode->sdc()->setCaseAnalysis(pin, value);
  mode->sim()->constantsInvalid();
  // Constants disable edges which isolate downstream vertices of the
  // graph from the delay calculator's BFS search.  This means that
  // simply invaldating the delays downstream from the constant pin
  // fails.  This could be handled incrementally by invalidating delays
  // on the output of gates one level downstream.
  delaysInvalid();
  power_->activitiesInvalid();
}

void
Sta::removeCaseAnalysis(Pin *pin,
                        Mode *mode)
{
  mode->sdc()->removeCaseAnalysis(pin);
  mode->sim()->constantsInvalid();
  // Constants disable edges which isolate downstream vertices of the
  // graph from the delay calculator's BFS search.  This means that
  // simply invaldating the delays downstream from the constant pin
  // fails.  This could be handled incrementally by invalidating delays
  // on the output of gates one level downstream.
  delaysInvalid();
  // Activities through the pin change too.
  power_->activitiesInvalid();
}

void
Sta::setInputDelay(const Pin *pin,
                   const RiseFallBoth *rf,
                   const Clock *clk,
                   const RiseFall *clk_rf,
                   const Pin *ref_pin,
                   bool source_latency_included,
                   bool network_latency_included,
                   const MinMaxAll *min_max,
                   bool add,
                   float delay,
                   Sdc *sdc)
{
  sdc->setInputDelay(pin, rf, clk, clk_rf, ref_pin, source_latency_included,
                     network_latency_included, min_max, add, delay);

  search_->arrivalInvalid(pin);
  if (ref_pin && graph_) {
    // reference pins make graph edges from the ref pin to the input pin.
    graph_->verticesApply(ref_pin, [this] (Vertex *vertex) {
      levelize_->relevelizeFrom(vertex);
    });
  }
}

void
Sta::removeInputDelay(const Pin *pin,
                      const RiseFallBoth *rf,
                      const Clock *clk,
                      const RiseFall *clk_rf,
                      const MinMaxAll *min_max,
                      Sdc *sdc)
{
  sdc->removeInputDelay(pin, rf, clk, clk_rf, min_max);
  search_->arrivalInvalid(pin);
}

void
Sta::setOutputDelay(const Pin *pin,
                    const RiseFallBoth *rf,
                    const Clock *clk,
                    const RiseFall *clk_rf,
                    const Pin *ref_pin,
                    bool source_latency_included,
                    bool network_latency_included,
                    const MinMaxAll *min_max,
                    bool add,
                    float delay,
                    Sdc *sdc)
{
  sdc->setOutputDelay(pin, rf, clk, clk_rf, ref_pin, source_latency_included,
                      network_latency_included, min_max, add, delay);
  search_->requiredInvalid(pin);
}

void
Sta::removeOutputDelay(const Pin *pin,
                       const RiseFallBoth *rf,
                       const Clock *clk,
                       const RiseFall *clk_rf,
                       const MinMaxAll *min_max,
                       Sdc *sdc)
{
  sdc->removeOutputDelay(pin, rf, clk, clk_rf, min_max);
  search_->arrivalInvalid(pin);
}

void
Sta::makeFalsePath(ExceptionFrom *from,
                   ExceptionThruSeq *thrus,
                   ExceptionTo *to,
                   const MinMaxAll *min_max,
                   std::string_view comment,
                   Sdc *sdc)
{
  sdc->makeFalsePath(from, thrus, to, min_max, comment);
  search_->arrivalsInvalid();
}

void
Sta::makeMulticyclePath(ExceptionFrom *from,
                        ExceptionThruSeq *thrus,
                        ExceptionTo *to,
                        const MinMaxAll *min_max,
                        bool use_end_clk,
                        int path_multiplier,
                        std::string_view comment,
                        Sdc *sdc)
{
  sdc->makeMulticyclePath(from, thrus, to, min_max, use_end_clk, path_multiplier,
                          comment);
  search_->arrivalsInvalid();
}

void
Sta::makePathDelay(ExceptionFrom *from,
                   ExceptionThruSeq *thrus,
                   ExceptionTo *to,
                   const MinMax *min_max,
                   bool ignore_clk_latency,
                   bool break_path,
                   float delay,
                   std::string_view comment,
                   Sdc *sdc)
{
  sdc->makePathDelay(from, thrus, to, min_max, ignore_clk_latency, break_path, delay,
                     comment);
  search_->endpointsInvalid();
  search_->arrivalsInvalid();
}

void
Sta::makePathMargin(ExceptionFrom *from,
                    ExceptionThruSeq *thrus,
                    ExceptionTo *to,
                    const MinMaxAll *min_max,
                    float margin,
                    std::string_view comment,
                    Sdc *sdc)
{
  sdc->makePathMargin(from, thrus, to, min_max, margin, comment);
  search_->arrivalsInvalid();
}

void
Sta::resetPath(ExceptionFrom *from,
               ExceptionThruSeq *thrus,
               ExceptionTo *to,
               const MinMaxAll *min_max,
               Sdc *sdc)
{
  sdc->resetPath(from, thrus, to, min_max);
  search_->arrivalsInvalid();
}

void
Sta::makeGroupPath(std::string_view name,
                   bool is_default,
                   ExceptionFrom *from,
                   ExceptionThruSeq *thrus,
                   ExceptionTo *to,
                   std::string_view comment,
                   Sdc *sdc)
{
  sdc->makeGroupPath(name, is_default, from, thrus, to, comment);
  search_->arrivalsInvalid();
}

bool
Sta::isPathGroupName(std::string_view group_name,
                     const Sdc *sdc) const
{
  return sdc->findClock(group_name) || sdc->isGroupPathName(group_name)
      || group_name == PathGroups::asyncPathGroupName()
      || group_name == PathGroups::pathDelayGroupName()
      || group_name == PathGroups::gatedClkGroupName()
      || group_name == PathGroups::unconstrainedGroupName();
}

StringSeq
Sta::pathGroupNames(const Sdc *sdc) const
{
  StringSeq names;
  for (const Clock *clk : sdc->clocks())
    names.push_back(clk->name());

  for (auto const &[name, group] : sdc->groupPaths())
    names.push_back(name);

  names.emplace_back(PathGroups::asyncPathGroupName());
  names.emplace_back(PathGroups::pathDelayGroupName());
  names.emplace_back(PathGroups::gatedClkGroupName());
  names.emplace_back(PathGroups::unconstrainedGroupName());
  return names;
}

ExceptionFrom *
Sta::makeExceptionFrom(PinSet *from_pins,
                       ClockSet *from_clks,
                       InstanceSet *from_insts,
                       const RiseFallBoth *from_rf,
                       const Sdc *sdc)
{
  return sdc->makeExceptionFrom(from_pins, from_clks, from_insts, from_rf);
}

void
Sta::checkExceptionFromPins(ExceptionFrom *from,
                            std::string_view filename,
                            int line,
                            const Sdc *sdc) const
{
  if (from) {
    PinSet *pins = from->pins();
    if (pins) {
      for (const Pin *pin : *pins) {
        if (!sdc->isExceptionStartpoint(pin)) {
          if (line)
            report_->fileWarn(1554, filename, line, "'{}' is not a valid start point.",
                              cmd_network_->pathName(pin));
          else
            report_->warn(1550, "'{}' is not a valid start point.",
                          cmd_network_->pathName(pin));
        }
      }
    }
  }
}

void
Sta::deleteExceptionFrom(ExceptionFrom *from)
{
  delete from;
}

ExceptionThru *
Sta::makeExceptionThru(PinSet *pins,
                       NetSet *nets,
                       InstanceSet *insts,
                       const RiseFallBoth *rf,
                       const Sdc *sdc)
{
  return sdc->makeExceptionThru(pins, nets, insts, rf);
}

void
Sta::deleteExceptionThru(ExceptionThru *thru)
{
  delete thru;
}

ExceptionTo *
Sta::makeExceptionTo(PinSet *to_pins,
                     ClockSet *to_clks,
                     InstanceSet *to_insts,
                     const RiseFallBoth *rf,
                     const RiseFallBoth *end_rf,
                     const Sdc *sdc)
{
  return sdc->makeExceptionTo(to_pins, to_clks, to_insts, rf, end_rf);
}

void
Sta::deleteExceptionTo(ExceptionTo *to)
{
  delete to;
}

void
Sta::checkExceptionToPins(ExceptionTo *to,
                          const char *file,
                          int line,
                          const Sdc *sdc) const
{
  if (to) {
    PinSet *pins = to->pins();
    if (pins) {
      for (const Pin *pin : *pins) {
        if (!sdc->isExceptionEndpoint(pin)) {
          if (line)
            report_->fileWarn(1551, file, line, "'{}' is not a valid endpoint.",
                              cmd_network_->pathName(pin));
          else
            report_->warn(1552, "'{}' is not a valid endpoint.",
                          cmd_network_->pathName(pin));
        }
      }
    }
  }
}

void
Sta::writeSdc(std::string_view filename,
              std::string_view mode_name,
              bool leaf,
              bool native,
              int digits,
              bool gzip,
              bool no_timestamp)
{
  Mode *mode = findMode(mode_name);
  if (mode)
    writeSdc(mode->sdc(), filename, leaf, native, digits, gzip, no_timestamp);
  else
    report_->warn(1561, "mode {} not found.", mode_name);
}

void
Sta::writeSdc(const Sdc *sdc,
              std::string_view filename,
              bool leaf,
              bool native,
              int digits,
              bool gzip,
              bool no_timestamp)
{
  ensureLibLinked();
  sta::writeSdc(sdc, network_->topInstance(), filename, "write_sdc", leaf, native,
                digits, gzip, no_timestamp);
}

////////////////////////////////////////////////////////////////

CheckErrorSeq &
Sta::checkTiming(const Mode *mode,
                 bool no_input_delay,
                 bool no_output_delay,
                 bool reg_multiple_clks,
                 bool reg_no_clks,
                 bool unconstrained_endpoints,
                 bool loops,
                 bool generated_clks)
{
  if (unconstrained_endpoints) {
    // Only need non-clock arrivals to find unconstrained_endpoints.
    searchPreamble();
    search_->findAllArrivals();
  }
  else if (reg_no_clks)
    // An unclocked register is one no clock arrival reaches on its
    // launch edge.
    ensureClkArrivals();
  else {
    ensureGraph();
    ensureLevelized();
    mode->sim()->ensureConstantsPropagated();
    mode->clkNetwork()->ensureClkNetwork();
  }
  return check_timing_->check(mode, no_input_delay, no_output_delay,
                              reg_multiple_clks, reg_no_clks,
                              unconstrained_endpoints, loops, generated_clks);
}

////////////////////////////////////////////////////////////////

bool
Sta::crprEnabled() const
{
  return variables_->crprEnabled();
}

void
Sta::setCrprEnabled(bool enabled)
{
  if (enabled != variables_->crprEnabled())
    search_->arrivalsInvalid();
  variables_->setCrprEnabled(enabled);
}

CrprMode
Sta::crprMode() const
{
  return variables_->crprMode();
}

void
Sta::setCrprMode(CrprMode mode)
{
  // Pessimism is only relevant for on_chip_variation analysis.
  if (variables_->crprEnabled() && variables_->crprMode() != mode)
    search_->arrivalsInvalid();
  variables_->setCrprMode(mode);
}

PocvMode
Sta::pocvMode() const
{
  return variables_->pocvMode();
}

void
Sta::setPocvMode(PocvMode mode)
{
  if (mode != variables_->pocvMode()) {
    variables_->setPocvMode(mode);

    delete delay_ops_;
    switch (mode) {
    case PocvMode::scalar:
    default:
      delay_ops_ = new DelayOpsScalar();
      break;
    case PocvMode::normal:
      checkLibrarayPocv();
      delay_ops_ = new  DelayOpsNormal();
      break;
    case PocvMode::skew_normal:
      checkLibrarayPocv();
      delay_ops_ = new DelayOpsSkewNormal();
      break;
    }
    updateComponentsState();
    delaysInvalid();
    if (graph_)
      graph_->delayCountChanged();
  }
}

void
Sta::checkLibrarayPocv()
{
  LibertyLibraryIterator *lib_iter = network_->libertyLibraryIterator();
  while (lib_iter->hasNext()) {
    LibertyLibrary *lib = lib_iter->next();
    LibertyCellIterator cell_iter(lib);
    while (cell_iter.hasNext()) {
      LibertyCell *cell = cell_iter.next();
      for (const TimingArcSet *arc_set : cell->timingArcSets()) {
        for (const TimingArc *arc : arc_set->arcs()) {
          GateTableModel *gate_model = arc->gateTableModel();
          if (gate_model) {
            const TableModels *models = gate_model->delayModels();
            if (models->sigma(EarlyLate::early()) != nullptr) {
              delete lib_iter;
              return;
            }
          }
        }
      }
    }
  }
  delete lib_iter;
  report_->warn(1578, "No liberty POCV/LVF models found.");
}

float
Sta::pocvQuantile()
{
  return variables_->pocvQuantile();
}

void
Sta::setPocvQuantile(float quantile)
{
  if (!fuzzyEqual(quantile, variables_->pocvQuantile())) {
    variables_->setPocvQuantile(quantile);
    search_->arrivalsInvalid();
    updateComponentsState();
  }
}

bool
Sta::propagateGatedClockEnable() const
{
  return variables_->propagateGatedClockEnable();
}

void
Sta::setPropagateGatedClockEnable(bool enable)
{
  if (variables_->propagateGatedClockEnable() != enable)
    search_->arrivalsInvalid();
  variables_->setPropagateGatedClockEnable(enable);
}

bool
Sta::presetClrArcsEnabled() const
{
  return variables_->presetClrArcsEnabled();
}

void
Sta::setPresetClrArcsEnabled(bool enable)
{
  if (variables_->presetClrArcsEnabled() != enable) {
    levelize_->invalid();
    delaysInvalid();
  }
  variables_->setPresetClrArcsEnabled(enable);
}

bool
Sta::condDefaultArcsEnabled() const
{
  return variables_->condDefaultArcsEnabled();
}

void
Sta::setCondDefaultArcsEnabled(bool enabled)
{
  if (variables_->condDefaultArcsEnabled() != enabled) {
    delaysInvalid();
    variables_->setCondDefaultArcsEnabled(enabled);
  }
}

bool
Sta::bidirectInstPathsEnabled() const
{
  return variables_->bidirectInstPathsEnabled();
}

void
Sta::setBidirectInstPathsEnabled(bool enabled)
{
  if (variables_->bidirectInstPathsEnabled() != enabled) {
    levelize_->invalid();
    delaysInvalid();
    variables_->setBidirectInstPathsEnabled(enabled);
  }
}

bool
Sta::recoveryRemovalChecksEnabled() const
{
  return variables_->recoveryRemovalChecksEnabled();
}

void
Sta::setRecoveryRemovalChecksEnabled(bool enabled)
{
  if (variables_->recoveryRemovalChecksEnabled() != enabled) {
    search_->arrivalsInvalid();
    variables_->setRecoveryRemovalChecksEnabled(enabled);
  }
}

bool
Sta::gatedClkChecksEnabled() const
{
  return variables_->gatedClkChecksEnabled();
}

void
Sta::setGatedClkChecksEnabled(bool enabled)
{
  if (variables_->gatedClkChecksEnabled() != enabled) {
    search_->arrivalsInvalid();
    variables_->setGatedClkChecksEnabled(enabled);
  }
}

bool
Sta::dynamicLoopBreaking() const
{
  return variables_->dynamicLoopBreaking();
}

void
Sta::setDynamicLoopBreaking(bool enable)
{
  if (variables_->dynamicLoopBreaking() != enable) {
    for (Mode *mode : modes_) {
      Sdc *sdc = mode->sdc();
      if (enable)
        sdc->makeLoopExceptions();
      else
        sdc->deleteLoopExceptions();
    }
    search_->arrivalsInvalid();
    variables_->setDynamicLoopBreaking(enable);
  }
}

bool
Sta::useDefaultArrivalClock() const
{
  return variables_->useDefaultArrivalClock();
}

void
Sta::setUseDefaultArrivalClock(bool enable)
{
  if (variables_->useDefaultArrivalClock() != enable) {
    variables_->setUseDefaultArrivalClock(enable);
    search_->arrivalsInvalid();
  }
}

bool
Sta::propagateAllClocks() const
{
  return variables_->propagateAllClocks();
}

void
Sta::setPropagateAllClocks(bool prop)
{
  variables_->setPropagateAllClocks(prop);
}

bool
Sta::clkThruTristateEnabled() const
{
  return variables_->clkThruTristateEnabled();
}

void
Sta::setClkThruTristateEnabled(bool enable)
{
  if (enable != variables_->clkThruTristateEnabled()) {
    search_->arrivalsInvalid();
    variables_->setClkThruTristateEnabled(enable);
  }
}

////////////////////////////////////////////////////////////////

// Init one scene named "default".
void
Sta::makeDefaultScene()
{
  scenes_.clear();
  scene_name_map_.clear();
  modes_.clear();
  mode_name_map_.clear();

  std::string name("default");
  StringSeq scene_names;
  scene_names.emplace_back(name);
  Parasitics *parasitics = makeConcreteParasitics(name, "");

  Mode *mode = new Mode(name, 0, this);
  modes_.push_back(mode);
  mode_name_map_[name] = mode;
  mode->sim()->setMode(mode);
  mode->sim()->setObserver(new StaSimObserver(this));

  makeScene(name, mode, parasitics);

  cmd_scene_ = scenes_[0];
  cmd_mode_ = mode;
}

void
Sta::makeScene(const std::string &name,
               const std::string &mode_name,
               const StringSeq &liberty_min_files,
               const StringSeq &liberty_max_files,
               const std::string &spef_min_file,
               const std::string &spef_max_file)
{
  Mode *mode = findMode(mode_name);
  if (mode == nullptr) 
    mode = makeMode(mode_name);
  Parasitics *parasitics_default = findParasitics("default");
  Parasitics *parasitics_min = parasitics_default;
  Parasitics *parasitics_max = parasitics_default;
  if (!spef_min_file.empty() && !spef_max_file.empty()) {
    parasitics_min = findParasitics(spef_min_file);
    parasitics_max = findParasitics(spef_max_file);
    if (parasitics_min == nullptr)
      report_->error(1558, "Spef file {} not found.", spef_min_file);
    if (parasitics_max == nullptr && spef_max_file != spef_min_file)
      report_->error(1559, "Spef file {} not found.", spef_max_file);
  }

  Scene *scene = makeScene(name, mode, parasitics_min, parasitics_max);
  updateComponentsState();
  if (graph_)
    graph_->delayCountChanged();
  updateSceneLiberty(scene, liberty_min_files, liberty_max_files);
  cmd_scene_ = scene;
}

Scene *
Sta::makeScene(const std::string &name,
               Mode *mode,
               Parasitics *parasitics)
{
  Scene *scene = new Scene(name, scenes_.size(), mode, parasitics);
  scene_name_map_[name] = scene;
  scenes_.push_back(scene);
  mode->addScene(scene);
  return scene;
}

Scene *
Sta::makeScene(const std::string &name,
               Mode *mode,
               Parasitics *parasitics_min,
               Parasitics *parasitics_max)
{
  Scene *scene_default = findScene("default");
  if (scenes_.size() == 1 && scene_default) {
    scene_default->mode()->removeScene(scene_default);
    scenes_.clear();
    scene_name_map_.clear();
  }

  Scene *scene = new Scene(name, scenes_.size(), mode,
                           parasitics_min, parasitics_max);
  scene_name_map_[name] = scene;
  scenes_.push_back(scene);
  mode->addScene(scene);
  return scene;
}

Scene *
Sta::findScene(const std::string &name) const
{
  return findKey(scene_name_map_, name);
}

SceneSeq
Sta::findScenes(const std::string &name) const
{
  SceneSeq matches;
  PatternMatch pattern(name);
  for (Scene *scene : scenes_) {
    if (pattern.match(scene->name()))
      matches.push_back(scene);
  }
  return matches;
}

SceneSeq
Sta::findScenes(const std::string &name,
                ModeSeq &modes) const
{
  SceneSeq matches;
  PatternMatch pattern(name);
  for (Mode *mode : modes) {
    for (Scene *scene : mode->scenes()) {
      if (pattern.match(scene->name()))
        matches.push_back(scene);
    }
  }
  return matches;
}

void
Sta::updateSceneLiberty(Scene *scene,
                        const StringSeq &liberty_min_files,
                        const StringSeq &liberty_max_files)
{
  if (liberty_min_files == liberty_max_files)
    updateSceneLiberty(scene, liberty_max_files, MinMaxAll::minMax());
  else {
    updateSceneLiberty(scene, liberty_min_files, MinMaxAll::min());
    updateSceneLiberty(scene, liberty_max_files, MinMaxAll::max());
  }
}

void
Sta::updateSceneLiberty(Scene *scene,
                        const StringSeq &liberty_files,
                        const MinMaxAll *min_max)
{
  for (const std::string &lib_file : liberty_files) {
    LibertyLibrary *lib = network_->findLiberty(lib_file);
    if (lib == nullptr)
      lib = network_->findLibertyFilename(lib_file);
    if (lib) {
      LibertyLibrary::makeSceneMap(lib, scene, min_max, network_, report_);
      for (const MinMax *min_max : min_max->range())
        scene->addLiberty(lib, min_max);
    }
    else
      report_->warn(1555, "liberty name/filename {} not found.", lib_file);
  }
}

void
Sta::updateLibertyScenes()
{
  for (Scene *scene : scenes_) {
    LibertyLibraryIterator *iter = network_->libertyLibraryIterator();
    while (iter->hasNext()) {
      LibertyLibrary *lib = iter->next();
      LibertyLibrary::makeSceneMap(lib, scene, MinMaxAll::minMax(),
                                   network_, report_);
    }
  }
}

Scene *
Sta::cmdScene() const
{
  return cmd_scene_;
}

void
Sta::setCmdScene(Scene *scene)
{
  cmd_scene_ = scene;
  cmd_mode_ = scene->mode();
}

SceneSeq
Sta::makeSceneSeq(Scene *scene) const
{
  SceneSeq scenes;
  if (scene)
    scenes.push_back(scene);
  else
    scenes = scenes_;
  return scenes;
}

void
Sta::makeScenes(const SceneSeq &scenes)
{
  Scene *scene_default = findScene("default");
  scene_default->mode()->removeScene(scene_default);
  scenes_.clear();
  scene_name_map_.clear();

  Mode *mode_default = findMode("default");
  Parasitics *parasitics_default = findParasitics("default");
  for (const Scene *scene : scenes)
    makeScene(scene->name(), mode_default, parasitics_default);
}

////////////////////////////////////////////////////////////////

// from/thrus/to are owned and deleted by Search.
// Returned sequence is owned by the caller.
// PathEnds are owned by Search PathGroups and deleted on next call.
PathEndSeq
Sta::findPathEnds(ExceptionFrom *from,
                  ExceptionThruSeq *thrus,
                  ExceptionTo *to,
                  bool unconstrained,
                  const SceneSeq &scenes,
                  const MinMaxAll *min_max,
                  int group_path_count,
                  int endpoint_path_count,
                  bool unique_pins,
                  bool unique_edges,
                  float slack_min,
                  float slack_max,
                  bool sort_by_slack,
                  StringSeq &group_names,
                  bool setup,
                  bool hold,
                  bool recovery,
                  bool removal,
                  bool clk_gating_setup,
                  bool clk_gating_hold)
{
  searchPreamble();
  clk_skews_->clear();
  return search_->findPathEnds(from, thrus, to, unconstrained, scenes, min_max,
                               group_path_count, endpoint_path_count, unique_pins,
                               unique_edges, slack_min, slack_max, sort_by_slack,
                               group_names, setup, hold, recovery, removal,
                               clk_gating_setup, clk_gating_hold);
}

////////////////////////////////////////////////////////////////

// Overall flow:
//  make graph
//  levelize
//  delay calculation
//  update generated clocks
//  propagate constants
//  find arrivals

void
Sta::searchPreamble()
{
  findDelays();
  for (Mode *mode : modes_) {
    mode->sim()->ensureConstantsPropagated();
    mode->sdc()->searchPreamble();
  }
  updateGeneratedClks();
  // Delete results from last findPathEnds because they point to filtered arrivals.
  search_->deletePathGroups();
  search_->deleteFilteredArrivals();
}

void
Sta::setReportPathFormat(ReportPathFormat format)
{
  report_path_->setPathFormat(format);
}

void
Sta::setReportPathFieldOrder(const StringSeq &field_names)
{
  report_path_->setReportFieldOrder(field_names);
}

void
Sta::setReportPathFields(const StringSeq &fields)
{
  report_path_->setReportFields(fields);
}

ReportField *
Sta::findReportPathField(std::string_view name)
{
  return report_path_->findField(name);
}

ReportField *
Sta::findReportPathFieldAbrev(std::string_view name)
{
  return report_path_->findFieldAbrev(name);
}

void
Sta::makeReportPathField(std::string_view name,
                         std::string_view name_abrev,
                         std::string_view title,
                         size_t width,
                         bool left_justify,
                         Unit *unit,
                         ReportFieldGetValue get_value)
{
  report_path_->makeField(name, name_abrev, title, width, left_justify, unit,
                          std::move(get_value));
}

void
Sta::setReportPathDigits(int digits)
{
  report_path_->setDigits(digits);
}

void
Sta::setReportPathNoSplit(bool no_split)
{
  report_path_->setNoSplit(no_split);
}

void
Sta::reportPathEnd(PathEnd *end)
{
  report_path_->reportPathEnd(end);
}

void
Sta::reportPathEnds(PathEndSeq *ends)
{
  report_path_->reportPathEnds(ends);
}

void
Sta::reportPath(const Path *path)
{
  report_path_->reportPath(path);
}

void
Sta::reportPathVerbose(const Path *path)
{
  const StringSeq field_names = {"input_pins", "slew", "capacitance"};
  setReportPathFields(field_names);
  report_path_->reportPath(path);
}

void
Sta::updateTiming(bool full)
{
  searchPreamble();
  if (full)
    search_->arrivalsInvalid();
  search_->findAllArrivals();
}

////////////////////////////////////////////////////////////////

void
Sta::reportClkSkew(ConstClockSeq &clks,
                   const SceneSeq &scenes,
                   const SetupHold *setup_hold,
                   bool include_internal_latency,
                   int digits)
{
  clkSkewPreamble();
  clk_skews_->reportClkSkew(clks, scenes, setup_hold, include_internal_latency,
                            digits);
}

Delay
Sta::findWorstClkSkew(const SetupHold *setup_hold,
                      bool include_internal_latency)
{
  clkSkewPreamble();
  return clk_skews_->findWorstClkSkew(scenes_, setup_hold, include_internal_latency);
}

void
Sta::clkSkewPreamble()
{
  ensureClkArrivals();
}

void
Sta::makeClkSkews()
{
  clk_skews_ = new ClkSkews(this);
}

////////////////////////////////////////////////////////////////

void
Sta::reportClkLatency(ConstClockSeq &clks,
                      const SceneSeq &scenes,
                      bool include_internal_latency,
                      int digits)
{
  ensureClkArrivals();
  ClkLatency clk_latency(this);
  clk_latency.reportClkLatency(clks, scenes, include_internal_latency, digits);
}

ClkDelays
Sta::findClkDelays(const Clock *clk,
                   const Scene *scene,
                   bool include_internal_latency)
{
  ensureClkArrivals();
  ClkLatency clk_latency(this);
  return clk_latency.findClkDelays(clk, scene, include_internal_latency);
}

////////////////////////////////////////////////////////////////

void
Sta::delaysInvalid() const
{
  graph_delay_calc_->delaysInvalid();
  search_->arrivalsInvalid();
  delay_noise_->noiseDelaysInvalid();
}

void
Sta::arrivalsInvalid()
{
  search_->arrivalsInvalid();
  delay_noise_->noiseDelaysInvalid();
}

void
Sta::ensureClkArrivals()
{
  searchPreamble();
  search_->findClkArrivals();
}

////////////////////////////////////////////////////////////////

VertexSet &
Sta::endpoints()
{
  ensureGraph();
  return search_->endpoints();
}

PinSet
Sta::endpointPins()
{
  ensureGraph();
  PinSet pins(network_);
  for (Vertex *vertex : search_->endpoints())
    pins.insert(vertex->pin());
  return pins;
}

int
Sta::endpointViolationCount(const MinMax *min_max)
{
  int violations = 0;
  for (Vertex *end : search_->endpoints()) {
    if (delayLess(slack(end, min_max), 0.0, this))
      violations++;
  }
  return violations;
}

////////////////////////////////////////////////////////////////

void
Sta::findRequireds()
{
  searchPreamble();
  search_->findAllArrivals();
  search_->findRequireds();
}

////////////////////////////////////////////////////////////////

Path *
Sta::vertexWorstArrivalPath(Vertex *vertex,
                            const MinMax *min_max)
{
  return vertexWorstArrivalPath(vertex, nullptr, min_max);
}

Path *
Sta::vertexWorstArrivalPath(Vertex *vertex,
                            const RiseFall *rf,
                            const MinMax *min_max)
{
  Path *worst_path = nullptr;
  Arrival worst_arrival = min_max->initValue();
  VertexPathIterator path_iter(vertex, rf, min_max, this);
  while (path_iter.hasNext()) {
    Path *path = path_iter.next();
    Arrival arrival = path->arrival();
    if (!path->tag(this)->isGenClkSrcPath()
        && delayGreater(arrival, worst_arrival, min_max, this)) {
      worst_arrival = arrival;
      worst_path = path;
    }
  }
  return worst_path;
}

Path *
Sta::vertexWorstRequiredPath(Vertex *vertex,
                             const MinMax *min_max)
{
  return vertexWorstRequiredPath(vertex, nullptr, min_max);
}

Path *
Sta::vertexWorstRequiredPath(Vertex *vertex,
                             const RiseFall *rf,
                             const MinMax *min_max)
{
  Path *worst_path = nullptr;
  const MinMax *req_min_max = min_max->opposite();
  Arrival worst_req = req_min_max->initValue();
  VertexPathIterator path_iter(vertex, rf, min_max, this);
  while (path_iter.hasNext()) {
    Path *path = path_iter.next();
    const Required path_req = path->required();
    if (!path->tag(this)->isGenClkSrcPath()
        && delayGreater(path_req, worst_req, req_min_max, this)) {
      worst_req = path_req;
      worst_path = path;
    }
  }
  return worst_path;
}

Path *
Sta::vertexWorstSlackPath(Vertex *vertex,
                          const RiseFall *rf,
                          const MinMax *min_max)
{
  Path *worst_path = nullptr;
  Slack min_slack = MinMax::min()->initValue();
  VertexPathIterator path_iter(vertex, rf, min_max, this);
  while (path_iter.hasNext()) {
    Path *path = path_iter.next();
    Slack slack = path->slack(this);
    if (!path->tag(this)->isGenClkSrcPath() && delayLess(slack, min_slack, this)) {
      min_slack = slack;
      worst_path = path;
    }
  }
  return worst_path;
}

Path *
Sta::vertexWorstSlackPath(Vertex *vertex,
                          const MinMax *min_max)

{
  return vertexWorstSlackPath(vertex, nullptr, min_max);
}

Arrival
Sta::arrival(const Pin *pin,
             const RiseFallBoth *rf,
             const MinMax *min_max)
{
  ensureGraph();
  Arrival worst_arrival = min_max->initValue();
  graph_->verticesApply(pin, [this, rf, min_max, &worst_arrival] (Vertex *vertex) {
    Arrival arrival1 = arrival(vertex, rf, scenes_, min_max);
    if (delayGreater(arrival1, worst_arrival, min_max, this))
      worst_arrival = arrival1;
  });
  return worst_arrival;
}

Arrival
Sta::arrival(Vertex *vertex,
             const RiseFallBoth *rf,
             const SceneSeq &scenes,
             const MinMax *min_max)
{
  searchPreamble();
  search_->findArrivals(vertex->level());
  const SceneSet scenes_set = Scene::sceneSet(scenes);
  Arrival arrival = min_max->initValue();
  VertexPathIterator path_iter(vertex, this);
  while (path_iter.hasNext()) {
    Path *path = path_iter.next();
    const Arrival &path_arrival = path->arrival();
    const ClkInfo *clk_info = path->clkInfo(search_);
    if (!clk_info->isGenClkSrcPath()
        && (rf == RiseFallBoth::riseFall()
            || path->transition(this)->asRiseFallBoth() == rf)
        && path->minMax(this) == min_max && scenes_set.contains(path->scene(this))
        && delayGreater(path->arrival(), arrival, min_max, this))
      arrival = path_arrival;
  }
  return arrival;
}

Arrival
Sta::arrival(Vertex *vertex,
             const RiseFall *rf,
             const ClockEdge *clk_edge,
             const SceneSeq &scenes,
             const MinMax *min_max)
{
  searchPreamble();
  search_->findArrivals(vertex->level());
  const SceneSet scenes_set = Scene::sceneSet(scenes);
  Arrival arrival = min_max->initValue();
  VertexPathIterator path_iter(vertex, rf, min_max, this);
  while (path_iter.hasNext()) {
    Path *path = path_iter.next();
    const Arrival &path_arrival = path->arrival();
    const ClkInfo *clk_info = path->clkInfo(search_);
    if (clk_info->clkEdge() == clk_edge
        && !clk_info->isGenClkSrcPath()
        && scenes_set.contains(path->scene(this))
        && delayGreater(path->arrival(), arrival, min_max, this))
      arrival = path_arrival;
  }
  return arrival;
}

Required
Sta::required(Vertex *vertex,
              const RiseFallBoth *rf,
              const SceneSeq &scenes,
              const MinMax *min_max)
{
  findRequired(vertex);
  const SceneSet scenes_set = Scene::sceneSet(scenes);
  const MinMax *req_min_max = min_max->opposite();
  Required required = req_min_max->initValue();
  VertexPathIterator path_iter(vertex, this);
  while (path_iter.hasNext()) {
    const Path *path = path_iter.next();
    const Required path_required = path->required();
    if ((rf == RiseFallBoth::riseFall()
         || path->transition(this)->asRiseFallBoth() == rf)
        && path->minMax(this) == min_max && scenes_set.contains(path->scene(this))
        && delayGreater(path_required, required, req_min_max, this))
      required = path_required;
  }
  return required;
}

////////////////////////////////////////////////////////////////

Slack
Sta::slack(const Net *net,
           const MinMax *min_max)
{
  ensureGraph();
  Slack min_slack = MinMax::min()->initValue();
  NetConnectedPinIterator *pin_iter = network_->connectedPinIterator(net);
  while (pin_iter->hasNext()) {
    const Pin *pin = pin_iter->next();
    if (network_->isLoad(pin)) {
      Vertex *vertex = graph_->pinLoadVertex(pin);
      Slack pin_slack = slack(vertex, min_max);
      if (delayLess(pin_slack, min_slack, this))
        min_slack = pin_slack;
    }
  }
  delete pin_iter;
  return min_slack;
}

Slack
Sta::slack(const Pin *pin,
           const RiseFallBoth *rf,
           const SceneSeq &scenes,
           const MinMax *min_max)
{
  ensureGraph();
  Slack min_slack = MinMax::min()->initValue();
  graph_->verticesApply(pin, [this, rf, &scenes, min_max, &min_slack] (Vertex *vertex) {
    Slack slack1 = slack(vertex, rf, scenes, min_max);
    if (delayLess(slack1, min_slack, this))
      min_slack = slack1;
  });
  return min_slack;
}

Slack
Sta::slack(Vertex *vertex,
           const MinMax *min_max)
{
  return slack(vertex, RiseFallBoth::riseFall(), scenes_, min_max);
}

Slack
Sta::slack(Vertex *vertex,
           const RiseFall *rf,
           const MinMax *min_max)
{
  return slack(vertex, rf->asRiseFallBoth(), scenes_, min_max);
}

Slack
Sta::slack(Vertex *vertex,
           const RiseFallBoth *rf,
           const SceneSeq &scenes,
           const MinMax *min_max)
{
  findRequired(vertex);
  const SceneSet scenes_set = Scene::sceneSet(scenes);
  const MinMax *min = MinMax::min();
  Slack slack = min->initValue();
  VertexPathIterator path_iter(vertex, this);
  while (path_iter.hasNext()) {
    Path *path = path_iter.next();
    Slack path_slack = path->slack(this);
    if ((rf == RiseFallBoth::riseFall()
         || path->transition(this)->asRiseFallBoth() == rf)
        && path->minMax(this) == min_max && scenes_set.contains(path->scene(this))
        && delayLess(path_slack, slack, this))
      slack = path_slack;
  }
  return slack;
}

void
Sta::slacks(Vertex *vertex,
            Slack (&slacks)[RiseFall::index_count][MinMax::index_count])
{
  findRequired(vertex);
  for (int rf_index : RiseFall::rangeIndex()) {
    for (const MinMax *min_max : MinMax::range()) {
      slacks[rf_index][min_max->index()] = MinMax::min()->initValue();
    }
  }
  VertexPathIterator path_iter(vertex, this);
  while (path_iter.hasNext()) {
    Path *path = path_iter.next();
    Slack path_slack = path->slack(this);
    int rf_index = path->rfIndex(this);
    int mm_index = path->minMax(this)->index();
    if (delayLess(path_slack, slacks[rf_index][mm_index], this))
      slacks[rf_index][mm_index] = path_slack;
  }
}

////////////////////////////////////////////////////////////////

class EndpointPathEndVisitor : public PathEndVisitor
{
public:
  EndpointPathEndVisitor(std::string_view path_group_name,
                         const MinMax *min_max,
                         const StaState *sta);
  PathEndVisitor *copy() const override;
  void visit(PathEnd *path_end) override;
  Slack slack() const { return slack_; }

private:
  std::string_view path_group_name_;
  const MinMax *min_max_;
  Slack slack_;
  const StaState *sta_;
};

EndpointPathEndVisitor::EndpointPathEndVisitor(std::string_view path_group_name,
                                               const MinMax *min_max,
                                               const StaState *sta) :
  path_group_name_(path_group_name),
  min_max_(min_max),
  slack_(MinMax::min()->initValue()),
  sta_(sta)
{
}

PathEndVisitor *
EndpointPathEndVisitor::copy() const
{
  return new EndpointPathEndVisitor(*this);
}

void
EndpointPathEndVisitor::visit(PathEnd *path_end)
{
  if (path_end->minMax(sta_) == min_max_
      && PathGroups::inPathGroupNamed(path_end, path_group_name_, sta_)) {
    Slack end_slack = path_end->slack(sta_);
    if (delayLess(end_slack, slack_, sta_))
      slack_ = end_slack;
  }
}

Slack
Sta::endpointSlack(const Pin *pin,
                   std::string_view path_group_name,
                   const MinMax *min_max)
{
  ensureGraph();
  Vertex *vertex = graph_->pinLoadVertex(pin);
  if (vertex) {
    findRequired(vertex);
    VisitPathEnds visit_ends(this);
    EndpointPathEndVisitor path_end_visitor(path_group_name, min_max, this);
    visit_ends.visitPathEnds(vertex, &path_end_visitor);
    return path_end_visitor.slack();
  }
  else
    return INF;
}

////////////////////////////////////////////////////////////////

void
Sta::reportArrivalWrtClks(const Pin *pin,
                          const Scene *scene,
                          bool report_variance,
                          int digits)
{
  searchPreamble();
  reportDelaysWrtClks(pin, scene, report_variance, digits, false,
                      [] (const Path *path) {
                        return path->arrival();
                      });
}

void
Sta::reportRequiredWrtClks(const Pin *pin,
                           const Scene *scene,
                           bool report_variance,
                           int digits)
{
  reportDelaysWrtClks(pin, scene, report_variance, digits, true,
                      [] (const Path *path) {
                        return path->required();
                      });
}

void
Sta::reportSlackWrtClks(const Pin *pin,
                        const Scene *scene,
                        bool report_variance,
                        int digits)
{
  reportDelaysWrtClks(pin, scene, report_variance, digits, true,
                      [this] (const Path *path) {
                        return path->slack(this);
                      });
}

void
Sta::reportDelaysWrtClks(const Pin *pin,
                         const Scene *scene,
                         bool report_variance,
                         int digits,
                         bool find_required,
                         const PathDelayFunc &get_path_delay)
{
  ensureGraph();
  graph_->verticesApply(pin, [this, scene, report_variance, digits, find_required,
                              &get_path_delay] (Vertex *vertex) {
    reportDelaysWrtClks(vertex, scene, report_variance, digits,
                        find_required, get_path_delay);
  });
}

void
Sta::reportDelaysWrtClks(Vertex *vertex,
                         const Scene *scene,
                         bool report_variance,
                         int digits,
                         bool find_required,
                         const PathDelayFunc &get_path_delay)
{
  if (find_required)
    findRequired(vertex);
  else
    search_->findArrivals(vertex->level());
  const Sdc *sdc = scene->sdc();
  DelaysWrtClks clk_delays = search_->delaysWrtClks(vertex, scene, get_path_delay);
  reportDelaysWrtClks(nullptr, report_variance, digits, clk_delays);
  const ClockEdge *default_clk_edge = sdc->defaultArrivalClock()->edge(RiseFall::rise());
  reportDelaysWrtClks(default_clk_edge, report_variance, digits, clk_delays);
  for (const Clock *clk : sdc->sortedClocks()) {
    for (const RiseFall *rf : RiseFall::range()) {
      const ClockEdge *clk_edge = clk->edge(rf);
      reportDelaysWrtClks(clk_edge, report_variance, digits, clk_delays);
    }
  }
}

void
Sta::reportDelaysWrtClks(const ClockEdge *clk_edge,
                         bool report_variance,
                         int digits,
                         DelaysWrtClks &clk_delays)
{
  const RiseFallMinMaxDelay &delays = clk_delays[clk_edge];
  if (!delays.empty()) {
    std::string clk_name;
    if (clk_edge)
      clk_name = sta::format("({})", clk_edge->name());
    report_->report("{} r {}:{} f {}:{}", clk_name,
                    formatDelay(RiseFall::rise(), MinMax::min(),
                                delays, report_variance, digits),
                    formatDelay(RiseFall::rise(), MinMax::max(),
                                delays, report_variance, digits),
                    formatDelay(RiseFall::fall(), MinMax::min(),
                                delays, report_variance, digits),
                    formatDelay(RiseFall::fall(), MinMax::max(),
                                delays, report_variance, digits));
  }
}

std::string
Sta::formatDelay(const RiseFall *rf,
                 const MinMax *min_max,
                 const RiseFallMinMaxDelay &delays,
                 bool report_variance,
                 int digits)
{
  Delay delay;
  bool exists;
  delays.value(rf, min_max, delay, exists);
  if (exists)
    return delayAsString(delay, min_max, report_variance, digits, this);
  else
    return "---";
}

////////////////////////////////////////////////////////////////

class MinPeriodEndVisitor : public PathEndVisitor
{
public:
  MinPeriodEndVisitor(const Clock *clk,
                      bool include_port_paths,
                      StaState *sta);
  MinPeriodEndVisitor(const MinPeriodEndVisitor &) = default;
  PathEndVisitor *copy() const override;
  void visit(PathEnd *path_end) override;
  float minPeriod() const { return min_period_; }

private:
  bool pathIsFromInputPort(PathEnd *path_end);

  const Clock *clk_;
  bool include_port_paths_;
  StaState *sta_;
  float min_period_{0.0};
};

MinPeriodEndVisitor::MinPeriodEndVisitor(const Clock *clk,
                                         bool include_port_paths,
                                         StaState *sta) :
  clk_(clk),
  include_port_paths_(include_port_paths),
  sta_(sta)
{
}

PathEndVisitor *
MinPeriodEndVisitor::copy() const
{
  return new MinPeriodEndVisitor(*this);
}

void
MinPeriodEndVisitor::visit(PathEnd *path_end)
{
  Network *network = sta_->network();
  Path *path = path_end->path();
  const ClockEdge *src_edge = path_end->sourceClkEdge(sta_);
  const ClockEdge *tgt_edge = path_end->targetClkEdge(sta_);
  PathEnd::Type end_type = path_end->type();
  if ((end_type == PathEnd::Type::check || end_type == PathEnd::Type::output_delay)
      && path->minMax(sta_) == MinMax::max() && src_edge->clock() == clk_
      && tgt_edge->clock() == clk_
      // Only consider rise/rise and fall/fall paths.
      && src_edge->transition() == tgt_edge->transition()
      && path_end->multiCyclePath() == nullptr
      && (include_port_paths_
          || !(network->isTopLevelPort(path->pin(sta_))
               || pathIsFromInputPort(path_end)))) {
    Slack slack = path_end->slack(sta_);
    float period = clk_->period() - delayAsFloat(slack, MinMax::min(), sta_);
    min_period_ = std::max(min_period_, period);
  }
}

bool
MinPeriodEndVisitor::pathIsFromInputPort(PathEnd *path_end)
{
  PathExpanded expanded(path_end->path(), sta_);
  const Path *start = expanded.startPath();
  Graph *graph = sta_->graph();
  const Pin *first_pin = start->pin(graph);
  Network *network = sta_->network();
  return network->isTopLevelPort(first_pin);
}

float
Sta::findClkMinPeriod(const Clock *clk,
                      bool include_port_paths)
{
  searchPreamble();
  search_->findArrivals();
  VisitPathEnds visit_ends(this);
  MinPeriodEndVisitor min_period_visitor(clk, include_port_paths, this);
  for (Vertex *vertex : search_->endpoints()) {
    findRequired(vertex);
    visit_ends.visitPathEnds(vertex, &min_period_visitor);
  }
  return min_period_visitor.minPeriod();
}

////////////////////////////////////////////////////////////////

void
Sta::findRequired(Vertex *vertex)
{
  searchPreamble();
  search_->findAllArrivals();
  if (search_->isEndpoint(vertex)
      // Need to include downstream required times if there is fanout.
      && !hasFanout(vertex, search_->evalPred(), graph_, cmd_mode_))
    search_->seedRequired(vertex);
  else
    search_->findRequireds(vertex->level());
}

Slack
Sta::totalNegativeSlack(const MinMax *min_max)
{
  searchPreamble();
  return search_->totalNegativeSlack(min_max);
}

Slack
Sta::totalNegativeSlack(const Scene *scene,
                        const MinMax *min_max)
{
  searchPreamble();
  return search_->totalNegativeSlack(scene, min_max);
}

Slack
Sta::worstSlack(const MinMax *min_max)
{
  searchPreamble();
  Slack worst_slack;
  Vertex *worst_vertex;
  search_->worstSlack(min_max, worst_slack, worst_vertex);
  return worst_slack;
}

void
Sta::worstSlack(const MinMax *min_max,
                // Return values.
                Slack &worst_slack,
                Vertex *&worst_vertex)
{
  searchPreamble();
  search_->worstSlack(min_max, worst_slack, worst_vertex);
}

void
Sta::worstSlack(const Scene *scene,
                const MinMax *min_max,
                // Return values.
                Slack &worst_slack,
                Vertex *&worst_vertex)
{
  searchPreamble();
  search_->worstSlack(scene, min_max, worst_slack, worst_vertex);
}

////////////////////////////////////////////////////////////////

std::string
Sta::reportDelayCalc(Edge *edge,
                     TimingArc *arc,
                     const Scene *scene,
                     const MinMax *min_max,
                     int digits)
{
  findDelays();
  return graph_delay_calc_->reportDelayCalc(edge, arc, scene, min_max, digits);
}

void
Sta::setArcDelayCalc(std::string_view delay_calc_name)
{
  delete arc_delay_calc_;
  arc_delay_calc_ = makeDelayCalc(delay_calc_name, sta_);
  // Update pointers to arc_delay_calc.
  updateComponentsState();
  delaysInvalid();
}

void
Sta::findDelays(Vertex *to_vertex)
{
  delayCalcPreamble();
  graph_delay_calc_->findDelays(to_vertex->level());
}

void
Sta::findDelays()
{
  delayCalcPreamble();
  graph_delay_calc_->findDelays();
}

void
Sta::findDelays(Level level)
{
  delayCalcPreamble();
  graph_delay_calc_->findDelays(level);
}

void
Sta::delayCalcPreamble()
{
  ensureLevelized();
  bool wireloads_enabled = false;
  for (Mode *mode : modes_) {
    mode->sim()->ensureConstantsPropagated();
    mode->clkNetwork()->ensureClkNetwork();
    if (mode->sdc()->wireloadModelsEnabled())
      wireloads_enabled = true;
  }
  if (wireloads_enabled) {
    // Make parasitic maps for wireload parasitics so avoid locking them.
    for (auto &[name, parasitics] : parasitics_name_map_)
      parasitics->ensureParasitics();
  }
}

void
Sta::setIncrementalDelayTolerance(float tol)
{
  graph_delay_calc_->setIncrementalDelayTolerance(tol);
}

ArcDelay
Sta::arcDelay(Edge *edge,
              TimingArc *arc,
              DcalcAPIndex ap_index)
{
  findDelays(edge->to(graph_));
  return graph_->arcDelay(edge, arc, ap_index);
}

bool
Sta::arcDelayAnnotated(Edge *edge,
                       TimingArc *arc,
                       const Scene *scene,
                       const MinMax *min_max)
{
  DcalcAPIndex ap_index = scene->dcalcAnalysisPtIndex(min_max);
  return graph_->arcDelayAnnotated(edge, arc, ap_index);
}

void
Sta::setArcDelayAnnotated(Edge *edge,
                          TimingArc *arc,
                          const Scene *scene,
                          const MinMax *min_max,
                          bool annotated)
{
  DcalcAPIndex ap_index = scene->dcalcAnalysisPtIndex(min_max);
  graph_->setArcDelayAnnotated(edge, arc, ap_index, annotated);
  Vertex *to = edge->to(graph_);
  search_->arrivalInvalid(to);
  search_->requiredInvalid(edge->from(graph_));
  if (!annotated)
    graph_delay_calc_->delayInvalid(to);
}

Slew
Sta::slew(Vertex *vertex,
          const RiseFallBoth *rf,
          const SceneSeq &scenes,
          const MinMax *min_max)
{
  findDelays(vertex);
  Slew mm_slew = min_max->initValue();
  for (const Scene *scene : scenes) {
    DcalcAPIndex ap_index = scene->dcalcAnalysisPtIndex(min_max);
    for (const RiseFall *rf : rf->range()) {
      Slew slew = graph_->slew(vertex, rf, ap_index);
      if (delayGreater(slew, mm_slew, min_max, this))
        mm_slew = slew;
    }
  }
  return mm_slew;
}

////////////////////////////////////////////////////////////////

// Make sure the network has been read and linked.
// Throwing an error means the caller doesn't have to check the result.
Network *
Sta::ensureLinked()
{
  if (network_ == nullptr || !network_->isLinked())
    report_->error(1570, "No network has been linked.");
  // Return cmd/sdc network.
  return cmd_network_;
}

Network *
Sta::ensureLibLinked()
{
  if (network_ == nullptr || !network_->isLinked())
    report_->error(1571, "No network has been linked.");
  // OpenROAD db is inherently linked but may not have associated
  // liberty files so check for them here.
  if (network_ && network_->defaultLibertyLibrary() == nullptr)
    report_->error(2141, "No liberty libraries found.");
  // Return cmd/sdc network.
  return cmd_network_;
}

Graph *
Sta::ensureGraph()
{
  ensureLibLinked();
  if (graph_ == nullptr && network_) {
    makeGraph();
    // Update pointers to graph.
    updateComponentsState();
  }
  return graph_;
}

void
Sta::makeGraph()
{
  graph_ = new Graph(this, dcalcAnalysisPtCount());
  graph_->makeGraph();
}

void
Sta::ensureLevelized()
{
  ensureGraph();
  levelize_->ensureLevelized();
}

void
Sta::setLevelizeObserver(LevelizeObserver *observer)
{
  levelize_->setObserver(observer);
}

void
Sta::updateGeneratedClks()
{
  if (update_genclks_) {
    ensureLevelized();
    for (Mode *mode : modes_) {
      Genclks *genclks = mode->genclks();
      Sdc *sdc = mode->sdc();
      bool gen_clk_changed = true;
      while (gen_clk_changed) {
        gen_clk_changed = false;
        for (Clock *clk : sdc->clocks()) {
          if (clk->isGenerated() && !clk->waveformValid()) {
            genclks->ensureMaster(clk, sdc);
            Clock *master_clk = clk->masterClk();
            if (master_clk && master_clk->waveformValid()) {
              clk->generate(master_clk);
              gen_clk_changed = true;
            }
          }
        }
      }
    }
  }
  update_genclks_ = false;
}

static bool
hasLibertyGenClks(Network *network)
{
  LibertyLibraryIterator *lib_iter = network->libertyLibraryIterator();
  while (lib_iter->hasNext()) {
    LibertyLibrary *lib = lib_iter->next();
    LibertyCellIterator cell_iter(lib);
    while (cell_iter.hasNext()) {
      LibertyCell *cell = cell_iter.next();
      if (!cell->libertyGenClks().empty()) {
        delete lib_iter;
        return true;
      }
    }
  }
  delete lib_iter;
  return false;
}

void
Sta::makeLibertyGeneratedClocks(Clock *clk,
                                const Mode *mode)
{
  Network *network = network_;
  // ensureClkNetwork() levelizes. Skip that when no Liberty generated
  // clocks exist so create_clock does not build the graph before
  // set_input_delay -reference_pin can add ref_pin edges.
  if (network->defaultLibertyLibrary() && hasLibertyGenClks(network)) {
    Sdc *sdc = mode->sdc();
    clkPinsInvalid(mode);
    ensureClkNetwork(mode);
    const PinSet *clk_pins = pins(clk, mode);
    if (clk_pins) {
      // Copy before makeGeneratedClock invalidates the clock-network pin set.
      PinSet clk_network_pins(*clk_pins);

      LeafInstanceIterator *inst_iter = network->leafInstanceIterator();
      while (inst_iter->hasNext()) {
        Instance *inst = inst_iter->next();
        LibertyCell *cell = network->libertyCell(inst);
        if (cell && !cell->libertyGenClks().empty()) {
          for (LibertyGenClk *gen_clk : cell->libertyGenClks()) {
            Pin *master_pin = network->findPin(inst, gen_clk->masterPin());
            if (master_pin && clk_network_pins.contains(master_pin)) {
              std::string inst_path = network->pathName(inst);
              std::string gen_clk_name = sta::format("{}/{}", inst_path,
                                                    gen_clk->clockPin());
              debugPrint(debug_, "libgenclk", 1,
                         "Creating generated clock {} from clock {} in instance {}",
                         gen_clk_name, clk->name(), inst_path);

              Pin *clk_out_pin = network->findPin(inst, gen_clk->clockPin());
              PinSet clk_pins_out(network);
              if (clk_out_pin)
                clk_pins_out.insert(clk_out_pin);

              IntSeq edges_copy;
              if (gen_clk->edges())
                edges_copy = *gen_clk->edges();
              FloatSeq edge_shifts_copy;
              if (gen_clk->edgeShifts())
                edge_shifts_copy = *gen_clk->edgeShifts();

              int divide_by = edges_copy.empty() ? gen_clk->dividedBy() : 0;
              int multiply_by = edges_copy.empty() ? gen_clk->multipliedBy() : 0;
              if (divide_by == 1 && multiply_by > 1)
                divide_by = 0;

              Clock *lib_gen_clk = sdc->makeGeneratedClock(gen_clk_name,
                                                          clk_pins_out,
                                                          true,
                                                          master_pin,
                                                          clk,
                                                          divide_by,
                                                          multiply_by,
                                                          gen_clk->dutyCycle(),
                                                          gen_clk->invert(),
                                                          false,
                                                          edges_copy,
                                                          edge_shifts_copy,
                                                          "");
              update_genclks_ = true;
              search_->arrivalsInvalid();
              power_->activitiesInvalid();
              mode->clkNetwork()->clkPinsInvalid();
              // Nested Liberty generated clocks may hang off this new clock.
              makeLibertyGeneratedClocks(lib_gen_clk, mode);
            }
          }
        }
      }
      delete inst_iter;
      updateGeneratedClks();
    }
  }
}

Level
Sta::vertexLevel(Vertex *vertex)
{
  ensureLevelized();
  return vertex->level();
}

GraphLoopSeq &
Sta::graphLoops()
{
  ensureLevelized();
  return levelize_->loops();
}

Vertex *
Sta::maxPathCountVertex() const
{
  Vertex *max_vertex = nullptr;
  int max_count = 0;
  VertexIterator vertex_iter(graph_);
  while (vertex_iter.hasNext()) {
    Vertex *vertex = vertex_iter.next();
    int count = vertexPathCount(vertex);
    if (count > max_count) {
      max_count = count;
      max_vertex = vertex;
    }
  }
  return max_vertex;
}

int
Sta::vertexPathCount(Vertex *vertex) const
{
  TagGroup *tag_group = search_->tagGroup(vertex);
  if (tag_group)
    return tag_group->pathCount();
  else
    return 0;
}

int
Sta::pathCount() const
{
  int count = 0;
  VertexIterator vertex_iter(graph_);
  while (vertex_iter.hasNext()) {
    Vertex *vertex = vertex_iter.next();
    count += vertexPathCount(vertex);
  }
  return count;
}

TagIndex
Sta::tagCount() const
{
  return search_->tagCount();
}

TagGroupIndex
Sta::tagGroupCount() const
{
  return search_->tagGroupCount();
}

int
Sta::clkInfoCount() const
{
  return search_->clkInfoCount();
}

////////////////////////////////////////////////////////////////

void
Sta::setAnnotatedDelay(const PinSeq &from_pins,
                       const PinSeq &to_pins,
                       const RiseFallBoth *to_rf,
                       const Mode *mode,
                       const MinMaxAll *min_max,
                       ArcDelay delay,
                       bool cell,
                       bool net)
{
  ensureGraph();
  if (cell) {
    if (!from_pins.empty()) {
      const Instance *inst = cmd_network_->instance(from_pins[0]);
      for (const Pin *pin : from_pins)
        if (cmd_network_->instance(pin) != inst)
          report_->error(2505,"set_assigned_delay pin {} is not attached to instance {}.",
                         cmd_network_->pathName(pin),
                         cmd_network_->pathName(inst));
      for (const Pin *pin : to_pins)
        if (cmd_network_->instance(pin) != inst)
          report_->error(2506, "set_assigned_delay pin {} is not attached to instance {}",
                         cmd_network_->pathName(pin),
                         cmd_network_->pathName(inst));
    }
  }
  else if (!net)
    report_->error(2508, "set_assigned_delay -cell or -net required.");

  for (const Pin *from_pin : from_pins) {
    Vertex *from_vertex;
    Vertex *from_bidirect;
    graph_->pinVertices(from_pin, from_vertex, from_bidirect);
    for (Vertex *vertex : {from_vertex, from_bidirect}) {
      if (vertex) {
        for (const Pin *to_pin : to_pins)
          graph_->verticesApply(to_pin, [&](Vertex *to) {
            if (!setAnnotatedDelay(vertex, to, to_rf, mode, min_max, delay))
              report_->error(2509, "set_assigned_delay no timing arcs "
                             "found between from/to pins.");
          });
      }
    }
  }
}

void
Sta::setAssignedCheck(const PinSeq &from_pins,
                      const RiseFallBoth *from_rf,
                      const PinSeq &to_pins,
                      const RiseFallBoth *to_rf,
                      const TimingRole *role,
                      const MinMaxAll *min_max,
                      const std::string &cond,
                      const Mode *mode,
                      ArcDelay check)
{
  ensureGraph();
  for (const Pin *from_pin : from_pins) {
    Vertex *from_vertex;
    Vertex *from_bidirect;
    graph_->pinVertices(from_pin, from_vertex, from_bidirect);
    for (Vertex *from : {from_vertex, from_bidirect}) {
      if (from)
        for (const Pin *to_pin : to_pins) {
          Vertex *to_vertex;
          Vertex *to_bidirect;
          graph_->pinVertices(to_pin, to_vertex, to_bidirect);
          for (Vertex *to : {to_vertex, to_bidirect}) {
            if (to) {
              bool matched = false;
              VertexOutEdgeIterator edge_iter(from, graph_);
              while (edge_iter.hasNext()) {
                Edge *edge = edge_iter.next();
                if (edge->to(graph_) == to)
                  for (TimingArc *arc : edge->timingArcSet()->arcs())
                    if (from_rf->matches(arc->fromEdge()->asRiseFall())
                        && to_rf->matches(arc->toEdge()->asRiseFall())
                        && arc->role() == role
                        && (cond.empty()
                            || arc->set()->sdfCond() == cond)) {
                      setAnnotatedDelay(edge, arc, mode, min_max, check);
                      matched = true;
                    }
              }
              if (!matched)
                report_->error(2516,
                               "set_assigned_check no check arcs "
                               "found between from/to pins.");
            }
          }
        }
    }
  }
}

bool
Sta::setAnnotatedDelay(Vertex *from_vertex,
                       Vertex *to_vertex,
                       const RiseFallBoth *to_rf,
                       const Mode *mode,
                       const MinMaxAll *min_max,
                       ArcDelay delay)
{
  ensureGraph();
  bool matched = false;
  VertexOutEdgeIterator edge_iter(from_vertex, graph_);
  while (edge_iter.hasNext()) {
    Edge *edge = edge_iter.next();
    if (edge->to(graph_) == to_vertex
        && !edge->role()->isTimingCheck())
      for (TimingArc *arc : edge->timingArcSet()->arcs())
        if (to_rf == RiseFallBoth::riseFall()
            || to_rf->matches(arc->toEdge()->asRiseFall())) {
          setAnnotatedDelay(edge, arc, mode, min_max, delay);
          matched = true;
        }
  }
  return matched;
}

void
Sta::setAnnotatedDelay(Edge *edge,
                       TimingArc *arc,
                       const Mode *mode,
                       const MinMaxAll *min_max,
                       ArcDelay delay)
{
  ensureGraph();
  Vertex *from_vertex = edge->from(graph_);
  Vertex *to_vertex = edge->to(graph_);
  const Pin *from_pin = from_vertex->pin();
  const Pin *to_pin = to_vertex->pin();
  mode->sdc()->setAnnotatedDelay(from_pin, to_pin, arc, min_max, delay);
  edge->setDelayAnnotated(true);
  // Wire delays are annotated from the driver.
  if (edge->isWire()) {
    graph_delay_calc_->delayInvalid(from_vertex);
    graph_delay_calc_->delayInvalid(to_vertex);
  }
  else
    graph_delay_calc_->delayInvalid(to_vertex);
  if (edge->role()->isTimingCheck())
    search_->requiredInvalid(to_vertex);
  else {
    search_->arrivalInvalid(to_vertex);
    search_->requiredInvalid(from_vertex);
  }
}

void
Sta::unsetAnnotatedDelay(const PinSeq &from_pins,
                         const PinSeq &to_pins,
                         const RiseFallBoth *to_rf,
                         const Mode *mode,
                         const MinMaxAll *min_max,
                         bool cell,
                         bool net)
{
  ensureGraph();
  if (cell) {
    if (!from_pins.empty()) {
      const Instance *inst = cmd_network_->instance(from_pins[0]);
      for (const Pin *pin : from_pins)
        if (cmd_network_->instance(pin) != inst)
          report_->error(2522, "unset_assigned_delay pin {} is not attached "
                         "to instance {}.",
                         cmd_network_->pathName(pin),
                         cmd_network_->pathName(inst));
      for (const Pin *pin : to_pins)
        if (cmd_network_->instance(pin) != inst)
          report_->error(2523, "unset_assigned_delay pin {} is not attached "
                         "to instance {}.",
                         cmd_network_->pathName(pin),
                         cmd_network_->pathName(inst));
    }
  }
  else if (!net)
    report_->error(2524, "unset_assigned_delay -cell or -net required.");

  for (const Pin *from_pin : from_pins) {
    Vertex *from_vertex;
    Vertex *from_bidirect;
    graph_->pinVertices(from_pin, from_vertex, from_bidirect);
    for (Vertex *vertex : {from_vertex, from_bidirect}) {
      if (vertex)
        for (const Pin *to_pin : to_pins)
          graph_->verticesApply(to_pin, [&](Vertex *to) {
            if (!unsetAnnotatedDelay(vertex, to, to_rf, mode, min_max))
              report_->error(2525, "unset_assigned_delay no timing arcs "
                             "found between from/to pins.");
          });
    }
  }
}

void
Sta::unsetAssignedCheck(const PinSeq &from_pins,
                        const RiseFallBoth *from_rf,
                        const PinSeq &to_pins,
                        const RiseFallBoth *to_rf,
                        const TimingRole *role,
                        const MinMaxAll *min_max,
                        const std::string &cond,
                        const Mode *mode)
{
  ensureGraph();
  for (const Pin *from_pin : from_pins) {
    Vertex *from_vertex;
    Vertex *from_bidirect;
    graph_->pinVertices(from_pin, from_vertex, from_bidirect);
    for (Vertex *from : {from_vertex, from_bidirect}) {
      if (from)
        for (const Pin *to_pin : to_pins) {
          Vertex *to_vertex;
          Vertex *to_bidirect;
          graph_->pinVertices(to_pin, to_vertex, to_bidirect);
          for (Vertex *to : {to_vertex, to_bidirect}) {
            if (to) {
              bool matched = false;
              VertexOutEdgeIterator edge_iter(from, graph_);
              while (edge_iter.hasNext()) {
                Edge *edge = edge_iter.next();
                if (edge->to(graph_) == to)
                  for (TimingArc *arc : edge->timingArcSet()->arcs())
                    if (from_rf->matches(arc->fromEdge()->asRiseFall())
                        && to_rf->matches(arc->toEdge()->asRiseFall())
                        && arc->role() == role
                        && (cond.empty()
                            || arc->set()->sdfCond() == cond)) {
                      unsetAnnotatedDelay(edge, arc, mode, min_max);
                      matched = true;
                    }
              }
              if (!matched)
                report_->error(2530, "unset_assigned_check no check arcs "
                               "found between from/to pins.");
            }
          }
        }
    }
  }
}

bool
Sta::unsetAnnotatedDelay(Vertex *from_vertex,
                         Vertex *to_vertex,
                         const RiseFallBoth *to_rf,
                         const Mode *mode,
                         const MinMaxAll *min_max)
{
  ensureGraph();
  bool matched = false;
  VertexOutEdgeIterator edge_iter(from_vertex, graph_);
  while (edge_iter.hasNext()) {
    Edge *edge = edge_iter.next();
    if (edge->to(graph_) == to_vertex
        && !edge->role()->isTimingCheck())
      for (TimingArc *arc : edge->timingArcSet()->arcs())
        if (to_rf == RiseFallBoth::riseFall()
            || to_rf->matches(arc->toEdge()->asRiseFall())) {
          unsetAnnotatedDelay(edge, arc, mode, min_max);
          matched = true;
        }
  }
  return matched;
}

void
Sta::unsetAnnotatedDelay(Edge *edge,
                         TimingArc *arc,
                         const Mode *mode,
                         const MinMaxAll *min_max)
{
  ensureGraph();
  Vertex *from_vertex = edge->from(graph_);
  Vertex *to_vertex = edge->to(graph_);
  const Pin *from_pin = from_vertex->pin();
  const Pin *to_pin = to_vertex->pin();
  if (mode->sdc()->removeAnnotatedDelay(from_pin, to_pin, arc, min_max)) {
    bool annotated = false;
    for (Mode *check_mode : modes_) {
      if (check_mode->sdc()->hasAnnotatedDelay(from_pin, to_pin,
                                               edge->timingArcSet()))
        annotated = true;
    }
    edge->setDelayAnnotated(annotated);
    for (const MinMax *mm : min_max->range()) {
      for (Scene *scene : scenes()) {
        if (scene->mode() == mode)
          graph_->setArcDelayAnnotated(edge, arc,
                                       scene->dcalcAnalysisPtIndex(mm),
                                       false);
      }
    }
    if (edge->isWire()) {
      graph_delay_calc_->delayInvalid(from_vertex);
      graph_delay_calc_->delayInvalid(to_vertex);
    }
    else
      graph_delay_calc_->delayInvalid(to_vertex);
    if (edge->role()->isTimingCheck())
      search_->requiredInvalid(to_vertex);
    else {
      search_->arrivalInvalid(to_vertex);
      search_->requiredInvalid(from_vertex);
    }
  }
}

////////////////////////////////////////////////////////////////

void
Sta::setAnnotatedSlew(const Pin *pin,
                      const Mode *mode,
                      const MinMaxAll *min_max,
                      const RiseFallBoth *rf,
                      float slew)
{
  ensureGraph();
  mode->sdc()->setAnnotatedSlew(pin, rf, min_max, slew);
  graph_->verticesApply(pin, [this, mode, min_max, rf, slew](Vertex *vertex) {
    vertex->setSlewAnnotated(true);
    for (const Scene *scene : mode->scenes()) {
      for (const MinMax *mm : min_max->range()) {
        DcalcAPIndex ap_index = scene->dcalcAnalysisPtIndex(mm);
        for (const RiseFall *rf1 : rf->range())
          graph_->setSlew(vertex, rf1, ap_index, slew);
      }
    }
    delaysInvalidFrom(vertex);
  });
}

void
Sta::unsetAnnotatedSlew(const Pin *pin,
                        const Mode *mode,
                        const MinMaxAll *min_max,
                        const RiseFallBoth *rf)
{
  ensureGraph();
  mode->sdc()->removeAnnotatedSlew(pin, rf, min_max);
  // The driver has to be recomputed to restore the load's slew.
  bool annotated = false;
  for (Mode *check_mode : modes_) {
    if (check_mode->sdc()->hasAnnotatedSlew(pin))
      annotated = true;
  }
  graph_->verticesApply(pin, [this, annotated](Vertex *vertex) {
    vertex->setSlewAnnotated(annotated);
    if (vertex->isDriver(network_) || vertex->isRoot())
      graph_delay_calc_->delayInvalid(vertex);
    else
      delaysInvalidFromFanin(vertex);
  });
}

void
Sta::writeSdf(std::string_view filename,
              const Scene *scene,
              char divider,
              bool include_typ,
              int digits,
              bool gzip,
              bool no_timestamp,
              bool no_version)
{
  findDelays();
  sta::writeSdf(filename, scene, divider, include_typ, digits, gzip, no_timestamp,
                no_version, this);
}

void
Sta::removeDelaySlewAnnotations()
{
  for (Mode *mode : modes_)
    mode->sdc()->removeDelaySlewAnnotations();
  if (graph_) {
    graph_->removeDelaySlewAnnotations();
    delaysInvalid();
  }
}

LogicValue
Sta::simLogicValue(const Pin *pin,
                   const Mode *mode)
{
  ensureGraph();
  Sim *sim = mode->sim();
  sim->ensureConstantsPropagated();
  return sim->simValue(pin);
}

////////////////////////////////////////////////////////////////

// These constants are mode/sdc independent.

void
Sta::findLogicConstants()
{
  ensureGraph();
  // Sdc independent constants so any mode should return the same values.
  Sim *sim = cmd_mode_->sim();
  sim->findLogicConstants();
}

void
Sta::clearLogicConstants()
{
  Sim *sim = cmd_mode_->sim();
  sim->clear();
}

////////////////////////////////////////////////////////////////

void
Sta::setPortExtPinCap(const Port *port,
                      const RiseFallBoth *rf,
                      const MinMaxAll *min_max,
                      float cap,
                      Sdc *sdc)
{
  for (const RiseFall *rf1 : rf->range()) {
    for (const MinMax *mm : min_max->range())
      sdc->setPortExtPinCap(port, rf1, mm, cap);
  }
  delaysInvalidFromFanin(port);
}

void
Sta::portExtCaps(const Port *port,
                 const MinMax *min_max,
                 const Sdc *sdc,
                 float &pin_cap,
                 float &wire_cap,
                 int &fanout)
{
  bool pin_exists = false;
  bool wire_exists = false;
  bool fanout_exists = false;
  pin_cap = min_max->initValue();
  wire_cap = min_max->initValue();
  fanout = min_max->initValueInt();
  for (const RiseFall *rf : RiseFall::range()) {
    float pin_cap1, wire_cap1;
    int fanout1;
    bool pin_exists1, wire_exists1, fanout_exists1;
    sdc->portExtCap(port, rf, min_max, pin_cap1, pin_exists1, wire_cap1,
                    wire_exists1, fanout1, fanout_exists1);
    if (pin_exists1) {
      pin_cap = min_max->minMax(pin_cap, pin_cap1);
      pin_exists = true;
    }
    if (wire_exists1) {
      wire_cap = min_max->minMax(wire_cap, wire_cap1);
      wire_exists = true;
    }
    if (fanout_exists1) {
      fanout = min_max->minMax(fanout, fanout1);
      fanout_exists = true;
    }
  }
  if (!pin_exists)
    pin_cap = 0.0;
  if (!wire_exists)
    wire_cap = 0.0;
  if (!fanout_exists)
    fanout = 0;
}

void
Sta::setPortExtWireCap(const Port *port,
                       const RiseFallBoth *rf,
                       const MinMaxAll *min_max,
                       float cap,
                       Sdc *sdc)
{
  for (const RiseFall *rf1 : rf->range()) {
    for (const MinMax *mm : min_max->range())
      sdc->setPortExtWireCap(port, rf1, mm, cap);
  }
  delaysInvalidFromFanin(port);
}

void
Sta::removeNetLoadCaps(Sdc *sdc) const
{
  sdc->removeNetLoadCaps();
  delaysInvalid();
}

void
Sta::setPortExtFanout(const Port *port,
                      int fanout,
                      const MinMaxAll *min_max,
                      Sdc *sdc)
{
  for (const MinMax *mm : min_max->range())
    sdc->setPortExtFanout(port, mm, fanout);
  delaysInvalidFromFanin(port);
}

void
Sta::setNetWireCap(const Net *net,
                   bool subtract_pin_cap,
                   const MinMaxAll *min_max,
                   float cap,
                   Sdc *sdc)
{
  for (const MinMax *mm : min_max->range())
    sdc->setNetWireCap(net, subtract_pin_cap, mm, cap);
  delaysInvalidFromFanin(net);
}

void
Sta::connectedCap(const Pin *drvr_pin,
                  const RiseFall *rf,
                  const Scene *scene,
                  const MinMax *min_max,
                  float &pin_cap,
                  float &wire_cap) const
{
  graph_delay_calc_->loadCap(drvr_pin, rf, scene, min_max, pin_cap, wire_cap);
}

void
Sta::connectedCap(const Net *net,
                  Scene *scene,
                  const MinMax *min_max,
                  float &pin_cap,
                  float &wire_cap) const
{
  const Pin *drvr_pin = findNetParasiticDrvrPin(net);
  if (drvr_pin) {
    pin_cap = min_max->initValue();
    wire_cap = min_max->initValue();
    for (const Scene *scene : makeSceneSeq(scene)) {
      for (const RiseFall *rf : RiseFall::range()) {
        float pin_cap1, wire_cap1;
        connectedCap(drvr_pin, rf, scene, min_max, pin_cap1, wire_cap1);
        pin_cap = min_max->minMax(pin_cap, pin_cap1);
        wire_cap = min_max->minMax(wire_cap, wire_cap1);
      }
    }
  }
  else {
    pin_cap = 0.0;
    wire_cap = 0.0;
  }
}

float
Sta::capacitance(const LibertyPort *port,
                 Scene *scene,
                 const MinMax *min_max)
{
  float cap = min_max->initValue();
  for (const Scene *scene : makeSceneSeq(scene)) {
    const Sdc *sdc = scene->sdc();
    OperatingConditions *op_cond = operatingConditions(min_max, sdc);
    const LibertyPort *scene_port = port->scenePort(scene, min_max);
    for (const RiseFall *rf : RiseFall::range())
      cap = min_max->minMax(cap,
                            scene_port->capacitance(rf, min_max, op_cond, op_cond));
  }
  return cap;
}

// Look for a driver to find a parasitic if the net has one.
// Settle for a load pin if there are no drivers.
const Pin *
Sta::findNetParasiticDrvrPin(const Net *net) const
{
  const Pin *load_pin = nullptr;
  NetConnectedPinIterator *pin_iter = network_->connectedPinIterator(net);
  while (pin_iter->hasNext()) {
    const Pin *pin = pin_iter->next();
    if (network_->isDriver(pin)) {
      delete pin_iter;
      return pin;
    }
    if (network_->isLoad(pin))
      load_pin = pin;
  }
  delete pin_iter;
  return load_pin;
}

void
Sta::setResistance(const Net *net,
                   const MinMaxAll *min_max,
                   float res,
                   Sdc *sdc)
{
  sdc->setResistance(net, min_max, res);
}

////////////////////////////////////////////////////////////////

bool
Sta::readSpef(std::string_view name,
              std::string_view filename,
              Instance *instance,
              Scene *scene,
              const MinMaxAll *min_max,
              bool pin_cap_included,
              bool keep_coupling_caps,
              float coupling_cap_factor,
              bool reduce,
              bool replace)
{
  ensureLibLinked();
  Parasitics *parasitics = nullptr;
  // Use -name to distinguish rel 2.7 args for compatibility.
  if (name.empty()) {
    std::string spef_name = "default";
    if (scene || min_max != MinMaxAll::minMax()) {
      if (scene)
        spef_name = scene->name();
      if (min_max != MinMaxAll::minMax()) {
        spef_name += '_';
        spef_name += min_max->to_string();
      }
      parasitics = makeConcreteParasitics(spef_name, filename);
    }
    else
      parasitics = findParasitics(spef_name);
    if (scene)
      scene->setParasitics(parasitics, min_max);
    else {
      parasitics = findParasitics(spef_name);
      for (Scene *scene : scenes_)
        scene->setParasitics(parasitics, min_max);
    }
  }
  else {
    parasitics = findParasitics(std::string(name));
    if (parasitics == nullptr)
      parasitics = makeConcreteParasitics(name, filename);
  }

  bool success = readSpefFile(filename, instance, pin_cap_included,
                              keep_coupling_caps, coupling_cap_factor, reduce,
                              replace, scene, min_max, parasitics, this);
  delaysInvalid();
  return success;
}

Parasitics *
Sta::findParasitics(const std::string &name)
{
  return findKey(parasitics_name_map_, name);
}

void
Sta::reportParasiticAnnotation(const std::string &spef_name,
                               bool report_unannotated)
{
  ensureLibLinked();
  ensureGraph();
  Parasitics *parasitics = nullptr;
  if (!spef_name.empty()) {
    parasitics = findParasitics(spef_name);
    if (parasitics == nullptr)
      report_->error(1560, "spef {} not found.", spef_name);
  }
  else
    parasitics = cmd_scene_->parasitics(MinMax::max());
  if (parasitics)
    sta::reportParasiticAnnotation(parasitics, report_unannotated, cmd_scene_, this);
}

void
Sta::findPiElmore(Pin *drvr_pin,
                  const RiseFall *rf,
                  const MinMax *min_max,
                  float &c2,
                  float &rpi,
                  float &c1,
                  bool &exists) const
{
  Scene *scene = cmd_scene_;
  const Parasitics *parasitics = scene->parasitics(min_max);
  Parasitic *pi_elmore = parasitics->findPiElmore(drvr_pin, rf, min_max);
  if (pi_elmore) {
    parasitics->piModel(pi_elmore, c2, rpi, c1);
    exists = true;
  }
  else
    exists = false;
}

void
Sta::makePiElmore(Pin *drvr_pin,
                  const RiseFall *rf,
                  const MinMaxAll *min_max,
                  float c2,
                  float rpi,
                  float c1)
{
  const Scene *scene = cmd_scene_;
  for (const MinMax *mm : min_max->range()) {
    Parasitics *parasitics = scene->parasitics(mm);
    parasitics->makePiElmore(drvr_pin, rf, mm, c2, rpi, c1);
  }
  delaysInvalidFrom(drvr_pin);
}

void
Sta::findElmore(Pin *drvr_pin,
                Pin *load_pin,
                const RiseFall *rf,
                const MinMax *min_max,
                float &elmore,
                bool &exists) const
{
  Scene *scene = cmd_scene_;
  const Parasitics *parasitics = scene->parasitics(min_max);
  Parasitic *pi_elmore = parasitics->findPiElmore(drvr_pin, rf, min_max);
  if (pi_elmore)
    parasitics->findElmore(pi_elmore, load_pin, elmore, exists);
  else
    exists = false;
}

void
Sta::setElmore(Pin *drvr_pin,
               Pin *load_pin,
               const RiseFall *rf,
               const MinMaxAll *min_max,
               float elmore)
{
  const Scene *scene = cmd_scene_;
  for (const MinMax *mm : min_max->range()) {
    Parasitics *parasitics = scene->parasitics(mm);
    Parasitic *pi_elmore = parasitics->findPiElmore(drvr_pin, rf, mm);
    if (pi_elmore)
      parasitics->setElmore(pi_elmore, load_pin, elmore);
  }
  delaysInvalidFrom(drvr_pin);
}

void
Sta::deleteParasitics()
{
  Parasitics *parasitics_default = findParasitics("default");
  for (auto &[name, parasitics] : parasitics_name_map_) {
    if (parasitics != parasitics_default)
      delete parasitics;
  }
  parasitics_name_map_.clear();

  parasitics_name_map_[parasitics_default->name()] = parasitics_default;
  parasitics_default->clear();

  for (Scene *scene : scenes_)
    scene->setParasitics(parasitics_default, MinMaxAll::minMax());

  delaysInvalid();
}

Parasitics *
Sta::makeConcreteParasitics(std::string_view name,
                            std::string_view filename)
{
  // Free the prior entry to avoid leaking it on overwrite.
  std::string key(name);
  auto it = parasitics_name_map_.find(key);
  if (it != parasitics_name_map_.end()) {
    delete it->second;
    parasitics_name_map_.erase(it);
  }
  Parasitics *parasitics = new ConcreteParasitics(name, filename, this);
  parasitics_name_map_[key] = parasitics;
  return parasitics;
}

Parasitic *
Sta::makeParasiticNetwork(const Net *net,
                          bool includes_pin_caps,
                          const Scene *scene,
                          const MinMax *min_max)
{
  Parasitics *parasitics = scene->parasitics(min_max);
  Parasitic *parasitic = parasitics->makeParasiticNetwork(net, includes_pin_caps);
  delaysInvalidFromFanin(net);
  return parasitic;
}

////////////////////////////////////////////////////////////////
//
// Network edit commands.
//
// This implementation calls Sta before/after methods to
// update the Sta components.
// A different implementation may let the network edits
// call the before/after methods implicitly so these functions
// should not (Verific).
//
////////////////////////////////////////////////////////////////

NetworkEdit *
Sta::networkCmdEdit()
{
  return dynamic_cast<NetworkEdit *>(cmd_network_);
}

Instance *
Sta::makeInstance(const char *name,
                  LibertyCell *cell,
                  Instance *parent)
{
  NetworkEdit *network = networkCmdEdit();
  Instance *inst = network->makeInstance(cell, name, parent);
  network->makePins(inst);
  makeInstanceAfter(inst);
  return inst;
}

void
Sta::deleteInstance(Instance *inst)
{
  NetworkEdit *network = networkCmdEdit();
  deleteInstanceBefore(inst);
  network->deleteInstance(inst);
}

void
Sta::replaceCell(Instance *inst,
                 LibertyCell *to_lib_cell)
{
  Cell *to_cell = network_->cell(to_lib_cell);
  replaceCell(inst, to_cell, to_lib_cell);
}

void
Sta::replaceCell(Instance *inst,
                 Cell *to_cell)
{
  LibertyCell *to_lib_cell = network_->libertyCell(to_cell);
  replaceCell(inst, to_cell, to_lib_cell);
}

void
Sta::replaceCell(Instance *inst,
                 Cell *to_cell,
                 LibertyCell *to_lib_cell)
{
  NetworkEdit *network = networkCmdEdit();
  LibertyCell *from_lib_cell = network->libertyCell(inst);
  if (sta::equivCellsArcs(from_lib_cell, to_lib_cell)) {
    // Replace celll optimized for less disruption to graph
    // when ports and timing arcs are equivalent.
    replaceEquivCellBefore(inst, to_lib_cell);
    network->replaceCell(inst, to_cell);
    replaceEquivCellAfter(inst);
  }
  else {
    replaceCellBefore(inst, to_lib_cell);
    network->replaceCell(inst, to_cell);
    replaceCellAfter(inst);
  }
}

// Move set_disable_timing on graph edges to the edges between the
// pins that map_pin maps their ends to. Pins that do not move map
// to themselves. Edges without a matching edge are dropped.
static bool
moveDisabledEdges(Sdc *sdc,
                  Graph *graph,
                  bool wire_edges,
                  const std::function<const Pin* (const Pin *pin)> &map_pin)
{
  EdgeSeq edges;
  for (Edge *edge : *sdc->disabledEdges()) {
    const Pin *from = edge->from(graph)->pin();
    const Pin *to = edge->to(graph)->pin();
    if (edge->role()->isWire() == wire_edges
        && (map_pin(from) != from || map_pin(to) != to))
      edges.push_back(edge);
  }
  for (Edge *edge : edges) {
    sdc->removeDisable(edge);
    const Pin *from = map_pin(edge->from(graph)->pin());
    const Pin *to = map_pin(edge->to(graph)->pin());
    Vertex *from_vertex = from ? graph->pinDrvrVertex(from) : nullptr;
    Vertex *to_vertex = to ? graph->pinLoadVertex(to) : nullptr;
    if (from_vertex && to_vertex) {
      VertexOutEdgeIterator edge_iter(from_vertex, graph);
      while (edge_iter.hasNext()) {
        Edge *to_edge = edge_iter.next();
        if (to_edge->to(graph) == to_vertex
            && to_edge->role() == edge->role())
          sdc->disable(to_edge);
      }
    }
  }
  return !edges.empty();
}

static void
updateAnnotationFlags(const Pin *pin,
                      StaState *sta)
{
  Graph *graph = sta->graph();
  if (graph) {
    bool slew = false;
    for (Mode *mode : sta->modes()) {
      if (mode->sdc()->hasAnnotatedSlew(pin))
        slew = true;
    }
    graph->verticesApply(pin, [slew](Vertex *vertex) {
      vertex->setSlewAnnotated(slew);
    });
    auto update_edge = [sta](Edge *edge) {
      Graph *graph = sta->graph();
      bool delay = false;
      const Pin *from_pin = edge->from(graph)->pin();
      const Pin *to_pin = edge->to(graph)->pin();
      for (Mode *mode : sta->modes()) {
        if (mode->sdc()->hasAnnotatedDelay(from_pin, to_pin,
                                           edge->timingArcSet()))
          delay = true;
      }
      edge->setDelayAnnotated(delay);
    };
    graph->verticesApply(pin, [graph, &update_edge](Vertex *vertex) {
      VertexOutEdgeIterator out_iter(vertex, graph);
      while (out_iter.hasNext())
        update_edge(out_iter.next());
      VertexInEdgeIterator in_iter(vertex, graph);
      while (in_iter.hasNext())
        update_edge(in_iter.next());
    });
  }
}

// Wire edges to and from the pin move with the pin.
void
Sta::moveConstraints(const Pin *from,
                     const Pin *to)
{
  bool moved = false;
  for (Mode *mode : modes_) {
    Sdc *sdc = mode->sdc();
    moved |= sdc->moveConstraints(from, to);
    if (graph_)
      moved |= moveDisabledEdges(sdc, graph_, true,
                                 [from, to](const Pin *pin) {
                                   return pin == from ? to : pin;
                                 });
    // ---- OpenROAD fork: analysis_corner support (begin) ----
    for (const auto [corner, corner_sdc] : mode->cornerSdcs()) {
      moved |= corner_sdc->moveConstraints(from, to);
      if (graph_)
        moved |= moveDisabledEdges(corner_sdc, graph_, true,
                                   [from, to](const Pin *pin) {
                                     return pin == from ? to : pin;
                                   });
    }
    // ---- OpenROAD fork: analysis_corner support (end) ----
  }
  if (graph_) {
    updateAnnotationFlags(from, this);
    updateAnnotationFlags(to, this);
  }
  if (moved)
    constraintsMoved();
}

// Timing arc edges of the instance move to the arcs between the pins
// of to with the same port names.
void
Sta::moveConstraints(const Instance *from,
                     const Instance *to)
{
  auto map_pin = [this, from, to](const Pin *pin) {
    const Pin *to_pin = pin;
    if (network_->instance(pin) == from)
      to_pin = network_->findPin(to, network_->portName(pin));
    return to_pin;
  };
  bool moved = false;
  for (Mode *mode : modes_) {
    Sdc *sdc = mode->sdc();
    moved |= sdc->moveConstraints(from, to);
    if (graph_)
      moved |= moveDisabledEdges(sdc, graph_, false, map_pin);
    // ---- OpenROAD fork: analysis_corner support (begin) ----
    for (const auto [corner, corner_sdc] : mode->cornerSdcs()) {
      moved |= corner_sdc->moveConstraints(from, to);
      if (graph_)
        moved |= moveDisabledEdges(corner_sdc, graph_, false, map_pin);
    }
    // ---- OpenROAD fork: analysis_corner support (end) ----
  }
  if (moved)
    constraintsMoved();
}

void
Sta::moveConstraints(const Net *from,
                     const Net *to)
{
  bool moved = false;
  for (Mode *mode : modes_) {
    moved |= mode->sdc()->moveConstraints(from, to);
    // ---- OpenROAD fork: analysis_corner support (begin) ----
    for (const auto [corner, corner_sdc] : mode->cornerSdcs())
      moved |= corner_sdc->moveConstraints(from, to);
    // ---- OpenROAD fork: analysis_corner support (end) ----
  }
  if (moved)
    constraintsMoved();
}

void
Sta::constraintsMoved()
{
  for (Mode *mode : modes_) {
    mode->sim()->constantsInvalid();
    mode->clkNetwork()->clkPinsInvalid();
  }
  update_genclks_ = true;
  delaysInvalid();
  search_->arrivalsInvalid();
  power_->activitiesInvalid();
}

Net *
Sta::makeNet(const char *name,
             Instance *parent)
{
  NetworkEdit *network = networkCmdEdit();
  std::string escaped = escapeBrackets(name, network);
  if (network->findNet(parent, escaped)) {
    report_->warn(1557, "net {} already exists.", name);
    return nullptr;
  }
  else {
    Net *net = network->makeNet(escaped, parent);
    // Sta notification unnecessary.
    return net;
  }
}

void
Sta::deleteNet(Net *net)
{
  NetworkEdit *network = networkCmdEdit();
  deleteNetBefore(net);
  network->deleteNet(net);
}

void
Sta::connectPin(Instance *inst,
                Port *port,
                Net *net)
{
  NetworkEdit *network = networkCmdEdit();
  Pin *pin = network->connect(inst, port, net);
  connectPinAfter(pin);
}

void
Sta::connectPin(Instance *inst,
                LibertyPort *port,
                Net *net)
{
  NetworkEdit *network = networkCmdEdit();
  Pin *pin = network->connect(inst, port, net);
  connectPinAfter(pin);
}

void
Sta::disconnectPin(Pin *pin)
{
  NetworkEdit *network = networkCmdEdit();
  disconnectPinBefore(pin);
  network->disconnectPin(pin);
}

void
Sta::makePortPin(const char *port_name,
                 const PortDirection *dir)
{
  ensureLinked();
  NetworkReader *network = networkReader();
  if (network) {
    Instance *top_inst = network->topInstance();
    std::string escaped = escapeBrackets(port_name, network);
    Cell *top_cell = network->cell(top_inst);
    Port *port = network->makePort(top_cell, escaped);
    network->setDirection(port, dir);
    Pin *pin = network->makePin(top_inst, port, nullptr);
    makePortPinAfter(pin);
  }
}

////////////////////////////////////////////////////////////////
//
// Network edit before/after methods.
//
////////////////////////////////////////////////////////////////

void
Sta::makeInstanceAfter(const Instance *inst)
{
  debugPrint(debug_, "network_edit", 1, "make instance {}",
             sdc_network_->pathName(inst));
  if (graph_) {
    LibertyCell *lib_cell = network_->libertyCell(inst);
    if (lib_cell) {
      // Make vertices and internal instance edges.
      LibertyCellPortBitIterator port_iter(lib_cell);
      while (port_iter.hasNext()) {
        LibertyPort *lib_port = port_iter.next();
        Pin *pin = network_->findPin(inst, lib_port);
        if (pin) {
          Vertex *vertex, *bidir_drvr_vertex;
          graph_->makePinVertices(pin, vertex, bidir_drvr_vertex);
          if (vertex)
            search_->endpointInvalid(vertex);
          if (bidir_drvr_vertex)
            search_->endpointInvalid(bidir_drvr_vertex);
          for (auto &[name, parasitics] : parasitics_name_map_)
            parasitics->ensureParasitics(pin);
        }
      }
      graph_->makeInstanceEdges(inst);
      power_->powerInvalid();
    }
  }
}

void
Sta::makePortPinAfter(Pin *pin)
{
  if (graph_) {
    Vertex *vertex, *bidir_drvr_vertex;
    graph_->makePinVertices(pin, vertex, bidir_drvr_vertex);
    for (auto &[name, parasitics] : parasitics_name_map_)
      parasitics->ensureParasitics(pin);
  }
}

void
Sta::replaceEquivCellBefore(const Instance *inst,
                            const LibertyCell *to_cell)
{
  if (graph_) {
    InstancePinIterator *pin_iter = network_->pinIterator(inst);
    while (pin_iter->hasNext()) {
      Pin *pin = pin_iter->next();
      LibertyPort *port = network_->libertyPort(pin);
      if (port) {
        const PortDirection *dir = port->direction();
        Vertex *vertex = nullptr;
        if (dir->isAnyInput()) {
          vertex = graph_->pinLoadVertex(pin);
          if (vertex)
            replaceCellPinInvalidate(port, vertex, to_cell);
        }
        else if (dir->isAnyOutput()) {
          // Force delay calculation on output pins.
          vertex = graph_->pinDrvrVertex(pin);
          if (vertex)
            graph_delay_calc_->delayInvalid(vertex);
        }
        if (vertex) {
          // Replace the timing arc sets in the graph edges.
          VertexOutEdgeIterator edge_iter(vertex, graph_);
          while (edge_iter.hasNext()) {
            Edge *edge = edge_iter.next();
            if (!edge->isWire()) {
              TimingArcSet *from_set = edge->timingArcSet();
              // Find corresponding timing arc set.
              TimingArcSet *to_set = to_cell->findTimingArcSet(from_set);
              if (to_set)
                edge->setTimingArcSet(to_set);
              else
                report_->critical(1563, "corresponding timing arc set not found in equiv cells");
            }
          }
        }
      }
    }
    delete pin_iter;
  }
}

void
Sta::replaceEquivCellAfter(const Instance *inst)
{
  if (graph_) {
    InstancePinIterator *pin_iter = network_->pinIterator(inst);
    while (pin_iter->hasNext()) {
      Pin *pin = pin_iter->next();
      if (network_->direction(pin)->isAnyInput()) {
        for (auto [name, parasitics] : parasitics_name_map_)
          parasitics->loadPinCapacitanceChanged(pin);
      }
    }
    delete pin_iter;
    clk_skews_->clear();
    power_->powerInvalid();
  }
}

void
Sta::replaceCellPinInvalidate(const LibertyPort *from_port,
                              Vertex *vertex,
                              const LibertyCell *to_cell)
{
  LibertyPort *to_port = to_cell->findLibertyPort(from_port->name());
  if (to_port == nullptr
      || (!libertyPortCapsEqual(to_port, from_port)
          // If this is an ideal clock pin, do not invalidate
          // arrivals and delay calc on the clock pin driver.
          && !(to_port->isClock() && idealClockMode())))
    // Input port capacitance changed, so invalidate delay
    // calculation from input driver.
    delaysInvalidFromFanin(vertex);
  else
    delaysInvalidFrom(vertex);
}

bool
Sta::idealClockMode()
{
  for (Mode *mode : modes_) {
    Sdc *sdc = mode->sdc();
    for (Clock *clk : sdc->clocks()) {
      if (clk->isPropagated())
        return false;
    }
  }
  return true;
}

static bool
libertyPortCapsEqual(const LibertyPort *port1,
                     const LibertyPort *port2)
{
  return port1->capacitance(RiseFall::rise(), MinMax::min())
      == port2->capacitance(RiseFall::rise(), MinMax::min())
      && port1->capacitance(RiseFall::rise(), MinMax::max())
      == port2->capacitance(RiseFall::rise(), MinMax::max())
      && port1->capacitance(RiseFall::fall(), MinMax::min())
      == port2->capacitance(RiseFall::fall(), MinMax::min())
      && port1->capacitance(RiseFall::fall(), MinMax::max())
      == port2->capacitance(RiseFall::fall(), MinMax::max());
}

void
Sta::replaceCellBefore(const Instance *inst,
                       const LibertyCell *to_cell)
{
  if (graph_) {
    InstancePinIterator *pin_iter = network_->pinIterator(inst);
    while (pin_iter->hasNext()) {
      Pin *pin = pin_iter->next();
      LibertyPort *port = network_->libertyPort(pin);
      if (port) {
        const PortDirection *dir = port->direction();
        Vertex *vertex = nullptr;
        if (dir->isAnyInput()) {
          vertex = graph_->pinLoadVertex(pin);
          replaceCellPinInvalidate(port, vertex, to_cell);
        }
        else if (dir->isAnyOutput())
          // Force delay calculation on output pins.
          vertex = graph_->pinDrvrVertex(pin);
        if (vertex) {
          // Delete all graph edges between instance pins.
          VertexOutEdgeIterator edge_iter(vertex, graph_);
          while (edge_iter.hasNext()) {
            Edge *edge = edge_iter.next();
            if (!edge->isWire())
              deleteEdge(edge);
          }
        }
      }
    }
    delete pin_iter;
  }
}

void
Sta::replaceCellAfter(const Instance *inst)
{
  if (graph_) {
    graph_->makeInstanceEdges(inst);
    InstancePinIterator *pin_iter = network_->pinIterator(inst);
    while (pin_iter->hasNext()) {
      Pin *pin = pin_iter->next();
      for (const Mode *mode : modes_)
        mode->sim()->pinSetFuncAfter(pin);
      if (network_->direction(pin)->isAnyInput()) {
        for (auto [name, parasitics] : parasitics_name_map_)
          parasitics->loadPinCapacitanceChanged(pin);
      }
    }
    delete pin_iter;
  }
}

void
Sta::connectPinAfter(const Pin *pin)
{
  debugPrint(debug_, "network_edit", 1, "connect {} to {}",
             sdc_network_->pathName(pin),
             sdc_network_->pathName(network_->net(pin)));
  if (graph_) {
    if (network_->isHierarchical(pin)) {
      graph_->makeWireEdgesThruPin(pin);
      EdgesThruHierPinIterator edge_iter(pin, network_, graph_);
      while (edge_iter.hasNext()) {
        Edge *edge = edge_iter.next();
        if (edge->role()->isWire()) {
          connectDrvrPinAfter(edge->from(graph_));
          connectLoadPinAfter(edge->to(graph_));
        }
      }
    }
    else {
      Vertex *vertex, *bidir_drvr_vertex;
      graph_->pinVertices(pin, vertex, bidir_drvr_vertex);
      if (vertex) {
        search_->arrivalInvalid(vertex);
        search_->requiredInvalid(vertex);
        if (bidir_drvr_vertex) {
          search_->arrivalInvalid(bidir_drvr_vertex);
          search_->requiredInvalid(bidir_drvr_vertex);
        }

        // Make interconnect edges from/to pin.
        if (network_->isDriver(pin)) {
          graph_->makeWireEdgesFromPin(pin);
          connectDrvrPinAfter(bidir_drvr_vertex ? bidir_drvr_vertex : vertex);
        }
        // Note that a bidirect is both a driver and a load so this
        // is NOT an else clause for the above "if".
        if (network_->isLoad(pin)) {
          graph_->makeWireEdgesToPin(pin);
          connectLoadPinAfter(vertex);
        }
      }
    }
  }
  for (Mode *mode : modes_) {
    mode->sdc()->connectPinAfter(pin);
    mode->sim()->connectPinAfter(pin);
  }
  clk_skews_->clear();
  power_->powerInvalid();
}

void
Sta::connectDrvrPinAfter(Vertex *vertex)
{
  // Invalidate arrival at fanout vertices.
  VertexOutEdgeIterator edge_iter(vertex, graph_);
  while (edge_iter.hasNext()) {
    Edge *edge = edge_iter.next();
    Vertex *to_vertex = edge->to(graph_);
    search_->arrivalInvalid(to_vertex);
    search_->endpointInvalid(to_vertex);
    for (Mode *mode : modes_)
      mode->sdc()->clkHpinDisablesChanged(to_vertex->pin());
  }
  Pin *pin = vertex->pin();
  for (Mode *mode : modes_) {
    mode->sdc()->clkHpinDisablesChanged(pin);
    mode->clkNetwork()->connectPinAfter(pin);
  }
  graph_delay_calc_->delayInvalid(vertex);
  search_->requiredInvalid(vertex);
  search_->endpointInvalid(vertex);
  levelize_->relevelizeFrom(vertex);
}

void
Sta::connectLoadPinAfter(Vertex *vertex)
{
  // Invalidate delays and required at fanin vertices.
  VertexInEdgeIterator edge_iter(vertex, graph_);
  while (edge_iter.hasNext()) {
    Edge *edge = edge_iter.next();
    if (!edge->role()->isTimingCheck()) {
      Vertex *from_vertex = edge->from(graph_);
      graph_delay_calc_->delayInvalid(from_vertex);
      search_->requiredInvalid(from_vertex);
      levelize_->relevelizeFrom(from_vertex);
      for (Mode *mode : modes_)
        mode->sdc()->clkHpinDisablesChanged(from_vertex->pin());
    }
  }
  Pin *pin = vertex->pin();
  for (Mode *mode : modes_) {
    mode->sdc()->clkHpinDisablesChanged(pin);
    mode->clkNetwork()->connectPinAfter(pin);
  }
  graph_delay_calc_->delayInvalid(vertex);
  search_->arrivalInvalid(vertex);
  search_->endpointInvalid(vertex);
}

void
Sta::disconnectPinBefore(const Pin *pin)
{
  debugPrint(debug_, "network_edit", 1, "disconnect {} from {}",
             sdc_network_->pathName(pin),
             sdc_network_->pathName(network_->net(pin)));

  for (auto [name, parasitics] : parasitics_name_map_)
    parasitics->disconnectPinBefore(pin);
  bool is_hierarchical = network_->isHierarchical(pin);
  for (Mode *mode : modes_) {
    mode->sim()->disconnectPinBefore(pin);
    if (!is_hierarchical)
      mode->clkNetwork()->disconnectPinBefore(pin);
  }
  // OpenROAD fork: clear net-inherited SAIF/VCD activity on disconnected loads.
  power_->disconnectPinBefore(pin);

  if (graph_) {
    if (network_->isDriver(pin)) {
      Vertex *vertex = graph_->pinDrvrVertex(pin);
      // Delete wire edges from pin.
      if (vertex) {
        VertexOutEdgeIterator edge_iter(vertex, graph_);
        while (edge_iter.hasNext()) {
          Edge *edge = edge_iter.next();
          if (edge->role()->isWire())
            deleteEdge(edge);
        }
      }
    }
    if (network_->isLoad(pin)) {
      // Delete wire edges to pin.
      Vertex *vertex = graph_->pinLoadVertex(pin);
      if (vertex) {
        search_->disconnectVertexBefore(vertex);
        VertexInEdgeIterator edge_iter(vertex, graph_);
        while (edge_iter.hasNext()) {
          Edge *edge = edge_iter.next();
          if (edge->role()->isWire())
            deleteEdge(edge);
        }
      }
    }
    if (is_hierarchical) {
      // Delete wire edges thru pin.
      EdgesThruHierPinIterator edge_iter(pin, network_, graph_);
      while (edge_iter.hasNext()) {
        Edge *edge = edge_iter.next();
        if (edge->role()->isWire()) {
          deleteEdge(edge);
          const Pin *from_pin = edge->from(graph_)->pin();
          for (Mode *mode : modes_)
            mode->clkNetwork()->disconnectPinBefore(from_pin);
        }
      }
    }
    clk_skews_->clear();
    power_->powerInvalid();
  }
}

// Remove the edges of a vertex about to be deleted from
// set_disable_timing edge disables.
static void
removeDisabledEdges(Vertex *vertex,
                    Graph *graph,
                    const ModeSeq &modes)
{
  for (Mode *mode : modes) {
    Sdc *sdc = mode->sdc();
    if (sdc->disabledEdges()->empty())
      continue;
    VertexInEdgeIterator in_edge_iter(vertex, graph);
    while (in_edge_iter.hasNext())
      sdc->removeDisable(in_edge_iter.next());
    VertexOutEdgeIterator out_edge_iter(vertex, graph);
    while (out_edge_iter.hasNext())
      sdc->removeDisable(out_edge_iter.next());
  }
}

void
Sta::deleteEdge(Edge *edge)
{
  debugPrint(debug_, "network_edit", 2, "delete edge {} -> {}",
             edge->from(graph_)->name(sdc_network_),
             edge->to(graph_)->name(sdc_network_));
  Vertex *to = edge->to(graph_);
  if (!edge->role()->isTimingCheck()) {
    search_->deleteEdgeBefore(edge);
    graph_delay_calc_->delayInvalid(to);
    levelize_->relevelizeFrom(to);
    levelize_->deleteEdgeBefore(edge);
    for (Mode *mode : modes_)
      mode->sdc()->clkHpinDisablesChanged(edge->from(graph_)->pin());
  }
  for (Mode *mode : modes_)
    mode->sdc()->removeDisable(edge);
  graph_->deleteEdge(edge);
}

void
Sta::deleteNetBefore(const Net *net)
{
  debugPrint(debug_, "network_edit", 1, "delete net {}",
             sdc_network_->pathName(net));
  if (graph_) {
    NetConnectedPinIterator *pin_iter = network_->connectedPinIterator(net);
    while (pin_iter->hasNext()) {
      const Pin *pin = pin_iter->next();
      if (!network_->isHierarchical(pin)) {
        disconnectPinBefore(pin);
        // Delete wire edges on net pins.
        Vertex *vertex = graph_->pinDrvrVertex(pin);
        if (vertex) {
          VertexOutEdgeIterator edge_iter(vertex, graph_);
          while (edge_iter.hasNext()) {
            Edge *edge = edge_iter.next();
            if (edge->role()->isWire())
              deleteEdge(edge);
          }
        }
      }
    }
    delete pin_iter;
  }
  bool exceptions_deleted = false;
  for (Mode *mode : modes_) {
    exceptions_deleted |= mode->sdc()->deleteNetBefore(net);
    // ---- OpenROAD fork: analysis_corner support (begin) ----
    for (const auto [corner, corner_sdc] : mode->cornerSdcs())
      exceptions_deleted |= corner_sdc->deleteNetBefore(net);
    // ---- OpenROAD fork: analysis_corner support (end) ----
  }
  // Tags reference the deleted exceptions.
  if (exceptions_deleted)
    search_->arrivalsInvalid();
  for (auto [name, parasitics] : parasitics_name_map_)
    parasitics->deleteNetBefore(net);
  clk_skews_->clear();
  power_->powerInvalid();
}

void
Sta::deleteInstanceBefore(const Instance *inst)
{
  debugPrint(debug_, "network_edit", 1, "delete instance {}",
             sdc_network_->pathName(inst));
  if (network_->isLeaf(inst)) {
    deleteInstancePinsBefore(inst);
    deleteLeafInstanceBefore(inst);
  }
  else {
    // Delete hierarchical instance children.
    InstanceChildIterator *child_iter = network_->childIterator(inst);
    while (child_iter->hasNext()) {
      Instance *child = child_iter->next();
      deleteInstanceBefore(child);
    }
    delete child_iter;
  }
}

void
Sta::deleteLeafInstanceBefore(const Instance *inst)
{
  bool exceptions_deleted = false;
  for (Mode *mode : modes_) {
    mode->sim()->deleteInstanceBefore(inst);
    exceptions_deleted |= mode->sdc()->deleteInstanceBefore(inst);
    // ---- OpenROAD fork: analysis_corner support (begin) ----
    for (const auto [corner, corner_sdc] : mode->cornerSdcs())
      exceptions_deleted |= corner_sdc->deleteInstanceBefore(inst);
    // ---- OpenROAD fork: analysis_corner support (end) ----
  }
  // Tags reference the deleted exceptions.
  if (exceptions_deleted)
    search_->arrivalsInvalid();
  clk_skews_->clear();
  power_->powerInvalid();
}

void
Sta::deleteInstancePinsBefore(const Instance *inst)
{
  InstancePinIterator *pin_iter = network_->pinIterator(inst);
  while (pin_iter->hasNext()) {
    Pin *pin = pin_iter->next();
    deletePinBefore(pin);
  }
  delete pin_iter;
}

void
Sta::deletePinBefore(const Pin *pin)
{
  if (graph_) {
    debugPrint(debug_, "network_edit", 1, "delete pin {}",
               sdc_network_->pathName(pin));
    if (network_->isLoad(pin)) {
      Vertex *vertex = graph_->pinLoadVertex(pin);
      if (vertex) {
        levelize_->deleteVertexBefore(vertex);
        graph_delay_calc_->deleteVertexBefore(vertex);
        search_->deleteVertexBefore(vertex);

        VertexInEdgeIterator in_edge_iter(vertex, graph_);
        while (in_edge_iter.hasNext()) {
          Edge *edge = in_edge_iter.next();
          if (edge->role()->isWire()) {
            Vertex *from = edge->from(graph_);
            // Only notify to_vertex (from_vertex will be deleted).
            search_->requiredInvalid(from);
          }
          levelize_->deleteEdgeBefore(edge);
        }
        // Deletes edges to/from vertex also.
        removeDisabledEdges(vertex, graph_, modes_);
        graph_->deleteVertex(vertex);
      }
    }
    if (network_->isDriver(pin)) {
      Vertex *vertex = graph_->pinDrvrVertex(pin);
      if (vertex) {
        levelize_->deleteVertexBefore(vertex);
        graph_delay_calc_->deleteVertexBefore(vertex);
        search_->deleteVertexBefore(vertex);

        VertexOutEdgeIterator edge_iter(vertex, graph_);
        while (edge_iter.hasNext()) {
          Edge *edge = edge_iter.next();
          if (edge->role()->isWire()) {
            // Only notify to vertex (from will be deleted).
            Vertex *to = edge->to(graph_);
            search_->arrivalInvalid(to);
            graph_delay_calc_->delayInvalid(to);
            levelize_->relevelizeFrom(to);
          }
          levelize_->deleteEdgeBefore(edge);
        }
        // Deletes edges to/from vertex also.
        removeDisabledEdges(vertex, graph_, modes_);
        graph_->deleteVertex(vertex);
      }
    }
    if (network_->direction(pin) == PortDirection::internal()) {
      // Internal pins are not loads or drivers.
      Vertex *vertex = graph_->pinLoadVertex(pin);
      if (vertex) {
        levelize_->deleteVertexBefore(vertex);
        graph_delay_calc_->deleteVertexBefore(vertex);
        search_->deleteVertexBefore(vertex);
        removeDisabledEdges(vertex, graph_, modes_);
        graph_->deleteVertex(vertex);
      }
    }
  }
  deletePinConstraintsBefore(pin);
}

// Delete the SDC constraints on the pin in every mode.
void
Sta::deletePinConstraintsBefore(const Pin *pin)
{
  bool port_delay_deleted = false;
  bool exceptions_deleted = false;
  bool constant_deleted = false;
  bool clk_deleted = false;
  for (const Mode *mode : modes_) {
    port_delay_deleted |= mode->sdc()->hasPortDelays(pin);
    // Generated clocks sourced from the pin are removed.
    clk_deleted |= std::ranges::any_of(mode->sdc()->clocks(),
                                       [pin](const Clock *clk) {
                                         return clk->srcPin() == pin;
                                       });
    bool has_logic_value = mode->sdc()->hasLogicValue(pin);
    exceptions_deleted |= mode->sdc()->deletePinBefore(pin);
    // ---- OpenROAD fork: analysis_corner support (begin) ----
    for (const auto [corner, corner_sdc] : mode->cornerSdcs())
      exceptions_deleted |= corner_sdc->deletePinBefore(pin);
    // ---- OpenROAD fork: analysis_corner support (end) ----
    mode->sim()->deletePinBefore(pin);
    // Constants propagated from the pin's case/logic value are stale.
    if (has_logic_value)
      mode->sim()->constantsInvalid();
    constant_deleted |= has_logic_value;
    mode->clkNetwork()->deletePinBefore(pin);
  }
  // Constants disable edges, so invalidate all delays as in removeCaseAnalysis.
  if (constant_deleted)
    delaysInvalid();
  power_->deletePinBefore(pin);
  // Tags on pins downstream from input delays reference the input delay,
  // and tags reference exceptions.
  if (port_delay_deleted || exceptions_deleted)
    search_->arrivalsInvalid();
  if (clk_deleted) {
    for (const Mode *mode : modes_)
      mode->clkNetwork()->clkPinsInvalid();
    update_genclks_ = true;
    power_->activitiesInvalid();
  }
}

void
Sta::delaysInvalidFrom(const Port *port)
{
  if (graph_) {
    Instance *top_inst = network_->topInstance();
    Pin *pin = network_->findPin(top_inst, port);
    delaysInvalidFrom(pin);
  }
}

void
Sta::delaysInvalidFrom(const Instance *inst)
{
  if (graph_) {
    InstancePinIterator *pin_iter = network_->pinIterator(inst);
    while (pin_iter->hasNext()) {
      Pin *pin = pin_iter->next();
      delaysInvalidFrom(pin);
    }
    delete pin_iter;
  }
}

void
Sta::delaysInvalidFrom(const Pin *pin)
{
  if (graph_) {
    graph_->verticesApply(pin, [this] (Vertex *vertex) {
      delaysInvalidFrom(vertex);
    });
  }
}

void
Sta::delaysInvalidFrom(Vertex *vertex)
{
  search_->arrivalInvalid(vertex);
  search_->requiredInvalid(vertex);
  graph_delay_calc_->delayInvalid(vertex);
}

void
Sta::delaysInvalidFromFanin(const Port *port)
{
  if (graph_) {
    Instance *top_inst = network_->topInstance();
    Pin *pin = network_->findPin(top_inst, port);
    graph_->verticesApply(pin, [this] (Vertex *vertex) {
      delaysInvalidFromFanin(vertex);
    });
  }
}

void
Sta::delaysInvalidFromFanin(const Pin *pin)
{
  if (graph_) {
    graph_->verticesApply(pin, [this] (Vertex *vertex) {
      delaysInvalidFromFanin(vertex);
    });
  }
}

void
Sta::delaysInvalidFromFanin(const Net *net)
{
  if (graph_) {
    NetConnectedPinIterator *pin_iter = network_->connectedPinIterator(net);
    while (pin_iter->hasNext()) {
      const Pin *pin = pin_iter->next();
      if (!network_->isHierarchical(pin)) {
        graph_->verticesApply(pin, [this] (Vertex *vertex) {
          delaysInvalidFrom(vertex);
        });
      }
    }
    delete pin_iter;
  }
}

void
Sta::delaysInvalidFromFanin(Vertex *vertex)
{
  VertexInEdgeIterator edge_iter(vertex, graph_);
  while (edge_iter.hasNext()) {
    Edge *edge = edge_iter.next();
    if (edge->isWire()) {
      Vertex *from_vertex = edge->from(graph_);
      delaysInvalidFrom(from_vertex);
      search_->requiredInvalid(from_vertex);
    }
  }
}

////////////////////////////////////////////////////////////////

ClockSet
Sta::clocks(const Pin *pin,
            const Mode *mode)
{
  ensureClkArrivals();
  return search_->clocks(pin, mode);
}

ClockSet
Sta::clockDomains(const Pin *pin,
                  const Mode *mode)
{
  searchPreamble();
  Vertex *vertex = graph_->pinLoadVertex(pin);
  search_->findArrivals(vertex->level());
  return search_->clockDomains(pin, mode);
}

////////////////////////////////////////////////////////////////

InstanceSet
Sta::findRegisterInstances(ClockSet *clks,
                           const RiseFallBoth *clk_rf,
                           bool registers,
                           bool latches,
                           const Mode *mode)
{
  findRegisterPreamble(mode);
  return findRegInstances(clks, clk_rf, registers, latches, mode, this);
}

PinSet
Sta::findRegisterDataPins(ClockSet *clks,
                          const RiseFallBoth *clk_rf,
                          bool registers,
                          bool latches,
                          const Mode *mode)
{
  findRegisterPreamble(mode);
  return findRegDataPins(clks, clk_rf, registers, latches, mode, this);
}

PinSet
Sta::findRegisterClkPins(ClockSet *clks,
                         const RiseFallBoth *clk_rf,
                         bool registers,
                         bool latches,
                         const Mode *mode)
{
  findRegisterPreamble(mode);
  return findRegClkPins(clks, clk_rf, registers, latches, mode, this);
}

PinSet
Sta::findRegisterAsyncPins(ClockSet *clks,
                           const RiseFallBoth *clk_rf,
                           bool registers,
                           bool latches,
                           const Mode *mode)
{
  findRegisterPreamble(mode);
  return findRegAsyncPins(clks, clk_rf, registers, latches, mode, this);
}

PinSet
Sta::findRegisterOutputPins(ClockSet *clks,
                            const RiseFallBoth *clk_rf,
                            bool registers,
                            bool latches,
                            const Mode *mode)
{
  findRegisterPreamble(mode);
  return findRegOutputPins(clks, clk_rf, registers, latches, mode, this);
}

void
Sta::findRegisterPreamble(const Mode *mode)
{
  ensureLibLinked();
  ensureGraph();
  mode->sim()->ensureConstantsPropagated();
}

////////////////////////////////////////////////////////////////

class FanInOutSrchPred : public SearchPred
{
public:
  FanInOutSrchPred(bool thru_disabled,
                   bool thru_constants,
                   const StaState *sta);
  bool searchFrom(const Vertex *from_vertex,
                  const Mode *mode) const override;
  bool searchThru(Edge *edge,
                  const Mode *mode) const override;
  bool searchTo(const Vertex *to_vertex,
                const Mode *mode) const override;

protected:
  bool crossesHierarchy(Edge *edge);
  virtual bool searchThruRole(Edge *edge) const;

  bool thru_disabled_;
  bool thru_constants_;
  const StaState *sta_;
};

FanInOutSrchPred::FanInOutSrchPred(bool thru_disabled,
                                   bool thru_constants,
                                   const StaState *sta) :
  SearchPred(sta),
  thru_disabled_(thru_disabled),
  thru_constants_(thru_constants),
  sta_(sta)
{
}

bool
FanInOutSrchPred::searchFrom(const Vertex *from_vertex,
                             const Mode *mode) const
{
  const Pin *from_pin = from_vertex->pin();
  const Sdc *sdc = mode->sdc();
  return (thru_disabled_ || !sdc->isDisabledConstraint(from_pin))
      && (thru_constants_ || !mode->sim()->isConstant(from_vertex));
}

bool
FanInOutSrchPred::searchThru(Edge *edge,
                             const Mode *mode) const
{
  const Sdc *sdc = mode->sdc();
  const Sim *sim = mode->sim();
  return searchThruRole(edge)
      && (thru_disabled_
          || !(sdc->isDisabledConstraint(edge)
               || sim->isDisabledCond(edge)
               || sta_->isDisabledCondDefault(edge)
               || sta_->isDisabledBidirectInstPath(edge)))
      && (thru_constants_ || sim->simTimingSense(edge) != TimingSense::none);
}

bool
FanInOutSrchPred::searchThruRole(Edge *edge) const
{
  const TimingRole *role = edge->role();
  return role == TimingRole::wire() || role == TimingRole::combinational()
      || role == TimingRole::tristateEnable()
      || role == TimingRole::tristateDisable();
}

bool
FanInOutSrchPred::crossesHierarchy(Edge *edge)
{
  Network *network = sta_->network();
  Graph *graph = sta_->graph();
  Vertex *from = edge->from(graph);
  Vertex *to = edge->to(graph);
  Instance *from_inst = network->instance(from->pin());
  Instance *to_inst = network->instance(to->pin());
  return network->parent(from_inst) != network->parent(to_inst);
}

bool
FanInOutSrchPred::searchTo(const Vertex *to_vertex,
                           const Mode *mode) const
{
  const Pin *to_pin = to_vertex->pin();
  const Sdc *sdc = mode->sdc();
  return (thru_disabled_ || !sdc->isDisabledConstraint(to_pin))
      && (thru_constants_ || !mode->sim()->isConstant(to_vertex));
}

class FaninSrchPred : public FanInOutSrchPred
{
public:
  FaninSrchPred(bool thru_disabled,
                bool thru_constants,
                const StaState *sta);

protected:
  bool searchThruRole(Edge *edge) const override;
};

FaninSrchPred::FaninSrchPred(bool thru_disabled,
                             bool thru_constants,
                             const StaState *sta) :
  FanInOutSrchPred(thru_disabled,
                   thru_constants,
                   sta)
{
}

bool
FaninSrchPred::searchThruRole(Edge *edge) const
{
  const TimingRole *role = edge->role();
  return role == TimingRole::wire() || role == TimingRole::combinational()
      || role == TimingRole::tristateEnable()
      || role == TimingRole::tristateDisable() || role == TimingRole::regClkToQ()
      || role == TimingRole::latchEnToQ();
}

PinSet
Sta::findFaninPins(PinSeq *to,
                   bool flat,
                   bool startpoints_only,
                   int inst_levels,
                   int pin_levels,
                   bool thru_disabled,
                   bool thru_constants,
                   const Mode *mode)
{
  ensureGraph();
  ensureLevelized();
  mode->sim()->ensureConstantsPropagated();
  PinSet fanin(network_);
  FaninSrchPred pred(thru_disabled, thru_constants, this);
  for (const Pin *pin : *to) {
    if (network_->isHierarchical(pin)) {
      EdgesThruHierPinIterator edge_iter(pin, network_, graph_);
      while (edge_iter.hasNext()) {
        Edge *edge = edge_iter.next();
        findFaninPins(edge->from(graph_), flat, startpoints_only, inst_levels,
                      pin_levels, fanin, pred, mode);
      }
    }
    else {
      Vertex *vertex = graph_->pinLoadVertex(pin);
      findFaninPins(vertex, flat, startpoints_only, inst_levels, pin_levels, fanin,
                    pred, mode);
    }
  }
  return fanin;
}

void
Sta::findFaninPins(Vertex *vertex,
                   bool flat,
                   bool startpoints_only,
                   int inst_levels,
                   int pin_levels,
                   PinSet &fanin,
                   SearchPred &pred,
                   const Mode *mode)
{
  VertexSet visited(graph_);
  findFaninPins(vertex, flat, inst_levels, pin_levels, visited, &pred, 0, 0, mode);
  for (Vertex *visited_vertex : visited) {
    Pin *visited_pin = visited_vertex->pin();
    if (!startpoints_only || network_->isRegClkPin(visited_pin)
        || !hasFanin(visited_vertex, &pred, graph_, mode))
      fanin.insert(visited_pin);
  }
}

void
Sta::findFaninPins(Vertex *to,
                   bool flat,
                   int inst_levels,
                   int pin_levels,
                   VertexSet &visited,
                   SearchPred *pred,
                   int inst_level,
                   int pin_level,
                   const Mode *mode)
{
  debugPrint(debug_, "fanin", 1, "{}", to->to_string(this));
  if (!visited.contains(to)) {
    visited.insert(to);
    Pin *to_pin = to->pin();
    bool is_reg_clk_pin = network_->isRegClkPin(to_pin);
    if (!is_reg_clk_pin && (inst_levels <= 0 || inst_level < inst_levels)
        && (pin_levels <= 0 || pin_level < pin_levels) && pred->searchTo(to, mode)) {
      VertexInEdgeIterator edge_iter(to, graph_);
      while (edge_iter.hasNext()) {
        Edge *edge = edge_iter.next();
        Vertex *from_vertex = edge->from(graph_);
        if (pred->searchThru(edge, mode) && (flat || !crossesHierarchy(edge))
            && pred->searchFrom(from_vertex, mode)) {
          findFaninPins(from_vertex, flat, inst_levels, pin_levels, visited, pred,
                        edge->role()->isWire() ? inst_level : inst_level + 1,
                        pin_level + 1, mode);
        }
      }
    }
  }
}

InstanceSet
Sta::findFaninInstances(PinSeq *to,
                        bool flat,
                        bool startpoints_only,
                        int inst_levels,
                        int pin_levels,
                        bool thru_disabled,
                        bool thru_constants,
                        const Mode *mode)
{
  PinSet pins = findFaninPins(to, flat, startpoints_only, inst_levels, pin_levels,
                              thru_disabled, thru_constants, mode);
  return pinInstances(pins, network_);
}

PinSet
Sta::findFanoutPins(PinSeq *from,
                    bool flat,
                    bool endpoints_only,
                    int inst_levels,
                    int pin_levels,
                    bool thru_disabled,
                    bool thru_constants,
                    const Mode *mode)
{
  ensureGraph();
  ensureLevelized();
  mode->sim()->ensureConstantsPropagated();
  PinSet fanout(network_);
  FanInOutSrchPred pred(thru_disabled, thru_constants, this);
  for (const Pin *pin : *from) {
    if (network_->isHierarchical(pin)) {
      EdgesThruHierPinIterator edge_iter(pin, network_, graph_);
      while (edge_iter.hasNext()) {
        Edge *edge = edge_iter.next();
        findFanoutPins(edge->to(graph_), flat, endpoints_only, inst_levels,
                       pin_levels, fanout, pred, mode);
      }
    }
    else {
      Vertex *vertex = graph_->pinDrvrVertex(pin);
      findFanoutPins(vertex, flat, endpoints_only, inst_levels, pin_levels, fanout,
                     pred, mode);
    }
  }
  return fanout;
}

void
Sta::findFanoutPins(Vertex *vertex,
                    bool flat,
                    bool endpoints_only,
                    int inst_levels,
                    int pin_levels,
                    PinSet &fanout,
                    SearchPred &pred,
                    const Mode *mode)
{
  VertexSet visited(graph_);
  findFanoutPins(vertex, flat, inst_levels, pin_levels, visited, &pred, 0, 0, mode);
  for (Vertex *visited_vertex : visited) {
    Pin *visited_pin = visited_vertex->pin();
    if (!endpoints_only || search_->isEndpoint(visited_vertex, &pred, mode))
      fanout.insert(visited_pin);
  }
}

// DFS to support level limits.
void
Sta::findFanoutPins(Vertex *from,
                    bool flat,
                    int inst_levels,
                    int pin_levels,
                    VertexSet &visited,
                    SearchPred *pred,
                    int inst_level,
                    int pin_level,
                    const Mode *mode)
{
  debugPrint(debug_, "fanout", 1, "{}", from->to_string(this));
  if (!visited.contains(from)) {
    visited.insert(from);
    if (!search_->isEndpoint(from, pred, mode)
        && (inst_levels <= 0 || inst_level < inst_levels)
        && (pin_levels <= 0 || pin_level < pin_levels)
        && pred->searchFrom(from, mode)) {
      VertexOutEdgeIterator edge_iter(from, graph_);
      while (edge_iter.hasNext()) {
        Edge *edge = edge_iter.next();
        Vertex *to_vertex = edge->to(graph_);
        if (pred->searchThru(edge, mode) && (flat || !crossesHierarchy(edge))
            && pred->searchTo(to_vertex, mode)) {
          findFanoutPins(to_vertex, flat, inst_levels, pin_levels, visited, pred,
                         edge->role()->isWire() ? inst_level : inst_level + 1,
                         pin_level + 1, mode);
        }
      }
    }
  }
}

InstanceSet
Sta::findFanoutInstances(PinSeq *from,
                         bool flat,
                         bool endpoints_only,
                         int inst_levels,
                         int pin_levels,
                         bool thru_disabled,
                         bool thru_constants,
                         const Mode *mode)
{
  PinSet pins = findFanoutPins(from, flat, endpoints_only, inst_levels, pin_levels,
                               thru_disabled, thru_constants, mode);
  return pinInstances(pins, network_);
}

static InstanceSet
pinInstances(PinSet &pins,
             const Network *network)
{
  InstanceSet insts(network);
  for (const Pin *pin : pins)
    insts.insert(network->instance(pin));
  return insts;
}

bool
Sta::crossesHierarchy(Edge *edge) const
{
  Vertex *from = edge->from(graph_);
  Vertex *to = edge->to(graph_);
  const Pin *from_pin = from->pin();
  Instance *from_inst = network_->instance(from_pin);
  Instance *to_inst = network_->instance(to->pin());
  Instance *from_parent, *to_parent;
  // Treat input/output port pins as "inside".
  if (network_->isTopInstance(from_inst))
    from_parent = from_inst;
  else
    from_parent = network_->parent(from_inst);
  if (network_->isTopInstance(to_inst))
    to_parent = to_inst;
  else
    to_parent = network_->parent(to_inst);
  return from_parent != to_parent;
}

////////////////////////////////////////////////////////////////

static Slew
instMaxSlew(const Instance *inst,
            Sta *sta)
{
  Network *network = sta->network();
  Graph *graph = sta->graph();
  Slew max_slew = 0.0;
  InstancePinIterator *pin_iter = network->pinIterator(inst);
  while (pin_iter->hasNext()) {
    Pin *pin = pin_iter->next();
    if (network->isDriver(pin)) {
      Vertex *vertex = graph->pinDrvrVertex(pin);
      Slew slew =
          sta->slew(vertex, RiseFallBoth::riseFall(), sta->scenes(), MinMax::max());
      if (delayGreater(slew, max_slew, sta))
        max_slew = slew;
    }
  }
  delete pin_iter;
  return max_slew;
}

InstanceSeq
Sta::slowDrivers(int count)
{
  findDelays();
  InstanceSeq insts = network_->leafInstances();
  sort(insts, [this](const Instance *inst1, const Instance *inst2) {
    return delayGreater(instMaxSlew(inst1, this), instMaxSlew(inst2, this), this);
  });
  insts.resize(count);
  return insts;
}

////////////////////////////////////////////////////////////////

void
Sta::reportSlewChecks(const Net *net,
                      size_t max_count,
                      bool violators,
                      bool verbose,
                      const SceneSeq &scenes,
                      const MinMax *min_max)
{
  checkSlewsPreamble();
  SlewCheckSeq &checks =
      check_slews_->check(net, max_count, violators, scenes, min_max);
  if (!checks.empty()) {
    report_->report("{} slew", min_max->to_string());
    report_->report("");

    if (!verbose)
      report_path_->reportLimitShortHeader(report_path_->fieldSlew());
    for (SlewCheck &check : checks) {
      if (verbose)
        report_path_->reportLimitVerbose(report_path_->fieldSlew(),
                                         check.pin(), check.edge(),
                                         delayAsFloat(check.slew(), min_max, this),
                                         check.limit(), check.slack(),
                                         check.scene(), min_max);
      else
        report_path_->reportLimitShort(report_path_->fieldSlew(), check.pin(),
                                       delayAsFloat(check.slew(), min_max, this),
                                       check.limit(), check.slack());
    }
    report_->report("");
  }
}

void
Sta::checkSlewsPreamble()
{
  ensureLevelized();
  bool have_clk_slew_limits = false;
  for (Mode *mode : modes_) {
    if (mode->sdc()->haveClkSlewLimits())
      have_clk_slew_limits = true;
    mode->clkNetwork()->ensureClkNetwork();
  }
  if (have_clk_slew_limits)
    // Arrivals are needed to know pin clock domains.
    updateTiming(false);
  else
    findDelays();
  if (check_slews_ == nullptr)
    makeCheckSlews();
}

void
Sta::checkSlew(const Pin *pin,
               const SceneSeq &scenes,
               const MinMax *min_max,
               bool check_clks,
               // Return values.
               Slew &slew,
               float &limit,
               float &slack,
               const RiseFall *&rf,
               const Scene *&scene)
{
  check_slews_->check(pin, scenes, min_max, check_clks, slew, limit, slack, rf,
                      scene);
}

size_t
Sta::maxSlewViolationCount()
{
  checkSlewsPreamble();
  return check_slews_->check(nullptr, 1, true, scenes_, MinMax::max()).size();
}

void
Sta::maxSlewCheck(  // Return values.
    const Pin *&pin,
    Slew &slew,
    float &slack,
    float &limit)
{
  checkSlewsPreamble();
  SlewCheckSeq &checks =
      check_slews_->check(nullptr, 1, false, scenes_, MinMax::max());
  if (!checks.empty()) {
    SlewCheck &check = checks[0];
    pin = check.pin();
    slew = check.slew();
    slack = check.slack();
    limit = check.limit();
  }
  else {
    pin = nullptr;
    slew = 0.0;
    slack = INF;
  }
}

void
Sta::findSlewLimit(const LibertyPort *port,
                   const Scene *scene,
                   const MinMax *min_max,
                   // Return values.
                   float &limit,
                   bool &exists)
{
  if (check_slews_ == nullptr)
    makeCheckSlews();
  check_slews_->findLimit(port, scene, min_max, limit, exists);
}

////////////////////////////////////////////////////////////////'

void
Sta::reportFanoutChecks(const Net *net,
                        size_t max_count,
                        bool violators,
                        bool verbose,
                        const SceneSeq &scenes,
                        const MinMax *min_max)
{
  checkFanoutPreamble();
  const ModeSeq modes = Scene::modesSorted(scenes);
  FanoutCheckSeq &checks =
      check_fanouts_->check(net, max_count, violators, modes, min_max);
  if (!checks.empty()) {
    report_->report("{} fanout", min_max->to_string());
    report_->report("");

    if (!verbose)
      report_path_->reportLimitShortHeader(report_path_->fieldFanout());

    for (const FanoutCheck &check : checks) {
      if (verbose)
        report_path_->reportLimitVerbose(report_path_->fieldFanout(), check.pin(),
                                         nullptr, check.fanout(), check.limit(),
                                         check.slack(), nullptr, min_max);
      else
        report_path_->reportLimitShort(report_path_->fieldFanout(), check.pin(),
                                       check.fanout(), check.limit(), check.slack());
    }
    report_->report("");
  }
}

void
Sta::checkFanoutPreamble()
{
  if (check_fanouts_ == nullptr)
    makeCheckFanouts();
  ensureLevelized();
  for (Mode *mode : modes_) {
    mode->sim()->ensureConstantsPropagated();
    mode->clkNetwork()->ensureClkNetwork();
  }
}

size_t
Sta::fanoutViolationCount(const MinMax *min_max,
                          const ModeSeq &modes)
{
  checkFanoutPreamble();
  FanoutCheckSeq &checks = check_fanouts_->check(nullptr, 0, true, modes, min_max);
  return checks.size();
}

void
Sta::checkFanout(const Pin *pin,
                 const Mode *mode,
                 const MinMax *min_max,
                 // Return values.
                 float &fanout,
                 float &limit,
                 float &slack)
{
  FanoutCheck check = check_fanouts_->check(pin, mode, min_max);
  fanout = check.fanout();
  limit = check.limit();
  slack = check.slack();
}

void
Sta::maxFanoutMinSlackPin(const ModeSeq &modes,
                          // Return values.
                          const Pin *&pin,
                          float &fanout,
                          float &limit,
                          float &slack,
                          const Mode *&mode)
{
  checkFanoutPreamble();
  FanoutCheckSeq &checks =
      check_fanouts_->check(nullptr, 1, false, modes, MinMax::max());
  if (!checks.empty()) {
    FanoutCheck &check = checks[0];
    pin = check.pin();
    fanout = check.fanout();
    limit = check.limit();
    slack = check.slack();
    mode = check.mode();
  }
  else {
    pin = nullptr;
    fanout = 0;
    limit = INF;
    slack = INF;
    mode = nullptr;
  }
}

////////////////////////////////////////////////////////////////'

void
Sta::reportCapacitanceChecks(const Net *net,
                             size_t max_count,
                             bool violators,
                             bool verbose,
                             const SceneSeq &scenes,
                             const MinMax *min_max)
{
  checkCapacitancesPreamble(scenes);
  CapacitanceCheckSeq &checks =
      check_capacitances_->check(net, max_count, violators, scenes, min_max);
  if (!checks.empty()) {
    report_->report("{} capacitance", min_max->to_string());
    report_->report("");

    if (!verbose)
      report_path_->reportLimitShortHeader(report_path_->fieldCapacitance());
    for (CapacitanceCheck &check : checks) {
      if (verbose)
        report_path_->reportLimitVerbose(report_path_->fieldCapacitance(),
                                         check.pin(), check.rf(),
                                         check.capacitance(), check.limit(),
                                         check.slack(), check.scene(), min_max);
      else
        report_path_->reportLimitShort(report_path_->fieldCapacitance(), check.pin(),
                                       check.capacitance(), check.limit(),
                                       check.slack());
      report_->report("");
    }
  }
}

void
Sta::checkCapacitancesPreamble(const SceneSeq &scenes)
{
  ensureLevelized();
  if (check_capacitances_ == nullptr)
    makeCheckCapacitances();
  for (Mode *mode : Scene::modes(scenes)) {
    mode->sim()->ensureConstantsPropagated();
    mode->clkNetwork()->ensureClkNetwork();
  }
}

void
Sta::checkCapacitance(const Pin *pin,
                      const SceneSeq &scenes,
                      const MinMax *min_max,
                      // Return values.
                      float &capacitance,
                      float &limit,
                      float &slack,
                      const RiseFall *&rf,
                      const Scene *&scene)
{
  CapacitanceCheck check = check_capacitances_->check(pin, scenes, min_max);
  capacitance = check.capacitance();
  limit = check.limit();
  slack = check.slack();
  rf = check.rf();
  scene = check.scene();
}

size_t
Sta::maxCapacitanceViolationCount()
{
  checkCapacitancesPreamble(scenes_);
  return check_capacitances_->check(nullptr, 1, true, scenes_, MinMax::max()).size();
}

void
Sta::maxCapacitanceCheck(  // Return values.
    const Pin *&pin,
    float &capacitance,
    float &slack,
    float &limit)
{
  checkCapacitancesPreamble(scenes_);
  CapacitanceCheckSeq &checks =
      check_capacitances_->check(nullptr, 1, false, scenes_, MinMax::max());
  pin = nullptr;
  capacitance = 0.0;
  slack = INF;
  limit = INF;
  if (!checks.empty()) {
    const CapacitanceCheck &check = checks[0];
    pin = check.pin();
    capacitance = check.capacitance();
    limit = check.limit();
    slack = check.slack();
  }
}

////////////////////////////////////////////////////////////////

void
Sta::reportMinPulseWidthChecks(const Net *net,
                               size_t max_count,
                               bool violators,
                               bool verbose,
                               const SceneSeq &scenes)
{
  ensureClkArrivals();
  if (check_min_pulse_widths_ == nullptr)
    makeCheckMinPulseWidths();
  MinPulseWidthCheckSeq &checks =
      check_min_pulse_widths_->check(net, max_count, violators, scenes);
  report_path_->reportMpwChecks(checks, verbose);
}

////////////////////////////////////////////////////////////////

void
Sta::reportMinPeriodChecks(const Net *net,
                           size_t max_count,
                           bool violators,
                           bool verbose,
                           const SceneSeq &scenes)
{
  // Need clk arrivals to know what clks arrive at the clk tree endpoints.
  ensureClkArrivals();
  if (check_min_periods_ == nullptr)
    makeCheckMinPeriods();
  MinPeriodCheckSeq &checks =
      check_min_periods_->check(net, max_count, violators, scenes);
  report_path_->reportChecks(checks, verbose);
}

////////////////////////////////////////////////////////////////

void
Sta::reportMaxSkewChecks(const Net *net,
                         size_t max_count,
                         bool violators,
                         bool verbose,
                         const SceneSeq &scenes)
{
  maxSkewPreamble();
  MaxSkewCheckSeq &checks =
      check_max_skews_->check(net, max_count, violators, scenes);
  report_path_->reportChecks(checks, verbose);
}

void
Sta::maxSkewPreamble()
{
  ensureClkArrivals();
  if (check_max_skews_ == nullptr)
    makeCheckMaxSkews();
}

////////////////////////////////////////////////////////////////

void
Sta::makeEquivCells(LibertyLibrarySeq *equiv_libs,
                    LibertyLibrarySeq *map_libs)
{
  delete equiv_cells_;
  equiv_cells_ = new EquivCells(equiv_libs, map_libs);
}

LibertyCellSeq *
Sta::equivCells(LibertyCell *cell)
{
  if (equiv_cells_)
    return equiv_cells_->equivs(cell);
  else
    return nullptr;
}

////////////////////////////////////////////////////////////////

void
Sta::writeTimingModel(std::string_view lib_name,
                      std::string_view cell_name,
                      std::string_view filename,
                      const Scene *scene)
{
  ensureLibLinked();
  ensureGraph();
  LibertyLibrary *library = makeTimingModel(lib_name, cell_name,
                                            filename, scene, this);
  if (filename.ends_with(".blib"))
    writeLibertyBinary(library, std::string(filename).c_str(), this);
  else
    writeLiberty(library, std::string(filename).c_str(), this);
}

////////////////////////////////////////////////////////////////

void
Sta::reportPowerDesign(const Scene *scene,
                       int digits)
{
  powerPreamble(scene);
  power_->reportDesign(scene, digits);
}

void
Sta::reportPowerInsts(const InstanceSeq &insts,
                      const Scene *scene,
                      int digits)
{
  powerPreamble(scene);
  power_->reportInsts(insts, scene, digits);
}

void
Sta::reportPowerHighestInsts(size_t count,
                             const Scene *scene,
                             int digits)
{
  powerPreamble(scene);
  power_->reportHighestInsts(count, scene, digits);
}

void
Sta::reportPowerDesignJson(const Scene *scene,
                           int digits)
{
  powerPreamble(scene);
  power_->reportDesignJson(scene, digits);
}

void
Sta::reportPowerInstsJson(const InstanceSeq &insts,
                          const Scene *scene,
                          int digits)
{
  powerPreamble(scene);
  power_->reportInstsJson(insts, scene, digits);
}

void
Sta::powerPreamble(const Scene *scene)
{
  ensureLibLinked();
  // Use arrivals to find clocking info.
  searchPreamble();
  search_->findAllArrivals();
  if (scene)
    scene->mode()->clkNetwork()->ensureClkNetwork();
  else {
    for (Mode *mode : modes_)
      mode->clkNetwork()->ensureClkNetwork();
  }
}

void
Sta::power(const Scene *scene,
           // Return values.
           PowerResult &total,
           PowerResult &sequential,
           PowerResult &combinational,
           PowerResult &clock,
           PowerResult &macro,
           PowerResult &pad)
{
  powerPreamble(scene);
  power_->power(scene, total, sequential, combinational, clock, macro, pad);
}

PowerResult
Sta::power(const Instance *inst,
           const Scene *scene)
{
  powerPreamble(scene);
  return power_->power(inst, scene);
}

PwrActivity
Sta::activity(const Pin *pin,
              const Scene *scene)
{
  powerPreamble(scene);
  return power_->pinActivity(pin, scene);
}

////////////////////////////////////////////////////////////////

void
Sta::annotateNoiseDelays(float min_coupling_sum_ratio,
                         float min_coupling_ratio,
                         const SceneSeq &scenes,
                         const MinMaxAll *min_max)
{
  if (libraryHasCcsModels()) {
    noiseDelayPreamble();
    delay_noise_->annotateNoiseDelays(min_coupling_sum_ratio,
                                      min_coupling_ratio, scenes, min_max);
  }
}

void
Sta::reportNoiseDelays(size_t max_count,
                       const RiseFallBoth *drvr_rf,
                       float min_coupling_sum_ratio,
                       float min_coupling_ratio,
                       const Scene *scene,
                       const MinMaxAll *min_max,
                       int digits)
{
  if (libraryHasCcsModels()) {
    noiseDelayPreamble();
    delay_noise_->reportNoiseDelays(max_count, drvr_rf, min_coupling_sum_ratio,
                                    min_coupling_ratio, scene, min_max, digits);
  }
}
 
void
Sta::reportNoiseDelays(const Net *net,
                       const RiseFallBoth *drvr_rf,
                       float min_coupling_ratio,
                       const Scene *scene,
                       const MinMaxAll *min_max,
                       int digits)
{
  if (libraryHasCcsModels()) {
    delay_noise_->removeNoiseAnnotations();
    noiseDelayPreamble();
    delay_noise_->reportNoiseDelays(net, drvr_rf, min_coupling_ratio, scene,
                                    min_max, digits);
  }
}

void
Sta::reportNoiseDelays(ArcDcalcArgSeq gates,
                       const Scene *scene,
                       const MinMax *min_max,
                       int digits)
{
  if (libraryHasCcsModels()) {
    noiseDelayPreamble();
    delay_noise_->reportNoiseDelays(gates, scene, min_max, digits);
  }
}

void
Sta::reportVictimNets(float min_coupling_ratio,
                      const Scene *scene,
                      const MinMax *min_max)
{
  // No delay calc or arrival dependence.
  if (libraryHasCcsModels())
    delay_noise_->reportVictimNets(min_coupling_ratio, scene, min_max);
}

void
Sta::reportAggressors(const Net *victim,
                      float min_coupling_ratio,
                      const Scene *scene,
                      const MinMax *min_max)
{
  // Non-noise delays necessary for arrivals to find timing window overlap.
  delay_noise_->removeNoiseAnnotations();
  noiseDelayPreamble();
  delay_noise_->reportAggressors(victim, min_coupling_ratio, scene, min_max);
}

void
Sta::writeNoiseDelayCase(const Net *net,
                         const RiseFall *drvr_rf,
                         std::string_view file_basename,
                         float min_coupling_sum_ratio,
                         float min_coupling_ratio,
                         bool no_timestamp,
                         const Scene *scene,
                         const MinMax *min_max)
{
  noiseDelayPreamble();
  delay_noise_->writeCaseFiles(net, drvr_rf, file_basename,
                               min_coupling_sum_ratio,
                               min_coupling_ratio, no_timestamp,
                               scene, min_max);
}

void
Sta::noiseDelayPreamble()
{
  // Arrivals required to filter aggressors.
  searchPreamble();
  search_->findArrivals();
}

bool
Sta::libraryHasCcsModels() const
{
  LibertyLibraryIterator *lib_iter = network_->libertyLibraryIterator();
  while (lib_iter->hasNext()) {
    LibertyLibrary *lib = lib_iter->next();
    if (lib->hasCcsModels()) {
      delete lib_iter;
      return true;
    }
  }
  delete lib_iter;
  report_->warn(1579, "No liberty CCS models found.");
  return false;
}

// External api for tcl debug.
ArcDcalcArgSeq
Sta::makeDcalcArgs(const Net *net,
                   const RiseFall *drvr_rf,
                   float min_coupling_ratio,
                   const Scene *scene,
                   const MinMax *min_max)
{
  noiseDelayPreamble();
  return delay_noise_->makeDcalcArgs(net, drvr_rf, min_coupling_ratio,
                                     scene, min_max);
}

////////////////////////////////////////////////////////////////

void
Sta::writePathSpice(const Path *path,
                    std::string_view spice_filename,
                    std::string_view subckt_filename,
                    const StringSeq &lib_subckt_filenames,
                    std::string_view model_filename,
                    std::string_view power_name,
                    std::string_view gnd_name,
                    CircuitSim ckt_sim)
{
  ensureLibLinked();
  sta::writePathSpice(path, spice_filename, subckt_filename, lib_subckt_filenames,
                      model_filename, power_name, gnd_name, ckt_sim, this);
}

void
Sta::writeGateSpice(ArcDcalcArgSeq &gates,
                    const char *spice_filename,
                    const char *subckt_filename,
                    const StringSeq &lib_subckt_filenames,
                    const char *model_filename,
                    const char *power_name,
                    const char *gnd_name,
                    CircuitSim ckt_sim,
                    const Scene *scene,
                    const MinMax *min_max)
{
  if (!gates.empty()) {
    ensureGraph();
    findDelays();
    sta::writeGateSpice(gates, spice_filename, subckt_filename,
                        lib_subckt_filenames, model_filename,
                        power_name, gnd_name, ckt_sim, scene,
                        min_max, this);
  }
}

void
Sta::writeGateGnuplot(ArcDcalcArgSeq &gates,
                      const PinSet &plot_pins,
                      std::string_view spice_waveform_filename,
                      std::string_view gnuplot_filename,
                      std::string_view gnuplot_csv_filename,
                      const Scene *scene,
                      const MinMax *min_max)
{
  ensureGraph();
  findDelays();
  sta::writeGateGnuplot(gates, plot_pins, spice_waveform_filename,
                        gnuplot_filename, gnuplot_csv_filename,
                        scene, min_max, this);
}

void
Sta::writePathGnuplot(const Path *path,
                      const PinSet &plot_pins,
                      std::string_view spice_waveform_filename,
                      std::string_view gnuplot_filename,
                      std::string_view gnuplot_csv_filename)
{
  ensureGraph();
  findDelays();
  sta::writePathGnuplot(path, plot_pins, spice_waveform_filename,
                        gnuplot_filename, gnuplot_csv_filename, this);
}

////////////////////////////////////////////////////////////////

void
Sta::ensureClkNetwork(const Mode *mode)
{
  ensureLevelized();
  mode->clkNetwork()->ensureClkNetwork();
}

bool
Sta::isClock(const Pin *pin,
             const Mode *mode)
{
  ensureClkNetwork(mode);
  return mode->clkNetwork()->isClock(pin);
}

bool
Sta::isClock(const Net *net,
             const Mode *mode)
{
  ensureClkNetwork(mode);
  return mode->clkNetwork()->isClock(net);
}

bool
Sta::isIdealClock(const Pin *pin,
                  const Mode *mode)
{
  ensureClkNetwork(mode);
  return mode->clkNetwork()->isIdealClock(pin);
}

bool
Sta::isPropagatedClock(const Pin *pin,
                       const Mode *mode)
{
  return mode->clkNetwork()->isPropagatedClock(pin);
}

const PinSet *
Sta::pins(const Clock *clk,
          const Mode *mode)
{
  ensureClkNetwork(mode);
  return mode->clkNetwork()->pins(clk);
}

void
Sta::clkPinsInvalid(const Mode *mode)
{
  ensureClkNetwork(mode);
  mode->clkNetwork()->clkPinsInvalid();
}

}  // namespace sta
