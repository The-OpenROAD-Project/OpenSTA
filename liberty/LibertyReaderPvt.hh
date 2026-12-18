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

#include <cstdarg>
#include <functional>
#include <memory>
#include <array>
#include <string>
#include <string_view>
#include <vector>
#include <unordered_map>

#include "StringUtil.hh"
#include "MinMax.hh"
#include "NetworkClass.hh"
#include "Transition.hh"
#include "TimingArc.hh"
#include "InternalPower.hh"
#include "LeakagePower.hh"
#include "Liberty.hh"
#include "Sequential.hh"
#include "TableModel.hh"
#include "LibertyParser.hh"
#include "LibertyReader.hh"
#include "LibertyBuilder.hh"
#include "Report.hh"

namespace sta {

class LibertyBuilder;
class LibertyReader;
class PortNameBitIterator;
class TimingArcBuilder;
class OutputWaveform;

enum class LibertyMessageKind {
  line,
  blank_line,
  msg,
  warn,
  file_warn,
  print,
  library_exists
};

class LibertyMessage
{
public:
  LibertyMessageKind kind;
  int id;
  std::string filename;
  int line;
  std::string text;
};

// The messages of a liberty file parsed on another thread, reported later
// as they would have been.
class LibertyMessageBuffer : public Report
{
public:
  LibertyMessageBuffer(Report *default_report = Report::defaultReport());
  void reportLine(const std::string &line) override;
  void reportBlankLine() override;
  void reportMsg(const std::string &formatted_msg) override;
  void warnMsg(int id,
               const std::string &formatted_msg) override;
  void fileWarnMsg(int id,
                   std::string_view filename,
                   int line,
                   const std::string &formatted_msg) override;
  void errorMsg(int id,
                const std::string &formatted_msg) override;
  void fileErrorMsg(int id,
                    std::string_view filename,
                    int line,
                    const std::string &formatted_msg) override;
  void criticalMsg(int id,
                   const std::string &formatted_msg) override;
  void fileCriticalMsg(int id,
                       std::string_view filename,
                       int line,
                       const std::string &formatted_msg) override;
  size_t printString(const char *buffer,
                     size_t length) override;
  // Warning 1140, if a library named name exists when the messages are
  // reported.
  void libraryExists(std::string_view filename,
                     int line,
                     std::string_view name);
  bool failed() const { return failed_; }
  void report(Report *report,
              Network *network) const;

private:
  std::vector<LibertyMessage> messages_;
  bool failed_{false};
};

using LibraryGroupVisitor = void (LibertyReader::*)(const LibertyGroup *group,
                                                    LibertyGroup *parent_group);
using LibraryGroupVisitorMap = std::unordered_map<std::string, LibraryGroupVisitor>;
using LibertyPortGroupMap = std::map<const LibertyGroup*, LibertyPortSeq,
                                     LibertyGroupLineLess>;
using OutputWaveformSeq = std::vector<OutputWaveform>;

// Timing group attributes most timing groups do not have.
class PendingTimingRare
{
public:
  std::string when;
  int when_line{0};
  bool has_related_output_pin{false};
  std::string related_output_pin;
  int related_output_pin_line{0};
  StringSeq related_bus_pins;
};

// A timing group read as it is parsed, waiting for the cell's ports.
class PendingTiming
{
public:
  TimingArcAttrsPtr attrs;
  StringSeq related_pins;
  int line{0};
  std::unique_ptr<PendingTimingRare> rare;
};
using PendingTimingSeq = std::vector<PendingTiming>;

class LibertyReader : public LibertyGroupVisitor
{
public:
  LibertyReader(std::string_view filename,
                bool infer_latches,
                Network *network);
  // The library is made outside any network, with its ids taken from
  // id_count, and messages go to messages.
  LibertyReader(std::string_view filename,
                bool infer_latches,
                Debug *debug,
                LibertyMessageBuffer *messages,
                ObjectId *id_count);
  LibertyLibrary *readLibertyFile(std::string_view filename);
  LibertyLibrary *library() { return library_; }
  const LibertyLibrary *library() const { return library_; }

  void beginLibrary(const LibertyGroup *group,
                    LibertyGroup *library_group);
  void endLibrary(const LibertyGroup *group,
                  LibertyGroup *null_group);
  void visitAttr(const LibertySimpleAttr *attr) override;
  void visitAttr(const LibertyComplexAttr *attr) override;
  void visitVariable(LibertyVariable *var) override;

