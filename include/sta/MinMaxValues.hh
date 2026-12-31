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

#include "Error.hh"
#include "MinMax.hh"

namespace sta {

template <class TYPE>
class MinMaxValues
{
public:
  MinMaxValues()
  {
    clear();
  }

  MinMaxValues(TYPE init_value)
  {
    int mm_index;

    mm_index = MinMax::minIndex();
    values_[mm_index] = init_value;
    exists_[mm_index] = true;

    mm_index = MinMax::maxIndex();
    values_[mm_index] = init_value;
    exists_[mm_index] = true;
  }

  void
  clear()
  {
    exists_[MinMax::minIndex()] = false;
    exists_[MinMax::maxIndex()] = false;
  }

  void
  clear(const MinMaxAll *min_max)
  {
    exists_[min_max->index()] = false;
  }

  bool
  empty()
  {
    return !exists_[MinMax::minIndex()]
      && !exists_[MinMax::maxIndex()];
  }

  void
  setValue(TYPE value)
  {
    for (size_t mm_index : MinMax::rangeIndex()) {
      values_[mm_index] = value;
      exists_[mm_index] = true;
    }
  }

  void
  setValue(const MinMaxAll *min_max,
           TYPE value)
  {
    for (size_t mm_index : min_max->rangeIndex()) {
      values_[mm_index] = value;
      exists_[mm_index] = true;
    }
  }

  void
  setValue(const MinMax *min_max,
           TYPE value)
  {
    size_t mm_index = min_max->index();
    values_[mm_index] = value;
    exists_[mm_index] = true;
  }

  void
  mergeValue(const MinMax *min_max,
             TYPE value)
  {
    size_t mm_index = min_max->index();
    if (!exists_[mm_index]
        || min_max->compare(value, values_[mm_index])) {
      values_[mm_index] = value;
      exists_[mm_index] = true;
    }
  }

  TYPE
  value(const MinMax *min_max) const
  {
    size_t mm_index = min_max->index();
    bool exists = exists_[mm_index];
    if (exists)
      return values_[mm_index];
    else {
      criticalError(226, "uninitialized value reference");
      return 0.0;
    }
  }

  void
  value(const MinMax *min_max,
        // Return values.
        TYPE &value,
        bool &exists) const
  {
    int mm_index = min_max->index();
    exists = exists_[mm_index];
    value = values_[mm_index];
  }

  bool
  hasValue(const MinMax *min_max) const
  {
    int mm_index = min_max->index();
    return exists_[mm_index];
  }

  void
  removeValue(const MinMaxAll *min_max)
  {
    for (size_t mm_index : min_max->rangeIndex())
      exists_[mm_index] = false;
  }

  static bool equal(const MinMaxValues *values1,
                    const MinMaxValues *values2)
  {
    return ((!values1->exists_[MinMax::minIndex()]
             && !values2->exists_[MinMax::minIndex()])
            || (values1->exists_[MinMax::minIndex()]
                && values2->exists_[MinMax::minIndex()]
                && values1->values_[MinMax::minIndex()] 
                == values2->values_[MinMax::minIndex()]))
      && ((!values1->exists_[MinMax::maxIndex()]
           && !values2->exists_[MinMax::maxIndex()])
         || (values1->exists_[MinMax::maxIndex()]
             && values2->exists_[MinMax::maxIndex()]
             && values1->values_[MinMax::maxIndex()] 
             == values2->values_[MinMax::maxIndex()]));
  }

  static int cmp(const MinMaxValues *values1,
                 const MinMaxValues *values2)
  {
    if (!values1->exists_[MinMax::minIndex()]
        && !values2->exists_[MinMax::minIndex()]
        && !values1->exists_[MinMax::maxIndex()]
        && !values2->exists_[MinMax::maxIndex()])
      return 0;
    if (!values1->exists_[MinMax::minIndex()]
        && values2->exists_[MinMax::minIndex()])
      return -1;
    if (values1->exists_[MinMax::minIndex()]
        && !values2->exists_[MinMax::minIndex()])
      return 1;
    if (!values1->exists_[MinMax::maxIndex()]
        && values2->exists_[MinMax::maxIndex()])
      return -1;
    if (values1->exists_[MinMax::maxIndex()]
        && !values2->exists_[MinMax::maxIndex()])
      return 1;
    if (values1->values_[MinMax::minIndex()] < values2->values_[MinMax::minIndex()])
      return -1;
    if (values1->values_[MinMax::minIndex()] > values2->values_[MinMax::minIndex()])
      return 1;
    if (values1->values_[MinMax::maxIndex()] < values2->values_[MinMax::maxIndex()])
      return -1;
    if (values1->values_[MinMax::maxIndex()] > values2->values_[MinMax::maxIndex()])
      return 1;
    return 0;
  }

  static bool isZero(const MinMaxValues *values)
  {
    return values->exists_[MinMax::minIndex()]
      && values->values_[MinMax::minIndex()] == 0.0
      && values->exists_[MinMax::maxIndex()]
      && values->values_[MinMax::maxIndex()] == 0.0;
  }

private:
  TYPE values_[MinMax::index_count];
  bool exists_[MinMax::index_count];
};

using MinMaxFloatValues = MinMaxValues<float>;
using MinMaxIntValues = MinMaxValues<int>;

} // namespace sta
