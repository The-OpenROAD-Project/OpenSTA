#include <gtest/gtest.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include <tcl.h>

#include "ConcreteNetwork.hh"
#include "Error.hh"
#include "Liberty.hh"
#include "Network.hh"
#include "Report.hh"
#include "ReportTcl.hh"
#include "Sta.hh"
#include "liberty/LibertyBinaryCommon.hh"
#include "liberty/LibertyBinaryWriter.hh"
#include "liberty/LibertyBuilder.hh"

namespace sta {

static const char *seq_library = R"(library (par_seq) {
  delay_model : table_lookup;
  time_unit : "1ns";
  capacitive_load_unit (1, pf);
  bus_naming_style : "%s[%d]";
  type (bus2) {
    base_type : array;
    data_type : bit;
    bit_width : 2;
    bit_from : 1;
    bit_to : 0;
  }
  cell (sdff) {
    area : 4;
    ff (IQ, IQN) {
      clocked_on : "CK";
      next_state : "D";
    }
    pin (CK) {
      direction : input;
      clock : true;
      capacitance : 0.1;
    }
    pin (D) {
      direction : input;
      capacitance : 0.1;
      timing () {
        related_pin : "CK";
        timing_type : setup_rising;
      }
    }
    pin (SI) {
      direction : input;
      capacitance : 0.1;
    }
    pin (Q) {
      direction : output;
      function : "IQ";
      timing () {
        related_pin : "CK";
        timing_type : rising_edge;
      }
    }
    test_cell () {
      ff (IQ, IQN) {
        clocked_on : "CK";
        next_state : "D";
      }
      pin (CK) {
        direction : input;
      }
      pin (D) {
        direction : input;
      }
      pin (SI) {
        direction : input;
        signal_type : test_scan_in;
      }
      pin (Q) {
        direction : output;
        function : "IQ";
        signal_type : test_scan_out;
      }
    }
  }
  cell (busbuf) {
    area : 2;
    bus (A) {
      bus_type : bus2;
      direction : input;
      capacitance : 0.1;
    }
    bus (Z) {
      bus_type : bus2;
      direction : output;
      function : "A";
    }
  }
}
)";

// A scaled_cell is made outside the library's cells, by its owner.
static const char *scaled_library = R"(library (par_scaled) {
  delay_model : table_lookup;
  time_unit : "1ns";
  capacitive_load_unit (1, pf);
  nom_process : 1;
  nom_voltage : 1;
  nom_temperature : 25;
  operating_conditions (slow) {
    process : 1;
    voltage : 0.9;
    temperature : 125;
  }
  cell (sbuf) {
    area : 1;
    pin (A) {
      direction : input;
      capacitance : 0.1;
    }
    pin (Z) {
      direction : output;
      function : "A";
      timing () {
        related_pin : "A";
      }
    }
  }
  scaled_cell (sbuf, slow) {
    area : 1;
    pin (A) {
      direction : input;
      capacitance : 0.2;
    }
    pin (Z) {
      direction : output;
      function : "A";
      timing () {
        related_pin : "A";
      }
    }
  }
}
)";

static std::string
combLibrary(const std::string &name,
            int cells)
{
  std::string text = "library (" + name + ") {\n"
    "  delay_model : table_lookup;\n"
    "  time_unit : \"1ns\";\n"
    "  capacitive_load_unit (1, pf);\n";
  for (int i = 0; i < cells; i++) {
    text += "  cell (inv" + std::to_string(i) + ") {\n"
      "    area : 1;\n"
      "    pin (A) { direction : input; capacitance : 0.1; }\n"
      "    pin (Y) {\n"
      "      direction : output;\n"
      "      function : \"!A\";\n"
      "      timing () { related_pin : \"A\"; }\n"
      "    }\n"
      "  }\n";
  }
  return text + "}\n";
}