  void begin(const LibertyGroup *group,
             LibertyGroup *parent_group) override;
  void end(const LibertyGroup *group,
           LibertyGroup *parent_group) override;

  void beginCell(const LibertyGroup *group,
                 LibertyGroup *library_group);
  void endCell(const LibertyGroup *group,
               LibertyGroup *library_group);
  void endTiming(const LibertyGroup *group,
                 LibertyGroup *pin_group);
  void endScaledCell(const LibertyGroup *group,
                     LibertyGroup *library_group);
  void checkScaledCell(LibertyCell *scaled_cell,
                       LibertyCell *owner,
                       const LibertyGroup *scaled_cell_group,
                       std::string_view op_cond_name);

  void setPortCapDefault(LibertyPort *port);
  void checkLatchEnableSense(FuncExpr *enable_func,
                             int line);
  FloatTable makeFloatTable(const LibertyComplexAttr *attr,
                            const LibertyGroup *table_group,
                            size_t rows,
                            size_t cols,
                            float scale);

  LibertyPort *findPort(LibertyCell *cell,
                        std::string_view port_name);
  StringSeq findAttributStrings(const LibertyGroup *group,
                                std::string_view name_attr);

protected:
  bool isCellPortTiming() const;
  bool timingPortResolves() const;
  bool findBusTypeRange(const LibertyGroup *bus_group,
                        // Return values.
                        int &from,
                        int &to) const;
  bool busPinResolves(const LibertyGroup *pin_group,
                      const LibertyGroup *bus_group,
                      int from,
                      int to) const;
  PendingTiming makePendingTiming(const LibertyGroup *timing_group);
  void makeTimingArcs(LibertyCell *cell,
                      const LibertyPortSeq &ports,
                      const TimingArcAttrsPtr &timing_attrs,
                      LibertyPort *related_output_port,
                      const StringSeq &related_port_names,
                      const StringSeq &related_bus_names,
                      int line);
  void readTimingSdfConds(const LibertyGroup *timing_group,
                          TimingArcAttrs &timing_attrs);

  // Library gruops.
  void makeLibrary(const LibertyGroup *library_group);
  void readLibraryAttributes(const LibertyGroup *library_group);
  void readLibraryUnits(const LibertyGroup *library_group);
  void readDelayModel(const LibertyGroup *library_group);
  void readBusStyle(const LibertyGroup *library_group);
  void readDefaultWireLoad(const LibertyGroup *library_group);
  void readDefaultWireLoadMode(const LibertyGroup *library_group);
  void readTechnology(const LibertyGroup *library_group);
  void readDefaultWireLoadSelection(const LibertyGroup *library_group);
  void readUnit(std::string_view unit_attr_name,
                std::string_view unit_suffix,
                float &scale_var,
                Unit *unit,
                const LibertyGroup *library_group);
  void readBusTypes(LibertyCell *cell,
                    const LibertyGroup *type_group);
  void readTableTemplates(const LibertyGroup *library_group);
  void readTableTemplates(const LibertyGroup *library_group,
                          std::string_view group_name,
                          TableTemplateType type);
  void readThresholds(const LibertyGroup *library_group);
  void checkThresholds(const LibertyGroup *library_group) const;
  TableAxisPtr makeTableTemplateAxis(const LibertyGroup *template_group,
                                     int axis_index);
  void readVoltateMaps(const LibertyGroup *library_group);
  void readWireloads(const LibertyGroup *library_group);
  void readWireloadSelection(const LibertyGroup *library_group);
  void readOperatingConds(const LibertyGroup *library_group);
  void readScaleFactors(const LibertyGroup *library_group);
  void readScaleFactors(const LibertyGroup *scale_group,
                        ScaleFactors *scale_factors);
  void readOcvDerateFactors(LibertyCell *cell,
                            const LibertyGroup *parent_group);
  void readDefaultOcvDerateGroup(const LibertyGroup *library_group);
  void readNormalizedDriverWaveform(const LibertyGroup *library_group);
  void readSlewDegradations(const LibertyGroup *library_group);
  void readLibAttrFloat(const LibertyGroup *library_group,
                        std::string_view attr_name,
                        void (LibertyLibrary::*set_func)(float value),
                        float scale);
  void readLibAttrFloat(const LibertyGroup *library_group,
                        std::string_view attr_name,
                        void (LibertyLibrary::*set_func)(const RiseFall *rf,
                                                         float value),
                        const RiseFall *rf,
                        float scale);
  void readLibAttrFloatWarnZero(const LibertyGroup *library_group,
                                std::string_view attr_name,
                                void (LibertyLibrary::*set_func)(float value),
                                float scale);

