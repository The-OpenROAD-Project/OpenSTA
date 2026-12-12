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
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "LibertyClass.hh"
#include "MinMax.hh"
#include "TimingModel.hh"
#include "Transition.hh"
#include "Variables.hh"

namespace sta {

class Unit;
class Units;
class Report;
class TableModels;
class Table;
class TableModel;
class TableAxis;
class OutputWaveforms;

using FloatSeq = std::vector<float>;
using FloatTable = std::vector<FloatSeq>;
// Sequence of 1D tables (order 1).
using Table1Seq = std::vector<Table*>;
using Waveform = Table;
using TableModelsEarlyLate = std::array<TableModel*, EarlyLate::index_count>;

TableAxisVariable
stringTableAxisVariable(std::string_view variable);
std::string_view
tableVariableString(TableAxisVariable variable);
const Unit *
tableVariableUnit(TableAxisVariable variable,
                  const Units *units);

class GateTableModel : public GateTimingModel
{
public:
  GateTableModel(LibertyCell *cell,
                 TableModels *delay_models,
                 TableModels *slew_models,
                 ReceiverModelPtr receiver_model,
                 OutputWaveforms *output_waveforms);
  GateTableModel(LibertyCell *cell,
                 TableModels *delay_models,
                 TableModels *slew_models);
  // Slew models shared by the arcs to one output.
  GateTableModel(LibertyCell *cell,
                 TableModels *delay_models,
                 std::shared_ptr<TableModels> slew_models,
                 ReceiverModelPtr receiver_model,
                 OutputWaveforms *output_waveforms);
  void gateDelay(const Pvt *pvt,
                 float in_slew,
                 float load_cap,
                 // Return values.
                 float &gate_delay,
                 float &drvr_slew) const override;
  // Fill in pocv parameters in gate_delay, drvr_slew.
  void gateDelayPocv(const Pvt *pvt,
                     float in_slew,
                     float load_cap,
                     const MinMax *min_max,
                     PocvMode pocv_mode,
                     // Return values.
                     ArcDelay &gate_delay,
                     Slew &drvr_slew) const override;
  std::string reportGateDelay(const Pvt *pvt,
                              float in_slew,
                              float load_cap,
                              const MinMax *min_max,
                              PocvMode pocv_mode,
                              int digits) const override;
  float driveResistance(const Pvt *pvt) const override;
  void setIsScaled(bool is_scaled) override;

  const TableModels *delayModels() const { return delay_models_.get(); }
  const TableModel *delayModel() const;
  const TableModels *slewModels() const { return slew_models_.get(); }
  const TableModel *slewModel() const;
  const ReceiverModel *receiverModel() const { return receiver_model_.get(); }
  OutputWaveforms *outputWaveforms() const { return output_waveforms_.get(); }
  // Check the axes before making the model.
  // Return true if the model axes are supported.
  static bool checkAxes(const TableModel *table);

protected:
  void maxCapSlew(float in_slew,
                  const Pvt *pvt,
                  float &slew,
                  float &cap) const;
  float axisValue(const TableAxis *axis,
                  float in_slew,
                  float load_cap,
                  float related_out_cap) const;
  float findValue(const Pvt *pvt,
                  const TableModel *model,
                  float in_slew,
                  float load_cap,
                  float related_out_cap) const;
  std::string reportTableLookup(std::string_view result_name,
                                const Pvt *pvt,
                                const TableModel *model,
                                float in_slew,
                                float load_cap,
                                float related_out_cap,
                                int digits) const;
  void findAxisValues(const TableModel *model,
                      float in_slew,
                      float load_cap,
                      float related_out_cap,
                      // Return values.
                      float &axis_value1,
                      float &axis_value2,
                      float &axis_value3) const;
  static bool checkAxis(const TableAxis *axis);

  std::unique_ptr<TableModels> delay_models_;
  std::shared_ptr<TableModels> slew_models_;
  ReceiverModelPtr receiver_model_;
  std::unique_ptr<OutputWaveforms> output_waveforms_;
};

class CheckTableModel : public CheckTimingModel
{
public:
  CheckTableModel(LibertyCell *cell,
                  TableModels *check_models);
  ArcDelay checkDelay(const Pvt *pvt,
                      float from_slew,
                      float to_slew,
                      float related_out_cap,
                      const MinMax *min_max,
                      PocvMode pocv_mode) const override;
  std::string reportCheckDelay(const Pvt *pvt,
                               float from_slew,
                               std::string_view from_slew_annotation,
                               float to_slew,
                               float related_out_cap,
                               const MinMax *min_max,
                               PocvMode pocv_mode,
                               int digits) const override;
  const TableModels *checkModels() const { return check_models_.get(); }
  const TableModel *checkModel() const;
  void setIsScaled(bool is_scaled) override;

