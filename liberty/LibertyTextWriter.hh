// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, The OpenROAD Authors

// OpenROAD fork: liberty text written as a library is parsed, so a library
// of any size is converted, from text or binary liberty, in the memory of
// its largest pin.

#pragma once

#include <cstdio>
#include <string>

#include "LibertyClass.hh"
#include "LibertyParser.hh"

namespace sta {

class Report;

class LibertyTextWriter : public LibertyGroupVisitor
{
public:
  LibertyTextWriter(FILE *stream);
  void begin(const LibertyGroup *group,
             LibertyGroup *parent_group) override;
  void end(const LibertyGroup *group,
           LibertyGroup *parent_group) override;
  void visitAttr(const LibertySimpleAttr *attr) override;
  void visitAttr(const LibertyComplexAttr *attr) override;
  void visitVariable(LibertyVariable *variable) override;

private:
  void indent();
  void appendValue(const LibertyAttrValue *value);
  void flush();

  FILE *stream_;
  std::string line_;
  int depth_ = 0;
};

// Writes in_filename, text or binary liberty, as liberty text, keeping
// what filter keeps.
void
writeLibertyText(const char *in_filename,
                 const char *out_filename,
                 LibertyFilter filter,
                 Report *report);

} // namespace sta