  // Cell groups.
  void readCell(LibertyCell *cell,
                const LibertyGroup *cell_group);
  void readScaledCell(const LibertyGroup *scaled_cell_group);
  LibertyPortGroupMap makeCellPorts(LibertyCell *cell,
                                    const LibertyGroup *cell_group);
  void makePinPort(LibertyCell *cell,
                   const LibertyGroup *pin_group,
                   LibertyPortGroupMap &port_group_map);
  void makeBusPort(LibertyCell *cell,
                   const LibertyGroup *bus_group,
                   LibertyPortGroupMap &port_group_map);
  void makeBusPinPorts(LibertyCell *cell,
                       const LibertyGroup *bus_group,
                       LibertyPortGroupMap &port_group_map);
  void makeBundlePort(LibertyCell *cell,
                      const LibertyGroup *bundle_group,
                      LibertyPortGroupMap &port_group_map);
  void makeBundlePinPorts(LibertyCell *cell,
                          const LibertyGroup *bundle_group,
                          LibertyPortGroupMap &port_group_map);
  void makePgPinPort(LibertyCell *cell,
                     const LibertyGroup *pg_pin_group);
  LibertyPort *makePort(LibertyCell *cell,
                        std::string_view port_name);
  LibertyPort *makeBusPort(LibertyCell *cell,
                           std::string_view bus_name,
                           int from_index,
                           int to_index,
                           BusDcl *bus_dcl);

  void readPortAttributes(LibertyCell *cell,
                          const LibertyPortSeq &ports,
                          const LibertyGroup *port_group);
  void readPortAttrString(std::string_view attr_name,
                          void (LibertyPort::*set_func)(std::string value),
                          const LibertyPortSeq &ports,
                          const LibertyGroup *group);
  void readPortAttrLibertyPort(std::string_view attr_name,
                               void (LibertyPort::*set_func)(LibertyPort *port),
                               LibertyCell *cell,
                               const LibertyPortSeq &ports,
                               const LibertyGroup *group);
  void readPortAttrFloat(std::string_view attr_name,
                         void (LibertyPort::*set_func)(float value),
                         const LibertyPortSeq &ports,
                         const LibertyGroup *group,
                         float scale);
  void readPortAttrBool(std::string_view attr_name,
                        void (LibertyPort::*set_func)(bool value),
                        const LibertyPortSeq &ports,
                        const LibertyGroup *group);
  void readDriverWaveform(const LibertyPortSeq &ports,
                         const LibertyGroup *port_group);
  void readPortAttrFloatMinMax(std::string_view attr_name,
                               void (LibertyPort::*set_func)(float value,
                                                             const MinMax *min_max),
                               const LibertyPortSeq &ports,
                               const LibertyGroup *group,
                               const MinMax *min_max,
                               float scale);
  void readPulseClock(const LibertyPortSeq &ports,
                      const LibertyGroup *port_group);
  void readSignalType(LibertyCell *cell,
                      const LibertyPortSeq &ports,
                      const LibertyGroup *port_group);
  void readMinPulseWidth(LibertyCell *cell,
                         const LibertyPortSeq &ports,
                         const LibertyGroup *port_group);
  void readModeDefs(LibertyCell *cell,
                    const LibertyGroup *cell_group);
  void makeTimingArcs(LibertyCell *cell,
                      const LibertyPortSeq &ports,
                      const LibertyGroup *port_group);
  bool isGateTimingType(TimingType timing_type);
  TableModel *readTableModel(const LibertyGroup *timing_group,
                             const std::string &table_group_name,
                             const RiseFall *rf,
                             TableTemplateType template_type,
                             float scale,
                             ScaleFactorType scale_factor_type,
                             const std::function<bool(TableModel *model)> &check_axes);
  TableModelsEarlyLate
  readEarlyLateTableModels(const LibertyGroup *timing_group,
                           std::string_view table_group_name,
                           const RiseFall *rf,
                           TableTemplateType template_type,
                           float scale,
                           ScaleFactorType scale_factor_type,
                           const std::function<bool(TableModel *model)> &check_axes);
  ReceiverModelPtr readReceiverCapacitance(const LibertyGroup *timing_group,
                                           const RiseFall *rf);
  void readReceiverCapacitance(const LibertyGroup *timing_group,
                               std::string_view cap_group_name,
                               int index,
                               const RiseFall *rf,
                               ReceiverModelPtr &receiver_model);
  OutputWaveforms *readOutputWaveforms(const LibertyGroup *timing_group,
                                       const RiseFall *rf);
  OutputWaveforms *makeOutputWaveforms(const LibertyGroup *current_group,
                                       OutputWaveformSeq &output_currents,
                                       const RiseFall *rf);

