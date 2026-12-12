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

#include "SpefReader.hh"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <istream>
#include <streambuf>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "ArcDelayCalc.hh"
#include "Debug.hh"
#include "DispatchQueue.hh"
#include "Liberty.hh"
#include "Network.hh"
#include "Parasitics.hh"
#include "PortDirection.hh"
#include "Report.hh"
#include "Scene.hh"
#include "Sdc.hh"
#include "SpefNamespace.hh"
#include "SpefReaderPvt.hh"
#include "Stats.hh"
#include "StringUtil.hh"
#include "Transition.hh"
#include "Zlib.hh"
#include "parasitics/SpefScanner.hh"

namespace sta {

bool
readSpefFile(std::string_view filename,
             Instance *instance,
             bool pin_cap_included,
             bool keep_coupling_caps,
             float coupling_cap_factor,
             bool reduce,
             bool replace,
             const Scene *scene,
             const MinMaxAll *min_max,
             Parasitics *parasitics,
             StaState *sta)
{
  SpefReader reader(filename, instance, pin_cap_included, keep_coupling_caps,
                    coupling_cap_factor, reduce, replace, scene, min_max,
                    parasitics, sta);
  bool success = reader.read();
  return success;
}

SpefReader::SpefReader(std::string_view filename,
                       Instance *instance,
                       bool pin_cap_included,
                       bool keep_coupling_caps,
                       float coupling_cap_factor,
                       bool reduce,
                       bool replace,
                       const Scene *scene,
                       const MinMaxAll *min_max,
                       Parasitics *parasitics,
                       StaState *sta) :
  StaState(sta),
  filename_(filename),
  instance_(instance),
  pin_cap_included_(pin_cap_included),
  keep_coupling_caps_(keep_coupling_caps),
  coupling_cap_factor_(coupling_cap_factor),
  reduce_(reduce),
  replace_(replace),
  scene_(scene),
  min_max_(min_max),
  connected_nets_(network_),
  lookup_name_map_(&name_map_),
  parasitics_(parasitics)
{
  parasitics->setCouplingCapFactor(coupling_cap_factor);
}

SpefReader::SpefReader(const SpefReader *reader,
                       SpefChunk *chunk) :
  StaState(reader),
  filename_(reader->filename_),
  chunk_(chunk),
  instance_(reader->instance_),
  pin_cap_included_(reader->pin_cap_included_),
  keep_coupling_caps_(reader->keep_coupling_caps_),
  coupling_cap_factor_(reader->coupling_cap_factor_),
  reduce_(reader->reduce_),
  replace_(reader->replace_),
  scene_(reader->scene_),
  min_max_(reader->min_max_),
  divider_(reader->divider_),
  delimiter_(reader->delimiter_),
  bus_brkt_left_(reader->bus_brkt_left_),
  bus_brkt_right_(reader->bus_brkt_right_),
  connected_nets_(network_),
  triple_index_(reader->triple_index_),
  time_scale_(reader->time_scale_),
  cap_scale_(reader->cap_scale_),
  res_scale_(reader->res_scale_),
  induct_scale_(reader->induct_scale_),
  lookup_name_map_(&reader->name_map_),
  parasitics_(reader->parasitics_)
{
}

static constexpr size_t spef_chunk_size_min = 1 << 12;
static constexpr size_t spef_chunk_size_max = 1 << 20;
static constexpr size_t spef_block_size = 1 << 20;

bool
SpefReader::read()
{
  bool success;
  gzstream::igzstream stream(std::string(filename_).c_str());
  if (stream.is_open()) {
    Stats stats(debug_, report_);
    if (dispatch_queue_
        && dispatch_queue_->getThreadCount() > 1
        && !debug_->check("spef_lookup", 1))
      success = readThreaded(stream);
    else {
      SpefScanner scanner(&stream, filename_, false, this, report_);
      scanner_ = &scanner;
      SpefParse parser(&scanner, this);
      // parser.set_debug_level(1);
      //  yyparse returns 0 on success.
      success = (parser.parse() == 0);
    }
    stats.report("Read spef");
  }
  else
    throw FileNotReadable(filename_);
  return success;
}

static bool
isNetStart(std::string_view text,
           size_t pos)
{
  std::string_view line = text.substr(pos, 8);
  return line.starts_with("*D_NET ")
    || line.starts_with("*R_NET ")
    || line.starts_with("*D_NET\t")
    || line.starts_with("*R_NET\t")
    || line.starts_with("*D_PNET ")
    || line.starts_with("*R_PNET ")
    || line.starts_with("*D_PNET\t")
    || line.starts_with("*R_PNET\t");
}

// Characters that can precede a '/' inside a SPEF name.
static bool
isIdentChar(char ch)
{
  return std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '.'
      || ch == '/' || ch == '|' || ch == ':' || ch == ']' || ch == '}' || ch == ')'
      || ch == '>';
}

class SpefTextBuf : public std::streambuf
{
public:
  SpefTextBuf(std::string_view text,
              std::istream *stream);

protected:
  int_type underflow() override;

private:
  std::istream *stream_;
  std::vector<char> buffer_;
};

SpefTextBuf::SpefTextBuf(std::string_view text,
                         std::istream *stream) :
  stream_(stream)
{
  char *begin = const_cast<char*>(text.data());
  setg(begin, begin, begin + text.size());
}

SpefTextBuf::int_type
SpefTextBuf::underflow()
{
  int_type ch = traits_type::eof();
  if (gptr() < egptr())
    ch = traits_type::to_int_type(*gptr());
  else if (stream_ && *stream_) {
    buffer_.resize(spef_block_size);
    stream_->read(buffer_.data(), buffer_.size());
    size_t count = stream_->gcount();
    if (count > 0) {
      setg(buffer_.data(), buffer_.data(), buffer_.data() + count);
      ch = traits_type::to_int_type(*gptr());
    }
  }
  return ch;
}

class SpefTextReader
{
public:
  SpefTextReader(std::istream &stream,
                 size_t chunk_size);
  std::string prefix();
  SpefChunkSeq readChunks(size_t count);
  std::string rest();
  std::string pending();

private:
  size_t findNetStart(size_t pos);
  size_t findFirstOf(size_t pos,
                     const char *chars);
  void ensureSize(size_t size);
  void readBlock();

