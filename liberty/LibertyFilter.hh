// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, The OpenROAD Authors

// OpenROAD fork: views of a liberty library that drop groups as they are
// parsed.

#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "LibertyClass.hh"
#include "LibertyParser.hh"

namespace sta {

class Report;

// What a filtered read keeps of a library.
//  interface: cells, buses, bundles, pins and their attributes; no
//    timing, timing check, power or current groups.
//  drive: interface, plus every timing group that is not combinational
//    (checks, clock-to-output arcs, clock tree paths) and of a pin's
//    combinational arcs one for each related_pin, timing_type and
//    timing_sense: the unconditional arc (no when or mode), or every
//    conditional arc when there is none. No path through the pin is lost,
//    and its drive is the unconditional arc's, not a conditional one's.
//  Both drop the power, current, noise and receiver capacitance groups,
//  wherever they are.
// Errors on a name other than "", "full", "interface" or "drive".
LibertyFilter
libertyFilter(std::string_view name,
              Report *report);

// Passes the events of the groups a filter keeps to another visitor and
// deletes each dropped group from its parent's parse tree when it ends.
// A timing group is held until its timing_type is known, and a
// combinational one until its parent ends, when the arcs to keep are
// known. The file's root group is always kept.
class LibertyFilterVisitor : public LibertyGroupVisitor
{
public:
  LibertyFilterVisitor(LibertyFilter filter,
                       LibertyGroupVisitor *visitor);
  void begin(const LibertyGroup *group,
             LibertyGroup *parent_group) override;
  void end(const LibertyGroup *group,
           LibertyGroup *parent_group) override;
  void visitAttr(const LibertySimpleAttr *attr) override;
  void visitAttr(const LibertyComplexAttr *attr) override;
  void visitVariable(LibertyVariable *variable) override;
  bool dropsGroup(std::string_view type) override;
  bool dropsOpenGroup() override;

private:
  enum class EventKind { begin, end, simple_attr, complex_attr, variable };
  struct Event
  {
    EventKind kind;
    const void *object;
    // begin, end: the parent group. simple_attr: the group the attribute
    // is in.
    LibertyGroup *parent;
    // simple_attr: the attribute's name.
    std::string name;
  };

  // A combinational timing group held until its parent group ends.
  struct Arc
  {
    const LibertyGroup *group;
    LibertyGroup *parent;
    // related_pin, related_bus_pins, timing_type and timing_sense.
    std::string key;
    // Has a when or a mode.
    bool conditional;
    std::vector<Event> events;
  };

  bool isDropped(std::string_view type) const;
  void holdEvent(Event &&event);
  void releaseHeld();
  void holdArc(const LibertyGroup *group,
               LibertyGroup *parent_group);
  void decideArcs();
  void forward(const Event &event);

  LibertyFilter filter_;
  LibertyGroupVisitor *visitor_;
  // Depth of open groups inside the dropped group being skipped, 0 when
  // none is.
  int drop_depth_ = 0;
  // A timing group whose timing_type is not yet known, or that is
  // combinational, and the events under it, held until it ends.
  const LibertyGroup *held_ = nullptr;
  std::vector<const LibertyGroup*> held_stack_;
  std::vector<Event> held_events_;
  // The combinational arcs held under each open group that is passed on;
  // empty before the root group begins.
  std::vector<std::vector<Arc>> frames_;
};

} // namespace sta