  // Check the axes before making the model.
  // Return true if the model axes are supported.
  static bool checkAxes(const TableModel *table);

protected:
  float findValue(const Pvt *pvt,
                  const TableModel *model,
                  float from_slew,
                  float to_slew,
                  float related_out_cap) const;
  void findAxisValues(float from_slew,
                      float to_slew,
                      float related_out_cap,
                      // Return values.
                      float &axis_value1,
                      float &axis_value2,
                      float &axis_value3) const;
  float axisValue(const TableAxis *axis,
                  float from_slew,
                  float to_slew,
                  float related_out_cap) const;
  std::string reportTableDelay(std::string_view result_name,
                               const Pvt *pvt,
                               const TableModel *model,
                               float from_slew,
                               std::string_view from_slew_annotation,
                               float to_slew,
                               float related_out_cap,
                               int digits) const;
  static bool checkAxis(const TableAxis *axis);

  std::unique_ptr<TableModels> check_models_;
};

class TableAxis
{
public:
  TableAxis(TableAxisVariable variable,
            FloatSeq &&values);
  TableAxisVariable variable() const { return variable_; }
  std::string_view variableString() const;
  const Unit *unit(const Units *units);
  size_t size() const { return values_.size(); }
  bool inBounds(float value) const;
  float axisValue(size_t index) const { return values_[index]; }
  // Find the index for value such that axis[index] <= value < axis[index+1].
  size_t findAxisIndex(float value) const;
  void findAxisIndex(float value,
                     // Return values.
                     size_t &index,
                     bool &exists) const;
  size_t findAxisClosestIndex(float value) const;
  const FloatSeq &values() const { return values_; }
  float min() const;
  float max() const;

private:
  TableAxisVariable variable_;
  FloatSeq values_;
};

// 0, 1, 2, or 3 dimension float tables.
class Table
{
public:
  Table();
  explicit Table(float value);
  Table(FloatSeq *values,
        TableAxisPtr axis1);
  Table(FloatSeq &&values,
        TableAxisPtr axis1);
  Table(FloatTable &&values,
        TableAxisPtr axis1,
        TableAxisPtr axis2);
  Table(FloatTable &&values,
        TableAxisPtr axis1,
        TableAxisPtr axis2,
        TableAxisPtr axis3);
  Table(Table &&table) noexcept;
  Table(const Table &table);
  ~Table();
  Table &operator=(Table &&table) noexcept;

  void setIsScaled(bool is_scaled);
  void setScaleFactorType(ScaleFactorType type);
  int order() const { return order_; }
  const TableAxis *axis1() const { return axis1_.get(); }
  const TableAxis *axis2() const;
  const TableAxis *axis3() const;
  TableAxisPtr axis1ptr() const { return axis1_; }
  TableAxisPtr axis2ptr() const;
  TableAxisPtr axis3ptr() const;

  float value(size_t axis_idx1,
              size_t axis_idx2,
              size_t axis_idx3) const;
  // Single-index value (order 1 only).
  float value(size_t index1) const;
  // Two-index value (order 2 and 3).
  float value(size_t axis_index1,
              size_t axis_index2) const;

  // Table interpolated lookup.
  float findValue(float axis_value1,
                  float axis_value2,
                  float axis_value3) const;
  // One-argument lookup (order 1).
  void findValue(float axis_value1,
                 float &value,
                 bool &extrapolated) const;
  float findValue(float axis_value1) const;
  float findValueClip(float axis_value1) const;
  // Table interpolated lookup with scale factor.
  float findValue(const LibertyLibrary *library,
                  const LibertyCell *cell,
                  const Pvt *pvt,
                  float axis_value1,
                  float axis_value2,
                  float axis_value3) const;

