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

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>

#include "LibertyClass.hh"
#include "NetworkClass.hh"
#include "PowerClass.hh"
#include "SdcClass.hh"
#include "SearchClass.hh"

namespace sta {

class Sta;
class PropertyValue;
class Scene;
class Mode;
// OpenROAD fork: analysis_corner support.
class AnalysisCorner;

template<class TYPE>
class PropertyRegistry
{
public:
  using PropertyHandler = std::function<PropertyValue (TYPE object, Sta *sta)>;
  // OpenROAD fork: handler removal and hasProperty lookup.
  void defineProperty(std::string_view property,
                      PropertyHandler handler)
  {
    if (handler)
      registry_[std::string(property)] = std::move(handler);
    else {
      auto itr = registry_.find(property);
      if (itr != registry_.end())
        registry_.erase(itr);
    }
  }
  bool hasProperty(std::string_view property) const
  {
    return registry_.find(property) != registry_.end();
  }
  PropertyValue getProperty(TYPE object,
                            std::string_view property,
                            std::string_view type_name,
                            Sta *sta) const;

private:
  std::map<std::string, PropertyHandler, std::less<>> registry_;
};

// Adding a new property type
//  value union (string values use std::string* so the union stays trivial)
//  enum Type
//  constructor
//  copy constructor switch clause
//  move constructor switch clause
//  operator= &  switch clause
//  operator= && switch clause
//  StaTcl.i swig %typemap(out) PropertyValue switch clause

class PropertyValue
{
public:
  enum class Type { none, string, float_, bool_,
                    library, cell, port,
                    liberty_library, liberty_cell, liberty_port,
                    instance, pin, pins, net,
                    clk, clks, paths, pwr_activity };
  PropertyValue();
  explicit PropertyValue(std::string_view value);
  explicit PropertyValue(std::string value);
  PropertyValue(float value,
                const Unit *unit);
  explicit PropertyValue(bool value);
  PropertyValue(const Library *value);
  PropertyValue(const Cell *value);
  PropertyValue(const Port *value);
  PropertyValue(const LibertyLibrary *value);
  PropertyValue(const LibertyCell *value);
  PropertyValue(const LibertyPort *value);
  PropertyValue(const Instance *value);
  PropertyValue(const Pin *value);
  PropertyValue(PinSeq *value);
  PropertyValue(PinSet *value);
  PropertyValue(const PinSet &value);
  PropertyValue(const Net *value);
  PropertyValue(const Clock *value);
  PropertyValue(ClockSeq *value);
  PropertyValue(ClockSet *value);
  PropertyValue(ConstPathSeq *value);
  PropertyValue(PwrActivity *value);
  PropertyValue(const PropertyValue &value);
  PropertyValue(PropertyValue &&value) noexcept;
  ~PropertyValue();
  Type type() const { return type_; }
  const Unit *unit() const { return unit_; }

  std::string to_string(const Network *network) const;
  const std::string &stringValue() const; // valid for type string
  float floatValue() const;        // valid for type float
  bool boolValue() const;          // valid for type bool
  const LibertyLibrary *libertyLibrary() const { return liberty_library_; }
  const LibertyCell *libertyCell() const { return liberty_cell_; }
  const LibertyPort *libertyPort() const { return liberty_port_; }
  const Library *library() const { return library_; }
  const Cell *cell() const { return cell_; }
  const Port *port() const { return port_; }
  const Instance *instance() const { return inst_; }
  const Pin *pin() const { return pin_; }
  PinSeq *pins() const { return pins_; }
  const Net *net() const { return net_; }
  const Clock *clock() const { return clk_; }
  ClockSeq *clocks() const { return clks_; }
  ConstPathSeq *paths() const { return paths_; }
  PwrActivity pwrActivity() const { return pwr_activity_; }

  // Copy assignment.
  PropertyValue &operator=(const PropertyValue &);
  // Move assignment.
  PropertyValue &operator=(PropertyValue &&) noexcept;

private:
  void destroyActive();

