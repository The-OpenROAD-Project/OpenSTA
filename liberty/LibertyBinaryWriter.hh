// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2025-2026, The OpenROAD Authors

#pragma once

#include <cstdint>
#include <functional>
#include <iosfwd>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "LibertyBinaryCommon.hh"
#include "LibertyClass.hh"
#include "LibertyParser.hh"

namespace sta {

class StaState;

// Heterogeneous lookup so the table can be probed with a string_view
// without allocating a key.
class StringViewHash
{
public:
  using is_transparent = void;
  size_t
  operator()(std::string_view str) const {
    return std::hash<std::string_view>()(str);
  }
};
using LibertyStringTable =
  std::unordered_map<std::string, uint32_t, StringViewHash, std::equal_to<>>;

class LibertyBinaryWriter : public LibertyGroupVisitor
{
public:
  // Records are buffered and written in blocks of buffer_size bytes; the
  // stream is at the offset the records start at.
  LibertyBinaryWriter(std::ostream *stream,
                      size_t buffer_size = liberty_binary_buffer_size);
  void begin(const LibertyGroup *group,
             LibertyGroup *parent_group) override;
  void end(const LibertyGroup *group,
           LibertyGroup *parent_group) override;
  void visitAttr(const LibertySimpleAttr *attr) override;
  void visitAttr(const LibertyComplexAttr *attr) override;
  void visitVariable(LibertyVariable *variable) override;
  const LibertyStringTable &stringTable() const { return string_table_; }
  // Writes what is buffered; the stream is then at the end of the records.
  void flush();

private:
  void writeTag(LibertyBinaryTag tag);
  void writeType(LibertyBinaryValueType type);
  void writeString(std::string_view str);
  void writeFloat(float val);
  void writeValue(const LibertyAttrValue *value);
  void writeFloatSeq(const std::vector<float> &floats);
  // Source line of a statement, as a zigzag varint delta from the previous
  // statement's line.
  void writeLine(int line);
  void writeVarint(uint32_t val);
  void put(const char *bytes,
           size_t size);
  template <typename T>
  void put(const T &val)
  {
    put(reinterpret_cast<const char*>(&val), sizeof(val));
  }

  std::ostream *stream_;
  // Records not yet written to stream_, and the file offset of the first.
  // A group's length is patched in here when the group is small enough to
  // still be buffered, and in the stream otherwise.
  std::string buffer_;
  uint64_t buffer_offset_;
  // File offset of the length of each open group.
  std::vector<uint64_t> length_offsets_;
  size_t buffer_size_;
  LibertyStringTable string_table_;
  // Line of the previous statement, for delta encoding.
  int last_line_ = 0;
};

void
writeLibertyBinary(const char *in_filename,
                   const char *out_filename,
                   Report *report,
                   size_t buffer_size = liberty_binary_buffer_size);

// lib as binary liberty, through its Liberty text without keeping it: the
// file write_liberty_binary makes of the text write_liberty writes, with
// write_timing_model recorded as its source.
void
writeLibertyBinary(LibertyLibrary *lib,
                   const char *out_filename,
                   StaState *sta);

} // namespace sta