  std::string reportValue(std::string_view result_name,
                          const LibertyCell *cell,
                          const Pvt *pvt,
                          float value1,
                          std::string_view comment1,
                          float value2,
                          float value3,
                          const Unit *table_unit,
                          int digits) const;
  void report(const Units *units,
              Report *report) const;

  // Order 1: pointer to value sequence (nullptr if not order 1).
  FloatSeq *values() const;
  // Order 2 and 3: pointer to value table (nullptr otherwise).
  FloatTable *values3();
  const FloatTable *values3() const;

private:
  void clear();
  float findValueOrder2(float axis_value1, float axis_value2) const;
  float findValueOrder3(float axis_value1, float axis_value2, float axis_value3) const;
  std::string reportValueOrder0(std::string_view result_name,
                                std::string_view comment1,
                                const Unit *table_unit,
                                int digits) const;
  std::string reportValueOrder1(std::string_view result_name,
                                const LibertyCell *cell,
                                float value1,
                                std::string_view comment1,
                                float value2,
                                float value3,
                                const Unit *table_unit,
                                int digits) const;
  std::string reportValueOrder2(std::string_view result_name,
                                const LibertyCell *cell,
                                float value1,
                                std::string_view comment1,
                                float value2,
                                float value3,
                                const Unit *table_unit,
                                int digits) const;
  std::string reportValueOrder3(std::string_view result_name,
                                const LibertyCell *cell,
                                float value1,
                                std::string_view comment1,
                                float value2,
                                float value3,
                                const Unit *table_unit,
                                int digits) const;

  // Order 2 and 3 values and axes, kept out of line so the common
  // order 0 and 1 tables are small.
  struct HighOrder
  {
    FloatTable values_table_;
    TableAxisPtr axis2_;
    TableAxisPtr axis3_;
  };

  int order_;
  float value_;              // order 0 only
  FloatSeq values1_;         // order 1 only
  TableAxisPtr axis1_;
  std::unique_ptr<HighOrder> high_;
};

// Wrapper class for Table to apply scale factors.
class TableModel
{
public:
  TableModel();
  TableModel(TablePtr table,
             TableTemplate *tbl_template,
             ScaleFactorType scale_factor_type,
             const RiseFall *rf);
  void setScaleFactorType(ScaleFactorType type);
  int order() const;
  TableTemplate *tblTemplate() const { return tbl_template_; }
  const TablePtr &table() const { return table_; }
  ScaleFactorType scaleFactorType() const;
  int rfIndex() const { return rf_index_; }
  const TableAxis *axis1() const;
  const TableAxis *axis2() const;
  const TableAxis *axis3() const;
  void setIsScaled(bool is_scaled);
  float value(size_t index1,
              size_t index2,
              size_t index3) const;
  // Table interpolated lookup.
  float findValue(float value1,
                  float value2,
                  float value3) const;
  // Table interpolated lookup with scale factor.
  float findValue(const LibertyCell *cell,
                  const Pvt *pvt,
                  float value1,
                  float value2,
                  float value3) const;
  std::string reportValue(std::string_view result_name,
                          const LibertyCell *cell,
                          const Pvt *pvt,
                          float value1,
                          std::string_view comment1,
                          float value2,
                          float value3,
                          const Unit *table_unit,
                          int digits) const;
  std::string report(const Units *units,
                     Report *report) const;

protected:
  float scaleFactor(const LibertyCell *cell,
                    const Pvt *pvt) const;
  std::string reportPvtScaleFactor(const LibertyCell *cell,
                                   const Pvt *pvt,
                                   int digits) const;

  TablePtr table_;
  TableTemplate *tbl_template_;
  // ScaleFactorType gcc barfs if this is dcl'd.
  unsigned scale_factor_type_:scale_factor_bits;
  unsigned rf_index_:RiseFall::index_bit_count;
  bool is_scaled_:1;
};

// cell/transition/check nldm/ocv/lvf models for one rise/fall edge.
class TableModels
{
public:
  TableModels();
  TableModels(TableModel *model);
  ~TableModels();
  TableModel *model() const { return model_.get(); }
  void setModel(TableModel *model);
  TableModel *sigma(const EarlyLate *early_late) const;
  void setSigma(TableModel *table,
                const EarlyLate *early_late);
  TableModel *meanShift() const;
  void setMeanShift(TableModel *table);
  TableModel *skewness() const;
  void setSkewness(TableModel *table);
  TableModel *stdDev() const;
  void setStdDev(TableModel *table);
  bool hasStatistics() const { return statistics_ != nullptr; }

protected:
  // ocv/lvf models, which most libraries do not have.
  struct Statistics
  {
    ~Statistics();
    // Note early/late can point to the same model.
    std::array<TableModel*, EarlyLate::index_count> sigma_{};
    std::unique_ptr<TableModel> std_dev_;
    std::unique_ptr<TableModel> mean_shift_;
    std::unique_ptr<TableModel> skewness_;
  };
  Statistics &statistics();

