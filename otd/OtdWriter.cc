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

#include "otd/OtdWriter.hh"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_map>

#include "AnalysisCorner.hh"
#include "ClkNetwork.hh"
#include "Clock.hh"
#include "Error.hh"
#include "Format.hh"
#include "Fuzzy.hh"
#include "Graph.hh"
#include "GraphDelayCalc.hh"
#include "InputDrive.hh"
#include "Liberty.hh"
#include "Mode.hh"
#include "Network.hh"
#include "OtdOptions.hh"
#include "Path.hh"
#include "PortDirection.hh"
#include "RiseFallMinMaxDelay.hh"
#include "Scene.hh"
#include "Sdc.hh"
#include "Search.hh"
#include "SearchPred.hh"
#include "StaConfig.hh"
#include "TimingArc.hh"
#include "TimingRole.hh"
#include "Units.hh"
#include "Zlib.hh"
#include "search/Sim.hh"
#include "search/Tag.hh"

namespace sta {

namespace {

// The specification defines this field guide. See otd/NOTICE.
constexpr char field_guide[] =
  "# OTD 1 field guide. Brackets enclose optional fields.\n"
  "# otd version\n"
  "# design name\n"
  "# time_unit seconds_per_unit\n"
  "# cap_unit farads_per_unit\n"
  "# res_unit ohms_per_unit\n"
  "# slew_thresholds low_pct high_pct\n"
  "# clock name period rise_edge fall_edge [key=value ...]\n"
  "# n net role [key=value ...]\n"
  "# i instance (- for top-level ports)\n"
  "# p pin role [key=value ...]\n"
  "# w launch_clock launch_edge role rise_early rise_late fall_early fall_late"
  " rise_slew_min rise_slew_max fall_slew_min fall_slew_max [key=value ...]\n"
  "# a output_edge input_pin input_edge delay [tags=list] [output_arrival=time]"
  " [key=value ...]\n"
  "# end net_count pin_count window_count\n"
  "# Roles: c clock, d data, u unconstrained, z constant. Edges: r rise, f fall.\n"
  "# On w, - marks an absent launch clock, launch edge, or transition value.\n"
  "# Clock indices start at 0. Arrivals, slews, and delays use time_unit.\n"
  "# Common object attrs: clocks (indices), load, value, drive_rise, drive_fall.\n"
  "# Window attrs include rise_res, fall_res, rise_slack, and fall_slack.\n"
  "# A range uses min:max or one value for both bounds.\n"
  "# Arc tags min_delay and max_delay describe the extrema for the output edge.\n";

char
edgeName(size_t index)
{
  return index == RiseFall::riseIndex() ? 'r' : 'f';
}

using ClockIndices = std::unordered_map<const Clock*, int>;

struct WindowKey
{
  int clock;
  size_t edge;
  char role;
  auto operator<=>(const WindowKey &) const = default;
};

WindowKey
windowKey(const Tag *tag,
          const ClockIndices &indices)
{
  const ClockEdge *edge = tag->clkEdge();
  auto index = edge ? indices.find(edge->clock()) : indices.end();
  const char role = tag->isClock() ? 'c' : 'd';
  if (index == indices.end())
    return {-1, 0, role};
  return {index->second, edge->transition()->index(), role};
}

struct Window
{
  RiseFallMinMaxDelay arrivals;
  RiseFallMinMaxDelay slews;
  RiseFallMinMaxDelay slacks;
  std::array<std::array<bool, MinMax::index_count>, RiseFall::index_count>
    slack_checks{};
};

using Windows = std::map<WindowKey, Window>;
using Domains = std::set<int>;
using OutputStream = std::remove_pointer_t<gzFile>;

bool
validDelay(const Delay &value,
           const StaState *sta)
{
  return !delayInf(value, sta) && std::isfinite(delayAsFloat(value));
}

using Bounds = std::array<std::optional<float>, MinMax::index_count>;
using EdgeBounds = std::array<Bounds, RiseFall::index_count>;

void
includeValue(float value,
             Bounds &bounds)
{
  if (std::isfinite(value)) {
    auto &[low, high] = bounds;
    low = low ? std::min(*low, value) : value;
    high = high ? std::max(*high, value) : value;
  }
}

Bounds
orderedBounds(const RiseFallMinMaxDelay &values,
               const RiseFall *rf)
{
  Bounds bounds;
  for (const MinMax *min_max : MinMax::range()) {
    Delay value;
    bool exists;
    values.value(rf, min_max, value, exists);
    if (exists)
      bounds[min_max->index()] = delayAsFloat(value);
  }
  auto &[early, late] = bounds;
  if (early && late && *early > *late)
    std::swap(early, late);
  return bounds;
}

bool
samePvt(const Pvt *min,
        const Pvt *max)
{
  return min == max
    || (min && max && min->process() == max->process()
        && min->voltage() == max->voltage()
        && min->temperature() == max->temperature());
}

struct ArcObservation
{
  std::string input_pin;
  size_t input_edge;
  float delay;
  float arrival;