  TableModel *readTableModel(const LibertyGroup *table_group,
                             const RiseFall *rf,
                             TableTemplateType template_type,
                             float scale,
                             ScaleFactorType scale_factor_type,
                             const std::function<bool(TableModel *model)> &check_axes =
                               [](TableModel *) { return true; });
  TablePtr readTableModel(const LibertyGroup *table_group,
                          const TableTemplate *tbl_template,
                          float scale);
  void makeTimingModels(LibertyCell *cell,
                        const LibertyGroup *timing_group,
                        TimingArcAttrs &timing_attrs);
  void makeLinearModels(LibertyCell *cell,
                        const LibertyGroup *timing_group,
                        TimingArcAttrs &timing_attrs);
  void makeTableModels(LibertyCell *cell,
                       const LibertyGroup *timing_group,
                       TimingArcAttrs &timing_attrs);
  bool makeRetainTableModels(LibertyCell *cell,
                             const LibertyGroup *timing_group,
                             const RiseFall *rf,
                             TableModel *slew_model,
                             TimingArcAttrs &timing_attrs);
  void readLvfModels(const LibertyGroup *timing_group,
                     const std::string &sigma_group_name,
                     const std::string &std_dev_group_name,
                     const std::string &mean_shift_group_name,
                     const std::string &skewness_group_name,
                     const RiseFall *rf,
                     TableModels *table_models,
                     const std::function<bool(TableModel *model)> &check_axes);

  TableAxisPtr makeTableAxis(const LibertyGroup *table_group,
                             std::string_view index_attr_name,
                             TableAxisPtr template_axis);
  void readGroupAttrFloat(std::string_view attr_name,
                          const LibertyGroup *group,
                          const std::function<void(float)> &set_func,
                          float scale = 1.0F);
  void readTimingArcAttrs(LibertyCell *cell,
                          const LibertyGroup *timing_group,
                          TimingArcAttrs &timing_attrs);
  void readTimingSense(const LibertyGroup *timing_group,
                       TimingArcAttrs &timing_attrs);
  void readTimingType(const LibertyGroup *timing_group,
                      TimingArcAttrs &timing_attrs);
  void readTimingWhen(const LibertyCell *cell,
                      const LibertyGroup *timing_group,
                      TimingArcAttrs &timing_attrs);
  void readTimingMode(const LibertyGroup *timing_group,
                      TimingArcAttrs &timing_attrs);
  void makePortFuncs(LibertyCell *cell,
                     const LibertyPortSeq &ports,
                     const LibertyGroup *port_group);

  void makeSequentials(LibertyCell *cell,
                       const LibertyGroup *cell_group);
  void makeSequentials(LibertyCell *cell,
                       const LibertyGroup *cell_group,
                       bool is_register,
                       std::string_view seq_group_name,
                       std::string_view clk_attr_name,
                       std::string_view data_attr_name);
  FuncExpr *makeSeqFunc(LibertyCell *cell,
                        const LibertyGroup *seq_group,
                        std::string_view attr_name,
                        int size);
  void makeSeqPorts(LibertyCell *cell,
                    const LibertyGroup *seq_group,
                    // Return values.
                    LibertyPort *&out_port,
                    LibertyPort *&out_port_inv,
                    size_t &size);
  void seqPortNames(const LibertyGroup *group,
                    // Return values.
                    std::string &out_name,
                    std::string &out_inv_name,
                    bool &has_size,
                    size_t &size);
  TimingModel *makeScalarCheckModel(LibertyCell *cell,
                                    float value,
                                    ScaleFactorType scale_factor_type,
                                    const RiseFall *rf);
  void readPortDir(const LibertyPortSeq &ports,
                   const LibertyGroup *port_group);
  void readCapacitance(const LibertyPortSeq &ports,
                       const LibertyGroup *port_group);
  void makeTimingArcs(LibertyCell *cell,
                      const std::string &from_port_name,
                      LibertyPort *to_port,
                      LibertyPort *related_out_port,
                      bool one_to_one,
                      const TimingArcAttrsPtr &timing_attrs,
                      int timing_line);
  void makeTimingArcs(LibertyCell *cell,
                      LibertyPort *to_port,
                      LibertyPort *related_out_port,
                      const TimingArcAttrsPtr &timing_attrs);

