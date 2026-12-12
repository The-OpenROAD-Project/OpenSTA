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

#include "TableModel.hh"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <string>
#include <utility>

#include "Delay.hh"
#include "Error.hh"
#include "ContainerHelpers.hh"
#include "EnumNameMap.hh"
#include "Format.hh"
#include "LibertyClass.hh"
#include "Liberty.hh"
#include "MinMax.hh"
#include "PocvMode.hh"
#include "TimingModel.hh"
#include "Transition.hh"
#include "Units.hh"

namespace sta {

size_t
findValueIndex(float value,
               const FloatSeq *values);
static std::string
reportPvt(const LibertyCell *cell,
          const Pvt *pvt,
          int digits);
static void
appendSpaces(std::string &result,
             int count);

TimingModel::TimingModel(LibertyCell *cell) :
  cell_(cell)
{
}

////////////////////////////////////////////////////////////////

GateTableModel::GateTableModel(LibertyCell *cell,
                               TableModels *delay_models,
                               TableModels *slew_models,
                               ReceiverModelPtr receiver_model,
                               OutputWaveforms *output_waveforms) :
  GateTimingModel(cell),
  delay_models_(delay_models),
  slew_models_(slew_models),
  receiver_model_(std::move(receiver_model)),
  output_waveforms_(output_waveforms)
{
}

GateTableModel::GateTableModel(LibertyCell *cell,
                               TableModels *delay_models,
                               TableModels *slew_models) :
  GateTimingModel(cell),
  delay_models_(delay_models),
  slew_models_(slew_models),
  receiver_model_(nullptr),
  output_waveforms_(nullptr)
{
}

GateTableModel::GateTableModel(LibertyCell *cell,
                               TableModels *delay_models,
                               std::shared_ptr<TableModels> slew_models,
                               ReceiverModelPtr receiver_model,
                               OutputWaveforms *output_waveforms) :
  GateTimingModel(cell),
  delay_models_(delay_models),
  slew_models_(std::move(slew_models)),
  receiver_model_(std::move(receiver_model)),
  output_waveforms_(output_waveforms)
{
}

const TableModel *
GateTableModel::delayModel() const
{
  return delay_models_ ? delay_models_->model() : nullptr;
}

const TableModel *
GateTableModel::slewModel() const
{
  return slew_models_ ? slew_models_->model() : nullptr;;
}

void
GateTableModel::setIsScaled(bool is_scaled)
{
  if (delay_models_ && delay_models_->model())
    delay_models_->model()->setIsScaled(is_scaled);
  if (slew_models_ && slew_models_->model())
    slew_models_->model()->setIsScaled(is_scaled);
}

void
GateTableModel::gateDelay(const Pvt *pvt,
                          float in_slew,
                          float load_cap,
                          // return values
                          float &gate_delay,
                          float &drvr_slew) const
{
  if (delay_models_ && delay_models_->model())
    gate_delay = findValue(pvt, delay_models_->model(), in_slew, load_cap, 0.0);
  else
    gate_delay = 0.0;
  if (slew_models_ && slew_models_->model()) {
    drvr_slew = findValue(pvt, slew_models_->model(), in_slew, load_cap, 0.0);
    // Clip negative slews to zero.
    drvr_slew = std::max(drvr_slew, 0.0F);
  }
  else
    drvr_slew = 0.0;
}

void
GateTableModel::gateDelayPocv(const Pvt *pvt,
                              float in_slew,
                              float load_cap,
                              const MinMax *min_max,
                              PocvMode pocv_mode,
                              // return values
                              ArcDelay &gate_delay,
                              Slew &drvr_slew) const
{
  switch (pocv_mode) {
  case PocvMode::normal: {
    // Delay
    TableModel *std_dev_model = delay_models_->stdDev();
    if (std_dev_model == nullptr)
      std_dev_model = delay_models_->sigma(min_max);
    if (std_dev_model) {
      float std_dev = findValue(pvt, std_dev_model, in_slew, load_cap, 0.0);
      gate_delay.setStdDev(std_dev);
    }

    // Slew
    std_dev_model = slew_models_->stdDev();
    if (std_dev_model == nullptr)
      std_dev_model = slew_models_->sigma(min_max);
    if (std_dev_model) {
      float std_dev = findValue(pvt, std_dev_model, in_slew, load_cap, 0.0);
      drvr_slew.setStdDev(std_dev);
    }
    break;
  }
  case PocvMode::skew_normal: {
    // Delay
    if (delay_models_->meanShift()) {
      float mean_shift = findValue(pvt, delay_models_->meanShift(),
                                   in_slew, load_cap, 0.0);
      gate_delay.setMeanShift(mean_shift);
    }

    if (delay_models_->stdDev()) {
      float std_dev = findValue(pvt, delay_models_->stdDev(), in_slew, load_cap, 0.0);
      gate_delay.setStdDev(std_dev);
    }

    if (delay_models_->skewness()) {
      float skewness = findValue(pvt, delay_models_->skewness(), in_slew, load_cap, 0.0);
      gate_delay.setSkewness(skewness);
    }

    // Slew
    if (slew_models_->meanShift()) {
      float mean_shift = findValue(pvt, slew_models_->meanShift(),
                                   in_slew, load_cap, 0.0);
      drvr_slew.setMeanShift(mean_shift);
    }

    if (slew_models_->stdDev()) {
      float std_dev = findValue(pvt, slew_models_->stdDev(), in_slew, load_cap, 0.0);
      drvr_slew.setStdDev(std_dev);
    }

    if (slew_models_->skewness()) {
      float skewness = findValue(pvt, slew_models_->skewness(), in_slew, load_cap, 0.0);
      drvr_slew.setSkewness(skewness);
    }
    break;
  }
  default:
    break;
  }
}

std::string
GateTableModel::reportGateDelay(const Pvt *pvt,
                                float in_slew,
                                float load_cap,
                                const MinMax *min_max,
				PocvMode pocv_mode,
                                int digits) const
{
  std::string result = reportPvt(cell_, pvt, digits);
  result += reportTableLookup("Delay", pvt, delay_models_->model(), in_slew,
                              load_cap, 0.0, digits);
  if (pocv_mode != PocvMode::scalar) {
    if (delay_models_->sigma(min_max))
      result += reportTableLookup("Delay sigma(early)", pvt,
                                  delay_models_->sigma(min_max),
                                  in_slew, load_cap, 0.0, digits);
    if (delay_models_->sigma(EarlyLate::late()))
      result += reportTableLookup("Delay sigma(late)", pvt,
                                  delay_models_->sigma(min_max),
                                  in_slew, load_cap, 0.0, digits);
    result += '\n';

    result += reportTableLookup("Slew", pvt, slew_models_->model(), in_slew,
                                load_cap, 9.0, digits);

    if (slew_models_->sigma(EarlyLate::early()))
      result += reportTableLookup("Slew sigma(early)", pvt,
                                  slew_models_->sigma(min_max),
                                  in_slew, load_cap, 0.0, digits);
    if (slew_models_->sigma(EarlyLate::late()))
      result += reportTableLookup("Slew sigma(late)", pvt,
                                  slew_models_->sigma(min_max),
                                  in_slew, load_cap, 0.0, digits);
  }
  else {
    result += '\n';
    result += reportTableLookup("Slew", pvt, slew_models_->model(), in_slew,
                                load_cap, 9.0, digits);
  }

  float drvr_slew = findValue(pvt, slew_models_->model(), in_slew, load_cap, 0.0);
  if (drvr_slew < 0.0)
    result += "Negative slew clipped to 0.0\n";
  return result;
}

std::string
GateTableModel::reportTableLookup(std::string_view result_name,
                                  const Pvt *pvt,
                                  const TableModel *model,
                                  float in_slew,
                                  float load_cap,
                                  float related_out_cap,
                                  int digits) const
{
  if (model) {
    float axis_value1, axis_value2, axis_value3;
    findAxisValues(model, in_slew, load_cap, related_out_cap, axis_value1,
                   axis_value2, axis_value3);
    const LibertyLibrary *library = cell_->libertyLibrary();
    return model->reportValue(result_name, cell_, pvt, axis_value1, {},
                              axis_value2, axis_value3, library->units()->timeUnit(),
                              digits);
  }
  return "";
}

float
GateTableModel::findValue(const Pvt *pvt,
                          const TableModel *model,
                          float in_slew,
                          float load_cap,
                          float related_out_cap) const
{
  if (model) {
    float axis_value1, axis_value2, axis_value3;
    findAxisValues(model, in_slew, load_cap, related_out_cap, axis_value1,
                   axis_value2, axis_value3);
    return model->findValue(cell_, pvt, axis_value1, axis_value2, axis_value3);
  }
  else
    return 0.0;
}

void
GateTableModel::findAxisValues(const TableModel *model,
                               float in_slew,
                               float load_cap,
                               float related_out_cap,
                               // Return values.
                               float &axis_value1,
                               float &axis_value2,
                               float &axis_value3) const
{
  switch (model->order()) {
    case 0:
      axis_value1 = 0.0;
      axis_value2 = 0.0;
      axis_value3 = 0.0;
      break;
    case 1:
      axis_value1 = axisValue(model->axis1(), in_slew, load_cap, related_out_cap);
      axis_value2 = 0.0;
      axis_value3 = 0.0;
      break;
    case 2:
      axis_value1 = axisValue(model->axis1(), in_slew, load_cap, related_out_cap);
      axis_value2 = axisValue(model->axis2(), in_slew, load_cap, related_out_cap);
      axis_value3 = 0.0;
      break;
    case 3:
      axis_value1 = axisValue(model->axis1(), in_slew, load_cap, related_out_cap);
      axis_value2 = axisValue(model->axis2(), in_slew, load_cap, related_out_cap);
      axis_value3 = axisValue(model->axis3(), in_slew, load_cap, related_out_cap);
      break;
    default:
      axis_value1 = 0.0;
      axis_value2 = 0.0;
      axis_value3 = 0.0;
      criticalError(239, "unsupported table order");
  }
}

// Use slew/Cload for the highest Cload, which approximates output
// admittance as the "drive".
float
GateTableModel::driveResistance(const Pvt *pvt) const
{
  float slew, cap;
  maxCapSlew(0.0, pvt, slew, cap);
  return slew / cap;
}

void
GateTableModel::maxCapSlew(float in_slew,
                           const Pvt *pvt,
                           float &slew,
                           float &cap) const
{
  TableModel *model = slew_models_->model();
  const TableAxis *axis1 = model->axis1();
  const TableAxis *axis2 = model->axis2();
  const TableAxis *axis3 = model->axis3();
  if (axis1
      && axis1->variable() == TableAxisVariable::total_output_net_capacitance) {
    cap = axis1->axisValue(axis1->size() - 1);
    slew = findValue(pvt, model, in_slew, cap, 0.0);
  }
  else if (axis2
           && axis2->variable() == TableAxisVariable::total_output_net_capacitance) {
    cap = axis2->axisValue(axis2->size() - 1);
    slew = findValue(pvt, model, in_slew, cap, 0.0);
  }
  else if (axis3
           && axis3->variable() == TableAxisVariable::total_output_net_capacitance) {
    cap = axis3->axisValue(axis3->size() - 1);
    slew = findValue(pvt, model, in_slew, cap, 0.0);
  }
  else {
    // Table not dependent on capacitance.
    cap = 1.0;
    slew = 0.0;
  }
  // Clip negative slews to zero.
  slew = std::max(slew, 0.0F);
}

float
GateTableModel::axisValue(const TableAxis *axis,
                          float in_slew,
                          float load_cap,
                          float related_out_cap) const
{
  TableAxisVariable var = axis->variable();
  if (var == TableAxisVariable::input_transition_time
      || var == TableAxisVariable::input_net_transition)
    return in_slew;
  else if (var == TableAxisVariable::total_output_net_capacitance)
    return load_cap;
  else if (var == TableAxisVariable::related_out_total_output_net_capacitance)
    return related_out_cap;
  else {
    criticalError(240, "unsupported table axes");
    return 0.0;
  }
}

bool
GateTableModel::checkAxes(const TableModel *table)
{
  const TableAxis *axis1 = table->axis1();
  const TableAxis *axis2 = table->axis2();
  const TableAxis *axis3 = table->axis3();
  bool axis_ok = true;
  if (axis1)
    axis_ok &= checkAxis(axis1);
  if (axis2)
    axis_ok &= checkAxis(axis2);
  if (axis3)
    axis_ok &= checkAxis(axis3);
  return axis_ok;
}

bool
GateTableModel::checkAxis(const TableAxis *axis)
{
  TableAxisVariable var = axis->variable();
  return var == TableAxisVariable::total_output_net_capacitance
      || var == TableAxisVariable::input_transition_time
      || var == TableAxisVariable::input_net_transition
      || var == TableAxisVariable::related_out_total_output_net_capacitance;
}

////////////////////////////////////////////////////////////////

void
ReceiverModel::setCapacitanceModel(TableModel table_model,
                                   size_t segment,
                                   const RiseFall *rf)
{
  if ((segment + 1) * RiseFall::index_count > capacitance_models_.size())
    capacitance_models_.resize((segment + 1) * RiseFall::index_count);
  size_t idx = segment * RiseFall::index_count + rf->index();
  capacitance_models_[idx] = std::move(table_model);
}

bool
ReceiverModel::checkAxes(const TableModel *table)
{
  const TableAxis *axis1 = table->axis1();
  const TableAxis *axis2 = table->axis2();
  const TableAxis *axis3 = table->axis3();
  return (axis1 && axis1->variable() == TableAxisVariable::input_net_transition
          && axis2 == nullptr && axis3 == nullptr)
      || (axis1 && axis1->variable() == TableAxisVariable::input_net_transition
          && axis2
          && axis2->variable() == TableAxisVariable::total_output_net_capacitance
          && axis3 == nullptr)
      || (axis1
          && axis1->variable() == TableAxisVariable::total_output_net_capacitance
          && axis2 && axis2->variable() == TableAxisVariable::input_net_transition
          && axis3 == nullptr);
}

////////////////////////////////////////////////////////////////

CheckTableModel::CheckTableModel(LibertyCell *cell,
                                 TableModels *check_models) :
  CheckTimingModel(cell),
  check_models_(check_models)
{
}

const TableModel *
CheckTableModel::checkModel() const
{
  return check_models_ ? check_models_->model() : nullptr;
}

void
CheckTableModel::setIsScaled(bool is_scaled)
{
  check_models_->model()->setIsScaled(is_scaled);
}

ArcDelay
CheckTableModel::checkDelay(const Pvt *pvt,
                            float from_slew,
                            float to_slew,
                            float related_out_cap,
                            const MinMax *min_max,
			    PocvMode pocv_mode) const
{
  ArcDelay check_delay;
  if (check_models_) {
    float margin = findValue(pvt, check_models_->model(), from_slew,
                             to_slew, related_out_cap);
    check_delay.setMean(margin);

    switch (pocv_mode) {
    case PocvMode::normal: {
      TableModel *std_dev_model = check_models_->stdDev();
      if (std_dev_model == nullptr)
        std_dev_model = check_models_->sigma(min_max);
      if (std_dev_model) {
        float std_dev = findValue(pvt, std_dev_model, from_slew,
                                  to_slew, related_out_cap);
        check_delay.setStdDev(std_dev);
      }
      break;
    }
    case PocvMode::skew_normal: {
      if (check_models_->meanShift()) {
        float mean_shift = findValue(pvt, check_models_->meanShift(),
                                     from_slew, to_slew, related_out_cap);
        check_delay.setMeanShift(mean_shift);
      }
        
      if (check_models_->stdDev()) {
        float std_dev = findValue(pvt, check_models_->stdDev(),
                                  from_slew, to_slew, related_out_cap);
        check_delay.setStdDev(std_dev);
      }

      if (check_models_->skewness()) {
        float skewness = findValue(pvt, check_models_->skewness(),
                                   from_slew, to_slew, related_out_cap);
        check_delay.setSkewness(skewness);
      }
      break;
    }
    default:
      break;
    }
  }
  return check_delay;
}

float
CheckTableModel::findValue(const Pvt *pvt,
                           const TableModel *model,
                           float from_slew,
                           float to_slew,
                           float related_out_cap) const
{
  if (model) {
    float axis_value1, axis_value2, axis_value3;
    findAxisValues(from_slew, to_slew, related_out_cap, axis_value1, axis_value2,
                   axis_value3);
    return model->findValue(cell_, pvt, axis_value1, axis_value2, axis_value3);
  }
  else
    return 0.0;
}

std::string
CheckTableModel::reportCheckDelay(const Pvt *pvt,
                                  float from_slew,
                                  std::string_view from_slew_annotation,
                                  float to_slew,
                                  float related_out_cap,
                                  const MinMax *min_max,
				  PocvMode pocv_mode,
                                  int digits) const
{
  std::string result = reportTableDelay("Check", pvt, check_models_->model(),
                                        from_slew, from_slew_annotation, to_slew,
                                        related_out_cap, digits);
  switch (pocv_mode) {
  case PocvMode::normal:
  case PocvMode::skew_normal: {
    TableModel *check_table = check_models_->stdDev();
    if (check_table == nullptr)
      check_table = check_models_->sigma(min_max);
    if (check_table)
      result += reportTableDelay("Check sigma", pvt, check_table,
                                 from_slew, from_slew_annotation, to_slew,
                                 related_out_cap, digits);
    break;
  }
  default:
    break;
  }
  return result;
}

std::string
CheckTableModel::reportTableDelay(std::string_view result_name,
                                  const Pvt *pvt,
                                  const TableModel *model,
                                  float from_slew,
                                  std::string_view from_slew_annotation,
                                  float to_slew,
                                  float related_out_cap,
                                  int digits) const
{
  if (model) {
    float axis_value1, axis_value2, axis_value3;
    findAxisValues(from_slew, to_slew, related_out_cap, axis_value1, axis_value2,
                   axis_value3);
    std::string result = reportPvt(cell_, pvt, digits);
    const Unit *time_unit = cell_->libertyLibrary()->units()->timeUnit();
    result += check_models_->model()->reportValue(result_name, cell_, pvt,
                                                  axis_value1, from_slew_annotation,
                                                  axis_value2, axis_value3,
                                                  time_unit, digits);
    return result;
  }
  return "";
}

void
CheckTableModel::findAxisValues(float from_slew,
                                float to_slew,
                                float related_out_cap,
                                // Return values.
                                float &axis_value1,
                                float &axis_value2,
                                float &axis_value3) const
{
  TableModel *model = check_models_->model();
  switch (model->order()) {
  case 0:
    axis_value1 = 0.0;
    axis_value2 = 0.0;
    axis_value3 = 0.0;
    break;
  case 1:
    axis_value1 = axisValue(model->axis1(), from_slew, to_slew,
                            related_out_cap);
    axis_value2 = 0.0;
    axis_value3 = 0.0;
    break;
  case 2:
    axis_value1 = axisValue(model->axis1(), from_slew, to_slew,
                            related_out_cap);
    axis_value2 = axisValue(model->axis2(), from_slew, to_slew,
                            related_out_cap);
    axis_value3 = 0.0;
    break;
  case 3:
    axis_value1 = axisValue(model->axis1(), from_slew, to_slew,
                            related_out_cap);
    axis_value2 = axisValue(model->axis2(), from_slew, to_slew,
                            related_out_cap);
    axis_value3 = axisValue(model->axis3(), from_slew, to_slew,
                            related_out_cap);
    break;
  default:
    criticalError(241, "unsupported table order");
  }
}

float
CheckTableModel::axisValue(const TableAxis *axis,
                           float from_slew,
                           float to_slew,
                           float related_out_cap) const
{
  TableAxisVariable var = axis->variable();
  if (var == TableAxisVariable::related_pin_transition)
    return from_slew;
  else if (var == TableAxisVariable::constrained_pin_transition)
    return to_slew;
  else if (var == TableAxisVariable::related_out_total_output_net_capacitance)
    return related_out_cap;
  else {
    criticalError(242, "unsupported table axes");
    return 0.0;
  }
}

bool
CheckTableModel::checkAxes(const TableModel *table)
{
  const TableAxis *axis1 = table->axis1();
  const TableAxis *axis2 = table->axis2();
  const TableAxis *axis3 = table->axis3();
  bool axis_ok = true;
  if (axis1)
    axis_ok &= checkAxis(axis1);
  if (axis2)
    axis_ok &= checkAxis(axis2);
  if (axis3)
    axis_ok &= checkAxis(axis3);
  return axis_ok;
}

bool
CheckTableModel::checkAxis(const TableAxis *axis)
{
  TableAxisVariable var = axis->variable();
  return var == TableAxisVariable::constrained_pin_transition
      || var == TableAxisVariable::related_pin_transition
      || var == TableAxisVariable::related_out_total_output_net_capacitance;
}

////////////////////////////////////////////////////////////////

TableModels::TableModels() :
  model_(nullptr)
{
}

TableModels::TableModels(TableModel *model) :
  model_(model)
{
}

TableModels::~TableModels() = default;

TableModels::Statistics::~Statistics()
{
  TableModel *sigma_early = sigma_[EarlyLate::earlyIndex()];
  TableModel *sigma_late  = sigma_[EarlyLate::lateIndex()];
  if (sigma_early == sigma_late)
    delete sigma_early;
  else {
    delete sigma_early;
    delete sigma_late;
  }
}

TableModels::Statistics &
TableModels::statistics()
{
  if (statistics_ == nullptr)
    statistics_ = std::make_unique<Statistics>();
  return *statistics_;
}

void
TableModels::setModel(TableModel *model)
{
  model_.reset(model);
}

TableModel *
TableModels::sigma(const EarlyLate *early_late) const
{
  return statistics_ ? statistics_->sigma_[early_late->index()] : nullptr;
}

void
TableModels::setSigma(TableModel *table,
                      const EarlyLate *early_late)
{
  if (table || statistics_)
    statistics().sigma_[early_late->index()] = table;
}

TableModel *
TableModels::meanShift() const
{
  return statistics_ ? statistics_->mean_shift_.get() : nullptr;
}

void
TableModels::setMeanShift(TableModel *table)
{
  if (table || statistics_)
    statistics().mean_shift_.reset(table);
}

TableModel *
TableModels::skewness() const
{
  return statistics_ ? statistics_->skewness_.get() : nullptr;
}

void
TableModels::setSkewness(TableModel *table)
{
  if (table || statistics_)
    statistics().skewness_.reset(table);
}

TableModel *
TableModels::stdDev() const
{
  return statistics_ ? statistics_->std_dev_.get() : nullptr;
}

void
TableModels::setStdDev(TableModel *table)
{
  if (table || statistics_)
    statistics().std_dev_.reset(table);
}

////////////////////////////////////////////////////////////////

TableModel::TableModel() :
  table_(nullptr),
  tbl_template_(nullptr),
  scale_factor_type_(0),
  rf_index_(0),
  is_scaled_(false)
{
}

TableModel::TableModel(TablePtr table,
                       TableTemplate *tbl_template,
                       ScaleFactorType scale_factor_type,
                       const RiseFall *rf) :
  table_(std::move(table)),
  tbl_template_(tbl_template),
  scale_factor_type_(static_cast<int>(scale_factor_type)),
  rf_index_(rf->index()),
  is_scaled_(false)
{
}

int
TableModel::order() const
{
  return table_->order();
}

ScaleFactorType
TableModel::scaleFactorType() const
{
  return static_cast<ScaleFactorType>(scale_factor_type_);
}

void
TableModel::setScaleFactorType(ScaleFactorType type)
{
  scale_factor_type_ = static_cast<int>(type);
}

void
TableModel::setIsScaled(bool is_scaled)
{
  is_scaled_ = is_scaled;
}

const TableAxis *
TableModel::axis1() const
{
  return table_->axis1();
}

const TableAxis *
TableModel::axis2() const
{
  return table_->axis2();
}

const TableAxis *
TableModel::axis3() const
{
  return table_->axis3();
}

float
TableModel::value(size_t axis_index1,
                  size_t axis_index2,
                  size_t axis_index3) const
{
  return table_->value(axis_index1, axis_index2, axis_index3);
}

float
TableModel::findValue(float axis_value1,
                      float axis_value2,
                      float axis_value3) const
{
  return table_->findValue(axis_value1, axis_value2, axis_value3);
}

float
TableModel::findValue(const LibertyCell *cell,
                      const Pvt *pvt,
                      float axis_value1,
                      float axis_value2,
                      float axis_value3) const
{
  return table_->findValue(axis_value1, axis_value2, axis_value3)
      * scaleFactor(cell, pvt);
}

float
TableModel::scaleFactor(const LibertyCell *cell,
                        const Pvt *pvt) const
{
  if (is_scaled_)
    // Scaled tables are not derated because scale factors are wrt
    // nominal pvt.
    return 1.0F;
  else
    return cell->libertyLibrary()->scaleFactor(
        static_cast<ScaleFactorType>(scale_factor_type_), rf_index_, cell, pvt);
}

std::string
TableModel::reportValue(std::string_view result_name,
                        const LibertyCell *cell,
                        const Pvt *pvt,
                        float value1,
                        std::string_view comment1,
                        float value2,
                        float value3,
                        const Unit *table_unit,
                        int digits) const
{
  std::string result =
      table_->reportValue("Table value", cell, pvt, value1, comment1, value2, value3,
                          table_unit, digits);

  result += reportPvtScaleFactor(cell, pvt, digits);

  result.append(result_name);
  result += " = ";
  result +=
      table_unit->asString(findValue(cell, pvt, value1, value2, value3), digits);
  result += '\n';
  return result;
}

static std::string
reportPvt(const LibertyCell *cell,
          const Pvt *pvt,
          int digits)
{
  const LibertyLibrary *library = cell->libertyLibrary();
  if (pvt == nullptr)
    pvt = library->defaultOperatingConditions();
  if (pvt)
    return sta::format("P = {:.{}f} V = {:.{}f} T = {:.{}f}\n",
                       pvt->process(), digits,
                       pvt->voltage(), digits,
                       pvt->temperature(), digits);
  return "";
}

std::string
TableModel::reportPvtScaleFactor(const LibertyCell *cell,
                                 const Pvt *pvt,
                                 int digits) const
{
  if (pvt == nullptr)
    pvt = cell->libertyLibrary()->defaultOperatingConditions();
  if (pvt)
    return sta::formatRuntime("PVT scale factor = {:.{}f}\n",
                              scaleFactor(cell, pvt), digits);
  return "";
}

////////////////////////////////////////////////////////////////

void
Table::clear()
{
  if (order_ == 1)
    values1_.clear();
  else if (order_ == 2 || order_ == 3)
    high_->values_table_.clear();
}

FloatSeq *
Table::values() const
{
  return (order_ == 1) ? const_cast<FloatSeq *>(&values1_) : nullptr;
}

FloatTable *
Table::values3()
{
  return (order_ >= 2) ? &high_->values_table_ : nullptr;
}

const FloatTable *
Table::values3() const
{
  return (order_ >= 2) ? &high_->values_table_ : nullptr;
}

const TableAxis *
Table::axis2() const
{
  return high_ ? high_->axis2_.get() : nullptr;
}

const TableAxis *
Table::axis3() const
{
  return high_ ? high_->axis3_.get() : nullptr;
}

TableAxisPtr
Table::axis2ptr() const
{
  return high_ ? high_->axis2_ : nullptr;
}

TableAxisPtr
Table::axis3ptr() const
{
  return high_ ? high_->axis3_ : nullptr;
}

Table::Table() :
  order_(0),
  value_(0.0)
{
}

Table::Table(float value) :
  order_(0),
  value_(value)
{
}

Table::Table(FloatSeq *values,
             TableAxisPtr axis1) :
  order_(1),
  value_(0.0),
  values1_(std::move(*values)),
  axis1_(std::move(axis1))
{
  delete values;
}

Table::Table(FloatSeq &&values,
             TableAxisPtr axis1) :
  order_(1),
  value_(0.0),
  values1_(std::move(values)),
  axis1_(std::move(axis1))
{
}

Table::Table(FloatTable &&values,
             TableAxisPtr axis1,
             TableAxisPtr axis2) :
  order_(2),
  value_(0.0),
  axis1_(std::move(axis1)),
  high_(std::make_unique<HighOrder>(HighOrder{std::move(values),
                                              std::move(axis2), nullptr}))
{
}

Table::Table(FloatTable &&values,
             TableAxisPtr axis1,
             TableAxisPtr axis2,
             TableAxisPtr axis3) :
  order_(3),
  value_(0.0),
  axis1_(std::move(axis1)),
  high_(std::make_unique<HighOrder>(HighOrder{std::move(values),
                                              std::move(axis2),
                                              std::move(axis3)}))
{
}

Table::Table(Table &&table) noexcept :
  order_(table.order_),
  value_(table.value_),
  values1_(std::move(table.values1_)),
  axis1_(std::move(table.axis1_)),
  high_(std::move(table.high_))
{
}

Table::Table(const Table &table) :
  order_(table.order_),
  value_(table.value_),
  values1_(table.values1_),
  axis1_(table.axis1_),
  high_(table.high_ ? std::make_unique<HighOrder>(*table.high_) : nullptr)
{
}

Table::~Table() = default;

Table &
Table::operator=(Table &&table) noexcept
{
  if (this != &table) {
    order_ = table.order_;
    value_ = table.value_;
    values1_ = std::move(table.values1_);
    axis1_ = table.axis1_;
    if (table.high_)
      high_ = std::make_unique<HighOrder>(
        HighOrder{std::move(table.high_->values_table_), table.high_->axis2_,
                  table.high_->axis3_});
    else
      high_.reset();
  }
  return *this;
}

void
Table::setScaleFactorType(ScaleFactorType)
{
}

void
Table::setIsScaled(bool)
{
}

float
Table::value(size_t axis_idx1,
             size_t axis_idx2,
             size_t axis_idx3) const
{
  if (order_ == 0)
    return value_;
  if (order_ == 1)
    return values1_[axis_idx1];
  if (order_ == 2)
    return high_->values_table_[axis_idx1][axis_idx2];
  // order_ == 3
  size_t row = axis_idx1 * high_->axis2_->size() + axis_idx2;
  return high_->values_table_[row][axis_idx3];
}

float
Table::value(size_t index1) const
{
  if (order_ != 1 || values1_.empty())
    return value_;
  return values1_[index1];
}

float
Table::value(size_t axis_index1,
             size_t axis_index2) const
{
  return high_->values_table_[axis_index1][axis_index2];
}

float
Table::findValue(float axis_value1,
                 float axis_value2,
                 float axis_value3) const
{
  if (order_ == 0)
    return value_;
  if (order_ == 1)
    return findValue(axis_value1);
  if (order_ == 2)
    return findValueOrder2(axis_value1, axis_value2);
  else
    return findValueOrder3(axis_value1, axis_value2, axis_value3);
}

float
Table::findValueOrder2(float axis_value1,
                       float axis_value2) const
{
  size_t size1 = axis1_->size();
  size_t size2 = high_->axis2_->size();
  if (size1 == 1) {
    if (size2 == 1)
      return value(0, 0);
    size_t axis_index2 = high_->axis2_->findAxisIndex(axis_value2);
    double x2 = axis_value2;
    double y00 = value(0, axis_index2);
    double x2l = high_->axis2_->axisValue(axis_index2);
    double x2u = high_->axis2_->axisValue(axis_index2 + 1);
    double dx2 = (x2 - x2l) / (x2u - x2l);
    double y01 = value(0, axis_index2 + 1);
    return (1 - dx2) * y00 + dx2 * y01;
  }
  if (size2 == 1) {
    size_t axis_index1 = axis1_->findAxisIndex(axis_value1);
    double x1 = axis_value1;
    double y00 = value(axis_index1, 0);
    double x1l = axis1_->axisValue(axis_index1);
    double x1u = axis1_->axisValue(axis_index1 + 1);
    double dx1 = (x1 - x1l) / (x1u - x1l);
    double y10 = value(axis_index1 + 1, 0);
    return (1 - dx1) * y00 + dx1 * y10;
  }
  size_t axis_index1 = axis1_->findAxisIndex(axis_value1);
  size_t axis_index2 = high_->axis2_->findAxisIndex(axis_value2);
  double x1 = axis_value1;
  double x2 = axis_value2;
  double y00 = value(axis_index1, axis_index2);
  double x1l = axis1_->axisValue(axis_index1);
  double x1u = axis1_->axisValue(axis_index1 + 1);
  double dx1 = (x1 - x1l) / (x1u - x1l);
  double y10 = value(axis_index1 + 1, axis_index2);
  double y11 = value(axis_index1 + 1, axis_index2 + 1);
  double x2l = high_->axis2_->axisValue(axis_index2);
  double x2u = high_->axis2_->axisValue(axis_index2 + 1);
  double dx2 = (x2 - x2l) / (x2u - x2l);
  double y01 = value(axis_index1, axis_index2 + 1);
  return (1 - dx1) * (1 - dx2) * y00
    + dx1 * (1 - dx2) * y10
    + dx1 * dx2 * y11
    + (1 - dx1) * dx2 * y01;
}

float
Table::findValueOrder3(float axis_value1,
                       float axis_value2,
                       float axis_value3) const
{
  size_t axis_index1 = axis1_->findAxisIndex(axis_value1);
  size_t axis_index2 = high_->axis2_->findAxisIndex(axis_value2);
  size_t axis_index3 = high_->axis3_->findAxisIndex(axis_value3);
  double x1 = axis_value1;
  double x2 = axis_value2;
  double x3 = axis_value3;
  double dx1 = 0.0;
  double dx2 = 0.0;
  double dx3 = 0.0;
  double y000 = value(axis_index1, axis_index2, axis_index3);
  double y001 = 0.0;
  double y010 = 0.0;
  double y011 = 0.0;
  double y100 = 0.0;
  double y101 = 0.0;
  double y110 = 0.0;
  double y111 = 0.0;

  if (axis1_->size() != 1) {
    double x1l = axis1_->axisValue(axis_index1);
    double x1u = axis1_->axisValue(axis_index1 + 1);
    dx1 = (x1 - x1l) / (x1u - x1l);
    y100 = value(axis_index1 + 1, axis_index2, axis_index3);
    if (high_->axis3_->size() != 1)
      y101 = value(axis_index1 + 1, axis_index2, axis_index3 + 1);
    if (high_->axis2_->size() != 1) {
      y110 = value(axis_index1 + 1, axis_index2 + 1, axis_index3);
      if (high_->axis3_->size() != 1)
        y111 = value(axis_index1 + 1, axis_index2 + 1, axis_index3 + 1);
    }
  }
  if (high_->axis2_->size() != 1) {
    double x2l = high_->axis2_->axisValue(axis_index2);
    double x2u = high_->axis2_->axisValue(axis_index2 + 1);
    dx2 = (x2 - x2l) / (x2u - x2l);
    y010 = value(axis_index1, axis_index2 + 1, axis_index3);
    if (high_->axis3_->size() != 1)
      y011 = value(axis_index1, axis_index2 + 1, axis_index3 + 1);
  }
  if (high_->axis3_->size() != 1) {
    double x3l = high_->axis3_->axisValue(axis_index3);
    double x3u = high_->axis3_->axisValue(axis_index3 + 1);
    dx3 = (x3 - x3l) / (x3u - x3l);
    y001 = value(axis_index1, axis_index2, axis_index3 + 1);
  }

  return (1 - dx1) * (1 - dx2) * (1 - dx3) * y000
      + (1 - dx1) * (1 - dx2) * dx3 * y001 + (1 - dx1) * dx2 * (1 - dx3) * y010
      + (1 - dx1) * dx2 * dx3 * y011 + dx1 * (1 - dx2) * (1 - dx3) * y100
      + dx1 * (1 - dx2) * dx3 * y101 + dx1 * dx2 * (1 - dx3) * y110
      + dx1 * dx2 * dx3 * y111;
}

void
Table::findValue(float axis_value1,
                 float &value,
                 bool &extrapolated) const
{
  if (axis1_->size() == 1) {
    value = this->value(0);
    extrapolated = false;
    return;
  }
  size_t axis_index1 = axis1_->findAxisIndex(axis_value1);
  double x1 = axis_value1;
  double x1l = axis1_->axisValue(axis_index1);
  double x1u = axis1_->axisValue(axis_index1 + 1);
  double y1 = this->value(axis_index1);
  double y2 = this->value(axis_index1 + 1);
  double dx1 = (x1 - x1l) / (x1u - x1l);
  value = (1 - dx1) * y1 + dx1 * y2;
  extrapolated = (axis_value1 < x1l || axis_value1 > x1u);
}

float
Table::findValue(float axis_value1) const
{
  if (axis1_->size() == 1)
    return value(0);
  size_t axis_index1 = axis1_->findAxisIndex(axis_value1);
  double x1 = axis_value1;
  double x1l = axis1_->axisValue(axis_index1);
  double x1u = axis1_->axisValue(axis_index1 + 1);
  double y1 = value(axis_index1);
  double y2 = value(axis_index1 + 1);
  double dx1 = (x1 - x1l) / (x1u - x1l);
  return (1 - dx1) * y1 + dx1 * y2;
}

float
Table::findValueClip(float axis_value1) const
{
  if (axis1_->size() == 1)
    return value(0);
  size_t axis_index1 = axis1_->findAxisIndex(axis_value1);
  double x1 = axis_value1;
  double x1l = axis1_->axisValue(axis_index1);
  double x1u = axis1_->axisValue(axis_index1 + 1);
  if (x1 < x1l)
    return 0.0;
  if (x1 > x1u)
    return value(axis1_->size() - 1);
  double y1 = value(axis_index1);
  double y2 = value(axis_index1 + 1);
  double dx1 = (x1 - x1l) / (x1u - x1l);
  return (1 - dx1) * y1 + dx1 * y2;
}

float
Table::findValue(const LibertyLibrary *,
                 const LibertyCell *,
                 const Pvt *,
                 float axis_value1,
                 float axis_value2,
                 float axis_value3) const
{
  return findValue(axis_value1, axis_value2, axis_value3);
}

std::string
Table::reportValue(std::string_view result_name,
                   const LibertyCell *cell,
                   const Pvt *,
                   float value1,
                   std::string_view comment1,
                   float value2,
                   float value3,
                   const Unit *table_unit,
                   int digits) const
{
  switch (order_) {
    case 0:
      return reportValueOrder0(result_name, comment1, table_unit, digits);
    case 1:
      return reportValueOrder1(result_name, cell, value1, comment1, value2, value3,
                               table_unit, digits);
    case 2:
      return reportValueOrder2(result_name, cell, value1, comment1, value2, value3,
                               table_unit, digits);
    case 3:
      return reportValueOrder3(result_name, cell, value1, comment1, value2, value3,
                               table_unit, digits);
    default:
      return "";
  }
}

std::string
Table::reportValueOrder0(std::string_view result_name,
                         std::string_view comment1,
                         const Unit *table_unit,
                         int digits) const
{
  std::string result(result_name);
  result += " constant = ";
  result += table_unit->asString(value_, digits);
  result.append(comment1);
  result += '\n';
  return result;
}

std::string
Table::reportValueOrder1(std::string_view result_name,
                         const LibertyCell *cell,
                         float value1,
                         std::string_view comment1,
                         float value2,
                         float value3,
                         const Unit *table_unit,
                         int digits) const
{
  const Units *units = cell->libertyLibrary()->units();
  const Unit *unit1 = axis1_->unit(units);
  std::string result = "Table is indexed by\n  ";
  result += axis1_->variableString();
  result += " = ";
  result += unit1->asString(value1, digits);
  result.append(comment1);
  result += '\n';
  if (axis1_->size() != 1) {
    size_t index1 = axis1_->findAxisIndex(value1);
    result += "  ";
    result += unit1->asString(axis1_->axisValue(index1), digits);
    result += "      ";
    result += unit1->asString(axis1_->axisValue(index1 + 1), digits);
    result += '\n';
    result += "    --------------------\n";
    result += "| ";
    result += table_unit->asString(value(index1), digits);
    result += "     ";
    result += table_unit->asString(value(index1 + 1), digits);
    result += '\n';
  }
  result.append(result_name);
  result += " = ";
  result += table_unit->asString(findValue(value1, value2, value3), digits);
  result += '\n';
  return result;
}

std::string
Table::reportValueOrder2(std::string_view result_name,
                         const LibertyCell *cell,
                         float value1,
                         std::string_view comment1,
                         float value2,
                         float value3,
                         const Unit *table_unit,
                         int digits) const
{
  const Units *units = cell->libertyLibrary()->units();
  const Unit *unit1 = axis1_->unit(units);
  const Unit *unit2 = high_->axis2_->unit(units);
  std::string result = "------- ";
  result += axis1_->variableString();
  result += " = ";
  result += unit1->asString(value1, digits);
  result.append(comment1);
  result += '\n';
  result += "|       ";
  result += high_->axis2_->variableString();
  result += " = ";
  result += unit2->asString(value2, digits);
  result += '\n';
  size_t index1 = axis1_->findAxisIndex(value1);
  size_t index2 = high_->axis2_->findAxisIndex(value2);
  result += "|        ";
  result += unit2->asString(high_->axis2_->axisValue(index2), digits);
  if (high_->axis2_->size() != 1) {
    result += "     ";
    result += unit2->asString(high_->axis2_->axisValue(index2 + 1), digits);
  }
  result += '\n';
  result += "v      --------------------\n";
  result += unit1->asString(axis1_->axisValue(index1), digits);
  result += " | ";
  result += table_unit->asString(value(index1, index2), digits);
  if (high_->axis2_->size() != 1) {
    result += "     ";
    result += table_unit->asString(value(index1, index2 + 1), digits);
  }
  result += '\n';
  if (axis1_->size() != 1) {
    result += unit1->asString(axis1_->axisValue(index1 + 1), digits);
    result += " | ";
    result += table_unit->asString(value(index1 + 1, index2), digits);
    if (high_->axis2_->size() != 1) {
      result += "     ";
      result += table_unit->asString(value(index1 + 1, index2 + 1), digits);
    }
  }
  result += '\n';
  result.append(result_name);
  result += " = ";
  result += table_unit->asString(findValue(value1, value2, value3), digits);
  result += '\n';
  return result;
}

std::string
Table::reportValueOrder3(std::string_view result_name,
                         const LibertyCell *cell,
                         float value1,
                         std::string_view comment1,
                         float value2,
                         float value3,
                         const Unit *table_unit,
                         int digits) const
{
  const Units *units = cell->libertyLibrary()->units();
  const Unit *unit1 = axis1_->unit(units);
  const Unit *unit2 = high_->axis2_->unit(units);
  const Unit *unit3 = high_->axis3_->unit(units);
  std::string result = "   --------- ";
  result += axis1_->variableString();
  result += " = ";
  result += unit1->asString(value1, digits);
  result.append(comment1);
  result += '\n';
  result += "   |    ---- ";
  result += high_->axis2_->variableString();
  result += " = ";
  result += unit2->asString(value2, digits);
  result += '\n';
  result += "   |    |    ";
  result += high_->axis3_->variableString();
  result += " = ";
  result += unit3->asString(value3, digits);
  result += '\n';
  size_t axis_index1 = axis1_->findAxisIndex(value1);
  size_t axis_index2 = high_->axis2_->findAxisIndex(value2);
  size_t axis_index3 = high_->axis3_->findAxisIndex(value3);
  result += "   |    |    ";
  result += unit3->asString(high_->axis3_->axisValue(axis_index3), digits);
  if (high_->axis3_->size() != 1) {
    result += "     ";
    result += unit3->asString(high_->axis3_->axisValue(axis_index3 + 1), digits);
  }
  result += '\n';
  result += "   v    |    --------------------\n";
  if (axis1_->size() != 1) {
    result += ' ';
    result += unit1->asString(axis1_->axisValue(axis_index1 + 1), digits);
    result += "   v   / ";
    result += table_unit->asString(value(axis_index1 + 1, axis_index2, axis_index3),
                                   digits);
    if (high_->axis3_->size() != 1) {
      result += "     ";
      result += table_unit->asString(
          value(axis_index1 + 1, axis_index2, axis_index3 + 1), digits);
    }
  }
  else {
    appendSpaces(result, digits + 3);
    result += "   v   / ";
  }
  result += '\n';
  result += unit1->asString(axis1_->axisValue(axis_index1), digits);
  result += "  ";
  result += unit2->asString(high_->axis2_->axisValue(axis_index2), digits);
  result += " | ";
  result +=
      table_unit->asString(value(axis_index1, axis_index2, axis_index3), digits);
  if (high_->axis3_->size() != 1) {
    result += "     ";
    result += table_unit->asString(value(axis_index1, axis_index2, axis_index3 + 1),
                                   digits);
  }
  result += '\n';
  result += "           |/ ";
  if (axis1_->size() != 1 && high_->axis2_->size() != 1) {
    result += table_unit->asString(
        value(axis_index1 + 1, axis_index2 + 1, axis_index3), digits);
    if (high_->axis3_->size() != 1) {
      result += "     ";
      result += table_unit->asString(
          value(axis_index1 + 1, axis_index2 + 1, axis_index3 + 1), digits);
    }
  }
  result += '\n';
  result += "      ";
  result += unit2->asString(high_->axis2_->axisValue(axis_index2 + 1), digits);
  result += " | ";
  if (high_->axis2_->size() != 1) {
    result += table_unit->asString(value(axis_index1, axis_index2 + 1, axis_index3),
                                   digits);
    if (high_->axis3_->size() != 1) {
      result += "     ";
      result += table_unit->asString(
          value(axis_index1, axis_index2 + 1, axis_index3 + 1), digits);
    }
  }
  result += '\n';
  result.append(result_name);
  result += " = ";
  result += table_unit->asString(findValue(value1, value2, value3), digits);
  result += '\n';
  return result;
}

void
Table::report(const Units *units,
              Report *report) const
{
  int digits = 4;
  const Unit *table_unit = units->timeUnit();
  if (order_ == 0) {
    report->report("{}", table_unit->asString(value_, digits));
    return;
  }
  if (order_ == 1) {
    const Unit *unit1 = axis1_->unit(units);
    report->report("{}", tableVariableString(axis1_->variable()));
    report->report("------------------------------");
    std::string line;
    for (size_t index1 = 0; index1 < axis1_->size(); index1++) {
      line += unit1->asString(axis1_->axisValue(index1), digits);
      line += ' ';
    }
    report->reportLine(line);
    line.clear();
    for (size_t index1 = 0; index1 < axis1_->size(); index1++) {
      line += table_unit->asString(value(index1), digits);
      line += ' ';
    }
    report->reportLine(line);
    return;
  }
  if (order_ == 2) {
    const Unit *unit1 = axis1_->unit(units);
    const Unit *unit2 = high_->axis2_->unit(units);
    report->report("{}", tableVariableString(high_->axis2_->variable()));
    report->report("     ------------------------------");
    std::string line = "     ";
    for (size_t index2 = 0; index2 < high_->axis2_->size(); index2++) {
      line += unit2->asString(high_->axis2_->axisValue(index2), digits);
      line += ' ';
    }
    report->reportLine(line);
    for (size_t index1 = 0; index1 < axis1_->size(); index1++) {
      line = unit1->asString(axis1_->axisValue(index1), digits);
      line += " |";
      for (size_t index2 = 0; index2 < high_->axis2_->size(); index2++) {
        line += table_unit->asString(value(index1, index2), digits);
        line += ' ';
      }
      report->reportLine(line);
    }
    return;
  }
  // order_ == 3
  const Unit *unit1 = axis1_->unit(units);
  const Unit *unit2 = high_->axis2_->unit(units);
  const Unit *unit3 = high_->axis3_->unit(units);
  for (size_t axis_index1 = 0; axis_index1 < axis1_->size(); axis_index1++) {
    report->report("{} {}", tableVariableString(axis1_->variable()),
                   unit1->asString(axis1_->axisValue(axis_index1), digits));
    report->report("{}", tableVariableString(high_->axis3_->variable()));
    report->report("     ------------------------------");
    std::string line = "     ";
    for (size_t axis_index3 = 0; axis_index3 < high_->axis3_->size(); axis_index3++) {
      line += unit3->asString(high_->axis3_->axisValue(axis_index3), digits);
      line += ' ';
    }
    report->reportLine(line);
    for (size_t axis_index2 = 0; axis_index2 < high_->axis2_->size(); axis_index2++) {
      line = unit2->asString(high_->axis2_->axisValue(axis_index2), digits);
      line += " |";
      for (size_t axis_index3 = 0; axis_index3 < high_->axis3_->size(); axis_index3++) {
        line += table_unit->asString(value(axis_index1, axis_index2, axis_index3),
                                     digits);
        line += ' ';
      }
      report->reportLine(line);
    }
  }
}

static void
appendSpaces(std::string &result,
             int count)
{
  while (count--)
    result += ' ';
}

////////////////////////////////////////////////////////////////

TableAxis::TableAxis(TableAxisVariable variable,
                     FloatSeq &&values) :
  variable_(variable),
  values_(std::move(values))
{
}

float
TableAxis::min() const
{
  if (!values_.empty())
    return values_[0];
  else
    return 0.0;
}

float
TableAxis::max() const
{
  size_t size = values_.size();
  if (size > 0)
    return values_[values_.size() - 1];
  else
    return 0.0;
}

bool
TableAxis::inBounds(float value) const
{
  size_t size = values_.size();
  return size > 1 && value >= values_[0] && value <= values_[size - 1];
}

size_t
TableAxis::findAxisIndex(float value) const
{
  return findValueIndex(value, &values_);
}

// Bisection search.
// Assumes values are monotonically increasing.
size_t
findValueIndex(float value,
               const FloatSeq *values)
{
  size_t size = values->size();
  if (size <= 1 || value <= (*values)[0])
    return 0;
  else if (value >= (*values)[size - 1])
    // Return max_index-1 for value too large so interpolation pts are index,index+1.
    return size - 2;
  else {
    size_t lower = 0;
    size_t upper = size - 1;
    while (upper - lower > 1) {
      size_t mid = (upper + lower) >> 1;
      if (value >= (*values)[mid])
        lower = mid;
      else
        upper = mid;
    }
    return lower;
  }
}

void
TableAxis::findAxisIndex(float value,
                         // Return values.
                         size_t &index,
                         bool &exists) const
{
  size_t size = values_.size();
  if (size != 0 && value >= values_[0] && value <= values_[size - 1]) {
    int lower = -1;
    int upper = size;
    while (upper - lower > 1) {
      int mid = (upper + lower) >> 1;
      if (value == values_[mid]) {
        index = mid;
        exists = true;
        return;
      }
      if (value > values_[mid])
        lower = mid;
      else
        upper = mid;
    }
  }
  exists = false;
}

size_t
TableAxis::findAxisClosestIndex(float value) const
{
  size_t size = values_.size();
  if (size <= 1 || value <= values_[0])
    return 0;
  else if (value >= values_[size - 1])
    return size - 1;
  else {
    size_t lower = 0;
    size_t upper = size - 1;
    while (upper - lower > 1) {
      size_t mid = (upper + lower) >> 1;
      if (value >= values_[mid])
        lower = mid;
      else
        upper = mid;
    }
    if ((value - values_[lower]) < (values_[upper] - value))
      return lower;
    else
      return upper;
  }
}

std::string_view
TableAxis::variableString() const
{
  return tableVariableString(variable_);
}

const Unit *
TableAxis::unit(const Units *units)
{
  return tableVariableUnit(variable_, units);
}

////////////////////////////////////////////////////////////////

static EnumNameMap<TableAxisVariable> table_axis_variable_map = {
    {TableAxisVariable::total_output_net_capacitance,
     "total_output_net_capacitance"},
    {TableAxisVariable::equal_or_opposite_output_net_capacitance,
     "equal_or_opposite_output_net_capacitance"},
    {TableAxisVariable::input_net_transition, "input_net_transition"},
    {TableAxisVariable::input_transition_time, "input_transition_time"},
    {TableAxisVariable::related_pin_transition, "related_pin_transition"},
    {TableAxisVariable::constrained_pin_transition, "constrained_pin_transition"},
    {TableAxisVariable::output_pin_transition, "output_pin_transition"},
    {TableAxisVariable::connect_delay, "connect_delay"},
    {TableAxisVariable::related_out_total_output_net_capacitance,
     "related_out_total_output_net_capacitance"},
    {TableAxisVariable::time, "time"},
    {TableAxisVariable::iv_output_voltage, "iv_output_voltage"},
    {TableAxisVariable::input_noise_width, "input_noise_width"},
    {TableAxisVariable::input_noise_height, "input_noise_height"},
    {TableAxisVariable::input_voltage, "input_voltage"},
    {TableAxisVariable::output_voltage, "output_voltage"},
    {TableAxisVariable::path_depth, "path_depth"},
    {TableAxisVariable::path_distance, "path_distance"},
    {TableAxisVariable::normalized_voltage, "normalized_voltage"}};

TableAxisVariable
stringTableAxisVariable(std::string_view variable)
{
  return table_axis_variable_map.find(variable, TableAxisVariable::unknown);
}

std::string_view
tableVariableString(TableAxisVariable variable)
{
  return table_axis_variable_map.find(variable);
}

const Unit *
tableVariableUnit(TableAxisVariable variable,
                  const Units *units)
{
  switch (variable) {
    case TableAxisVariable::total_output_net_capacitance:
    case TableAxisVariable::related_out_total_output_net_capacitance:
    case TableAxisVariable::equal_or_opposite_output_net_capacitance:
      return units->capacitanceUnit();
    case TableAxisVariable::input_net_transition:
    case TableAxisVariable::input_transition_time:
    case TableAxisVariable::related_pin_transition:
    case TableAxisVariable::constrained_pin_transition:
    case TableAxisVariable::output_pin_transition:
    case TableAxisVariable::connect_delay:
    case TableAxisVariable::time:
    case TableAxisVariable::input_noise_height:
      return units->timeUnit();
    case TableAxisVariable::input_voltage:
    case TableAxisVariable::output_voltage:
    case TableAxisVariable::iv_output_voltage:
    case TableAxisVariable::input_noise_width:
      return units->voltageUnit();
    case TableAxisVariable::path_distance:
      return units->distanceUnit();
    case TableAxisVariable::path_depth:
    case TableAxisVariable::normalized_voltage:
    case TableAxisVariable::unknown:
      return units->scalarUnit();
  }
  // Prevent warnings from lame compilers.
  return nullptr;
}

////////////////////////////////////////////////////////////////

OutputWaveforms::OutputWaveforms(TableAxisPtr slew_axis,
                                 TableAxisPtr cap_axis,
                                 const RiseFall *rf,
                                 Table1Seq &current_waveforms,
                                 Table ref_times) :
  slew_axis_(std::move(slew_axis)),
  cap_axis_(std::move(cap_axis)),
  rf_(rf),
  current_waveforms_(current_waveforms),
  ref_times_(std::move(ref_times))
{
}

OutputWaveforms::~OutputWaveforms()
{
  deleteContents(current_waveforms_);
  deleteContents(voltage_waveforms_);
  deleteContents(voltage_currents_);
}

bool
OutputWaveforms::checkAxes(const TableTemplate *tbl_template)
{
  const TableAxis *axis1 = tbl_template->axis1();
  const TableAxis *axis2 = tbl_template->axis2();
  const TableAxis *axis3 = tbl_template->axis3();
  return (axis1 && axis1->variable() == TableAxisVariable::input_net_transition
          && axis2->variable() == TableAxisVariable::time && axis3 == nullptr)
      || (axis1 && axis1->variable() == TableAxisVariable::input_net_transition
          && axis2
          && axis2->variable() == TableAxisVariable::total_output_net_capacitance
          && axis3->variable() == TableAxisVariable::time)
      || (axis1
          && axis1->variable() == TableAxisVariable::total_output_net_capacitance
          && axis2 && axis2->variable() == TableAxisVariable::input_net_transition
          && axis3->variable() == TableAxisVariable::time);
}

void
OutputWaveforms::ensureVoltageWaveforms(float vdd)
{
  if (voltage_waveforms_.empty()) {
    vdd_ = vdd;
    size_t size = current_waveforms_.size();
    voltage_waveforms_.resize(size);
    voltage_currents_.resize(size);
    size_t cap_count = cap_axis_->size();
    for (size_t slew_index = 0; slew_index < slew_axis_->size(); slew_index++) {
      for (size_t cap_index = 0; cap_index < cap_count; cap_index++) {
        size_t wave_index = slew_index * cap_count + cap_index;
        findVoltages(wave_index, cap_axis_->axisValue(cap_index));
      }
    }
  }
}

void
OutputWaveforms::findVoltages(size_t wave_index,
                              float cap)
{
  // Integrate current waveform to find voltage waveform.
  // i = C dv/dt
  FloatSeq volts;
  Table *currents = current_waveforms_[wave_index];
  const TableAxis *time_axis = currents->axis1();
  float prev_time = time_axis->axisValue(0);
  float prev_current = currents->value(0);
  float voltage = 0.0;
  volts.push_back(voltage);
  bool always_rise = true;
  bool invert = (always_rise && rf_ == RiseFall::fall());
  for (size_t i = 1; i < time_axis->size(); i++) {
    float time = time_axis->axisValue(i);
    float current = currents->value(i);
    float dv = (current + prev_current) / 2.0 * (time - prev_time) / cap;
    voltage += invert ? -dv : dv;
    volts.push_back(voltage);
    prev_time = time;
    prev_current = current;
  }
  volts[volts.size() - 1] = vdd_;
  Table *volt_table = new Table(new FloatSeq(volts), currents->axis1ptr());
  voltage_waveforms_[wave_index] = volt_table;

  // Make voltage -> current table.
  TableAxisPtr volt_axis = std::make_shared<TableAxis>(
      TableAxisVariable::input_voltage, std::move(volts));
  FloatSeq *currents1 = new FloatSeq(*currents->values());
  Table *volt_currents = new Table(currents1, std::move(volt_axis));
  voltage_currents_[wave_index] = volt_currents;
}

Table
OutputWaveforms::currentWaveform(float slew,
                                 float cap)
{
  FloatSeq *times = new FloatSeq;
  FloatSeq *currents = new FloatSeq;
  for (size_t i = 0; i <= voltage_waveform_step_count_; i++) {
    float volt = i * vdd_ / voltage_waveform_step_count_;
    float time = voltageTime(slew, cap, volt);
    float current = voltageCurrent(slew, cap, volt);
    times->push_back(time);
    currents->push_back(current);
  }
  TableAxisPtr time_axis =
      std::make_shared<TableAxis>(TableAxisVariable::time, std::move(*times));
  delete times;
  return Table(currents, std::move(time_axis));
}

const Table *
OutputWaveforms::currentWaveformRaw(float slew,
                                    float cap)
{
  size_t slew_index = slew_axis_->findAxisClosestIndex(slew);
  size_t cap_index = cap_axis_->findAxisClosestIndex(cap);
  size_t cap_count = cap_axis_->size();
  size_t wave_index = slew_index * cap_count + cap_index;
  return current_waveforms_[wave_index];
}

float
OutputWaveforms::timeCurrent(float slew,
                             float cap,
                             float time)
{
  // Current waveform is not monotonic, so use volt/current correspondence.
  float volt = timeVoltage(slew, cap, time);
  return voltageCurrent(slew, cap, volt);
}

float
OutputWaveforms::timeVoltage(float slew,
                             float cap,
                             float time)
{
  size_t slew_index = slew_axis_->findAxisIndex(slew);
  size_t cap_index = cap_axis_->findAxisIndex(cap);
  size_t cap_count = cap_axis_->size();
  size_t wave_index00 = slew_index * cap_count + cap_index;
  size_t wave_index01 = slew_index * cap_count + (cap_index + 1);
  size_t wave_index10 = (slew_index + 1) * cap_count + cap_index;
  size_t wave_index11 = (slew_index + 1) * cap_count + (cap_index + 1);

  size_t index1 = slew_index;
  size_t index2 = cap_index;
  double x1 = slew;
  double x2 = cap;
  double x1l = slew_axis_->axisValue(index1);
  double x1u = slew_axis_->axisValue(index1 + 1);
  double dx1 = (x1 - x1l) / (x1u - x1l);
  double x2l = cap_axis_->axisValue(index2);
  double x2u = cap_axis_->axisValue(index2 + 1);
  double dx2 = (x2 - x2l) / (x2u - x2l);

  double v_lo = 0.0;
  double v_hi = vdd_;
  double v_mid = (v_hi + v_lo) * 0.5;
  double time_mid;
  while (v_hi - v_lo > .001) {
    time_mid = voltageTime1(v_mid, dx1, dx2, wave_index00, wave_index01,
                            wave_index10, wave_index11);
    if (time > time_mid) {
      v_lo = v_mid;
      v_mid = (v_hi + v_lo) * 0.5;
    }
    else {
      v_hi = v_mid;
      v_mid = (v_hi + v_lo) * 0.5;
    }
  }
  return v_mid;
}

double
OutputWaveforms::voltageTime1(double volt,
                              double dx1,
                              double dx2,
                              size_t wave_index00,
                              size_t wave_index01,
                              size_t wave_index10,
                              size_t wave_index11)
{
  double y00 = voltageTime2(volt, wave_index00);
  double y01 = voltageTime2(volt, wave_index01);
  double y10 = voltageTime2(volt, wave_index10);
  double y11 = voltageTime2(volt, wave_index11);
  double time = (1 - dx1) * (1 - dx2) * y00 + dx1 * (1 - dx2) * y10 + dx1 * dx2 * y11
      + (1 - dx1) * dx2 * y01;
  return time;
}

float
OutputWaveforms::voltageTime2(float volt,
                              size_t wave_index)
{
  const Table *voltage_waveform = voltage_waveforms_[wave_index];
  const FloatSeq *voltages = voltage_waveform->values();
  size_t index1 = findValueIndex(volt, voltages);
  float volt_lo = (*voltages)[index1];
  float volt_hi = (*voltages)[index1 + 1];
  float dv = volt_hi - volt_lo;

  const TableAxis *time_axis = voltage_waveform->axis1();
  float time_lo = time_axis->axisValue(index1);
  float time_hi = time_axis->axisValue(index1 + 1);
  float dt = time_hi - time_lo;
  return time_lo + dt * (volt - volt_lo) / dv;
}

float
OutputWaveforms::voltageCurrent(float slew,
                                float cap,
                                float volt)
{
  return waveformValue(slew, cap, volt, voltage_currents_);
}

// findValueClip's linear piece. The upper end of an interior segment belongs
// to the next segment, except at the last axis point.
struct CurrentPiece {
  size_t index = 0;
  bool below = false;
  bool above = false;
  bool constant = false;
  float lo = 0.0;
  float hi = 0.0;
  bool lo_open = false;
  bool hi_open = false;
};

static CurrentPiece
currentPiece(const Table *table,
             float axis_value)
{
  CurrentPiece piece;
  const TableAxis *axis = table->axis1();
  size_t size = axis->size();
  if (size <= 1) {
    piece.constant = true;
    piece.lo = -std::numeric_limits<float>::infinity();
    piece.hi = std::numeric_limits<float>::infinity();
    return piece;
  }
  piece.index = axis->findAxisIndex(axis_value);
  float x_lo = axis->axisValue(piece.index);
  float x_hi = axis->axisValue(piece.index + 1);
  if (axis_value < x_lo) {
    piece.below = true;
    piece.lo = -std::numeric_limits<float>::infinity();
    piece.hi = x_lo;
    piece.hi_open = true;
    return piece;
  }
  if (axis_value > x_hi) {
    piece.above = true;
    piece.lo = x_hi;
    piece.lo_open = true;
    piece.hi = std::numeric_limits<float>::infinity();
    return piece;
  }
  piece.lo = x_lo;
  piece.hi = x_hi;
  piece.hi_open = piece.index + 2 < size;
  return piece;
}

static bool
inCurrentPiece(const CurrentPiece &piece,
               float axis_value)
{
  if (axis_value < piece.lo || (piece.lo_open && axis_value == piece.lo))
    return false;
  if (axis_value > piece.hi || (piece.hi_open && axis_value == piece.hi))
    return false;
  return true;
}

static float
pieceCurrent(const Table *table,
             const CurrentPiece &piece,
             float axis_value)
{
  if (piece.constant)
    return table->value(0);
  if (piece.below)
    return 0.0;
  if (piece.above)
    return table->value(table->axis1()->size() - 1);
  double x1 = axis_value;
  double x1l = table->axis1()->axisValue(piece.index);
  double x1u = table->axis1()->axisValue(piece.index + 1);
  double y1 = table->value(piece.index);
  double y2 = table->value(piece.index + 1);
  double dx1 = (x1 - x1l) / (x1u - x1l);
  return (1.0 - dx1) * y1 + dx1 * y2;
}

OutputWaveforms::LinearCurrent
OutputWaveforms::voltageCurrentLinear(float slew,
                                     float cap,
                                     float volt,
                                     float v_lo,
                                     float v_hi)
{
  LinearCurrent fit;
  size_t slew_index = slew_axis_->findAxisIndex(slew);
  size_t cap_index = cap_axis_->findAxisIndex(cap);
  size_t cap_count = cap_axis_->size();
  const Table *waveforms[4] = {
    voltage_currents_[slew_index * cap_count + cap_index],
    voltage_currents_[slew_index * cap_count + (cap_index + 1)],
    voltage_currents_[(slew_index + 1) * cap_count + cap_index],
    voltage_currents_[(slew_index + 1) * cap_count + (cap_index + 1)]
  };
  float axis_lo = std::min(v_lo, v_hi);
  float axis_hi = std::max(v_lo, v_hi);
  CurrentPiece pieces[4];
  for (int i = 0; i < 4; i++) {
    pieces[i] = currentPiece(waveforms[i], axis_lo);
    // The probed voltage can sit outside [v_lo, v_hi] when a rail clamp
    // moves an endpoint. findValueClip is flat there; do not extrapolate.
    if (!inCurrentPiece(pieces[i], axis_hi)
        || !inCurrentPiece(pieces[i], volt)
        || !inCurrentPiece(pieces[i], v_lo)
        || !inCurrentPiece(pieces[i], v_hi))
      return fit;
  }

  double x1l = slew_axis_->axisValue(slew_index);
  double x1u = slew_axis_->axisValue(slew_index + 1);
  double dx1 = (slew - x1l) / (x1u - x1l);
  double x2l = cap_axis_->axisValue(cap_index);
  double x2u = cap_axis_->axisValue(cap_index + 1);
  double dx2 = (cap - x2l) / (x2u - x2l);
  // waveformValue order: y00, y10, y11, y01.
  const double w00 = (1.0 - dx1) * (1.0 - dx2);
  const double w10 = dx1 * (1.0 - dx2);
  const double w11 = dx1 * dx2;
  const double w01 = (1.0 - dx1) * dx2;
  auto blend = [&](float axis_value) {
    double y00 = pieceCurrent(waveforms[0], pieces[0], axis_value);
    double y01 = pieceCurrent(waveforms[1], pieces[1], axis_value);
    double y10 = pieceCurrent(waveforms[2], pieces[2], axis_value);
    double y11 = pieceCurrent(waveforms[3], pieces[3], axis_value);
    return static_cast<float>(w00 * y00 + w10 * y10 + w11 * y11 + w01 * y01);
  };
  fit.current = blend(volt);
  fit.current_lo = blend(v_lo);
  fit.current_hi = blend(v_hi);
  fit.linear = true;
  return fit;
}

float
OutputWaveforms::waveformValue(float slew,
                               float cap,
                               float axis_value,
                               Table1Seq &waveforms)
{
  size_t slew_index = slew_axis_->findAxisIndex(slew);
  size_t cap_index = cap_axis_->findAxisIndex(cap);
  size_t cap_count = cap_axis_->size();
  size_t wave_index00 = slew_index * cap_count + cap_index;
  size_t wave_index01 = slew_index * cap_count + (cap_index + 1);
  size_t wave_index10 = (slew_index + 1) * cap_count + cap_index;
  size_t wave_index11 = (slew_index + 1) * cap_count + (cap_index + 1);

  const Table *waveform00 = waveforms[wave_index00];
  const Table *waveform01 = waveforms[wave_index01];
  const Table *waveform10 = waveforms[wave_index10];
  const Table *waveform11 = waveforms[wave_index11];

  // Interpolate waveform samples at voltage steps.
  size_t index1 = slew_index;
  size_t index2 = cap_index;
  double x1 = slew;
  double x2 = cap;
  double x1l = slew_axis_->axisValue(index1);
  double x1u = slew_axis_->axisValue(index1 + 1);
  double dx1 = (x1 - x1l) / (x1u - x1l);
  double x2l = cap_axis_->axisValue(index2);
  double x2u = cap_axis_->axisValue(index2 + 1);
  double dx2 = (x2 - x2l) / (x2u - x2l);

  double y00 = waveform00->findValueClip(axis_value);
  double y01 = waveform01->findValueClip(axis_value);
  double y10 = waveform10->findValueClip(axis_value);
  double y11 = waveform11->findValueClip(axis_value);
  double wave_value = (1 - dx1) * (1 - dx2) * y00 + dx1 * (1 - dx2) * y10
      + dx1 * dx2 * y11 + (1 - dx1) * dx2 * y01;
  return wave_value;
}

float
OutputWaveforms::referenceTime(float slew)
{
  return ref_times_.findValue(slew);
}

Table
OutputWaveforms::voltageWaveform(float slew,
                                 float cap)
{
  FloatSeq times;
  FloatSeq volts;
  for (size_t i = 0; i <= voltage_waveform_step_count_; i++) {
    float volt = i * vdd_ / voltage_waveform_step_count_;
    float time = voltageTime(slew, cap, volt);
    times.push_back(time);
    volts.push_back(volt);
  }
  TableAxisPtr time_axis =
      std::make_shared<TableAxis>(TableAxisVariable::time, std::move(times));
  return Table(std::move(volts), std::move(time_axis));
}

const Table *
OutputWaveforms::voltageWaveformRaw(float slew,
                                    float cap)
{
  size_t slew_index = slew_axis_->findAxisClosestIndex(slew);
  size_t cap_index = cap_axis_->findAxisClosestIndex(cap);
  size_t cap_count = cap_axis_->size();
  size_t wave_index = slew_index * cap_count + cap_index;
  return voltage_waveforms_[wave_index];
}

float
OutputWaveforms::voltageTime(float slew,
                             float cap,
                             float volt)
{
  size_t slew_index = slew_axis_->findAxisIndex(slew);
  size_t cap_index = cap_axis_->findAxisIndex(cap);
  size_t cap_count = cap_axis_->size();
  size_t wave_index00 = slew_index * cap_count + cap_index;
  size_t wave_index01 = slew_index * cap_count + (cap_index + 1);
  size_t wave_index10 = (slew_index + 1) * cap_count + cap_index;
  size_t wave_index11 = (slew_index + 1) * cap_count + (cap_index + 1);

  // Interpolate waveform samples at voltage steps.
  size_t index1 = slew_index;
  size_t index2 = cap_index;
  double x1 = slew;
  double x2 = cap;
  double x1l = slew_axis_->axisValue(index1);
  double x1u = slew_axis_->axisValue(index1 + 1);
  double dx1 = (x1 - x1l) / (x1u - x1l);
  double x2l = cap_axis_->axisValue(index2);
  double x2u = cap_axis_->axisValue(index2 + 1);
  double dx2 = (x2 - x2l) / (x2u - x2l);

  double time = voltageTime1(volt, dx1, dx2, wave_index00, wave_index01,
                             wave_index10, wave_index11);
  return time;
}

float
OutputWaveforms::beginTime(float slew,
                           float cap)
{
  return beginEndTime(slew, cap, true);
}

float
OutputWaveforms::endTime(float slew,
                         float cap)
{
  return beginEndTime(slew, cap, false);
}

float
OutputWaveforms::beginEndTime(float slew,
                              float cap,
                              bool begin)
{
  size_t slew_index = slew_axis_->findAxisIndex(slew);
  size_t cap_index = cap_axis_->findAxisIndex(cap);
  size_t cap_count = cap_axis_->size();
  size_t wave_index00 = slew_index * cap_count + cap_index;
  size_t wave_index01 = slew_index * cap_count + (cap_index + 1);
  size_t wave_index10 = (slew_index + 1) * cap_count + cap_index;
  size_t wave_index11 = (slew_index + 1) * cap_count + (cap_index + 1);

  const Table *waveform00 = current_waveforms_[wave_index00];
  const Table *waveform01 = current_waveforms_[wave_index01];
  const Table *waveform10 = current_waveforms_[wave_index10];
  const Table *waveform11 = current_waveforms_[wave_index11];

  // Interpolate waveform samples at voltage steps.
  size_t index1 = slew_index;
  size_t index2 = cap_index;
  float x1 = slew;
  float x2 = cap;
  float x1l = slew_axis_->axisValue(index1);
  float x1u = slew_axis_->axisValue(index1 + 1);
  float dx1 = (x1 - x1l) / (x1u - x1l);
  float x2l = cap_axis_->axisValue(index2);
  float x2u = cap_axis_->axisValue(index2 + 1);
  float dx2 = (x2 - x2l) / (x2u - x2l);

  float y00, y01, y10, y11;
  if (begin) {
    y00 = waveform00->axis1()->min();
    y01 = waveform01->axis1()->min();
    y10 = waveform10->axis1()->min();
    y11 = waveform11->axis1()->min();
  }
  else {
    y00 = waveform00->axis1()->max();
    y01 = waveform01->axis1()->max();
    y10 = waveform10->axis1()->max();
    y11 = waveform11->axis1()->max();
  }

  float wave_value = (1 - dx1) * (1 - dx2) * y00 + dx1 * (1 - dx2) * y10
      + dx1 * dx2 * y11 + (1 - dx1) * dx2 * y01;
  return wave_value;
}

Table
OutputWaveforms::voltageCurrentWaveform(float slew,
                                        float cap)
{
  FloatSeq *volts = new FloatSeq;
  FloatSeq *currents = new FloatSeq;
  for (size_t i = 0; i < voltage_waveform_step_count_; i++) {
    float volt = i * vdd_ / voltage_waveform_step_count_;
    float current = voltageCurrent(slew, cap, volt);
    volts->push_back(volt);
    currents->push_back(current);
  }
  TableAxisPtr volt_axis = std::make_shared<TableAxis>(
      TableAxisVariable::input_voltage, std::move(*volts));
  delete volts;
  return Table(currents, std::move(volt_axis));
}

// Incremental resistance at final value of waveform.
// This corresponds to the pulldown/pullup that holds the output to the rail
// after the waveform has transitioned to the final value.
float
OutputWaveforms::finalResistance()
{
  size_t slew_index = 0;
  size_t cap_count = cap_axis_->size();
  size_t cap_index = cap_count - 1;
  size_t wave_index = slew_index * cap_count + cap_index;
  const Table *voltage_currents = voltage_currents_[wave_index];
  const FloatSeq &voltages = voltage_currents->axis1()->values();
  FloatSeq *currents = voltage_currents->values();
  size_t idx_last1 = voltages.size() - 2;
  return (vdd_ - voltages[idx_last1]) / std::abs((*currents)[idx_last1]);
}

////////////////////////////////////////////////////////////////

DriverWaveform::DriverWaveform(std::string name,
                               TablePtr waveforms) :
  name_(std::move(name)),
  waveforms_(std::move(waveforms))
{
}

Table
DriverWaveform::waveform(float slew)
{
  const TableAxis *volt_axis = waveforms_->axis2();
  FloatSeq *time_values = new FloatSeq;
  FloatSeq *volt_values = new FloatSeq;
  for (float volt : volt_axis->values()) {
    float time = waveforms_->findValue(slew, volt, 0.0);
    time_values->push_back(time);
    volt_values->push_back(volt);
  }
  TableAxisPtr time_axis =
      std::make_shared<TableAxis>(TableAxisVariable::time, std::move(*time_values));
  delete time_values;
  Table waveform(volt_values, std::move(time_axis));
  return waveform;
}

}  // namespace sta