  auto identity() const;
};

auto
ArcObservation::identity() const
{
  return std::tie(input_pin, input_edge, delay);
}

using ArcExtrema = std::array<std::optional<ArcObservation>, MinMax::index_count>;
using WindowArcs = std::array<ArcExtrema, RiseFall::index_count>;

class OtdArcVisitor : public PathVisitor
{
public:
  OtdArcVisitor(const Scene *scene,
                const ClockIndices &indices,
                const Windows &windows,
                const StaState *sta);
  VertexVisitor *copy() const override;
  void visit(Vertex *vertex) override;
  const WindowArcs *arcs(const WindowKey &key) const;

private:
  bool visitEdge(const Pin *from_pin,
                 Vertex *from_vertex,
                 Edge *edge,
                 const Pin *to_pin,
                 Vertex *to_vertex) override;
  bool visitFromToPath(const Pin *from_pin,
                       Vertex *,
                       const RiseFall *from_rf,
                       Tag *,
                       Path *,
                       const Arrival &,
                       Edge *,
                       TimingArc *,
                       ArcDelay arc_delay,
                       Vertex *,
                       const RiseFall *to_rf,
                       Tag *to_tag,
                       Arrival &to_arrival,
                       const MinMax *) override;

  const Scene *scene_;
  const ClockIndices &indices_;
  const Windows &windows_;
  std::map<WindowKey, WindowArcs> arcs_;
};

OtdArcVisitor::OtdArcVisitor(const Scene *scene,
                              const ClockIndices &indices,
                              const Windows &windows,
                              const StaState *sta) :
  PathVisitor(sta->search()->evalPred(), true, sta),
  scene_(scene),
  indices_(indices),
  windows_(windows)
{
}

VertexVisitor *
OtdArcVisitor::copy() const
{
  return new OtdArcVisitor(scene_, indices_, windows_, this);
}

void
OtdArcVisitor::visit(Vertex *vertex)
{
  visitFaninPaths(vertex, true);
}

const WindowArcs *
OtdArcVisitor::arcs(const WindowKey &key) const
{
  auto found = arcs_.find(key);
  return found == arcs_.end() ? nullptr : &found->second;
}

bool
OtdArcVisitor::visitEdge(const Pin *from_pin,
                         Vertex *from_vertex,
                         Edge *edge,
                         const Pin *to_pin,
                         Vertex *to_vertex)
{
  const TimingRole *role = edge->role();
  if (edge->isWire()
      || !(role == TimingRole::combinational() || role == TimingRole::regClkToQ()
           || role == TimingRole::regSetClr() || role == TimingRole::latchEnToQ()
           || role == TimingRole::latchDtoQ()))
    return true;

  const Mode *mode = scene_->mode();
  if (!pred_->searchFrom(from_vertex, mode) || !pred_->searchThru(edge, mode)
      || !pred_->searchTo(to_vertex, mode))
    return true;

  VertexPathIterator paths(from_vertex, scene_, nullptr, nullptr, this);
  while (paths.hasNext()) {
    Path *path = paths.next();
    if (!path->tag(this)->isGenClkSrcPath() && validDelay(path->arrival(), this)) {
      const RiseFall *from_rf = path->transition(this);
      const MinMax *min_max = path->minMax(this);
      TimingArc *arc1, *arc2;
      edge->timingArcSet()->arcsFrom(from_rf, arc1, arc2);
      if (!visitArc(from_pin, from_vertex, from_rf, path, edge, arc1, to_pin,
                    to_vertex, min_max, mode)
          || !visitArc(from_pin, from_vertex, from_rf, path, edge, arc2, to_pin,
                       to_vertex, min_max, mode))
        return false;
    }
  }
  return true;
}

bool
OtdArcVisitor::visitFromToPath(const Pin *from_pin,
                               Vertex *,
                               const RiseFall *from_rf,
                               Tag *,
                               Path *,
                               const Arrival &,
                               Edge *,
                               TimingArc *,
                               ArcDelay arc_delay,
                               Vertex *,
                               const RiseFall *to_rf,
                               Tag *to_tag,
                               Arrival &to_arrival,
                               const MinMax *)
{
  if (to_tag->scene() != scene_ || to_tag->isGenClkSrcPath()
      || !validDelay(arc_delay, this) || !validDelay(to_arrival, this))
    return true;

  WindowKey key = windowKey(to_tag, indices_);
  auto window = windows_.find(key);
  if (window == windows_.end())
    return true;

  const auto [early, late] = orderedBounds(window->second.arrivals, to_rf);
  if (!early && !late)
    return true;

  const float arrival = delayAsFloat(to_arrival);
  const bool in_bounds = (!early || arrival >= *early) && (!late || arrival <= *late);
  ArcObservation observation{network_->portName(from_pin), from_rf->index(),
                             delayAsFloat(arc_delay), arrival};
  // Prefer an in-bounds observation when identical arc extrema tie.
  if (!in_bounds)
    observation.arrival = std::numeric_limits<float>::infinity();

  ArcExtrema &extrema = arcs_[key][to_rf->index()];
  for (const MinMax *min_max : MinMaxAll::all()->range()) {
    auto &extreme = extrema[min_max->index()];
    if (!extreme
        || (min_max == MinMax::min() ? observation.delay < extreme->delay
                                    : observation.delay > extreme->delay)
        || (observation.delay == extreme->delay
            && (observation.identity() < extreme->identity()
                || (observation.identity() == extreme->identity()
                    && observation.arrival < extreme->arrival))))
      extreme = observation;
  }
  return true;
}

class OtdWriter : public StaState
{
public:
  OtdWriter(std::string_view filename,
            const Scene *scene,
            const OtdOptions &options,
            const StaState *sta);
  void write();

private:
  void writeHeader(const ClockSeq &clocks);
  void writeExportScope();
  std::string busDelimiter() const;
  const Pvt *headerPvt() const;
  void writeSlewThresholds();
  void writeClock(const Clock *clk);
  void writeNets();
  void collectNets(const Instance *inst, NetSet &seen, NetSeq &nets) const;
  std::pair<size_t, std::string> netRank(const Net *net) const;
  void writeNet(const Net *net);
  InstanceSeq instances() const;
  void writeInstance(const Instance *inst);
  void writePin(const Pin *pin, bool &instance_written);
  std::string instanceName(const Instance *inst) const;
  Windows extractWindows(Vertex *vertex) const;
  const PinSet *connectedDrivers(const Pin *pin) const;
  bool hasTristateDriver(const Pin *pin) const;
  bool isTristate(const Pin *driver) const;
  bool isUnconstrainedInput(const Pin *pin) const;
  char role(const Pin *pin, const Windows &windows, LogicValue value) const;
  void addDomains(const Windows &windows, Domains &domains) const;
  void addClockDomains(const Pin *pin, Domains &domains) const;
  void addDomainAttribute(const Domains &domains, std::string &line) const;
  void appendPortMeasurements(const Pin *pin, std::string &line) const;
  void appendNetLoad(const Net *net, const PinSet &drivers, std::string &line) const;
  Bounds sourceResistance(const Pin *driver, const RiseFall *rf) const;
  void appendRange(std::string_view key, const Bounds &bounds, float scale,
                    std::string &line) const;
  void writeWindows(const Windows &windows, bool unconstrained, Vertex *driver,
                    const Pin *source);
  void writeArcs(size_t edge, const ArcExtrema &extrema);
  void writeArc(size_t edge, const ArcObservation &arc, std::string_view tags);
  void appendValues(const RiseFallMinMaxDelay &values, std::string &line) const;
  std::string decimal(float value) const;
  std::string decimal(float value, float scale) const;
  std::string checkedName(std::string name) const;
  void writeText(std::string_view text);

