// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, The OpenROAD Authors

#include "LibertyFilter.hh"

#include <array>

#include "Report.hh"

namespace sta {

// The power, current and parasitic groups of a pin or cell: the bulk of a
// library after its timing tables, and read by no timing analysis.
static constexpr std::array<std::string_view, 10> power_groups = {
  "internal_power",
  "leakage_power",
  "leakage_current",
  "dynamic_current",
  "intrinsic_parasitic",
  "receiver_capacitance",
  "output_current_rise",
  "output_current_fall",
  "ccsn_first_stage",
  "ccsn_last_stage",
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
LibertyFilterVisitor::dropsGroup(std::string_view type)
{
  bool drops = false;
  if (filter_ != LibertyFilter::none && drop_depth_ == 0 && held_ == nullptr) {
    drops = filter_ == LibertyFilter::interface && type == "timing";
    for (std::string_view power : power_groups)
      drops |= type == power;
  }
  return drops;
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
  else if (held_) {
    held_events_.push_back({EventKind::begin, group, parent_group, {}});
    held_stack_.push_back(group);
  }
  else if (dropsGroup(group->type()))
    drop_depth_ = 1;
  else if (filter_ == LibertyFilter::drive && group->type() == "timing") {
    held_ = group;
    held_events_.push_back({EventKind::begin, group, parent_group, {}});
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
    held_events_.push_back({EventKind::end, group, parent_group, {}});
    held_stack_.pop_back();
    if (held_stack_.empty()) {
      // No timing_type: liberty reads the arc as combinational.
      if (!decideHeld("")) {
        drop_depth_ = 0;
        parent_group->deleteSubgroup(group);
      }
    }
  }
  else
    forward({EventKind::end, group, parent_group, {}});
}

void
LibertyFilterVisitor::visitAttr(const LibertySimpleAttr *attr)
{
  if (drop_depth_ == 0) {
    if (held_) {
      held_events_.push_back({EventKind::simple_attr, attr,
                              const_cast<LibertyGroup*>(held_stack_.back()),
                              attr->name()});
      if (held_stack_.size() == 1 && attr->name() == "timing_type")
        decideHeld(attr->stringValue());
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
      held_events_.push_back({EventKind::complex_attr, attr, nullptr, {}});
    else
      visitor_->visitAttr(attr);
  }
}

void
LibertyFilterVisitor::visitVariable(LibertyVariable *variable)
{
  if (drop_depth_ == 0) {
    if (held_)
      held_events_.push_back({EventKind::variable, variable, nullptr, {}});
    else
      visitor_->visitVariable(variable);
  }
}

// Keeps the held timing group, passing on its events so far, or drops it.
// Returns whether it is kept.
bool
LibertyFilterVisitor::decideHeld(const std::string &timing_type)
{
  const std::string kind = timing_type.empty() ? "combinational" : timing_type;
  bool keep = true;
  if (kind.starts_with("combinational")) {
    // The frame of the group the timing group is in.
    std::set<std::string> &kept = kept_.back();
    keep = kept.insert(kind).second;
  }
  std::vector<Event> events;
  events.swap(held_events_);
  int open = held_stack_.size();
  held_ = nullptr;
  held_stack_.clear();
  if (keep) {
    for (const Event &event : events)
      forward(event);
  }
  else
    drop_depth_ = open;
  return keep;
}

void
LibertyFilterVisitor::forward(const Event &event)
{
  switch (event.kind) {
    case EventKind::begin:
      kept_.emplace_back();
      visitor_->begin(static_cast<const LibertyGroup*>(event.object),
                      event.parent);
      break;
    case EventKind::end:
      kept_.pop_back();
      visitor_->end(static_cast<const LibertyGroup*>(event.object),
                    event.parent);
      break;
    case EventKind::simple_attr:
      // A later attribute of the same name in the same group replaced
      // (and deleted) this one; the later one has its own event.
      if (event.parent == nullptr
          || event.parent->findSimpleAttr(event.name) == event.object)
        visitor_->visitAttr(static_cast<const LibertySimpleAttr*>(event.object));
      break;
    case EventKind::complex_attr:
      visitor_->visitAttr(static_cast<const LibertyComplexAttr*>(event.object));
      break;
    case EventKind::variable:
      visitor_->visitVariable(
        static_cast<LibertyVariable*>(const_cast<void*>(event.object)));
      break;
  }
}

} // namespace sta