  void readInternalPowerGroups(LibertyCell *cell,
                               const LibertyPortSeq &ports,
                               const LibertyGroup *port_group);
  void readLeakageGrouops(LibertyCell *cell,
                          const LibertyGroup *cell_group);
  void readGeneratedClocks(LibertyCell *cell,
                           const LibertyGroup *cell_group);
  void readGeneratedClock(LibertyCell *cell,
                          const LibertyGroup *gen_clk_group);
  IntSeq readGeneratedClockEdges(const LibertyGroup *gen_clk_group);
  FloatSeq readGeneratedClockShifts(const LibertyGroup *gen_clk_group);

  void readCellAttributes(LibertyCell *cell,
                          const LibertyGroup *cell_group);
  void readScaleFactors(LibertyCell *cell,
                        const LibertyGroup *cell_group);
  void readCellAttrString(std::string_view attr_name,
                          void (LibertyCell::*set_func)(std::string_view value),
                          LibertyCell *cell,
                          const LibertyGroup *group);
  void readCellAttrFloat(std::string_view attr_name,
                         void (LibertyCell::*set_func)(float value),
                         LibertyCell *cell,
                         const LibertyGroup *group,
                         float scale);
  void readCellAttrBool(std::string_view attr_name,
                        void (LibertyCell::*set_func)(bool value),
                        LibertyCell *cell,
                        const LibertyGroup *group);
  void readLevelShifterType(LibertyCell *cell,
                            const LibertyGroup *cell_group);
  void readSwitchCellType(LibertyCell *cell,
                          const LibertyGroup *cell_group);
  void readCellOcvDerateGroup(LibertyCell *cell,
                              const LibertyGroup *cell_group);
  void readStatetable(LibertyCell *cell,
                      const LibertyGroup *cell_group);
  void readTestCell(LibertyCell *cell,
                    const LibertyGroup *cell_group);

  FuncExpr *readFuncExpr(LibertyCell *cell,
                         const LibertyGroup *group,
                         std::string_view attr_name);
  LibertyPort *findLibertyPort(LibertyCell *cell,
                               const LibertyGroup *group,
                               std::string_view port_name_attr);
  LibertyPort *findLibertyPort(LibertyCell *cell,
                               const std::string &port_name,
                               int line);
  LibertyPortSeq findLibertyPorts(LibertyCell *cell,
                                  const LibertyGroup *group,
                                  std::string_view port_name_attr);

  float energyScale();
  void defineVisitors();

  void defineGroupVisitor(std::string_view type,
                          LibraryGroupVisitor begin_visitor,
                          LibraryGroupVisitor end_visitor);

  float defaultCap(LibertyPort *port);
  void visitPorts(std::function<void (LibertyPort *port)> func);
  StateInputValues parseStateInputValues(StringSeq &inputs,
                                         const LibertySimpleAttr *attr);
  StateInternalValues parseStateInternalValues(StringSeq &states,
                                               const LibertySimpleAttr *attr);

  void getAttrFloat2(const LibertyComplexAttr *attr,
                     // Return values.
                     float &value1,
                     float &value2,
                     bool &exists);
  void getAttrFloat(const LibertyComplexAttr *attr,
                    const LibertyAttrValue *attr_value,
                    // Return values.
                    float &value,
                    bool &valid);
  LogicValue getAttrLogicValue(const LibertySimpleAttr *attr);
  void getAttrBool(const LibertySimpleAttr *attr,
                   // Return values.
                   bool &value,
                   bool &exists);
  const EarlyLateAll *getAttrEarlyLate(const LibertySimpleAttr *attr);