  std::unique_ptr<TableModel> model_;
  std::unique_ptr<Statistics> statistics_;
};

////////////////////////////////////////////////////////////////

class ReceiverModel
{
public:
  void setCapacitanceModel(TableModel table_model,
                           size_t segment,
                           const RiseFall *rf);
  static bool checkAxes(const TableModel *table);

private:
  std::vector<TableModel> capacitance_models_;
};

// Two dimensional (slew/cap) table of one dimensional time/current tables.
class OutputWaveforms
{
public:
  OutputWaveforms(TableAxisPtr slew_axis,
                  TableAxisPtr cap_axis,
                  const RiseFall *rf,
                  Table1Seq &current_waveforms,
                  Table ref_times);
  ~OutputWaveforms();
  const RiseFall *rf() const { return rf_; }
  const TableAxis *slewAxis() const { return slew_axis_.get(); }
  const TableAxis *capAxis() const { return cap_axis_.get(); }
  // Make voltage wavefroms from liberty time/current values.
  // Required before voltageTime, timeVoltage, voltageCurrent.
  void ensureVoltageWaveforms(float vdd);
  float timeCurrent(float slew,
                    float cap,
                    float time);
  float timeVoltage(float slew,
                    float cap,
                    float time);
  float voltageTime(float in_slew,
                    float load_cap,
                    float voltage);
  float voltageCurrent(float slew,
                       float cap,
                       float volt);
  // voltageCurrent at volt, v_lo, and v_hi when each corner table is
  // linear on those three voltages.
  struct LinearCurrent {
    float current = 0.0;
    float current_lo = 0.0;
    float current_hi = 0.0;
    bool linear = false;
  };
  LinearCurrent voltageCurrentLinear(float slew,
                                    float cap,
                                    float volt,
                                    float v_lo,
                                    float v_hi);
  float referenceTime(float slew);
  float beginTime(float slew,
                  float cap);
  float endTime(float slew,
                float cap);
  static bool checkAxes(const TableTemplate *tbl_template);

  Table currentWaveform(float slew,
                        float cap);
  // Waveform closest to slew/cap; no interpolation.
  const Table *currentWaveformRaw(float slew,
                                  float cap);
  Table voltageWaveform(float in_slew,
                        float load_cap);
  // Waveform closest to slew/cap; no interpolation.
  const Table *voltageWaveformRaw(float slew,
                                  float cap);
  Table voltageCurrentWaveform(float slew,
                               float cap);
  // V/I for last segment of min slew/max cap.
  float finalResistance();

private:
  void findVoltages(size_t wave_index,
                    float cap);
  float waveformValue(float slew,
                      float cap,
                      float axis_value,
                      Table1Seq &waveforms);
  float beginEndTime(float slew,
                     float cap,
                     bool begin);
  double voltageTime1(double volt,
                      double dx1,
                      double dx2,
                      size_t wave_index00,
                      size_t wave_index01,
                      size_t wave_index10,
                      size_t wave_index11);
  float voltageTime2(float volt,
                     size_t wave_index);

  // Row.
  TableAxisPtr slew_axis_;
  // Column.
  TableAxisPtr cap_axis_;
  const RiseFall *rf_;
  Table1Seq current_waveforms_;   // from liberty (1D tables)
  Table1Seq voltage_waveforms_;
  Table1Seq voltage_currents_;
  Table ref_times_;
  float vdd_{0.0F};
  static constexpr size_t voltage_waveform_step_count_ = 100;
};

class DriverWaveform
{
public:
  DriverWaveform(std::string name,
                 TablePtr waveforms);
  std::string_view name() const { return name_; }
  Table waveform(float slew);

private:
  std::string name_;
  TablePtr waveforms_;
};

} // namespace sta