  std::istream &stream_;
  size_t chunk_size_;
  std::string pending_;
  bool eof_{false};
};

SpefTextReader::SpefTextReader(std::istream &stream,
                               size_t chunk_size) :
  stream_(stream),
  chunk_size_(chunk_size)
{
}

void
SpefTextReader::readBlock()
{
  size_t size = pending_.size();
  pending_.resize(size + spef_block_size);
  stream_.read(pending_.data() + size, spef_block_size);
  pending_.resize(size + stream_.gcount());
  if (!stream_)
    eof_ = true;
}

size_t
SpefTextReader::findNetStart(size_t pos)
{
  size_t start = std::string::npos;
  bool done = false;
  while (!done) {
    size_t line = pending_.find("\n*", pos);
    if (line != std::string::npos
        && (eof_ || line + 9 <= pending_.size())) {
      if (isNetStart(pending_, line + 1)) {
        start = line + 1;
        done = true;
      }
      else
        pos = line + 1;
    }
    else if (eof_)
      done = true;
    else {
      if (line != std::string::npos)
        pos = line;
      else if (pending_.size() > pos)
        pos = pending_.size() - 1;
      readBlock();
    }
  }
  return start;
}

void
SpefTextReader::ensureSize(size_t size)
{
  while (!eof_ && pending_.size() < size)
    readBlock();
}

size_t
SpefTextReader::findFirstOf(size_t pos,
                            const char *chars)
{
  size_t found = pending_.find_first_of(chars, pos);
  while (found == std::string::npos && !eof_) {
    pos = std::max(pos, pending_.size());
    readBlock();
    found = pending_.find_first_of(chars, pos);
  }
  return found;
}

// The prefix is the header and the first net. It is parsed with no
// fallback, so net statements inside comments and quoted strings must
// not end it.
std::string
SpefTextReader::prefix()
{
  bool first_net = false;
  bool block_comment = false;
  bool quote = false;
  size_t end = std::string::npos;
  size_t pos = 0;
  while (end == std::string::npos && pos != std::string::npos) {
    if (block_comment) {
      pos = findFirstOf(pos, "*");
      if (pos != std::string::npos) {
        ensureSize(pos + 2);
        if (pending_.compare(pos, 2, "*/") == 0) {
          block_comment = false;
          pos += 2;
        }
        else
          pos++;
      }
    }
    else if (quote) {
      pos = findFirstOf(pos, "\"\\");
      if (pos != std::string::npos) {
        if (pending_[pos] == '"') {
          quote = false;
          pos++;
        }
        else
          // Escaped character.
          pos += 2;
      }
    }
    else {
      pos = findFirstOf(pos, "\n\"/\\");
      if (pos != std::string::npos) {
        char ch = pending_[pos];
        if (ch == '\n') {
          ensureSize(pos + 9);
          if (isNetStart(pending_, pos + 1)) {
            if (first_net)
              end = pos + 1;
            first_net = true;
          }
          pos++;
        }
        else if (ch == '"') {
          quote = true;
          pos++;
        }
        else if (ch == '\\')
          // Escaped character.
          pos += 2;
        else if (pos > 0 && isIdentChar(pending_[pos - 1]))
          // Hierarchy divider inside a name.
          pos++;
        else {
          ensureSize(pos + 2);
          if (pending_.compare(pos, 2, "//") == 0)
            // Line comment. Stop at the newline so the next line is checked.
            pos = findFirstOf(pos + 2, "\n");
          else if (pending_.compare(pos, 2, "/*") == 0) {
            block_comment = true;
            pos += 2;
          }
          else
            pos++;
        }
      }
    }
  }
  std::string text;
  if (end == std::string::npos)
    text = rest();
  else {
    text = pending_.substr(0, end);
    pending_.erase(0, end);
  }
  return text;
}

SpefChunkSeq
SpefTextReader::readChunks(size_t count)
{
  SpefChunkSeq chunks;
  while (chunks.size() < count && !(eof_ && pending_.empty())) {
    size_t end = findNetStart(chunk_size_);
    if (end == std::string::npos) {
      std::string text = rest();
      if (!text.empty())
        chunks.emplace_back(std::move(text));
    }
    else {
      chunks.emplace_back(pending_.substr(0, end));
      pending_.erase(0, end);
    }
  }
  return chunks;
}

std::string
SpefTextReader::rest()
{
  while (!eof_)
    readBlock();
  return std::move(pending_);
}

std::string
SpefTextReader::pending()
{
  return std::move(pending_);
}

bool
SpefReader::readThreaded(gzstream::igzstream &stream)
{
  size_t thread_count = dispatch_queue_->getThreadCount();
  std::error_code error;
  size_t file_size = std::filesystem::file_size(filename_, error);
  size_t chunk_size = spef_chunk_size_max;
  if (!error && file_size > 0)
    chunk_size = std::clamp(file_size / (thread_count * 16),
                            spef_chunk_size_min, spef_chunk_size_max);
  SpefTextReader text_reader(stream, chunk_size);
  std::string prefix = text_reader.prefix();
  bool success = parse(prefix, nullptr, false, 0);
  int line = 1 + std::count(prefix.begin(), prefix.end(), '\n');
  prefix = std::string();
  size_t batch_size = thread_count * 2;
  SpefChunkSeq chunks;
  if (success) {
    chunks = text_reader.readChunks(batch_size);
    dispatchChunks(chunks);
  }
  dispatch_queue_->finishTasks();
  bool failed = false;
  std::string rest;
  while (success && !failed && !chunks.empty()) {
    size_t ready = 0;
    while (ready < chunks.size() && !chunks[ready].failed)
      ready++;
    failed = ready < chunks.size();
    SpefChunkSeq next;
    if (!failed) {
      next = text_reader.readChunks(batch_size);
      dispatchChunks(next);
    }
    line = applyChunks(chunks, ready, line);
    dispatch_queue_->finishTasks();
    if (failed) {
      for (size_t i = ready; i < chunks.size(); i++)
        rest += chunks[i].text;
      rest += text_reader.pending();
    }
    chunks = std::move(next);
  }
  if (success && failed)
    success = parse(rest, &stream, true, line - 1);
  return success;
}

int
SpefReader::applyChunks(SpefChunkSeq &chunks,
                        size_t count,
                        int line)
{
  if (canApplyThreaded(chunks, 0, count)) {
    for (size_t i = 0; i < count; i++) {
      prepareChunk(chunks[i], line);
      line += chunks[i].line_count;
      SpefChunk *chunk = &chunks[i];
      dispatch_queue_->dispatch([this, chunk] (int) {
        applyElements(*chunk);
      });
    }
  }
  else {
    for (size_t i = 0; i < count; i++) {
      applyChunk(chunks[i], line);
      line += chunks[i].line_count;
    }
  }
  return line;
}

void
SpefReader::dispatchChunks(SpefChunkSeq &chunks) const
{
  for (SpefChunk &chunk : chunks) {
    SpefChunk *chunk_ptr = &chunk;
    dispatch_queue_->dispatch([this, chunk_ptr] (int) {
      parseChunk(*chunk_ptr);
    });
  }
}

bool
SpefReader::parse(std::string_view text,
                  std::istream *stream_rest,
                  bool nets_only,
                  int line_offset)
{
  SpefTextBuf buffer(text, stream_rest);
  std::istream stream(&buffer);
  SpefScanner scanner(&stream, filename_, nets_only, this, report_);
  scanner_ = &scanner;
  line_offset_ = line_offset;
  SpefParse parser(&scanner, this);
  bool success = (parser.parse() == 0);
  scanner_ = nullptr;
  return success;
}

void
SpefReader::parseChunk(SpefChunk &chunk) const
{
  chunk.line_count = std::count(chunk.text.begin(), chunk.text.end(), '\n');
  SpefReader reader(this, &chunk);
  try {
    if (!reader.parse(chunk.text, nullptr, true, 0))
      chunk.failed = true;
  }
  catch (...) {
    chunk.failed = true;
  }
  if (chunk.failed) {
    chunk.commands = SpefCommandSeq();
    chunk.warnings = SpefWarningSeq();
  }
}

void
SpefReader::applyChunk(const SpefChunk &chunk,
                       int first_line)
{
  for (const SpefCommand &command : chunk.commands) {
    if (command.type == SpefCommandType::warning) {
      const SpefWarning &warning = chunk.warnings[command.id];
      report_->fileWarn(warning.id, filename_, first_line + warning.line - 1,
                        "{}", warning.msg);
    }
    else
      apply(command);
  }
}

bool
SpefReader::canApplyThreaded(SpefChunkSeq &chunks,
                             size_t first,
                             size_t last)
{
  bool threaded = !reduce_;
  std::unordered_set<const Net*> nets;
  for (size_t i = first; threaded && i < last; i++) {
    for (const SpefCommand &command : chunks[i].commands) {
      if (command.type == SpefCommandType::rspf_begin
          || command.type == SpefCommandType::rspf_drvr_begin
          || command.type == SpefCommandType::rspf_load
          || command.type == SpefCommandType::rspf_drvr_finish)
        threaded = false;
      else if (command.type == SpefCommandType::dspf_begin && command.net) {
        const Net *dspef_net = network_->isTopInstance(instance_)
          ? command.net
          : dspefNet(command.net);
        if (!nets.insert(dspef_net).second)
          threaded = false;
      }
    }
  }
  return threaded;
}

void
SpefReader::prepareChunk(SpefChunk &chunk,
                         int first_line)
{
  for (SpefCommand &command : chunk.commands) {
    if (command.type == SpefCommandType::warning) {
      const SpefWarning &warning = chunk.warnings[command.id];
      report_->fileWarn(warning.id, filename_, first_line + warning.line - 1,
                        "{}", warning.msg);
    }
    else if (command.type == SpefCommandType::dspf_begin) {
      applyDspfBegin(command.net);
      command.parasitic = parasitic_;
    }
  }
  parasitic_ = nullptr;
  net_ = nullptr;
}

void
SpefReader::applyElements(const SpefChunk &chunk) const
{
  Parasitic *parasitic = nullptr;
  for (const SpefCommand &command : chunk.commands) {
    if (command.type == SpefCommandType::dspf_begin)
      parasitic = command.parasitic;
    else if (command.type == SpefCommandType::dspf_finish)
      parasitic = nullptr;
    else
      applyElement(command, parasitic);
  }
}

void
SpefReader::recordWarning(int id,
                          std::string msg)
{
  SpefCommand command;
  command.type = SpefCommandType::warning;
  command.id = chunk_->warnings.size();
  chunk_->warnings.push_back({id, warnLine(), std::move(msg)});
  chunk_->commands.push_back(command);
}

void
SpefReader::fileError(int id,
                      int line,
                      std::string_view msg)
{
  if (chunk_)
    chunk_->failed = true;
  else
    report_->fileError(id, filename_, line + line_offset_, "{}", msg);
}

void
SpefReader::setDivider(char divider)
{
  divider_ = divider;
}

void
SpefReader::setDelimiter(char delimiter)
{
  delimiter_ = delimiter;
}

void
SpefReader::setBusBrackets(char left,
                           char right)
{
  if (!((left == '[' && right == ']') || (left == '{' && right == '}')
        || (left == '(' && right == ')') || (left == '<' && right == '>')
        || (left == ':' && right == '\0') || (left == '.' && right == '\0')))
    warn(1640, "illegal bus delimiters.");
  bus_brkt_left_ = left;
  bus_brkt_right_ = right;
}

std::string
SpefReader::stripped(std::string_view spef_name) const
{
  std::string out;
  out.reserve(spef_name.size());
  for (size_t i = 0; i < spef_name.size(); i++) {
    char ch = spef_name[i];
    if (ch == '\\' && i + 1 < spef_name.size())
      out += spef_name[++i];
    else
      out += ch;
  }
  return out;
}

Instance *
SpefReader::findInstanceRelative(std::string_view name)
{
  // Network::findInstanceRelative splits at unescaped '/' and walks
  // hierarchy. That misses flat instance names with a literal '/' (e.g.
  // post-CTS buffers like "u_x/g1234") because there is no parent module
  // matching the pre-'/' segment; it also misses bracket-escaped names
  // ("bus\[0\]") whose unescaped form is what the DEF reader stored.
  // dbNetwork::findInstance has a flat block_->findInst() fallback that
  // both cases need.
  Instance *inst = sdc_network_->findInstanceRelative(instance_, name);
  if (inst == nullptr)
    inst = network_->findChild(instance_, name);
  if (inst == nullptr && name.find('\\') != std::string_view::npos)
    inst = network_->findChild(instance_, stripped(name));
  debugPrint(debug_, "spef_lookup", 1, "findInstance '{}' -> {}", name,
             inst ? "found" : "miss");
  return inst;
}

Instance *
SpefReader::findInstanceMapped(std::string_view mapped_name,
                               std::string_view name)
{
  Instance *inst = nullptr;
  if (!mapped_name.empty() && mapped_name[0] == '*') {
    auto itr = mapped_instances_.find(name);
    if (itr == mapped_instances_.end()) {
      inst = findInstanceRelative(name);
      mapped_instances_.emplace(name, inst);
    }
    else
      inst = itr->second;
  }
  else
    inst = findInstanceRelative(name);
  return inst;
}

Net *
SpefReader::findNetMapped(std::string_view mapped_name,
                          std::string_view name)
{
  Net *net = nullptr;
  std::string_view name1 = name;
  if (!mapped_name.empty() && mapped_name[0] == '*'
      && !name.empty() && name[0] != '*') {
    auto itr = mapped_nets_.find(name);
    if (itr == mapped_nets_.end()) {
      net = findNetRelative(name);
      mapped_nets_.emplace(name, net);
    }
    else
      net = itr->second;
  }
  else {
    name1 = nameMapLookup(name);
    if (!name1.empty())
      net = findNetRelative(name1);
  }
  if (net == nullptr && !name1.empty())
    warn(1650, "net {} not found.", name1);
  return net;
}

Net *
SpefReader::findNetRelative(std::string_view name)
{
  Net *net = network_->findNetRelative(instance_, name);
  // Relax spef escaping requirement because some commercial tools
  // don't follow the rules.
  if (net == nullptr)
    net = sdc_network_->findNetRelative(instance_, name);
  // dbNetwork::findNet at top scope does a literal block_->findNet() which
  // finds flat names with '/' that findNetRelative cannot.
  if (net == nullptr)
    net = network_->findNet(instance_, name);
  if (net == nullptr && name.find('\\') != std::string_view::npos)
    net = network_->findNet(instance_, stripped(name));
  debugPrint(debug_, "spef_lookup", 1, "findNet '{}' -> {}", name,
             net ? "found" : "miss");
  return net;
}

Pin *
SpefReader::findPinRelative(std::string_view name)
{
  return network_->findPinRelative(instance_, name);
}

Pin *
SpefReader::findPortPinRelative(std::string_view name)
{
  return network_->findPin(instance_, name);
}

std::string
SpefReader::translated(std::string_view spef_name)
{
  return spefToSta(spef_name, divider_, network_->pathDivider(),
                   network_->pathEscape());
}

int
SpefReader::warnLine() const
{
  return scanner_->line() + line_offset_;
}


void
SpefReader::setTimeScale(float scale,
                         std::string_view units)
{
  if (stringEqual(units, "NS"))
    time_scale_ = scale * 1E-9F;
  else if (stringEqual(units, "PS"))
    time_scale_ = scale * 1E-12F;
  else
    warn(1641, "unknown units {}.", units);
}

void
SpefReader::setCapScale(float scale,
                        std::string_view units)
{
  if (stringEqual(units, "PF"))
    cap_scale_ = scale * 1E-12F;
  else if (stringEqual(units, "FF"))
    cap_scale_ = scale * 1E-15F;
  else
    warn(1642, "unknown units {}.", units);
}

void
SpefReader::setResScale(float scale,
                        std::string_view units)
{
  if (stringEqual(units, "OHM"))
    res_scale_ = scale;
  else if (stringEqual(units, "KOHM"))
    res_scale_ = scale * 1E+3F;
  else
    warn(1643, "unknown units {}.", units);
}

void
SpefReader::setInductScale(float scale,
                           std::string_view units)
{
  if (stringEqual(units, "HENRY"))
    induct_scale_ = scale;
  else if (stringEqual(units, "MH"))
    induct_scale_ = scale * 1E-3F;
  else if (stringEqual(units, "UH"))
    induct_scale_ = scale * 1E-6F;
  else
    warn(1644, "unknown units {}.", units);
}

void
SpefReader::makeNameMapEntry(std::string_view index,
                             std::string_view name)
{
  int i = std::stoi(std::string(index.substr(1)));
  name_map_[i] = name;
}

std::string_view
SpefReader::nameMapLookup(std::string_view name)
{
  if (!name.empty() && name[0] == '*') {
    std::string index_str(name.substr(1));
    int index = std::stoi(index_str);
    const auto &itr = lookup_name_map_->find(index);
    if (itr != lookup_name_map_->end())
      return itr->second;
    else {
      warn(1645, "no name map entry for {}.", index);
      return "";
    }
  }
  else
    return name;
}

const PortDirection *
SpefReader::portDirection(std::string_view spef_dir)
{
  const PortDirection *direction = PortDirection::unknown();
  if (spef_dir == "I")
    direction = PortDirection::input();
  else if (spef_dir == "O")
    direction = PortDirection::output();
  else if (spef_dir == "B")
    direction = PortDirection::bidirect();
  else
    warn(1646, "unknown port direction {}.", spef_dir);
  return direction;
}

void
SpefReader::setDesignFlow(StringSeq *flow)
{
  design_flow_ = *flow;
  delete flow;
}

Pin *
SpefReader::findPin(std::string_view name)
{
  Pin *pin = nullptr;
  if (!name.empty()) {
    size_t delim = name.rfind(delimiter_);
    if (delim != std::string::npos) {
      std::string inst_name_mapped(name.substr(0, delim));
      std::string_view inst_name = nameMapLookup(inst_name_mapped);
      if (!inst_name.empty()) {
        Instance *inst = findInstanceMapped(inst_name_mapped, inst_name);
        std::string port_name(name.substr(delim + 1, std::string::npos));
        if (inst) {
          pin = network_->findPin(inst, port_name);
          if (pin == nullptr)
            warn(1647, "pin {}{}{} not found.",
                 inst_name, delimiter_, port_name);
        }
        else
          warn(1648, "instance {}{}{} not found.",
               inst_name, delimiter_, port_name);
      }
    }
    else {
      pin = findPortPinRelative(name);
      if (pin == nullptr)
        warn(1649, "pin {} not found.", name);
    }
  }
  return pin;
}

Net *
SpefReader::findNet(std::string_view name)
{
  return findNetMapped("", name);
}

void
SpefReader::execute(const SpefCommand &command)
{
  if (chunk_)
    chunk_->commands.push_back(command);
  else
    apply(command);
}

void
SpefReader::apply(const SpefCommand &command)
{
  switch (command.type) {
  case SpefCommandType::dspf_begin:
    applyDspfBegin(command.net);
    break;
  case SpefCommandType::dspf_finish:
    applyDspfFinish();
    break;
  case SpefCommandType::capacitor:
  case SpefCommandType::coupling_capacitor:
  case SpefCommandType::resistor:
    applyElement(command, parasitic_);
    break;
  case SpefCommandType::rspf_begin:
    if (command.net)
      parasitics_->deleteParasitics(command.net);
    break;
  case SpefCommandType::rspf_drvr_begin:
    // Only one parasitic, save it under rise transition.
    parasitic_ = parasitics_->makePiElmore(command.node1.pin, RiseFall::rise(),
                                           MinMax::max(), command.values[0],
                                           command.values[1], command.values[2]);
    break;
  case SpefCommandType::rspf_load:
    if (parasitic_)
      parasitics_->setElmore(parasitic_, command.node1.pin, command.values[0]);
    break;
  case SpefCommandType::rspf_drvr_finish:
    parasitic_ = nullptr;
    break;
  case SpefCommandType::warning:
    break;
  }
}

void
SpefReader::rspfBegin(Net *net,
                      SpefTriple *total_cap)
{
  SpefCommand command;
  command.type = SpefCommandType::rspf_begin;
  command.net = net;
  execute(command);
  // Net total capacitance is ignored.
  delete total_cap;
}

void
SpefReader::rspfFinish()
{
}

void
SpefReader::rspfDrvrBegin(Pin *drvr_pin,
                          SpefRspfPi *pi)
{
  if (drvr_pin) {
    SpefCommand command;
    command.type = SpefCommandType::rspf_drvr_begin;
    command.node1.pin = drvr_pin;
    command.values[0] = pi->c2()->value(triple_index_) * cap_scale_;
    command.values[1] = pi->r1()->value(triple_index_) * res_scale_;
    command.values[2] = pi->c1()->value(triple_index_) * cap_scale_;
    execute(command);
  }
  delete pi;
}

void
SpefReader::rspfLoad(Pin *load_pin,
                     SpefTriple *rc)
{
  if (load_pin) {
    SpefCommand command;
    command.type = SpefCommandType::rspf_load;
    command.node1.pin = load_pin;
    command.values[0] = rc->value(triple_index_) * time_scale_;
    execute(command);
  }
  delete rc;
}

void
SpefReader::rspfDrvrFinish()
{
  SpefCommand command;
  command.type = SpefCommandType::rspf_drvr_finish;
  execute(command);
}

// Net cap (total_cap) is ignored.
void
SpefReader::dspfBegin(Net *net,
                      SpefTriple *total_cap)
{
  net_ = net;
  connected_nets_.clear();
  if (net && !keep_coupling_caps_)
    network_->connectedNets(net, &connected_nets_);
  SpefCommand command;
  command.type = SpefCommandType::dspf_begin;
  command.net = net;
  execute(command);
  delete total_cap;
}

void
SpefReader::applyDspfBegin(Net *net)
{
  if (net) {
    const Net *dspef_net = network_->isTopInstance(instance_) ? net : dspefNet(net);
    // Reduced models made from the network before this read are stale.
    parasitics_->deleteReducedParasitics(dspef_net);
    parasitic_ = parasitics_->findParasiticNetwork(dspef_net);
    if (parasitic_ == nullptr)
      parasitic_ = parasitics_->makeParasiticNetwork(dspef_net, pin_cap_included_);
    else if (replace_)
      parasitics_->clearParasiticNetwork(parasitic_, pin_cap_included_);
    net_ = net;
  }
  else {
    parasitic_ = nullptr;
    net_ = nullptr;
  }
}

const Net *
SpefReader::dspefNet(const Net *net)
{
  const Net *dspef_net = net;
  NetTermIterator *term_iter = network_->termIterator(net);
  if (term_iter->hasNext()) {
    Term *term = term_iter->next();
    Pin *hpin = network_->pin(term);
    const Net *term_net = network_->net(hpin);
    if (term_net)
      dspef_net = term_net;
  }
  delete term_iter;
  // The highest connected net owns the parasitic network.
  return network_->highestConnectedNet(dspef_net);
}

void
SpefReader::dspfFinish()
{
  SpefCommand command;
  command.type = SpefCommandType::dspf_finish;
  execute(command);
  net_ = nullptr;
  connected_nets_.clear();
}

void
SpefReader::applyDspfFinish()
{
  if (parasitic_ && reduce_) {
    const Net *dspef_net = dspefNet(net_);
    arc_delay_calc_->reduceParasitic(parasitic_, dspef_net, scene_, min_max_);
    parasitics_->deleteParasiticNetwork(dspef_net);
  }
  parasitic_ = nullptr;
  net_ = nullptr;
}

ParasiticNode *
SpefReader::ensureNode(Parasitic *parasitic,
                       const SpefNodeRef &node) const
{
  ParasiticNode *parasitic_node = nullptr;
  if (node.pin)
    parasitic_node = parasitics_->ensureParasiticNode(parasitic, node.pin, network_);
  else if (node.net)
    parasitic_node = parasitics_->ensureParasiticNode(parasitic, node.net, node.id,
                                                      network_);
  return parasitic_node;
}

void
SpefReader::applyElement(const SpefCommand &command,
                         Parasitic *parasitic) const
{
  switch (command.type) {
  case SpefCommandType::capacitor:
    parasitics_->incrCap(ensureNode(parasitic, command.node1), command.values[0]);
    break;
  case SpefCommandType::coupling_capacitor:
    applyCouplingCap(command, parasitic);
    break;
  case SpefCommandType::resistor: {
    ParasiticNode *node1 = ensureNode(parasitic, command.node1);
    ParasiticNode *node2 = ensureNode(parasitic, command.node2);
    if (node1 && node2)
      parasitics_->makeResistor(parasitic, command.id, command.values[0],
                                node1, node2);
    break;
  }
  default:
    break;
  }
}

SpefNodeRef
SpefReader::findNode(std::string_view name,
                     bool local_only)
{
  SpefNodeRef node;
  if (!name.empty() && net_) {
    size_t delim = name.rfind(delimiter_);
    if (delim != std::string::npos) {
      std::string name1_mapped(name.substr(0, delim));
      std::string name2(name.substr(delim + 1, std::string::npos));
      std::string_view name1 = nameMapLookup(name1_mapped);
      if (!name1.empty()) {
        Instance *inst = findInstanceMapped(name1_mapped, name1);
        if (inst) {
          // <instance>:<port>
          Pin *pin = network_->findPin(inst, name2);
          if (pin) {
            if (local_only && !network_->isConnected(net_, pin))
              warn(1651, "{} not connected to net {}.",
                   sdc_network_->pathName(pin),
                   sdc_network_->pathName(net_));
            node.pin = pin;
          }
          else
            warn(1652, "pin {}{}{} not found.",
                 name1, delimiter_, name2);
        }
        else {
          Net *net = findNetMapped(name1_mapped, name1);
          if (net) {
            // <net>:<subnode_id>
            if (isDigits(name2)) {
              uint32_t id = std::stoi(name2);
              if (local_only && !network_->isConnected(net, net_))
                warn(1653, "{}{}{} not connected to net {}.",
                     name1, delimiter_, name2, network_->pathName(net_));
              node.net = net;
              node.id = id;
            }
            else
              warn(1654, "node {}{}{} not a pin or net:number",
                   name1, delimiter_, name2);
          }
        }
      }
    }
    else {
      // <top_level_port>
      std::string_view name1 = nameMapLookup(name);
      if (!name1.empty()) {
        Pin *pin = findPortPinRelative(name1);
        if (pin) {
          if (local_only && !network_->isConnected(net_, pin))
            warn(1655, "{} not connected to net {}.", name1,
                 network_->pathName(net_));
          node.pin = pin;
        }
        else
          warn(1656, "pin {} not found.", name1);
      }
      else
        warn(1657, "pin {} not found.", name);
    }
  }
  return node;
}

bool
SpefReader::connectedToNet(const SpefNodeRef &node) const
{
  const Net *net = node.net;
  if (node.pin) {
    net = network_->net(node.pin);
    if (net == nullptr) {
      const Term *term = network_->term(node.pin);
      if (term)
        net = network_->net(term);
    }
  }
  return net && (connected_nets_.contains(net)
                 || connected_nets_.contains(network_->highestNetAbove(net)));
}

void
SpefReader::makeCapacitor(uint32_t,
                          std::string_view node_name,
                          SpefTriple *cap)
{
  SpefNodeRef node = findNode(node_name, true);
  if (node.exists()) {
    SpefCommand command;
    command.type = SpefCommandType::capacitor;
    command.node1 = node;
    command.values[0] = cap->value(triple_index_) * cap_scale_;
    execute(command);
  }
  delete cap;
}

void
SpefReader::makeCapacitor(uint32_t id,
                          std::string_view node_name1,
                          std::string_view node_name2,
                          SpefTriple *cap)
{
  SpefCommand command;
  command.type = SpefCommandType::coupling_capacitor;
  command.id = id;
  command.node1 = findNode(node_name1, false);
  command.node2 = findNode(node_name2, false);
  if (!keep_coupling_caps_) {
    command.connected1 = connectedToNet(command.node1);
    command.connected2 = connectedToNet(command.node2);
  }
  command.values[0] = cap->value(triple_index_) * cap_scale_;
  execute(command);
  delete cap;
}

void
SpefReader::applyCouplingCap(const SpefCommand &command,
                             Parasitic *parasitic) const
{
  ParasiticNode *node1 = ensureNode(parasitic, command.node1);
  ParasiticNode *node2 = ensureNode(parasitic, command.node2);
  float cap1 = command.values[0];
  if (parasitic && (node1 || node2) && cap1 > 0.0) {
    if (keep_coupling_caps_)
      parasitics_->makeCapacitor(parasitic, command.id, cap1, node1, node2);
    else {
      float scaled_cap = cap1 * coupling_cap_factor_;
      if (node1 && command.connected1)
        parasitics_->incrCap(node1, scaled_cap);
      if (node2 && command.connected2)
        parasitics_->incrCap(node2, scaled_cap);
    }
  }
}

void
SpefReader::makeResistor(uint32_t id,
                         std::string_view node_name1,
                         std::string_view node_name2,
                         SpefTriple *res)
{
  SpefCommand command;
  command.type = SpefCommandType::resistor;
  command.id = id;
  command.node1 = findNode(node_name1, true);
  command.node2 = findNode(node_name2, true);
  command.values[0] = res->value(triple_index_) * res_scale_;
  execute(command);
  delete res;
}

////////////////////////////////////////////////////////////////

SpefRspfPi::SpefRspfPi(SpefTriple *c2,
                       SpefTriple *r1,
                       SpefTriple *c1) :
  c2_(c2),
  r1_(r1),
  c1_(c1)
{
}

SpefRspfPi::~SpefRspfPi()
{
  delete c2_;
  delete r1_;
  delete c1_;
}

////////////////////////////////////////////////////////////////

SpefTriple::SpefTriple(float value) :
  is_triple_(false)
{
  values_[0] = value;
}

SpefTriple::SpefTriple(float value1,
                       float value2,
                       float value3) :
  is_triple_(true)
{
  values_[0] = value1;
  values_[1] = value2;
  values_[2] = value3;
}

float
SpefTriple::value(int index) const
{
  if (is_triple_)
    return values_[index];
  else
    return values_[0];
}

////////////////////////////////////////////////////////////////

SpefScanner::SpefScanner(std::istream *stream,
                         std::string_view filename,
                         bool nets_only,
                         SpefReader *reader,
                         Report *report) :
  yyFlexLexer(stream),
  filename_(filename),
  nets_only_(nets_only),
  reader_(reader),
  report_(report)
{
}

void
SpefScanner::error(std::string_view msg)
{
  reader_->fileError(1658, lineno(), msg);
}

}  // namespace sta
