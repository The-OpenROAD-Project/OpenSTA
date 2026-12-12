// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2025-2026, The OpenROAD Authors

#include "LibertyBinaryWriter.hh"

#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <streambuf>
#include <string>
#include <string_view>
#include <thread>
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

// The header, the groups parse() passes to the writer, and the string
// table. source_hash() is asked after parse(), so a source read as a stream
// is hashed as it goes.
static void
writeLibertyBinaryFile(const std::string &source_filename,
                       const char *out_filename,
                       Report *report,
                       const std::function<void(LibertyGroupVisitor *)> &parse,
                       const std::function<uint64_t()> &source_hash)
{
  std::ofstream out_stream(out_filename, std::ios::binary);
  if (!out_stream)
    throw FileNotWritable(out_filename);

  try {
    LibertyBinaryWriter writer(&out_stream);
    // Write the magic number and version.
    out_stream.write(liberty_binary_magic, liberty_binary_magic_size);
    uint32_t version = liberty_binary_version;
    writeRaw(&out_stream, version);
    // Source file and its hash, for traceability.
    uint32_t source_filename_length = source_filename.size();
    writeRaw(&out_stream, source_filename_length);
    out_stream.write(source_filename.data(), source_filename.size());
    uint64_t source_hash_location = out_stream.tellp();
    writeRaw(&out_stream, uint64_t(0));
    uint64_t string_table_offset = 0;
    uint64_t string_table_offset_location = out_stream.tellp();
    writeRaw(&out_stream, string_table_offset);

    parse(&writer);

    // Write EOF tag.
    writeRaw(&out_stream, static_cast<uint8_t>(LibertyBinaryTag::eof));

    // Backpatch the source hash and the string table offset.
    string_table_offset = out_stream.tellp();
    out_stream.seekp(source_hash_location, out_stream.beg);
    writeRaw(&out_stream, source_hash());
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
                   Report *report)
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
  // Keep directory paths out of the metadata for reproducible, shareable files.
  writeLibertyBinaryFile(
      std::filesystem::path(in_filename).filename().string(),
      out_filename,
      report,
      [&](LibertyGroupVisitor *writer) {
        parseLibertyFile(in_filename, writer, report);
      },
      [&]() { return source_hash; });
}

namespace {

// Liberty text handed from a writer thread to the parser in chunks, at most
// max_chunks of them queued, so neither side holds the whole text.
class TextPipe
{
public:
  // Blocks while the queue is full; once reading has stopped the chunk is
  // dropped.
  void push(std::string &&chunk)
  {
    std::unique_lock<std::mutex> lock(mutex_);
    space_.wait(lock, [this] {
      return reading_stopped_ || chunks_.size() < max_chunks;
    });
    if (!reading_stopped_) {
      chunks_.push_back(std::move(chunk));
      data_.notify_one();
    }
  }
  // False when the writer has closed the pipe and every chunk is read.
  bool pop(std::string &chunk)
  {
    std::unique_lock<std::mutex> lock(mutex_);
    data_.wait(lock, [this] { return closed_ || !chunks_.empty(); });
    if (chunks_.empty())
      return false;
    chunk = std::move(chunks_.front());
    chunks_.pop_front();
    space_.notify_one();
    return true;
  }
  void close()
  {
    std::lock_guard<std::mutex> lock(mutex_);
    closed_ = true;
    data_.notify_all();
  }
  void stopReading()
  {
    std::lock_guard<std::mutex> lock(mutex_);
    reading_stopped_ = true;
    chunks_.clear();
    space_.notify_all();
  }

private:
  static constexpr size_t max_chunks = 4;
  std::mutex mutex_;
  std::condition_variable data_;
  std::condition_variable space_;
  std::deque<std::string> chunks_;
  bool closed_ = false;
  bool reading_stopped_ = false;
};

// The writer's end: the FNV-1a hash of every byte written, as hashFile
// takes it of a file.
class TextPipeOutBuf : public std::streambuf
{
public:
  explicit TextPipeOutBuf(TextPipe *pipe) :
    pipe_(pipe),
    buffer_(chunk_size)
  {
    setp(buffer_.data(), buffer_.data() + buffer_.size());
  }
  uint64_t hash() const { return hash_; }

protected:
  int_type overflow(int_type ch) override
  {
    send();
    if (!traits_type::eq_int_type(ch, traits_type::eof())) {
      *pptr() = traits_type::to_char_type(ch);
      pbump(1);
    }
    return traits_type::not_eof(ch);
  }
  int sync() override
  {
    send();
    return 0;
  }

private:
  static constexpr size_t chunk_size = 1 << 20;
  void send()
  {
    size_t size = pptr() - pbase();
    if (size > 0) {
      hash_ = libertyBinaryHash(hash_, pbase(), size);
      pipe_->push(std::string(pbase(), size));
      setp(buffer_.data(), buffer_.data() + buffer_.size());
    }
  }

