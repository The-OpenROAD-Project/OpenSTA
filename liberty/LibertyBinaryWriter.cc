// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2025-2026, The OpenROAD Authors

#include "LibertyBinaryWriter.hh"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include "Error.hh"
#include "LibertyBinaryCommon.hh"
#include "LibertyParser.hh"
#include "LibertyWriter.hh"
#include "Report.hh"
#include "StaState.hh"
#include "StringUtil.hh"
#include "util/gzstream.hh"

namespace sta {

// Write a scalar's raw little-endian bytes. Centralizes the cast/sizeof
// pairing so a mismatched address/size cannot creep into one call site.
template <typename T>
static void
writeRaw(std::ostream *stream,
         const T &val)
{
  stream->write(reinterpret_cast<const char*>(&val), sizeof(val));
}

// Liberty stores numeric index/value sequences as quoted, comma separated
// strings. Match the text reader's tokenization and validation, leaving the
// original string intact when a token is invalid so its diagnostics survive.
static bool
parseOptimisticFloatSeq(const std::string &str,
                        std::vector<float> &floats)
{
  floats.clear();
  for (const std::string &token : parseTokens(str, " ,{}")) {
    auto [value, valid] = stringFloat(token);
    if (!valid)
      return false; // Not a float list.
    floats.push_back(value);
  }
  return !floats.empty();
}

// Only table-style attributes are converted to native floats. Converting any
// numeric-looking string would change the type of values whose consumers
// need a string (e.g. a mode named "1" or a bundle member named "INF").
static bool
isFloatSeqAttr(const std::string &name)
{
  return name == "values"
    || name.starts_with("index_");
}

// Hash of the source file's bytes as stored on disk; false if it cannot be read.
static bool
hashFile(const char *filename,
         uint64_t &hash)
{
  std::ifstream stream(filename, std::ios::binary);
  if (!stream)
    return false;
  hash = liberty_binary_hash_offset;
  char buffer[64 * 1024];
  while (stream.read(buffer, sizeof(buffer)) || stream.gcount() > 0)
    hash = libertyBinaryHash(hash, buffer, stream.gcount());
  return true;
}

// True if the file, after any gzip decompression, starts with the binary
// liberty magic number.
static bool
isLibertyBinaryFile(const char *filename)
{
  gzstream::igzstream stream(filename);
  if (!stream.is_open())
    return false;
  char magic[liberty_binary_magic_size];
  stream.read(magic, sizeof(magic));
  return std::string_view(magic, stream.gcount()) == liberty_binary_magic;
}

// in_filename as binary liberty, its source recorded as source_filename.
static void
writeLibertyBinary(const char *in_filename,
                   const std::string &source_filename,
                   const char *out_filename,
                   Report *report,
                   size_t buffer_size)
{
  // Opening the output truncates it, so writing over the source would destroy
  // it before it is parsed. equivalent() also catches a different spelling of
  // the same path or a link to it, and is false when the output does not exist.
  std::error_code error;
  if (std::filesystem::equivalent(in_filename, out_filename, error))
    report->error(1899, "output {} is the input liberty file.", out_filename);
  // parseLibertyFile reads binary liberty too, so a .blib input would be
  // re-encoded with the .blib itself recorded as the source.
  if (isLibertyBinaryFile(in_filename))
    report->error(1898, "{} is already a binary liberty file.", in_filename);

  // Hash the source before creating the output so an unreadable input leaves
  // nothing behind.
  uint64_t source_hash;
  if (!hashFile(in_filename, source_hash))
    throw FileNotReadable(in_filename);

  std::ofstream out_stream(out_filename, std::ios::binary);
  if (!out_stream)
    throw FileNotWritable(out_filename);

  try {
    // Write the magic number and version.
    out_stream.write(liberty_binary_magic, liberty_binary_magic_size);
    uint32_t version = liberty_binary_version;
    writeRaw(&out_stream, version);
    // Source file and its hash, for traceability.
    uint32_t source_filename_length = source_filename.size();
    writeRaw(&out_stream, source_filename_length);
    out_stream.write(source_filename.data(), source_filename.size());
    writeRaw(&out_stream, source_hash);
    uint64_t string_table_offset = 0;
    uint64_t string_table_offset_location = out_stream.tellp();
    writeRaw(&out_stream, string_table_offset);

    LibertyBinaryWriter writer(&out_stream, buffer_size);
    parseLibertyFile(in_filename, &writer, report);
    writer.flush();

    // Write EOF tag.
    writeRaw(&out_stream, static_cast<uint8_t>(LibertyBinaryTag::eof));

    // Backpatch the string table offset.
    string_table_offset = out_stream.tellp();
    out_stream.seekp(string_table_offset_location, out_stream.beg);
    writeRaw(&out_stream, string_table_offset);

    // Write the string table at the end of the file.
    out_stream.seekp(0, out_stream.end);
    uint32_t string_table_size = writer.stringTable().size();
    writeRaw(&out_stream, string_table_size);
    for (const auto &entry : writer.stringTable()) {
      uint32_t string_length = entry.first.size();
      writeRaw(&out_stream, string_length);
      out_stream.write(entry.first.c_str(), entry.first.size());
      writeRaw(&out_stream, entry.second);
    }
  }
  catch (...) {
    // A parse error leaves a partial file with a valid magic number behind.
    out_stream.close();
    std::filesystem::remove(out_filename, error);
    throw;
  }

  // A failed write (e.g. disk full) silently poisons the stream, and the last
  // buffer is not flushed until close(), so check afterwards and remove the
  // corrupt file rather than reporting success.
  out_stream.close();
  if (out_stream.fail()) {
    std::filesystem::remove(out_filename, error);
    report->error(1901, "error writing {}.", out_filename);
  }
}

void
writeLibertyBinary(const char *in_filename,
                   const char *out_filename,
                   Report *report,
                   size_t buffer_size)
{
  // Keep directory paths out of the metadata for reproducible, shareable files.
  writeLibertyBinary(in_filename,
                     std::filesystem::path(in_filename).filename().string(),
                     out_filename, report, buffer_size);
}

void
writeLibertyBinary(LibertyLibrary *lib,
                   const char *out_filename,
                   StaState *sta)
{
  // The text goes to a temporary file beside the output, which is removed
  // whether or not the conversion succeeds.
  // The text is never kept, so the source recorded is the command that
  // wrote it rather than a file name.
  std::string text_filename = std::string(out_filename) + ".tmp";
  try {
    writeLiberty(lib, text_filename.c_str(), sta);
    writeLibertyBinary(text_filename.c_str(), "write_timing_model",
                       out_filename, sta->report(),
                       liberty_binary_buffer_size);
  }
  catch (...) {
    std::remove(text_filename.c_str());
    throw;
  }
  std::remove(text_filename.c_str());
}

LibertyBinaryWriter::LibertyBinaryWriter(std::ostream *stream,
                                         size_t buffer_size) :
  stream_(stream),
  buffer_offset_(stream->tellp()),
  buffer_size_(buffer_size)
{
  buffer_.reserve(buffer_size_);
}

void
LibertyBinaryWriter::put(const char *bytes,
                         size_t size)
{
  buffer_.append(bytes, size);
  if (buffer_.size() >= buffer_size_)
    flush();
}

void
LibertyBinaryWriter::flush()
{
  stream_->write(buffer_.data(), buffer_.size());
  buffer_offset_ += buffer_.size();
  buffer_.clear();
}

void
LibertyBinaryWriter::begin(const LibertyGroup *group,
                           LibertyGroup *)
{
  writeTag(LibertyBinaryTag::group_begin);
  writeLine(group->line());
  writeString(group->type());

  const LibertyAttrValueSeq &params = group->params();
  uint32_t param_count = params.size();
  put(param_count);
  for (const LibertyAttrValue *val : params)
    writeValue(val);
  length_offsets_.push_back(buffer_offset_ + buffer_.size());
  put(uint64_t(0));
}

void
LibertyBinaryWriter::end(const LibertyGroup *group,
                         LibertyGroup *parent_group)
{
  writeTag(LibertyBinaryTag::group_end);
  // Lines after a group are deltas from its first line, so a reader that
  // skips the group still knows them.
  last_line_ = group->line();
  uint64_t length_offset = length_offsets_.back();
  length_offsets_.pop_back();
  uint64_t end_offset = buffer_offset_ + buffer_.size();
  uint64_t length = end_offset - (length_offset + sizeof(uint64_t));
  if (length_offset >= buffer_offset_)
    std::memcpy(buffer_.data() + (length_offset - buffer_offset_), &length,
                sizeof(length));
  else {
    flush();
    stream_->seekp(length_offset);
    writeRaw(stream_, length);
    stream_->seekp(0, std::ios::end);
  }
  // A group is serialized when it ends, so free its parse tree then and
  // bound peak memory by the largest group still open, not by the library.
  // A group a filter replays after later siblings is freed with its parent.
  if (parent_group) {
    const LibertyGroupSeq &siblings = parent_group->subgroups();
    if (!siblings.empty() && siblings.back() == group)
      parent_group->deleteSubgroup(group);
  }
  // The parser pops the library group with no owner and the visitor is the
  // last to see it; the text reader's endLibrary deletes it the same way.
  else
    delete group;
}

void
LibertyBinaryWriter::visitAttr(const LibertySimpleAttr *attr)
{
  writeTag(LibertyBinaryTag::attr_simple);
  writeLine(attr->line());
  writeString(attr->name());
  uint32_t count = 1;
  put(count);
  writeValue(&attr->value());
}

void
LibertyBinaryWriter::visitAttr(const LibertyComplexAttr *attr)
{
  writeTag(LibertyBinaryTag::attr_complex);
  writeLine(attr->line());
  writeString(attr->name());

  const LibertyAttrValueSeq &values = attr->values();
  uint32_t count = values.size();
  put(count);
  bool float_seq_attr = isFloatSeqAttr(attr->name());
  std::vector<float> float_values;
  for (const LibertyAttrValue *val : values) {
    if (float_seq_attr
        && val->isString()
        && parseOptimisticFloatSeq(val->stringValue(), float_values)) {
      if (float_values.size() == 1)
        writeFloat(float_values[0]);
      else
        writeFloatSeq(float_values);
    }
    else
      writeValue(val);
  }
}

void
LibertyBinaryWriter::visitVariable(LibertyVariable *variable)
{
  writeTag(LibertyBinaryTag::variable);
  writeLine(variable->line());
  writeString(variable->variable());
  writeFloat(variable->value());
}

void
LibertyBinaryWriter::writeTag(LibertyBinaryTag tag)
{
  put(static_cast<uint8_t>(tag));
}

void
LibertyBinaryWriter::writeType(LibertyBinaryValueType type)
{
  put(static_cast<uint8_t>(type));
}

void
LibertyBinaryWriter::writeLine(int line)
{
  writeVarint(zigzagEncode(line - last_line_));
  last_line_ = line;
}

// Little-endian base 128; the high bit of each byte marks another byte.
void
LibertyBinaryWriter::writeVarint(uint32_t val)
{
  while (val >= 0x80) {
    put(static_cast<uint8_t>(val | 0x80));
    val >>= 7;
  }
  put(static_cast<uint8_t>(val));
}

void
LibertyBinaryWriter::writeString(std::string_view str)
{
  writeType(LibertyBinaryValueType::value_string);

  // Heterogeneous find so table hits (the common case) don't allocate a key.
  auto it = string_table_.find(str);
  uint32_t offset;
  if (it != string_table_.end())
    offset = it->second;
  else {
    offset = string_table_.size();
    string_table_.emplace(std::string(str), offset);
  }
  put(offset);
}

void
LibertyBinaryWriter::writeFloat(float val)
{
  writeType(LibertyBinaryValueType::value_float);
  put(val);
}

void
LibertyBinaryWriter::writeValue(const LibertyAttrValue *value)
{
  if (value->isString() || value->isEmptyString())
    writeString(value->stringValue());
  else if (value->isFloatSeq())
    writeFloatSeq(value->floatSeq());
  else if (value->isFloat())
    writeFloat(value->floatValue().first);
}

void
LibertyBinaryWriter::writeFloatSeq(const std::vector<float> &floats)
{
  writeType(LibertyBinaryValueType::value_float_seq);
  uint32_t count = floats.size();
  put(count);
  if (count > 0)
    put(reinterpret_cast<const char*>(floats.data()), count * sizeof(float));
}

} // namespace sta