  Type type_;
  union {
    // Use heap string to simplify initialization/destrucction.
    std::string *string_;
    float float_;
    bool bool_;
    const Library *library_;
    const Cell *cell_;
    const Port *port_;
    const LibertyLibrary *liberty_library_;
    const LibertyCell *liberty_cell_;
    const LibertyPort *liberty_port_;
    const Instance *inst_;
    const Pin *pin_;
    PinSeq *pins_;
    const Net *net_;
    const Clock *clk_;
    ClockSeq *clks_;
    ConstPathSeq *paths_;
    PwrActivity pwr_activity_;
  };
  const Unit *unit_;
};

// Key for user-defined property values: the object instance and the
// property name.
class PropertyKey
{
public:
  PropertyKey(const void *object,
              std::string_view property);
  bool operator<(const PropertyKey &key) const;

private:
  const void *object() const { return object_; }

  const void *object_;
  std::string property_;

  friend class Properties;
};

class Properties
{
public:
  Properties(Sta *sta);

  PropertyValue getProperty(const Library *lib,
                            std::string_view property);
  PropertyValue getProperty(const LibertyLibrary *lib,
                            std::string_view property);
  PropertyValue getProperty(const Cell *cell,
                            std::string_view property);
  PropertyValue getProperty(const LibertyCell *cell,
                            std::string_view property);
  PropertyValue getProperty(const Port *port,
                            std::string_view property);
  PropertyValue getProperty(const LibertyPort *port,
                            std::string_view property);
  PropertyValue getProperty(const Instance *inst,
                            std::string_view property);
  PropertyValue getProperty(const Pin *pin,
                            std::string_view property);
  PropertyValue getProperty(const Net *net,
                            std::string_view property);
  PropertyValue getProperty(Edge *edge,
                            std::string_view property);
  PropertyValue getProperty(const Clock *clk,
                            std::string_view property);
  PropertyValue getProperty(const Scene *scene,
                            std::string_view property);
  PropertyValue getProperty(const Mode *mode,
                            std::string_view property);
  // OpenROAD fork: analysis_corner support.
  PropertyValue getProperty(const AnalysisCorner *corner,
                            std::string_view property);
  PropertyValue getProperty(PathEnd *end,
                            std::string_view property);
  PropertyValue getProperty(Path *path,
                            std::string_view property);
  PropertyValue getProperty(TimingArcSet *arc_set,
                            std::string_view property);

  // Define handler for external property. Passing an empty handler removes
  // a previously registered external handler (user properties defined via
  // define_property cannot be cleared).
  // properties->defineProperty("foo",
  //                            [] (const Instance *, Sta *) -> PropertyValue {
  //                              return PropertyValue(std::string("bar"));
  //                            });
  void defineProperty(std::string_view property,
                      const PropertyRegistry<const Library *>::PropertyHandler &handler);
  void defineProperty(std::string_view property,
                      const PropertyRegistry<const LibertyLibrary *>::PropertyHandler &handler);
  void defineProperty(std::string_view property,
                      const PropertyRegistry<const Cell *>::PropertyHandler &handler);
  void defineProperty(std::string_view property,
                      const PropertyRegistry<const LibertyCell *>::PropertyHandler &handler);
  void defineProperty(std::string_view property,
                      const PropertyRegistry<const Port *>::PropertyHandler &handler);
  void defineProperty(std::string_view property,
                      const PropertyRegistry<const LibertyPort *>::PropertyHandler &handler);
  void defineProperty(std::string_view property,
                      const PropertyRegistry<const Instance *>::PropertyHandler &handler);
  void defineProperty(std::string_view property,
                      const PropertyRegistry<const Pin *>::PropertyHandler &handler);
  void defineProperty(std::string_view property,
                      const PropertyRegistry<const Net *>::PropertyHandler &handler);
  void defineProperty(std::string_view property,
                      const PropertyRegistry<const Clock *>::PropertyHandler &handler);
  void defineProperty(std::string_view property,
                      const PropertyRegistry<const Scene *>::PropertyHandler &handler);
  void defineProperty(std::string_view property,
                      const PropertyRegistry<const Mode *>::PropertyHandler &handler);
  // OpenROAD fork: analysis_corner support.
  void defineProperty(std::string_view property,
                      const PropertyRegistry<const AnalysisCorner *>::PropertyHandler &handler);

