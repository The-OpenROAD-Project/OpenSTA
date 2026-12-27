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

#include <gtest/gtest.h>
#include <tcl.h>
#include <unistd.h>

#include <cstdio>
#include <fstream>
#include <string>
#include <string_view>

#include "Error.hh"
#include "FuncExpr.hh"
#include "Liberty.hh"
#include "PortDirection.hh"
#include "Report.hh"
#include "Sta.hh"

namespace sta {

class LibertyIncludeScopedFile
{
public:
  LibertyIncludeScopedFile(std::string_view suffix,
                           std::string_view contents) :
    path_(::testing::TempDir())
  {
    if (!path_.empty() && path_.back() != '/')
      path_.push_back('/');
    path_ += "opensta_libinc_" + std::to_string(getpid()) + "_"
      + std::string(suffix);
    std::ofstream out(path_, std::ios::binary);
    out << contents;
  }

  LibertyIncludeScopedFile(const LibertyIncludeScopedFile &) = delete;
  LibertyIncludeScopedFile &operator=(const LibertyIncludeScopedFile &) = delete;

  ~LibertyIncludeScopedFile() { std::remove(path_.c_str()); }

  const std::string &path() const { return path_; }

private:
  std::string path_;
};

// Lines 2-15 of every test library header.
static constexpr const char *kLibHeaderAttrs =
  "  delay_model : table_lookup ;\n"
  "  time_unit : \"1ns\" ;\n"
  "  voltage_unit : \"1V\" ;\n"
  "  current_unit : \"1mA\" ;\n"
  "  capacitive_load_unit(1, pf) ;\n"
  "  slew_lower_threshold_pct_fall : 30.0 ;\n"
  "  slew_lower_threshold_pct_rise : 30.0 ;\n"
  "  slew_upper_threshold_pct_fall : 70.0 ;\n"
  "  slew_upper_threshold_pct_rise : 70.0 ;\n"
  "  slew_derate_from_library : 1.0 ;\n"
  "  input_threshold_pct_fall : 50.0 ;\n"
  "  input_threshold_pct_rise : 50.0 ;\n"
  "  output_threshold_pct_fall : 50.0 ;\n"
  "  output_threshold_pct_rise : 50.0 ;\n";

class LibertyIncludeTest : public ::testing::Test
{
protected:
  void SetUp() override
  {
    interp_ = Tcl_CreateInterp();
    initSta();
    sta_ = new Sta;
    Sta::setSta(sta_);
    sta_->makeComponents();
    sta_->setTclInterp(interp_);
  }

  void TearDown() override
  {
    deleteAllMemory();
    sta_ = nullptr;
    if (interp_ != nullptr) {
      Tcl_DeleteInterp(interp_);
      interp_ = nullptr;
    }
  }