// Every object id of a library, relative to the first id of its read.
static std::string
idSignature(const LibertyLibrarySeq &libraries,
            ObjectId first)
{
  std::string signature;
  for (const LibertyLibrary *library : libraries) {
    signature += library->name() + " "
      + std::to_string(library->id() - first) + "\n";
    LibertyCellIterator cell_iter(library);
    while (cell_iter.hasNext()) {
      LibertyCell *cell = cell_iter.next();
      std::vector<LibertyCell*> cells = {cell};
      if (cell->testCell())
        cells.push_back(cell->testCell());
      for (const auto &[op_cond, scaled_cell] : cell->scaledCells())
        cells.push_back(scaled_cell);
      for (LibertyCell *cell1 : cells) {
        signature += " " + cell1->name() + " "
          + std::to_string(cell1->id() - first) + "\n";
        LibertyCellPortIterator port_iter(cell1);
        while (port_iter.hasNext()) {
          LibertyPort *port = port_iter.next();
          signature += "  " + port->name() + " "
            + std::to_string(port->id() - first) + "\n";
          if (port->hasMembers()) {
            LibertyPortMemberIterator member_iter(port);
            while (member_iter.hasNext()) {
              LibertyPort *member = member_iter.next();
              signature += "   " + member->name() + " "
                + std::to_string(member->id() - first) + "\n";
            }
          }
        }
      }
    }
  }
  return signature + "next "
    + std::to_string(ConcreteNetwork::reserveObjectIds(0) - first) + "\n";
}

class LibertyParallelReadTest : public ::testing::Test
{
protected:
  void SetUp() override
  {
    const char *tmp = std::getenv("TEST_TMPDIR");
    dir_ = std::string(tmp ? tmp : ".") + "/";
    interp_ = Tcl_CreateInterp();
    initSta();
    sta_ = new Sta;
    Sta::setSta(sta_);
    sta_->makeComponents();
    ReportTcl *report = dynamic_cast<ReportTcl*>(sta_->report());
    if (report)
      report->setTclInterp(interp_);
  }

  void TearDown() override
  {
    deleteAllMemory();
    Tcl_DeleteInterp(interp_);
  }

  std::string writeBinary(const std::string &name,
                          const std::string &text)
  {
    std::string lib = dir_ + name + ".lib";
    std::string blib = dir_ + name + ".blib";
    std::ofstream(lib) << text;
    writeLibertyBinary(lib.c_str(), blib.c_str(), sta_->report());
    return blib;
  }

  // Replace the eof tag that ends the records with a group end, so the
  // file fails to parse after its library is built.
  static void corruptEof(const std::string &filename)
  {
    std::ifstream in(filename, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(in)),
                      std::istreambuf_iterator<char>());
    in.close();
    size_t offset = liberty_binary_magic_size + sizeof(uint32_t);
    uint32_t path_length;
    std::memcpy(&path_length, bytes.data() + offset, sizeof(path_length));
    offset += sizeof(path_length) + path_length + sizeof(uint64_t);
    uint64_t string_table_offset;
    std::memcpy(&string_table_offset, bytes.data() + offset,
                sizeof(string_table_offset));
    ASSERT_EQ(bytes[string_table_offset - 1],
              static_cast<char>(LibertyBinaryTag::eof));
    bytes[string_table_offset - 1] =
      static_cast<char>(LibertyBinaryTag::group_end);
    std::ofstream(filename, std::ios::binary) << bytes;
  }

  // The error a read throws.
  static std::string readError(const std::function<void()> &read)
  {
    std::string error;
    try {
      read();
    }
    catch (const Exception &e) {
      error = e.what();
    }
    return error;
  }

  std::string writeText(const std::string &name,
                        const std::string &text)
  {
    std::string lib = dir_ + name + ".lib";
    std::ofstream(lib) << text;
    return lib;
  }

  // The messages and object ids of a read.
  std::string read(const StringSeq &filenames,
                   bool parallel)
  {
    Report *report = sta_->report();
    ObjectId first = ConcreteNetwork::reserveObjectIds(0);
    report->redirectStringBegin();
    LibertyLibrarySeq libraries;
    if (parallel)
      libraries = sta_->readLibertyFiles(filenames, false);
    else {
      for (const std::string &filename : filenames)
        libraries.push_back(sta_->readLiberty(filename, false));
    }
    std::string result = report->redirectStringEnd();
    return result + idSignature(libraries, first);
  }

  std::string dir_;
  Tcl_Interp *interp_ = nullptr;
  Sta *sta_ = nullptr;
};

