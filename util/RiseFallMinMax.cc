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

#include "RiseFallMinMax.hh"

namespace sta {

RiseFallMinMax::RiseFallMinMax()
{
  clear();
}

void
RiseFallMinMax::clear()
{
  for (auto rf_exists : exists_) {
    for (size_t mm_index = 0; mm_index < MinMax::index_count; mm_index++)
      rf_exists[mm_index] = false;
  }
}

RiseFallMinMax::RiseFallMinMax(float init_value)
{
  for (size_t rf_index = 0 ; rf_index < RiseFall::index_count ; rf_index++) {
    for (size_t mm_index = 0; mm_index < MinMax::index_count; mm_index++) {
      values_[rf_index][mm_index] = init_value;
      exists_[rf_index][mm_index] = true;
    }
  }
}

RiseFallMinMax::RiseFallMinMax(const RiseFallMinMax *rfmm)
{
  for (size_t rf_index = 0 ; rf_index < RiseFall::index_count ; rf_index++) {
    for (size_t mm_index = 0; mm_index < MinMax::index_count; mm_index++) {
      values_[rf_index][mm_index] = rfmm->values_[rf_index][mm_index];
      exists_[rf_index][mm_index] = rfmm->exists_[rf_index][mm_index];
    }
  }
}

void
RiseFallMinMax::setValue(float value)
{
  setValue(RiseFallBoth::riseFall(), MinMaxAll::all(), value);
}

void
RiseFallMinMax::setValue(const RiseFallBoth *rf,
                         const MinMaxAll *min_max,
                         float value)
{
  for (size_t rf_index : rf->rangeIndex()) {
    for (size_t mm_index : min_max->rangeIndex()) {
      values_[rf_index][mm_index] = value;
      exists_[rf_index][mm_index] = true;
    }
  }
}

void
RiseFallMinMax::removeValue(const RiseFallBoth *rf,
                            const MinMax *min_max)
{
  size_t mm_index = min_max->index();
  for (size_t rf_index : rf->rangeIndex())
    exists_[rf_index][mm_index] = false;
}

void
RiseFallMinMax::removeValue(const RiseFallBoth *rf, 
                            const MinMaxAll *min_max)
{
  for (const MinMax *mm : min_max->range())
    removeValue(rf, mm);
}

void
RiseFallMinMax::mergeValue(const RiseFallBoth *rf,
                           const MinMaxAll *min_max,
                           float value)
{
  for (size_t rf_index : rf->rangeIndex()) {
    for (const MinMax *mm : min_max->range()) {
      size_t mm_index = mm->index();
      if (!exists_[rf_index][mm_index]
          || mm->compare(value, values_[rf_index][mm_index])) {
        values_[rf_index][mm_index] = value;
        exists_[rf_index][mm_index] = true;
      }
    }
  }
}

void
RiseFallMinMax::mergeValue(const RiseFall *rf,
                           const MinMax *min_max,
                           float value)
{
  int rf_index = rf->index();
  int mm_index = min_max->index();
  if (!exists_[rf_index][mm_index]
      || min_max->compare(value, values_[rf_index][mm_index])) {
    values_[rf_index][mm_index] = value;
    exists_[rf_index][mm_index] = true;
  }
}

void
RiseFallMinMax::setValue(const RiseFallBoth *rf,
                         const MinMax *min_max,
                         float value)
{
  size_t mm_index = min_max->index();
  for (size_t rf_index : rf->rangeIndex()) {
    values_[rf_index][mm_index] = value;
    exists_[rf_index][mm_index] = true;
  }
}

void
RiseFallMinMax::setValue(const RiseFall *rf,
                         const MinMax *min_max,
                         float value)
{
  size_t rf_index = rf->index();
  size_t mm_index = min_max->index();
  values_[rf_index][mm_index] = value;
  exists_[rf_index][mm_index] = true;
}

void
RiseFallMinMax::setValues(RiseFallMinMax *values)
{
  for (size_t rf_index = 0 ; rf_index < RiseFall::index_count ; rf_index++) {
    for (size_t mm_index = 0; mm_index < MinMax::index_count; mm_index++) {
      values_[rf_index][mm_index] = values->values_[rf_index][mm_index];
      exists_[rf_index][mm_index] = values->exists_[rf_index][mm_index];
    }
  }
}

void
RiseFallMinMax::value(const RiseFall *rf,
                      const MinMax *min_max,
                      // Return values.
                      float &value,
                      bool &exists) const
{
  exists = exists_[rf->index()][min_max->index()];
  if (exists)
    value = values_[rf->index()][min_max->index()];
}

float
RiseFallMinMax::value(const MinMax *min_max) const
{
  float rise = value(RiseFall::rise(), min_max);
  float fall = value(RiseFall::fall(), min_max);
  if (min_max->compare(rise, fall))
    return rise;
  else
    return fall;
}

float
RiseFallMinMax::value(const RiseFall *rf,
                      const MinMax *min_max) const
{
  size_t rf_index = rf->index();
  size_t mm_index = min_max->index();
  if (exists_[rf_index][mm_index])
    return values_[rf->index()][mm_index];
  else
    return 0.0;
}

bool
RiseFallMinMax::hasValue() const
{
  return !empty();
}

void
RiseFallMinMax::maxValue(// Return values
                         float &max_value,
                         bool &exists) const
{
  max_value = MinMax::max()->initValue();
  exists = false;
  for (size_t rf_index = 0 ; rf_index < RiseFall::index_count ; rf_index++) {
    for (size_t mm_index = 0; mm_index < MinMax::index_count; mm_index++) {
      if (exists_[rf_index][mm_index]) {
        max_value = std::max(max_value, values_[rf_index][mm_index]);
        exists = true;
      }
    }
  }
}

bool
RiseFallMinMax::empty() const
{
  for (auto rf_exists : exists_) {
    for (size_t mm_index = 0; mm_index < MinMax::index_count; mm_index++) {
      if (rf_exists[mm_index])
        return false;
    }
  }
  return true;
}

bool
RiseFallMinMax::hasValue(const RiseFall *rf, const MinMax *min_max) const
{
  return exists_[rf->index()][min_max->index()];
}

void
RiseFallMinMax::mergeWith(RiseFallMinMax *rfmm)
{
  for (const MinMax *min_max : MinMax::range()) {
    int mm_index = min_max->index();
    for (size_t rf_index : RiseFall::rangeIndex()) {
      bool exists1 = exists_[rf_index][mm_index];
      bool exists2 = rfmm->exists_[rf_index][mm_index];
      if (exists1 && exists2) {
        float rfmm_value = rfmm->values_[rf_index][mm_index];
        if (min_max->compare(rfmm_value, values_[rf_index][mm_index]))
          values_[rf_index][mm_index] = rfmm_value;
      }
      else if (!exists1 && exists2) {
        values_[rf_index][mm_index] = rfmm->values_[rf_index][mm_index];
        exists_[rf_index][mm_index] = true;
      }
    }
  }
}

bool
RiseFallMinMax::equal(const RiseFallMinMax *values) const
{
  for (size_t rf_index = 0 ; rf_index < RiseFall::index_count ; rf_index++) {
    for (size_t mm_index = 0; mm_index < MinMax::index_count; mm_index++) {
      bool exists1 = exists_[rf_index][mm_index];
      bool exists2 = values->exists_[rf_index][mm_index];
      if (exists1 != exists2)
        return false;
      if (exists1 && exists2
          && values_[rf_index][mm_index] != values->values_[rf_index][mm_index])
        return false;
    }
  }
  return true;
}

bool
RiseFallMinMax::isOneValue() const
{
  float value;
  return isOneValue(value);
}

bool
RiseFallMinMax::isOneValue(float &value) const
{
  if (exists_[0][0]) {
    value = values_[0][0];
    for (size_t rf_index = 0 ; rf_index < RiseFall::index_count ; rf_index++) {
      for (size_t mm_index=0; mm_index<MinMax::index_count;mm_index++) {
        if (!exists_[rf_index][mm_index]
            || values_[rf_index][mm_index] != value)
          return false;
      }
    }
    return true;
  }
  else
    return false;
}

bool
RiseFallMinMax::isOneValue(const MinMax *min_max,
                           // Return values.
                           float &value) const
{
  size_t mm_index = min_max->index();
  if (exists_[0][mm_index]) {
    value = values_[0][mm_index];
    for (size_t rf_index = 0 ; rf_index < RiseFall::index_count ; rf_index++) {
      if (!exists_[rf_index][mm_index]
          || values_[rf_index][mm_index] != value)
        return false;
    }
    return true;
  }
  else
    return false;
}

} // namespace sta