  Sta *sta_{nullptr};
  Tcl_Interp *interp_{nullptr};
};

// F1: outer pin(A) and included pin(Z) on the exact same line number (line 18)
// without a trailing newline in the included file.
TEST_F(LibertyIncludeTest, SameLineCellIncludeKeepsBothPins)
{
  std::string child_text;
  for (int i = 1; i < 18; i++)
    child_text += "/* pad line " + std::to_string(i) + " */\n";
  // Line 18 with no trailing newline.
  child_text += "pin(Z) { direction : output ; function : \"A\" ; }";
  LibertyIncludeScopedFile child("same_line_child.lib", child_text);

  std::string outer_text = std::string("library(inc_same_line) {\n")
    + kLibHeaderAttrs
    + "  cell(BUF_INC) {\n"
    + "    area : 1.0 ;\n"
    + "    pin(A) { direction : input ; capacitance : 0.02 ; }\n"  // line 18
    + "    include_file(" + child.path() + ") ;\n"
    + "  }\n"
    + "}\n";
  LibertyIncludeScopedFile outer("same_line_outer.lib", outer_text);

  LibertyLibrary *lib = sta_->readLiberty(outer.path(), false);
  ASSERT_NE(lib, nullptr);
  LibertyCell *cell = lib->findLibertyCell("BUF_INC");
  ASSERT_NE(cell, nullptr);

  LibertyPort *port_a = cell->findLibertyPort("A");
  LibertyPort *port_z = cell->findLibertyPort("Z");
  ASSERT_NE(port_a, nullptr);
  ASSERT_NE(port_z, nullptr);

  EXPECT_TRUE(port_a->direction()->isInput());
  EXPECT_NEAR(port_a->capacitance(), 0.02e-12f, 1e-16f);

  EXPECT_TRUE(port_z->direction()->isOutput());
  const FuncExpr *func = port_z->function();
  ASSERT_NE(func, nullptr);
  EXPECT_EQ(func->op(), FuncExpr::Op::port);
  EXPECT_EQ(func->port(), port_a);
}

// F1: included bus member pin on a smaller line number (line 1) than the
// enclosing outer bus (line 26) must keep its capacitance override.
TEST_F(LibertyIncludeTest, BusIncludePreservesMemberCapOverride)
{
  // Line 1 (< outer bus line 26) with no trailing newline.
  LibertyIncludeScopedFile child("bus_member.lib",
                                 "pin(D[0]) { capacitance : 0.12 ; }");

  std::string outer_text = std::string("library(inc_bus) {\n")
    + kLibHeaderAttrs
    + "  type(bus2) {\n"
    + "    base_type : array ;\n"
    + "    data_type : bit ;\n"
    + "    bit_width : 2 ;\n"
    + "    bit_from : 1 ;\n"
    + "    bit_to : 0 ;\n"
    + "    downto : true ;\n"
    + "  }\n"
    + "  cell(BUS_INC) {\n"
    + "    area : 2.0 ;\n"
    + "    bus(D) {\n"                                              // line 26
    + "      bus_type : bus2 ;\n"
    + "      direction : input ;\n"
    + "      capacitance : 0.05 ;\n"
    + "      include_file(" + child.path() + ") ;\n"
    + "    }\n"
    + "  }\n"
    + "}\n";
  LibertyIncludeScopedFile outer("bus_outer.lib", outer_text);

  LibertyLibrary *lib = sta_->readLiberty(outer.path(), false);
  ASSERT_NE(lib, nullptr);
  LibertyCell *cell = lib->findLibertyCell("BUS_INC");
  ASSERT_NE(cell, nullptr);

  LibertyPort *bus = cell->findLibertyPort("D");
  ASSERT_NE(bus, nullptr);
  EXPECT_TRUE(bus->isBus());
  EXPECT_EQ(bus->size(), 2u);

  LibertyPort *d0 = bus->findLibertyBusBit(0);
  LibertyPort *d1 = bus->findLibertyBusBit(1);
  ASSERT_NE(d0, nullptr);
  ASSERT_NE(d1, nullptr);

  EXPECT_TRUE(d0->direction()->isInput());
  EXPECT_TRUE(d1->direction()->isInput());
  EXPECT_NEAR(d0->capacitance(), 0.12e-12f, 1e-16f);
  EXPECT_NEAR(d1->capacitance(), 0.05e-12f, 1e-16f);
}

// Focus #2: LibertyReader semantic warnings inside an included file must
// report the included filename and per-file line number, and outer diagnostics
// after a missing include must still report the outer filename and line number.
TEST_F(LibertyIncludeTest, SemanticDiagnosticsReportOriginatingFilename)
{
  std::string child_text =
    "voltage_map(VDD, not_a_float) ;\n"                               // line 1
    "cell(CHILD_BAD) {\n"                                             // line 2
    "  bus(CBUS_NO_TYPE) { }\n"                                       // line 3
    "  bus(CBUS_BAD_TYPE) { bus_type : missing_type ; }\n"            // line 4
    "  pin(Y) { direction : output ;\n"                               // line 5
    "    timing() { related_pin : \"NO_SUCH_PIN\" ; }\n"              // line 6
    "  }\n"                                                           // line 7
    "  pin(Z) { direction : output ;\n"                               // line 8
    "    timing() { related_pin : \"Y\" ; related_output_pin : \"NO_OUT\" ; }\n"
    "  }\n"                                                           // line 10
    "}\n";                                                            // line 11
  LibertyIncludeScopedFile child("diag_child.lib", child_text);

  std::string missing_path = child.path() + ".missing";
  std::string outer_text = std::string("library(inc_diag) {\n")
    + kLibHeaderAttrs
    + "  include_file(" + child.path() + ") ;\n"                      // line 16
    + "  include_file(" + missing_path + ") ;\n"                      // line 17
    + "  cell(OUTER_BAD) {\n"                                         // line 18
    + "    bus(OBUS) { }\n"                                           // line 19
    + "  }\n"                                                         // line 20
    + "}\n";                                                          // line 21
  LibertyIncludeScopedFile outer("diag_outer.lib", outer_text);

  Report *report = sta_->report();
  report->redirectStringBegin();
  LibertyLibrary *lib = sta_->readLiberty(outer.path(), false);
  std::string output = report->redirectStringEnd();
  ASSERT_NE(lib, nullptr);

  // LibertyComplexAttr warning inside child.
  EXPECT_NE(output.find("Warning 1166: " + child.path()
                        + " line 1, voltage_map voltage is not a float."),
            std::string::npos) << output;
  // LibertyGroup warning inside child.
  EXPECT_NE(output.find("Warning 1236: " + child.path()
                        + " line 3, bus_type not found."),
            std::string::npos) << output;
  // LibertySimpleAttr warning inside child.
  EXPECT_NE(output.find("Warning 1235: " + child.path()
                        + " line 4, bus_type missing_type not found."),
            std::string::npos) << output;
  // PortNameBitIterator warning via PendingTiming inside child.
  EXPECT_NE(output.find("Warning 1294: " + child.path()
                        + " line 6, port NO_SUCH_PIN not found."),
            std::string::npos) << output;
  // findLibertyPort warning via PendingTimingRare inside child.
  EXPECT_NE(output.find("Warning 1290: " + child.path()
                        + " line 9, port NO_OUT not found."),
            std::string::npos) << output;
  // makeTimingArcs line-based warning inside child.
  EXPECT_NE(output.find("Warning 1212: " + child.path()
                        + " line 9, timing group from output port."),
            std::string::npos) << output;
  // Missing include warning in outer without corrupting subsequent lines.
  EXPECT_NE(output.find("Warning 25: " + outer.path()
                        + " line 17, cannot open include file "
                        + missing_path + "."),
            std::string::npos) << output;
  // Outer semantic warning after include_file and missing include.
  EXPECT_NE(output.find("Warning 1236: " + outer.path()
                        + " line 19, bus_type not found."),
            std::string::npos) << output;
}

// Nested include_file is rejected with Error 1866 reporting the child file
// and line number rather than the outer file.
TEST_F(LibertyIncludeTest, NestedIncludeReportsChildLocation)
{
  LibertyIncludeScopedFile grandchild("nested_grandchild.lib",
                                      "/* grandchild */\n");
  std::string child_text =
    "/* line 1 */\n"
    "/* line 2 */\n"
    "include_file(" + grandchild.path() + ") ;\n";                    // line 3
  LibertyIncludeScopedFile child("nested_child.lib", child_text);

  std::string outer_text = std::string("library(inc_nested) {\n")
    + kLibHeaderAttrs
    + "  include_file(" + child.path() + ") ;\n"                      // line 16
    + "}\n";
  LibertyIncludeScopedFile outer("nested_outer.lib", outer_text);

  bool threw = false;
  try {
    sta_->readLiberty(outer.path(), false);
  }
  catch (const ExceptionMsg &err) {
    threw = true;
    std::string msg = err.what();
    EXPECT_NE(msg.find("1866 " + child.path() + " line 3,"),
              std::string::npos) << msg;
    EXPECT_NE(msg.find("nested include_file's are not supported"),
              std::string::npos) << msg;
  }
  EXPECT_TRUE(threw);
}

} // namespace sta
