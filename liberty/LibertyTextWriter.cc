// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, The OpenROAD Authors

#include "LibertyTextWriter.hh"

#include <cctype>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "Error.hh"
#include "LibertyFilter.hh"
#include "Report.hh"

namespace sta {

LibertyTextWriter::LibertyTextWriter(FILE *stream) :
  stream_(stream)
{
}

void
LibertyTextWriter::indent()
{
  line_.append(2 * depth_, ' ');
}

// Nine significant digits read back as the same float.
static void
appendFloat(std::string &line,
            float value)
{
  char buffer[32];
  auto result = std::to_chars(buffer, buffer + sizeof(buffer), value,
                              std::chars_format::general, 9);
  line.append(buffer, result.ptr);
}

void
LibertyTextWriter::appendValue(const LibertyAttrValue *value)
{
  if (value->isString() || value->isEmptyString()) {
    line_ += '"';
    line_ += value->stringValue();
    line_ += '"';
  }
  else if (value->isFloatSeq()) {
    line_ += '"';
    bool first = true;
    for (float f : value->floatSeq()) {
      if (!first)
        line_ += ", ";
      appendFloat(line_, f);
      first = false;
    }
    line_ += '"';
  }
  else
    appendFloat(line_, value->floatValue().first);
}

void
LibertyTextWriter::begin(const LibertyGroup *group,
                         LibertyGroup *)
{
  indent();
  line_ += group->type();
  line_ += " (";
  bool first = true;
  for (const LibertyAttrValue *param : group->params()) {
    if (!first)
      line_ += ", ";
    appendValue(param);
    first = false;
  }
  line_ += ") {\n";
  depth_++;
  flush();
}

void
LibertyTextWriter::end(const LibertyGroup *group,
                       LibertyGroup *parent_group)
{
  depth_--;
  indent();
  line_ += "}\n";
  flush();
  // Each group is written when it ends, so its parse tree is freed then.
  // A group whose events a filter replays after later siblings is freed
  // with its parent.
  if (parent_group) {
    const LibertyGroupSeq &siblings = parent_group->subgroups();
    if (!siblings.empty() && siblings.back() == group)
      parent_group->deleteSubgroup(group);
  }
  else
    delete group;
}

void
LibertyTextWriter::visitAttr(const LibertySimpleAttr *attr)
{
  indent();
  line_ += attr->name();
  line_ += " : ";
  appendValue(&attr->value());
  line_ += ";\n";
  flush();
}

void
LibertyTextWriter::visitAttr(const LibertyComplexAttr *attr)
{
  indent();
  line_ += attr->name();
  line_ += " (";
  // Binary liberty stores a table row of one number as a float; the text
  // has it as a string, like every other row.
  const std::string &name = attr->name();
  bool table = name == "values" || name.starts_with("index_");
  bool first = true;
  for (const LibertyAttrValue *value : attr->values()) {
    if (!first)
      line_ += ", ";
    if (table && value->isFloat() && !value->isEmptyString()) {
      line_ += '"';
      appendValue(value);
      line_ += '"';
    }
    else
      appendValue(value);
    first = false;
  }
  line_ += ");\n";
  flush();
}

// A name the liberty lexer reads as one token is written as it is, any
// other name quoted.
static bool
isToken(std::string_view name)
{
  bool token = !name.empty();
  for (char c : name)
    token &= std::isalnum(static_cast<unsigned char>(c)) || c == '_'
      || c == '.' || c == '-' || c == '$';
  return token && !std::isdigit(static_cast<unsigned char>(name[0]))
    && name[0] != '.' && name[0] != '-';
}

void
LibertyTextWriter::visitVariable(LibertyVariable *variable)
{
  indent();
  const std::string &name = variable->variable();
  if (isToken(name))
    line_ += name;
  else {
    line_ += '"';
    line_ += name;
    line_ += '"';
  }
  line_ += " = ";
  appendFloat(line_, variable->value());
  line_ += ";\n";
  flush();
}

void
LibertyTextWriter::flush()
{
  std::fwrite(line_.data(), 1, line_.size(), stream_);
  line_.clear();
}

void
writeLibertyText(const char *in_filename,
                 const char *out_filename,
                 LibertyFilter filter,
                 Report *report)
{
  std::error_code error;
  if (std::filesystem::equivalent(in_filename, out_filename, error))
    report->error(1891, "output {} is the input liberty file.", out_filename);
  // A pipe is read like a file.
  if (!std::filesystem::exists(in_filename, error)
      || std::filesystem::is_directory(in_filename, error))
    throw FileNotReadable(in_filename);
  FILE *stream = std::fopen(out_filename, "w");
  if (stream == nullptr)
    throw FileNotWritable(out_filename);
  std::vector<char> buffer(1 << 20);
  std::setvbuf(stream, buffer.data(), _IOFBF, buffer.size());
  try {
    LibertyTextWriter writer(stream);
    if (filter == LibertyFilter::none)
      parseLibertyFile(in_filename, &writer, report);
    else {
      LibertyFilterVisitor filter_visitor(filter, &writer);
      parseLibertyFile(in_filename, &filter_visitor, report);
    }
  }
  catch (...) {
    std::fclose(stream);
    std::remove(out_filename);
    throw;
  }
  bool failed = std::ferror(stream) != 0;
  failed |= std::fclose(stream) != 0;
  if (failed) {
    std::remove(out_filename);
    report->error(1892, "error writing {}.", out_filename);
  }
}

} // namespace sta