// Binary liberty files parsed on several threads, with a text file and a
// library read twice among them, report the messages and take the object
// ids of reading the files one after another.
TEST_F(LibertyParallelReadTest, MatchesSerialRead)
{
  StringSeq filenames = {
    writeBinary("seq", seq_library),
    writeBinary("comb_a", combLibrary("par_comb_a", 40)),
    writeText("comb_t", combLibrary("par_comb_t", 3)),
    writeBinary("comb_b", combLibrary("par_comb_b", 7)),
    writeBinary("comb_a_again", combLibrary("par_comb_a", 5)),
  };
  sta_->setThreadCount(4);
  read(filenames, false);
  std::string parallel = read(filenames, true);
  std::string serial = read(filenames, false);
  EXPECT_NE(parallel.find("sdff/test_cell"), std::string::npos);
  EXPECT_NE(parallel.find("already exists"), std::string::npos);
  EXPECT_EQ(parallel.find("1186"), std::string::npos);
  EXPECT_EQ(parallel, serial);
}

// A library with an id count of its own numbers its cells and ports from
// it, while a library made on the same thread meanwhile takes the
// network's ids.
TEST_F(LibertyParallelReadTest, LibraryIdCount)
{
  ObjectId count = 0;
  LibertyLibrary private_lib("par_private", "private.lib", &count);
  LibertyBuilder builder(sta_->debug(), sta_->report());
  LibertyCell *cell = builder.makeCell(&private_lib, "pcell", "private.lib");
  LibertyPort *port = builder.makePort(cell, "A");
  ObjectId next = ConcreteNetwork::reserveObjectIds(0);
  LibertyLibrary *other =
    sta_->networkReader()->makeLibertyLibrary("par_other", "other.lib");
  EXPECT_EQ(private_lib.id(), 0u);
  EXPECT_EQ(cell->id(), 1u);
  EXPECT_EQ(port->id(), 2u);
  EXPECT_EQ(count, 3u);
  EXPECT_EQ(other->id(), next);
}

// A binary library with a scaled_cell is not read again on one thread.
TEST_F(LibertyParallelReadTest, ScaledCell)
{
  StringSeq filenames = {
    writeBinary("scaled", scaled_library),
    writeBinary("comb_s", combLibrary("par_comb_s", 2)),
  };
  sta_->setThreadCount(2);
  read(filenames, false);
  std::string parallel = read(filenames, true);
  std::string serial = read(filenames, false);
  EXPECT_NE(parallel.find(" sbuf "), std::string::npos);
  EXPECT_EQ(parallel.find("1186"), std::string::npos);
  EXPECT_EQ(parallel, serial);
}

// A binary file that fails to parse after its library is built throws
// the error a serial read throws. Under LeakSanitizer (--config=asan
// --test_env=ASAN_OPTIONS=detect_leaks=1) it also checks that the library
// the failed parse built is freed.
TEST_F(LibertyParallelReadTest, CorruptBinary)
{
  std::string good = writeBinary("comb_g", combLibrary("par_comb_g", 2));
  std::string corrupt = writeBinary("corrupt", combLibrary("par_corrupt", 2));
  corruptEof(corrupt);
  sta_->setThreadCount(2);
  std::string parallel = readError([&] {
    sta_->readLibertyFiles({good, corrupt}, false);
  });
  std::string serial = readError([&] {
    sta_->readLiberty(corrupt, false);
  });
  EXPECT_NE(parallel.find("is not a valid binary liberty file"),
            std::string::npos);
  EXPECT_EQ(parallel, serial);
}

}  // namespace sta
