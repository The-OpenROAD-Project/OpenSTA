// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, The OpenROAD Authors

// OpenROAD fork: views of a liberty library that drop groups as they are
// parsed.

#pragma once

#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "LibertyClass.hh"
#include "LibertyParser.hh"

namespace sta {

class Report;

// What a filtered read keeps of a library.
//  interface: cells, buses, bundles, pins and their attributes; no
//    timing, power or current groups.
//  drive: interface, plus every timing group that is not combinational
//    (checks, clock-to-output arcs, clock tree paths) and of each pin's
//    combinational arcs the first of each timing_type: a timing model
//    drives an output with one driver, so one arc gives the pin's drive.
// Errors on a name other than "", "full", "interface" or "drive".
LibertyFilter
libertyFilter(std::string_view name,
              Report *report);

// Passes the events of the groups a filter keeps to another visitor and
// deletes each dropped group from its parent's parse tree when it ends.
// A timing group is held until its timing_type is known.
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

  bool decideHeld(const std::string &timing_type);
  void forward(const Event &event);

  LibertyFilter filter_;
  LibertyGroupVisitor *visitor_;
  // Depth of open groups inside the dropped group being skipped, 0 when
  // none is.
  int drop_depth_ = 0;
  // A timing group whose timing_type is not yet known, and the events
  // under it, held until it is.
  const LibertyGroup *held_ = nullptr;
  std::vector<const LibertyGroup*> held_stack_;
  std::vector<Event> held_events_;
  // The combinational timing_types kept under each open group.
  std::vector<std::set<std::string>> kept_;
};

} // namespace sta