  TextPipe *pipe_;
  std::vector<char> buffer_;
  uint64_t hash_ = liberty_binary_hash_offset;
};

class TextPipeInBuf : public std::streambuf
{
public:
  explicit TextPipeInBuf(TextPipe *pipe) :
    pipe_(pipe)
  {
  }

protected:
  int_type underflow() override
  {
    if (gptr() < egptr())
      return traits_type::to_int_type(*gptr());
    if (!pipe_->pop(chunk_))
      return traits_type::eof();
    setg(chunk_.data(), chunk_.data(), chunk_.data() + chunk_.size());
    return traits_type::to_int_type(*gptr());
  }

private:
  TextPipe *pipe_;
  std::string chunk_;
};

} // namespace

void
writeLibertyBinary(LibertyLibrary *lib,
                   const char *out_filename,
                   StaState *sta)
{
  // The source is the text write_liberty would write beside the .blib, so
  // the file is the one write_liberty_binary makes of that text.
  std::filesystem::path text_path(out_filename);
  text_path.replace_extension(".lib");
  std::string text_filename = text_path.string();
  Report *report = sta->report();

  TextPipe pipe;
  TextPipeOutBuf out_buf(&pipe);
  std::exception_ptr write_error;
  std::thread text_writer([&] {
    try {
      std::ostream text(&out_buf);
      text.exceptions(std::ios_base::badbit);
      writeLiberty(lib, text_filename.c_str(), text, sta);
      text.flush();
    }
    catch (...) {
      write_error = std::current_exception();
    }
    pipe.close();
  });
  auto finish_writer = [&] {
    pipe.stopReading();
    if (text_writer.joinable())
      text_writer.join();
    if (write_error)
      std::rethrow_exception(write_error);
  };
  try {
    writeLibertyBinaryFile(
        text_path.filename().string(),
        out_filename,
        report,
        [&](LibertyGroupVisitor *writer) {
          TextPipeInBuf in_buf(&pipe);
          std::istream text(&in_buf);
          parseLibertyStream(&text, text_filename, writer, report);
          finish_writer();
        },
        [&]() { return out_buf.hash(); });
  }
  catch (...) {
    // The writer's error, when it has one, is why the text ended early.
    finish_writer();
    throw;
  }
}


LibertyBinaryWriter::LibertyBinaryWriter(std::ostream *stream) :
  stream_(stream)
{
}

void
LibertyBinaryWriter::begin(const LibertyGroup *group,
                           LibertyGroup *)
{
  depth_++;
  writeTag(LibertyBinaryTag::group_begin);
  writeLine(group->line());
  writeString(group->type());

  const LibertyAttrValueSeq &params = group->params();
  uint32_t param_count = params.size();
  writeRaw(stream_, param_count);
  for (const LibertyAttrValue *val : params)
    writeValue(val);
}

void
LibertyBinaryWriter::end(const LibertyGroup *group,
                         LibertyGroup *parent_group)
{
  writeTag(LibertyBinaryTag::group_end);
  depth_--;
  // LibertyParser retains the whole group tree as it parses. Once a top-level
  // group (a cell, table template, etc. directly under the library) has been
  // fully serialized, its subtree is no longer needed, so release it to bound
  // peak memory. This mirrors LibertyReader::endCell clearing library_group,
  // and lets large libraries stream with ~one-cell memory instead of holding
  // the entire (uncompressed) file in RAM.
  if (depth_ == 1)
    parent_group->clear();
  // The parser pops the library group with no owner and the visitor is the
  // last to see it; the text reader's endLibrary deletes it the same way.
  else if (!parent_group)
    delete group;
}

void
LibertyBinaryWriter::visitAttr(const LibertySimpleAttr *attr)
{
  writeTag(LibertyBinaryTag::attr_simple);
  writeLine(attr->line());
  writeString(attr->name());
  uint32_t count = 1;
  writeRaw(stream_, count);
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
  writeRaw(stream_, count);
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
  writeRaw(stream_, static_cast<uint8_t>(tag));
}

void
LibertyBinaryWriter::writeType(LibertyBinaryValueType type)
{
  writeRaw(stream_, static_cast<uint8_t>(type));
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
    writeRaw(stream_, static_cast<uint8_t>(val | 0x80));
    val >>= 7;
  }
  writeRaw(stream_, static_cast<uint8_t>(val));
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
  writeRaw(stream_, offset);
}

void
LibertyBinaryWriter::writeFloat(float val)
{
  writeType(LibertyBinaryValueType::value_float);
  writeRaw(stream_, val);
}

void
LibertyBinaryWriter::writeValue(const LibertyAttrValue *value)
{
  if (value->isString())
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
  writeRaw(stream_, count);
  if (count > 0)
    stream_->write(reinterpret_cast<const char*>(floats.data()),
                   count * sizeof(float));
}

} // namespace sta
