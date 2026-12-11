// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, The OpenROAD Authors

#include "LibertyFilter.hh"

#include <array>
#include <map>

#include "Error.hh"
#include "Report.hh"

namespace sta {

// The power, current, noise and parasitic groups of a pin, cell or timing
// group: the bulk of a library after its timing tables, which are all the
// filtered views time with.
static constexpr std::array<std::string_view, 21> power_groups = {
  "internal_power",
  "leakage_power",
  "leakage_current",
  "dynamic_current",
  "intrinsic_parasitic",
  "receiver_capacitance",
  "receiver_capacitance_rise",
  "receiver_capacitance_fall",
  "receiver_capacitance1_rise",
  "receiver_capacitance1_fall",
  "receiver_capacitance2_rise",
  "receiver_capacitance2_fall",
  "output_current_rise",
  "output_current_fall",
  "ccsn_first_stage",
  "ccsn_last_stage",
  "input_ccb",
  "output_ccb",
  "dc_current",
  "pg_current",
  "electromigration",
};

// The timing groups the interface filter drops, besides the power groups.
static constexpr std::array<std::string_view, 3> timing_groups = {
  "timing",
  "min_pulse_width",
  "minimum_period",
};

LibertyFilter
libertyFilter(std::string_view name,
              Report *report)
{
  LibertyFilter filter = LibertyFilter::none;
  if (name == "interface")
    filter = LibertyFilter::interface;
  else if (name == "drive")
    filter = LibertyFilter::drive;
  else if (!name.empty() && name != "full")
    report->error(1890, "-filter {} is not full, interface or drive.", name);
  return filter;
}

LibertyFilterVisitor::LibertyFilterVisitor(LibertyFilter filter,
                                           LibertyGroupVisitor *visitor) :
  filter_(filter),
  visitor_(visitor)
{
}

bool
LibertyFilterVisitor::isDropped(std::string_view type) const
{
  bool dropped = false;
  for (std::string_view power : power_groups)
    dropped |= type == power;
  if (filter_ == LibertyFilter::interface) {
    for (std::string_view timing : timing_groups)
      dropped |= type == timing;
  }
  return dropped;
}

// The file's root group is never dropped, so every dropped group has a
// parent to be deleted from. A group in a held timing group is dropped too.
bool
LibertyFilterVisitor::dropsGroup(std::string_view type)
{
  return filter_ != LibertyFilter::none
    && drop_depth_ == 0
    && !frames_.empty()
    && isDropped(type);
}

bool
LibertyFilterVisitor::dropsOpenGroup()
{
  return drop_depth_ == 1;
}

void
LibertyFilterVisitor::begin(const LibertyGroup *group,
                            LibertyGroup *parent_group)
{
  if (drop_depth_ > 0)
    drop_depth_++;
  else if (dropsGroup(group->type()))
    drop_depth_ = 1;
  else if (held_) {
    holdEvent({EventKind::begin, group, parent_group, {}});
    held_stack_.push_back(group);
  }
  else if (filter_ == LibertyFilter::drive
           && group->type() == "timing"
           && !frames_.empty()) {
    held_ = group;
    holdEvent({EventKind::begin, group, parent_group, {}});
    held_stack_.push_back(group);
  }
  else
    forward({EventKind::begin, group, parent_group, {}});
}

void
LibertyFilterVisitor::end(const LibertyGroup *group,
                          LibertyGroup *parent_group)
{
  if (drop_depth_ > 0) {
    if (--drop_depth_ == 0)
      parent_group->deleteSubgroup(group);
  }
  else if (held_) {
    holdEvent({EventKind::end, group, parent_group, {}});
    held_stack_.pop_back();
    // A timing group that ends held is combinational: no timing_type is
    // read as combinational.
    if (held_stack_.empty())
      holdArc(group, parent_group);
  }
  else {
    decideArcs();
    forward({EventKind::end, group, parent_group, {}});
  }
}

void
LibertyFilterVisitor::visitAttr(const LibertySimpleAttr *attr)
{
  if (drop_depth_ == 0) {
    if (held_) {
      holdEvent({EventKind::simple_attr, attr,
                 const_cast<LibertyGroup*>(held_stack_.back()),
                 attr->name()});
      if (held_stack_.size() == 1
          && attr->name() == "timing_type"
          && !attr->stringValue().starts_with("combinational"))
        releaseHeld();
    }
    else
      visitor_->visitAttr(attr);
  }
}

void
LibertyFilterVisitor::visitAttr(const LibertyComplexAttr *attr)
{
  if (drop_depth_ == 0) {
    if (held_)
      holdEvent({EventKind::complex_attr, attr, nullptr, {}});
    else
      visitor_->visitAttr(attr);
  }
}

void
LibertyFilterVisitor::visitVariable(LibertyVariable *variable)
{
  if (drop_depth_ == 0) {
    if (held_)
      holdEvent({EventKind::variable, variable, nullptr, {}});
    else
      visitor_->visitVariable(variable);
  }
}

void
LibertyFilterVisitor::holdEvent(Event &&event)
{
  if (event.kind == EventKind::simple_attr) {
    // The group kept only this attribute and deleted the one of the same
    // name before it, whose address a later attribute may reuse.
    for (Event &held : held_events_) {
      if (held.kind == EventKind::simple_attr
          && held.parent == event.parent
          && held.name == event.name)
        held.object = nullptr;
    }
  }
  held_events_.push_back(std::move(event));
}

// Passes on the held timing group, which is not combinational, and its
// events so far.
void
LibertyFilterVisitor::releaseHeld()
{
  std::vector<Event> events;
  events.swap(held_events_);
  held_ = nullptr;
  held_stack_.clear();
  for (const Event &event : events)
    forward(event);
}

void
LibertyFilterVisitor::holdArc(const LibertyGroup *group,
                              LibertyGroup *parent_group)
{
  std::string key = group->findAttrString("related_pin");
  key += '\n';
  key += group->findAttrString("related_bus_pins");
  key += '\n';
  const std::string &timing_type = group->findAttrString("timing_type");
  key += timing_type.empty() ? "combinational" : timing_type;
  key += '\n';
  key += group->findAttrString("timing_sense");
  bool conditional = group->findSimpleAttr("when") != nullptr
    || group->findComplexAttr("mode") != nullptr;
  std::vector<Event> events;
  events.swap(held_events_);
  held_ = nullptr;
  frames_.back().push_back({group, parent_group, std::move(key), conditional,
                            std::move(events)});
}

// The group whose frame is on top ends: of its combinational arcs, keeps
// the first unconditional arc of each key, or every arc of a key that has
// none, and deletes the others.
void
LibertyFilterVisitor::decideArcs()
{
  std::vector<Arc> arcs;
  arcs.swap(frames_.back());
  std::map<std::string, const LibertyGroup*> unconditional;
  for (const Arc &arc : arcs) {
    if (!arc.conditional)
      unconditional.emplace(arc.key, arc.group);
  }
  for (const Arc &arc : arcs) {
    auto it = unconditional.find(arc.key);
    if (it == unconditional.end() || it->second == arc.group) {
      for (const Event &event : arc.events)
        forward(event);
    }
    else
      arc.parent->deleteSubgroup(arc.group);
  }
}

void
LibertyFilterVisitor::forward(const Event &event)
{
  switch (event.kind) {
    case EventKind::begin:
      frames_.emplace_back();
      visitor_->begin(static_cast<const LibertyGroup*>(event.object),
                      event.parent);
      break;
    case EventKind::end:
      frames_.pop_back();
      visitor_->end(static_cast<const LibertyGroup*>(event.object),
                    event.parent);
      break;
    case EventKind::simple_attr:
      // Null when a later attribute of the same name replaced it.
      if (event.object)
        visitor_->visitAttr(static_cast<const LibertySimpleAttr*>(event.object));
      break;
    case EventKind::complex_attr:
      visitor_->visitAttr(static_cast<const LibertyComplexAttr*>(event.object));
      break;
    case EventKind::variable:
      visitor_->visitVariable(
        static_cast<LibertyVariable*>(const_cast<void*>(event.object)));
      break;
    default:
      criticalError(1893, "unknown liberty filter event");
  }
}

} // namespace sta