  FloatSeq parseFloatList(const std::string &float_list,
                          float scale,
                          int line);
  TableAxisPtr makeAxis(int index,
                        const LibertyGroup *group);
  FloatSeq readFloatSeq(const LibertyComplexAttr *attr,
                        float scale);
  void variableValue(std::string_view var,
                     float &value,
                     bool &exists);
  FuncExpr *parseFunc(std::string_view func,
                      std::string_view attr_name,
                      const LibertyCell *cell,
                      int line);
  template <typename... Args>
  void warn(int id,
            const LibertyGroup *group,
            std::string_view fmt,
            Args &&...args) const
  {
    report_->fileWarn(id, filename_, group->line(), fmt, std::forward<Args>(args)...);
  }
  template <typename... Args>
  void warn(int id,
            const LibertySimpleAttr *attr,
            std::string_view fmt,
            Args &&...args) const
  {
    report_->fileWarn(id, filename_, attr->line(), fmt, std::forward<Args>(args)...);
  }
  template <typename... Args>
  void warn(int id,
            const LibertyComplexAttr *attr,
            std::string_view fmt,
            Args &&...args) const
  {
    report_->fileWarn(id, filename_, attr->line(), fmt, std::forward<Args>(args)...);
  }
  template <typename... Args>
  void warn(int id,
            int line,
            std::string_view fmt,
            Args &&...args) const
  {
    report_->fileWarn(id, filename_, line, fmt, std::forward<Args>(args)...);
  }
  template <typename... Args>
  void error(int id,
                const LibertyGroup *group,
                std::string_view fmt,
                Args &&...args) const
  {
    report_->fileError(id, filename_, group->line(), fmt,
                      std::forward<Args>(args)...);
  }
  template <typename... Args>
  void error(int id,
                const LibertySimpleAttr *attr,
                std::string_view fmt,
                Args &&...args) const
  {
    report_->fileError(id, filename_, attr->line(), fmt,
                      std::forward<Args>(args)...);
  }
  template <typename... Args>
  void error(int id,
                const LibertyComplexAttr *attr,
                std::string_view fmt,
                Args &&...args) const
  {
    report_->fileError(id, filename_, attr->line(), fmt,
                      std::forward<Args>(args)...);
  }

  std::string_view filename_;
  bool infer_latches_{false};
  Report *report_{nullptr};
  Debug *debug_{nullptr};
  Network *network_{nullptr};
  LibertyMessageBuffer *messages_{nullptr};
  ObjectId *id_count_{nullptr};
  LibertyBuilder builder_;
  LibertyVariableMap var_map_;
  LibertyLibrary *library_{nullptr};
  LibraryGroupVisitorMap group_begin_map_;
  LibraryGroupVisitorMap group_end_map_;
  std::vector<const LibertyGroup*> group_stack_;
  LibertyCell *cell_{nullptr};
  std::unordered_map<const LibertyGroup*, PendingTimingSeq> pending_timings_;
  std::unordered_map<const LibertyGroup*, bool> timing_port_resolves_;

  float time_scale_{0.0};
  float cap_scale_{0.0};
  float res_scale_{0.0};
  float volt_scale_{0.0};
  float current_scale_{0.0};
  float power_scale_{0.0};
  float energy_scale_{0.0};
  float distance_scale_{0.0};

  static constexpr char escape_ = '\\';

private:
  friend class PortNameBitIterator;
};

// Named port iterator.  Port name can be:
//   Single bit port name - iterates over port.
//   Bus port name - iterates over bus bit ports.
//   Bus range - iterates over bus bit ports.
class PortNameBitIterator : public Iterator<LibertyPort*>
{
public:
  PortNameBitIterator(LibertyCell *cell,
                      std::string_view port_name,
                      LibertyReader *visitor,
                      int line);
  ~PortNameBitIterator() override;
  bool hasNext() override;
  LibertyPort *next() override;
  unsigned size() const { return size_; }

protected:
  void findRangeBusNameNext();

  void init(std::string_view port_name);
  LibertyCell *cell_;
  LibertyReader *visitor_;
  int line_;
  LibertyPort *port_{nullptr};
  LibertyPortMemberIterator *bit_iterator_{nullptr};
  LibertyPort *range_bus_port_{nullptr};
  std::string range_bus_name_;
  LibertyPort *range_name_next_{nullptr};
  int range_from_{0};
  int range_to_{0};
  int range_bit_{0};
  unsigned size_{0};
};

class OutputWaveform
{
public:
  OutputWaveform(float slew,
                 float cap,
                 Table *currents,
                 float reference_time);
  float slew() const { return slew_; }
  float cap() const { return cap_; }
  Table *releaseCurrents();

  float referenceTime() { return reference_time_; }

private:
  float slew_;
  float cap_;
  std::unique_ptr<Table> currents_;
  float reference_time_;
};

} // namespace sta
