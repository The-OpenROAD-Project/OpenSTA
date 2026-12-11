// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, The OpenROAD Authors

#include <fcntl.h>
#include <gtest/gtest.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>

#include "Report.hh"
#include "ReportStd.hh"
#include "liberty/LibertyBinaryReader.hh"
#include "liberty/LibertyBinaryWriter.hh"
#include "liberty/LibertyTextWriter.hh"

namespace sta {

static const char *library_text = R"(library (buffered) {
  time_unit : "1ps";
  lu_table_template (tbl) {
    variable_1 : input_net_transition;
    index_1 ("10, 20");
  }
  cell (block) {
    area : 2.5;
    pin (a) {
      direction : input;
      capacitance : 0.5;
    }
    pin (y) {
      direction : output;
      timing () {
        related_pin : "a";
        cell_rise (tbl) { values ("1, 2"); }
        cell_fall (tbl) { values ("3, 4"); }
      }
      timing () {
        related_pin : "a";
        timing_type : combinational_rise;
        cell_rise (tbl) { values ("5, 6"); }
      }
    }
  }
}
)";

static std::string
readFile(const std::string &filename)
{
  std::ifstream stream(filename, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(stream),
                     std::istreambuf_iterator<char>());
}

class LibertyBinaryWriterTest : public ::testing::Test
{
protected:
  void SetUp() override
  {
    // TEST_TMPDIR under bazel and ctest, else the system's.
    dir_ = ::testing::TempDir();
    lib_ = dir_ + "buffered.lib";
    std::ofstream(lib_) << library_text;
    report_ = makeReportStd();
  }
  void TearDown() override { delete report_; }

  std::string dir_;
  std::string lib_;
  Report *report_ = nullptr;
};

// A group larger than the writer's buffer has its length patched in the
// file; the file is the one a buffer that holds every group writes.
TEST_F(LibertyBinaryWriterTest, LengthsPatchedInFileMatchInBuffer)
{
  std::string in_memory = dir_ + "in_memory.blib";
  std::string in_file = dir_ + "in_file.blib";
  writeLibertyBinary(lib_.c_str(), in_memory.c_str(), report_);
  writeLibertyBinary(lib_.c_str(), in_file.c_str(), report_, 16);
  std::string bytes = readFile(in_memory);
  ASSERT_FALSE(bytes.empty());
  EXPECT_EQ(bytes, readFile(in_file));

  std::string from_lib = dir_ + "from_lib.lib";
  std::string from_blib = dir_ + "from_blib.lib";
  writeLibertyText(lib_.c_str(), from_lib.c_str(), LibertyFilter::none,
                   report_);
  writeLibertyText(in_file.c_str(), from_blib.c_str(), LibertyFilter::none,
                   report_);
  EXPECT_EQ(readFile(from_lib), readFile(from_blib));
}

// A library of many cells, so its .blib spans many pages.
static std::string
manyCells(int count)
{
  std::string text = "library (many) {\n";
  for (int i = 0; i < count; i++) {
    text += "  cell (c" + std::to_string(i) + ") {\n";
    text += "    area : " + std::to_string(i) + ";\n";
    text += "    pin (a) { direction : input; capacitance : 0.5; }\n";
    text += "  }\n";
  }
  text += "}\n";
  return text;
}

// Mapped pages given back behind the cursor are not read again: the text
// is the one an unmapped read writes.
TEST_F(LibertyBinaryWriterTest, ReleasedPagesReadAsUnmapped)
{
  std::string lib = dir_ + "many.lib";
  std::ofstream(lib) << manyCells(2000);
  std::string blib = dir_ + "many.blib";
  writeLibertyBinary(lib.c_str(), blib.c_str(), report_);
  std::string unmapped = dir_ + "many_unmapped.lib";
  writeLibertyText(lib.c_str(), unmapped.c_str(), LibertyFilter::none,
                   report_);

  int fd = ::open(blib.c_str(), O_RDONLY);
  ASSERT_GE(fd, 0);
  struct stat st;
  ASSERT_EQ(::fstat(fd, &st), 0);
  size_t size = st.st_size;
  size_t page = ::sysconf(_SC_PAGESIZE);
  ASSERT_GT(size, 8 * page);
  void *data = ::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
  ::close(fd);
  ASSERT_NE(data, MAP_FAILED);
  std::string mapped = dir_ + "many_mapped.lib";
  FILE *stream = std::fopen(mapped.c_str(), "w");
  ASSERT_NE(stream, nullptr);
  size_t released = 0;
  {
    LibertyTextWriter writer(stream);
    LibertyBinaryReader reader(&writer, blib, report_);
    reader.setReleaseBlock(page);
    reader.read(static_cast<const char*>(data), size, true);
    released = reader.released();
  }
  std::fclose(stream);
  ::munmap(data, size);
  EXPECT_GT(released, 4 * page);
  EXPECT_EQ(readFile(unmapped), readFile(mapped));
}

// A pipe is read like a file.
TEST_F(LibertyBinaryWriterTest, TextFromPipe)
{
  std::string fifo = dir_ + "buffered.fifo";
  std::remove(fifo.c_str());
  ASSERT_EQ(::mkfifo(fifo.c_str(), 0600), 0);
  // Opens without blocking once the reader has the pipe open, so the test
  // fails rather than hangs when it never is.
  std::thread writer([&fifo] {
    int fd = -1;
    for (int i = 0; fd < 0 && i < 1000; i++) {
      fd = ::open(fifo.c_str(), O_WRONLY | O_NONBLOCK);
      if (fd < 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (fd >= 0) {
      ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) & ~O_NONBLOCK);
      std::string text = library_text;
      size_t written = 0;
      while (written < text.size()) {
        ssize_t n = ::write(fd, text.data() + written, text.size() - written);
        if (n <= 0)
          break;
        written += n;
      }
      ::close(fd);
    }
  });
  std::string from_fifo = dir_ + "from_fifo.lib";
  std::string from_lib = dir_ + "from_lib.lib";
  bool read = true;
  try {
    writeLibertyText(fifo.c_str(), from_fifo.c_str(), LibertyFilter::none,
                     report_);
  }
  catch (...) {
    read = false;
  }
  writer.join();
  EXPECT_TRUE(read);
  writeLibertyText(lib_.c_str(), from_lib.c_str(), LibertyFilter::none,
                   report_);
  std::remove(fifo.c_str());
  std::string text = readFile(from_lib);
  ASSERT_FALSE(text.empty());
  EXPECT_EQ(text, readFile(from_fifo));
}

}  // namespace sta