  // User-defined, per-object mutable properties. defineProperty registers
  // a property of the given value type ("bool", "float" or "string");
  // setProperty sets the value on one object. Objects the property was never
  // set on read back as an empty (none) value. The property is read through
  // the same registry path as every other property so get_property /
  // get_* -filter work unchanged.
  template<class TYPE>
  void defineProperty(std::string_view object_type,
                      std::string_view property,
                      std::string_view value_type);
  void setProperty(const void *object,
                   std::string_view object_type,
                   std::string_view property,
                   std::string_view value);

  // User string property value, or empty if undeclared, unset, or not a string.
  // These accessors are specifically used for verilog attributes.
  std::string stringProperty(const Cell *cell,
                             std::string_view property) const;
  std::string stringProperty(const Instance *inst,
                             std::string_view property) const;
  std::string stringProperty(const Pin *pin,
                             std::string_view property) const;

  // Drop stored user property values (network objects are destroyed on
  // readNetlistBefore). Property definitions stay registered.
  void clearUserPropertyValues();
  // Values are keyed by the object's address, so an object made later at
  // the address of a deleted one would take the deleted object's values.
  void deleteUserPropertyValues(const void *object);

  // True if a user-defined property of this name was declared (via
  // defineProperty) on this object type.
  bool isUserProperty(std::string_view object_type,
                      std::string_view property) const;

protected:
  PropertyValue portSlew(const Port *port,
                         const RiseFallBoth *rf,
                         const MinMax *min_max);
  PropertyValue portSlack(const Port *port,
                          const RiseFallBoth *rf,
                          const MinMax *min_max);
  PropertyValue pinArrival(const Pin *pin,
                           const RiseFallBoth *rf,
                           const MinMax *min_max);

  PropertyValue pinSlack(const Pin *pin,
                         const RiseFallBoth *rf,
                         const MinMax *min_max);
  PropertyValue pinSlew(const Pin *pin,
                        const RiseFallBoth *rf,
                        const MinMax *min_max);

  PropertyValue delayPropertyValue(Delay delay);
  PropertyValue resistancePropertyValue(float res);
  PropertyValue capacitancePropertyValue(float cap);
  PropertyValue edgeDelay(Edge *edge,
                          const RiseFall *rf,
                          const MinMax *min_max);
  PropertyValue::Type propertyType(std::string_view type);
  PropertyValue coercePropertyValue(PropertyValue::Type type,
                                    std::string_view value);
  // OpenROAD fork: disallow clearing user-defined properties.
  template<class TYPE>
  void defineProperty(
    PropertyRegistry<TYPE> &registry,
    std::string_view object_type,
    std::string_view property,
    const typename PropertyRegistry<TYPE>::PropertyHandler &handler);

  PropertyRegistry<const Library*> registry_library_;
  PropertyRegistry<const LibertyLibrary*> registry_liberty_library_;
  PropertyRegistry<const Cell*> registry_cell_;
  PropertyRegistry<const LibertyCell*> registry_liberty_cell_;
  PropertyRegistry<const Port*> registry_port_;
  PropertyRegistry<const LibertyPort*> registry_liberty_port_;
  PropertyRegistry<const Instance*> registry_instance_;
  PropertyRegistry<const Pin*> registry_pin_;
  PropertyRegistry<const Net*> registry_net_;
  PropertyRegistry<const Clock*> registry_clock_;
  PropertyRegistry<const Scene*> registry_scene_;
  PropertyRegistry<const Mode*> registry_mode_;
  // OpenROAD fork: analysis_corner support.
  PropertyRegistry<const AnalysisCorner*> registry_analysis_corner_;

  // Value types of user-defined properties keyed by object type name and
  // property name.
  std::map<std::pair<std::string, std::string>, PropertyValue::Type> prop_types_;
  // User-defined property values.
  std::map<PropertyKey, PropertyValue> prop_values_;

  Sta *sta_;
};

} // namespace sta