  std::string filename_;
  const Scene *scene_;
  const Sdc *sdc_;
  const ClkNetwork *clk_network_;
  const Sim *sim_;
  const LibertyLibrary *default_lib_;
  float time_scale_;
  float cap_scale_;
  float res_scale_;
  int digits_;
  const OtdOptions &options_;
  ClockIndices indices_;
  std::unique_ptr<OutputStream, decltype(&gzclose)> stream_{nullptr, gzclose};
  size_t net_count_ = 0;
  size_t pin_count_ = 0;
  size_t window_count_ = 0;
};

OtdWriter::OtdWriter(std::string_view filename,
                     const Scene *scene,
                     const OtdOptions &options,
                     const StaState *sta) :
  StaState(sta),
  filename_(filename),
  scene_(scene),
  sdc_(scene->sdc()),
  clk_network_(scene->mode()->clkNetwork()),
  sim_(scene->mode()->sim()),
  default_lib_(network_->defaultLibertyLibrary()),
  time_scale_(default_lib_->units()->timeUnit()->scale()),
  cap_scale_(default_lib_->units()->capacitanceUnit()->scale()),
  res_scale_(default_lib_->units()->resistanceUnit()->scale()),
  // A binary double has a finite decimal expansion, even at subnormal values.
  digits_(std::min(options.digits, std::numeric_limits<double>::digits
                   - std::numeric_limits<double>::min_exponent)),
  options_(options)
{
}

void
OtdWriter::write()
{
  const ClockSeq clocks = sdc_->sortedClocks();
  for (const Clock *clk : clocks) {
    const FloatSeq &waveform = clk->waveform();
    if (!clk->waveformValid() || waveform.size() < 2
        || !std::isfinite(clk->period() / time_scale_)
        || !std::isfinite(waveform[0] / time_scale_)
        || !std::isfinite(waveform[1] / time_scale_))
      report_->error(2737, "write_otd clock {} has no valid waveform.", clk->name());
    indices_.emplace(clk, indices_.size());
  }

  const Pvt *op_min = sdc_->operatingConditions(MinMax::min());
  const Pvt *op_max = sdc_->operatingConditions(MinMax::max());
  if (!samePvt(op_min, op_max))
    report_->error(2738, "Different min and max operating conditions in scene {}.",
                   scene_->name());
  const InstanceSeq leaf_instances = instances();
  for (const Instance *inst : leaf_instances) {
    const Pvt *pvt_min = sdc_->pvt(inst, MinMax::min());
    const Pvt *pvt_max = sdc_->pvt(inst, MinMax::max());
    if (!samePvt(pvt_min ? pvt_min : op_min, pvt_max ? pvt_max : op_max))
      report_->error(2739, "write_otd instance {} has different min and max PVT.",
                     network_->pathName(inst));
  }

  Mode *mode = scene_->mode();
  mode->clkNetwork()->ensureClkNetwork();
  const bool gzip = filename_.ends_with(".gz");
#ifdef ZLIB_FOUND
  stream_.reset(gzopen(filename_.c_str(), gzip ? "wb" : "wT"));
#else
  if (gzip)
    report_->error(2736, "write_otd requires zlib to write a .gz file.");
  stream_.reset(std::fopen(filename_.c_str(), "wb"));
#endif
  if (!stream_)
    throw FileNotWritable(filename_);
  writeHeader(clocks);
  if (options_.objects != "pins")
    writeNets();
  if (options_.objects != "nets") {
    writeInstance(network_->topInstance());
    for (const Instance *inst : leaf_instances)
      writeInstance(inst);
  }
  writeText(sta::format("end {} {} {}\n", net_count_, pin_count_, window_count_));
  if (gzclose(stream_.release()) != 0)
    throw FileNotWritable(filename_);
}

void
OtdWriter::writeHeader(const ClockSeq &clocks)
{
  writeText(field_guide);
  writeText(sta::format("otd 1\ndesign {}\n",
                        checkedName(network_->cellName(network_->topInstance()))));
  writeText(sta::format("time_unit {}\ncap_unit {}\nres_unit {}\n", time_scale_,
                        cap_scale_, res_scale_));
  if (options_.window_fields == "arrival_slew")
    writeSlewThresholds();

  for (const Clock *clk : clocks)
    writeClock(clk);

  writeText(sta::format("corner {}\nprogram OpenSTA {}\ndivider {}\n",
                        checkedName(scene_->name()), STA_VERSION,
                        network_->pathDivider()));
  writeExportScope();
  if (const Pvt *op = headerPvt())
    writeText(sta::format("process {}\nvoltage {}\ntemperature {}\n",
                          op->process(), op->voltage(), op->temperature()));
  if (options_.measurements) {
    writeText(sta::format("default_input_slew {:g}\n",
                          GraphDelayCalc::defaultInputSlew() / time_scale_));
    const std::string delimiter = busDelimiter();
    if (!delimiter.empty())
      writeText(sta::format("bus_delimiter {}\n", delimiter));
  }
  if (!options_.no_timestamp) {
    const std::time_t now = std::time(nullptr);
    if (const char *date = std::ctime(&now))
      writeText(sta::format("date {}", date));
  }
}

void
OtdWriter::writeExportScope()
{
  const bool windowed = options_.coverage == "windowed";
  const bool has_windows = options_.window_fields != "none";
  const std::string_view arcs = has_windows ? options_.arcs : "none";
  writeText(sta::format("writer_options digits={} objects={} coverage={} arcs={}"
                        " window_fields={} measurements={}\n",
                        digits_, options_.objects, options_.coverage, arcs,
                        options_.window_fields, options_.measurements ? "on" : "off"));
  const auto views = options_.objects == "both" ? "nets,pins" : options_.objects;
  std::string scope = sta::format("export_scope views={}", views);
  if (windowed)
    scope += " selection=windowed";
  if (!has_windows)
    scope += " window_sites=none";
  else if (options_.objects == "nets")
    scope += " window_sites=net_driver";
  else if (options_.objects == "pins")
    scope += " window_sites=pin_driver,pin_sink";
  else
    scope += " window_sites=net_driver,pin_sink";
  if (options_.window_fields == "arrival")
    scope += " slew=omitted";
  writeText(scope + sta::format(" arcs={}\n", arcs));
}

const Pvt *
OtdWriter::headerPvt() const
{
  const Pvt *op = sdc_->operatingConditions(MinMax::min());
  if (op || !options_.measurements)
    return op;
  const auto &libs = scene_->libertyLibraries(MinMax::min());
  if (libs.empty())
    return default_lib_->defaultOperatingConditions();
  op = libs.front()->defaultOperatingConditions();
  if (std::all_of(libs.begin(), libs.end(), [op](const LibertyLibrary *lib) {
        return samePvt(op, lib->defaultOperatingConditions());
      }))
    return op;
  return nullptr;
}

std::string
OtdWriter::busDelimiter() const
{
  std::unique_ptr<CellPortIterator> ports(
      network_->portIterator(network_->cell(network_->topInstance())));
  std::string delimiter;
  while (ports->hasNext()) {
    const Port *port = ports->next();
    if (!network_->isBus(port))
      continue;
    const int index = network_->fromIndex(port);
    const Port *bit = network_->findBusBit(port, index);
    if (!bit)
      return {};
    const std::string base = network_->name(port);
    const std::string bit_name = network_->name(bit);
    const std::string number = std::to_string(index);
    if (!bit_name.starts_with(base) || bit_name.size() != base.size() + number.size() + 2
        || bit_name.compare(base.size() + 1, number.size(), number) != 0)
      return {};
    const std::string pair{bit_name[base.size()], bit_name.back()};
    if ((!delimiter.empty() && delimiter != pair)
        || !std::all_of(pair.begin(), pair.end(),
                        [](unsigned char ch) { return 0x21 <= ch && ch <= 0x7e; }))
      return {};
    delimiter = pair;
  }
  return delimiter;
}

void
OtdWriter::writeSlewThresholds()
{
  const float low = default_lib_->slewLowerThreshold(RiseFall::rise());
  const float high = default_lib_->slewUpperThreshold(RiseFall::rise());
  auto agrees = [low, high](const LibertyLibrary *lib) {
    if (!fuzzyEqual(lib->slewDerateFromLibrary(), 1.0F))
      return false;
    for (const RiseFall *rf : RiseFall::range()) {
      if (lib->slewLowerThreshold(rf) != low || lib->slewUpperThreshold(rf) != high)
        return false;
    }
    return true;
  };
  const auto &libs = scene_->libertyLibraries(MinMax::min());
  if (0.0F <= low && low < high && high <= 1.0F && agrees(default_lib_)
      && std::all_of(libs.begin(), libs.end(), agrees))
    writeText(sta::format("slew_thresholds {:g} {:g}\n", low * 100.0F, high * 100.0F));
}

void
OtdWriter::writeClock(const Clock *clk)
{
  const FloatSeq &waveform = clk->waveform();
  std::string line = sta::format("clock {} {:g} {:g} {:g}", checkedName(clk->name()),
                                 clk->period() / time_scale_, waveform[0] / time_scale_,
                                 waveform[1] / time_scale_);
  if (!clk->pins().empty()) {
    auto first_pin = std::min_element(clk->pins().begin(), clk->pins().end(),
                                     [this](const Pin *left, const Pin *right) {
                                       return network_->pathName(left)
                                         < network_->pathName(right);
                                     });
    line += sta::format(" source={}", checkedName(network_->pathName(*first_pin)));
  }
  auto master = indices_.find(clk->masterClk());
  if (master != indices_.end())
    line += sta::format(" master={}", master->second);
  writeText(line + '\n');
}

void
OtdWriter::collectNets(const Instance *inst,
                       NetSet &seen,
                       NetSeq &nets) const
{
  std::unique_ptr<InstanceNetIterator> iter(network_->netIterator(inst));
  while (iter->hasNext()) {
    const Net *net = iter->next();
    if (!seen.contains(net)) {
      NetSet aliases(network_);
      network_->connectedNets(net, &aliases);
      seen.insert(aliases.begin(), aliases.end());
      auto shallowest = std::ranges::min_element(aliases, {}, [this](const Net *alias) {
        return netRank(alias);
      });
      nets.push_back(*shallowest);
    }
  }
  std::unique_ptr<InstanceChildIterator> children(network_->childIterator(inst));
  while (children->hasNext())
    collectNets(children->next(), seen, nets);
}

std::pair<size_t, std::string>
OtdWriter::netRank(const Net *net) const
{
  size_t depth = 0;
  const Instance *inst = network_->instance(net);
  while (!network_->isTopInstance(inst)) {
    depth++;
    inst = network_->parent(inst);
  }
  return {depth, network_->pathName(net)};
}

void
OtdWriter::writeNets()
{
  NetSet seen(network_);
  NetSeq nets;
  collectNets(network_->topInstance(), seen, nets);
  std::ranges::sort(nets, {}, [this](const Net *net) {
    return network_->pathName(net);
  });
  for (const Net *net : nets)
    writeNet(net);
}

void
OtdWriter::writeNet(const Net *net)
{
  const PinSet *net_drivers = network_->drivers(net);
  const PinSet empty_drivers(network_);
  const PinSet &drivers = net_drivers ? *net_drivers : empty_drivers;
  const Pin *sole_driver = drivers.size() == 1 ? *drivers.begin() : nullptr;
  Vertex *vertex = sole_driver ? graph_->pinDrvrVertex(sole_driver) : nullptr;
  Windows windows;
  Domains domains;
  bool has_clock = clk_network_->isClock(net);
  bool has_data = false;
  LogicValue value = LogicValue::unknown;
  if (!drivers.empty())
    value = sim_->simValue(*drivers.begin());
  else if (network_->isGround(net))
    value = LogicValue::zero;
  else if (network_->isPower(net))
    value = LogicValue::one;
  for (const Pin *driver : drivers) {
    Windows arrivals = extractWindows(graph_->pinDrvrVertex(driver));
    LogicValue driver_value = sim_->simValue(driver);
    if (driver_value != value)
      value = LogicValue::unknown;
    char driver_role = role(driver, arrivals, driver_value);
    has_clock |= driver_role == 'c';
    has_data |= driver_role == 'd';
    addDomains(arrivals, domains);
    addClockDomains(driver, domains);
    if (driver == sole_driver && !isTristate(driver))
      windows = std::move(arrivals);
  }

  const bool constant = value == LogicValue::zero || value == LogicValue::one;
  const char net_role = has_clock ? 'c' : constant ? 'z' : has_data ? 'd' : 'u';
  const bool emit_windows = options_.window_fields != "none"
    && !windows.empty() && net_role != 'z';
  if (!emit_windows && options_.coverage == "windowed")
    return;
  std::string line = sta::format("n {} {}", checkedName(network_->pathName(net)),
                                 net_role);
  if (sole_driver)
    line += sta::format(" driver_instance={} driver_pin={}",
                        instanceName(network_->instance(sole_driver)),
                        checkedName(network_->portName(sole_driver)));
  if (net_role == 'z')
    line += value == LogicValue::one ? " value=1" : " value=0";
  if (!emit_windows)
    addDomainAttribute(domains, line);
  if (options_.measurements)
    appendNetLoad(net, drivers, line);
  writeText(line + '\n');
  net_count_++;
  if (emit_windows)
    writeWindows(windows, isUnconstrainedInput(sole_driver), vertex, sole_driver);
}

InstanceSeq
OtdWriter::instances() const
{
  std::unique_ptr<LeafInstanceIterator> leaves(network_->leafInstanceIterator());
  InstanceSeq instances;
  while (leaves->hasNext())
    instances.push_back(leaves->next());
  std::ranges::sort(instances, {}, [this](const Instance *inst) {
    return network_->pathName(inst);
  });
  return instances;
}

void
OtdWriter::writeInstance(const Instance *inst)
{
  std::unique_ptr<InstancePinIterator> iter(network_->pinIterator(inst));
  PinSeq pins;
  while (iter->hasNext())
    pins.push_back(iter->next());
  if (pins.empty())
    return;

  std::ranges::sort(pins, {}, [this](const Pin *pin) {
    return network_->portName(pin);
  });
  bool instance_written = false;
  for (const Pin *pin : pins)
    writePin(pin, instance_written);
}

void
OtdWriter::writePin(const Pin *pin,
                    bool &instance_written)
{
  Vertex *load = network_->isLoad(pin) ? graph_->pinLoadVertex(pin) : nullptr;
  Vertex *driver = network_->isDriver(pin) ? graph_->pinDrvrVertex(pin) : nullptr;
  const Windows load_windows = extractWindows(load);
  const Windows drive_windows = extractWindows(driver);
  LogicValue value = sim_->simValue(pin);
  char pin_role = std::min(role(pin, load_windows, value),
                           role(pin, drive_windows, value));
  const bool emit_driver = options_.window_fields != "none" && options_.objects == "pins"
    && !drive_windows.empty()
    && pin_role != 'z' && !isTristate(pin);
  const bool emit_load = options_.window_fields != "none"
    && !load_windows.empty() && pin_role != 'z'
    && (!emit_driver || load != driver) && !hasTristateDriver(pin);
  if (!emit_load && !emit_driver && options_.coverage == "windowed")
    return;
  if (!instance_written) {
    writeText(sta::format("i {}\n", instanceName(network_->instance(pin))));
    instance_written = true;
  }
  std::string line = sta::format("p {} {}", checkedName(network_->portName(pin)),
                                 pin_role);
  if (pin_role == 'z')
    line += value == LogicValue::one ? " value=1" : " value=0";
  if (!emit_load && !emit_driver) {
    Domains domains;
    addDomains(load_windows, domains);
    addDomains(drive_windows, domains);
    if (domains.empty())
      addClockDomains(pin, domains);
    addDomainAttribute(domains, line);
  }
  if (options_.measurements && network_->isTopLevelPort(pin))
    appendPortMeasurements(pin, line);
  writeText(line + '\n');
  pin_count_++;
  if (emit_driver)
    writeWindows(drive_windows, isUnconstrainedInput(pin), driver, pin);
  if (emit_load) {
    const Pin *source = nullptr;
    if (options_.measurements) {
      if (const PinSet *drivers = connectedDrivers(pin); drivers && drivers->size() == 1)
        source = *drivers->begin();
    }
    writeWindows(load_windows, isUnconstrainedInput(pin), nullptr, source);
  }
}

std::string
OtdWriter::instanceName(const Instance *inst) const
{
  if (network_->isTopInstance(inst))
    return "-";
  std::string name = checkedName(network_->pathName(inst));
  if (name == "-")
    report_->error(2740, "write_otd cannot represent instance name '-'.");
  return name;
}

Windows
OtdWriter::extractWindows(Vertex *vertex) const
{
  Windows windows;
  if (vertex) {
    VertexPathIterator paths(vertex, scene_, nullptr, nullptr, this);
    while (paths.hasNext()) {
      Path *path = paths.next();
      Tag *tag = path->tag(this);
      Delay arrival = path->arrival();
      if (!tag->isGenClkSrcPath() && validDelay(arrival, this)) {
        Window &window = windows[windowKey(tag, indices_)];
        const RiseFall *rf = path->transition(this);
        const MinMax *min_max = path->minMax(this);
        window.arrivals.mergeValue(rf, min_max, arrival, this);
        if (options_.window_fields == "arrival_slew") {
          Delay slew = path->slew(this);
          if (validDelay(slew, this))
            window.slews.mergeValue(rf, min_max, slew, this);
        }
        if (options_.measurements && options_.window_fields != "none"
            && validDelay(path->required(), this)) {
          Delay slack = path->slack(this);
          if (validDelay(slack, this)) {
            window.slack_checks[rf->index()][min_max->index()] = true;
            for (const MinMax *bound : MinMax::range())
              window.slacks.mergeValue(rf, bound, slack, this);
          }
        }
      }
    }
  }
  return windows;
}

const PinSet *
OtdWriter::connectedDrivers(const Pin *pin) const
{
  const Net *net = network_->net(pin);
  // Top-level output ports connect to their internal net through a terminal.
  if (!net) {
    if (const Term *term = network_->term(pin))
      net = network_->net(term);
  }
  return net ? network_->drivers(net) : nullptr;
}

bool
OtdWriter::hasTristateDriver(const Pin *pin) const
{
  const PinSet *drivers = connectedDrivers(pin);
  return drivers && std::any_of(drivers->begin(), drivers->end(),
                     [this](const Pin *driver) { return isTristate(driver); });
}

bool
OtdWriter::isTristate(const Pin *driver) const
{
  const LibertyPort *port = network_->libertyPort(driver);
  if (network_->direction(driver)->isAnyTristate() || (port && port->tristateEnable()))
    return true;

  Vertex *vertex = graph_->pinDrvrVertex(driver);
  if (vertex) {
    VertexInEdgeIterator edges(vertex, graph_);
    while (edges.hasNext()) {
      const TimingRole *role = edges.next()->role();
      if (role == TimingRole::tristateEnable() || role == TimingRole::tristateDisable())
        return true;
    }
  }
  return false;
}

bool
OtdWriter::isUnconstrainedInput(const Pin *pin) const
{
  return pin && network_->isTopLevelPort(pin) && network_->isDriver(pin)
    && !clk_network_->isClock(pin) && sceneSeesInputDelay(scene_, pin, nullptr);
}

char
OtdWriter::role(const Pin *pin,
                const Windows &windows,
                LogicValue value) const
{
  if (clk_network_->isClock(pin)
      || std::any_of(windows.begin(), windows.end(),
                     [](const auto &window) { return window.first.role == 'c'; }))
    return 'c';
  if (value == LogicValue::zero || value == LogicValue::one)
    return 'z';
  return windows.empty() || isUnconstrainedInput(pin) ? 'u' : 'd';
}

void
OtdWriter::addDomains(const Windows &windows,
                       Domains &domains) const
{
  for (const auto &[key, window] : windows) {
    if (key.clock >= 0)
      domains.insert(key.clock);
  }
}

void
OtdWriter::addClockDomains(const Pin *pin,
                            Domains &domains) const
{
  if (const ClockSet *clocks = clk_network_->clocks(pin)) {
    for (const Clock *clk : *clocks) {
      auto index = indices_.find(clk);
      if (index != indices_.end())
        domains.insert(index->second);
    }
  }
}

void
OtdWriter::addDomainAttribute(const Domains &domains,
                               std::string &line) const
{
  if (!domains.empty()) {
    line += " clocks=";
    const char *separator = "";
    for (int index : domains) {
      line += sta::format("{}{}", separator, index);
      separator = ",";
    }
  }
}

void
OtdWriter::appendPortMeasurements(const Pin *pin,
                                  std::string &line) const
{
  const Port *port = network_->port(pin);
  if (sdc_->hasPortExtCap(port)) {
    Bounds load;
    std::array<bool, MinMax::index_count> annotated{};
    bool valid_load = true;
    for (const MinMax *min_max : MinMax::range()) {
      for (const RiseFall *rf : RiseFall::range()) {
        float pin_cap, wire_cap;
        bool has_pin_cap, has_wire_cap, has_fanout;
        int fanout;
        sdc_->portExtCap(port, rf, min_max, pin_cap, has_pin_cap,
                         wire_cap, has_wire_cap, fanout, has_fanout);
        if (has_pin_cap || has_wire_cap)
          annotated[min_max->index()] = true;
        const float cap = (has_pin_cap ? pin_cap : 0.0F)
          + (has_wire_cap ? wire_cap : 0.0F);
        valid_load &= std::isfinite(cap);
        includeValue(cap, load);
      }
    }
    if (valid_load && annotated[MinMax::min()->index()]
        && annotated[MinMax::max()->index()])
      appendRange("load", load, cap_scale_, line);
  }
  if (network_->isDriver(pin)) {
    appendRange("drive_rise", sourceResistance(pin, RiseFall::rise()), res_scale_, line);
    appendRange("drive_fall", sourceResistance(pin, RiseFall::fall()), res_scale_, line);
  }
}

void
OtdWriter::appendNetLoad(const Net *net,
                         const PinSet &drivers,
                         std::string &line) const
{
  const auto annotated = std::find_if(drivers.begin(), drivers.end(),
                                     [this](const Pin *pin) {
                                       return sdc_->drvrPinHasWireCap(pin);
                                     });
  Bounds load;
  if (annotated != drivers.end()) {
    for (const MinMax *min_max : MinMax::range()) {
      float cap;
      bool exists, subtract_pin_cap;
      sdc_->drvrPinWireCap(*annotated, min_max, cap, exists, subtract_pin_cap);
      if (exists && std::isfinite(cap))
        load[min_max->index()] = cap;
    }
  }
  else {
    // Without a driver there can still be an annotation on a hierarchical alias.
    NetSet aliases(network_);
    network_->connectedNets(net, &aliases);
    for (const Net *alias : aliases) {
      if (!sdc_->hasNetWireCap(alias))
        continue;
      for (const MinMax *min_max : MinMax::range()) {
        float cap;
        bool exists;
        sdc_->netWireCap(alias, min_max, cap, exists);
        if (exists && std::isfinite(cap)) {
          auto &bound = load[min_max->index()];
          if (bound && *bound != cap)
            return;
          bound = cap;
        }
      }
    }
  }
  appendRange("load", load, cap_scale_, line);
}

Bounds
OtdWriter::sourceResistance(const Pin *driver,
                            const RiseFall *rf) const
{
  Bounds result;
  const auto *input_drive = network_->isTopLevelPort(driver)
    ? sdc_->findInputDrive(network_->port(driver)) : nullptr;
  if (!input_drive)
    return result;
  for (const MinMax *min_max : MinMax::range()) {
    // A driving cell takes precedence over the explicitly configured resistance.
    if (input_drive->hasDriveCell(rf, min_max))
      continue;
    float resistance;
    bool exists;
    input_drive->driveResistance(rf, min_max, resistance, exists);
    if (exists && std::isfinite(resistance) && resistance >= 0.0F)
      result[min_max->index()] = resistance;
  }
  return result;
}

void
OtdWriter::appendRange(std::string_view key,
                       const Bounds &bounds,
                       float scale,
                       std::string &line) const
{
  const auto &[min, max] = bounds;
  if (min && max) {
    const std::string low = decimal(std::min(*min, *max), scale);
    const std::string high = decimal(std::max(*min, *max), scale);
    line += sta::format(" {}={}", key, low);
    if (low != high)
      line += ':' + high;
  }
}

void
OtdWriter::writeWindows(const Windows &windows,
                         bool unconstrained,
                         Vertex *driver,
                         const Pin *source)
{
  std::optional<OtdArcVisitor> visitor;
  if (driver && options_.arcs == "extrema") {
    visitor.emplace(scene_, indices_, windows, this);
    visitor->visit(driver);
  }
  EdgeBounds resistance;
  if (options_.measurements && source) {
    for (const RiseFall *rf : RiseFall::range())
      resistance[rf->index()] = sourceResistance(source, rf);
  }
  for (const auto &[key, window] : windows) {
    std::string line = key.clock < 0 ? "w - -"
      : sta::format("w {} {}", key.clock, edgeName(key.edge));
    line += sta::format(" {}", unconstrained && key.role == 'd' ? 'u' : key.role);
    appendValues(window.arrivals, line);
    appendValues(window.slews, line);
    if (options_.measurements) {
      for (const RiseFall *rf : RiseFall::range()) {
        const auto [early, late] = orderedBounds(window.arrivals, rf);
        if (early || late)
          appendRange(rf == RiseFall::rise() ? "rise_res" : "fall_res",
                       resistance[rf->index()], res_scale_, line);
        const auto [hold, setup] = window.slack_checks[rf->index()];
        if (hold && setup)
          appendRange(rf == RiseFall::rise() ? "rise_slack" : "fall_slack",
                       orderedBounds(window.slacks, rf), time_scale_, line);
      }
    }
    writeText(line + '\n');
    window_count_++;
    if (const WindowArcs *arcs = visitor ? visitor->arcs(key) : nullptr) {
      for (const RiseFall *rf : RiseFall::range())
        writeArcs(rf->index(), (*arcs)[rf->index()]);
    }
  }
}

void
OtdWriter::writeArcs(size_t edge,
                      const ArcExtrema &extrema)
{
  const auto &min = extrema[MinMax::min()->index()];
  const auto &max = extrema[MinMax::max()->index()];
  if (!min || !max)
    return;
  if (min->identity() == max->identity())
    writeArc(edge, *min, "min_delay,max_delay");
  else if (min->identity() < max->identity()) {
    writeArc(edge, *min, "min_delay");
    writeArc(edge, *max, "max_delay");
  }
  else {
    writeArc(edge, *max, "max_delay");
    writeArc(edge, *min, "min_delay");
  }
}

void
OtdWriter::writeArc(size_t edge,
                     const ArcObservation &arc,
                     std::string_view tags)
{
  std::string line = sta::format("a {} {} {} {} tags={}", edgeName(edge),
                                 checkedName(arc.input_pin), edgeName(arc.input_edge),
                                 decimal(arc.delay), tags);
  if (std::isfinite(arc.arrival))
    line += sta::format(" output_arrival={}", decimal(arc.arrival));
  writeText(line + '\n');
}

void
OtdWriter::appendValues(const RiseFallMinMaxDelay &values,
                         std::string &line) const
{
  for (const RiseFall *rf : RiseFall::range()) {
    for (const auto &value : orderedBounds(values, rf)) {
      line += ' ';
      line += value ? decimal(*value) : "-";
    }
  }
}

std::string
OtdWriter::decimal(float value) const
{
  return decimal(value, time_scale_);
}

std::string
OtdWriter::decimal(float value,
                   float scale) const
{
  std::string result = sta::format("{:.{}f}", static_cast<double>(value) / scale,
                                  digits_);
  result.erase(result.find_last_not_of('0') + 1);
  if (result.back() == '.')
    result.pop_back();
  return result == "-0" ? "0" : result;
}

std::string
OtdWriter::checkedName(std::string name) const
{
  const auto invalid_char = [](unsigned char ch) { return ch < 0x21 || ch > 0x7e; };
  if (name.empty() || std::any_of(name.begin(), name.end(), invalid_char))
    report_->error(2735, "write_otd cannot represent name '{}'.", name);
  return name;
}

void
OtdWriter::writeText(std::string_view text)
{
#ifdef ZLIB_FOUND
  if (gzwrite(stream_.get(), text.data(), text.size()) != static_cast<int>(text.size()))
#else
  if (std::fwrite(text.data(), 1, text.size(), stream_.get()) != text.size())
#endif
    throw FileNotWritable(filename_);
}

} // namespace

void
writeOtd(std::string_view filename,
         const Scene *scene,
         const OtdOptions &options,
         const StaState *sta)
{
  OtdWriter writer(filename, scene, options, sta);
  writer.write();
}

} // namespace sta
