// read_liberty reaches a Sta subclass's readLiberty overrides, and
// read_liberty_cmd and Sta::readLibertyFile keep their two argument
// forms.

#include <gtest/gtest.h>
#include <tcl.h>
#include <unistd.h>

#include <cstdio>
#include <fstream>
#include <string>
#include <string_view>

#include "Liberty.hh"
#include "Network.hh"
#include "Sta.hh"

// Swig uses C linkage for init functions.
extern "C" {
extern int Sta_Init(Tcl_Interp *interp);
}

namespace sta {

static constexpr const char *kOverrideTestLib = R"(
library(test_override) {
  delay_model : table_lookup ;
  time_unit : "1ns" ;
  voltage_unit : "1V" ;
  current_unit : "1mA" ;
  capacitive_load_unit(1, pf) ;
  cell(BUF1) {
    area : 1.0 ;
    pin(A) { direction : input ; capacitance : 0.01 ; }
    pin(Z) { direction : output ; function : "A" ; }
  }
}
)";

class OverrideSta : public Sta
{
public:
  using Sta::readLiberty;
  LibertyLibrary *readLiberty(std::string_view filename,
                              bool infer_latches) override
  {
    two_arg_reads_++;
    // The protected two argument readLibertyFile, as a subclass that
    // reads the file itself calls it.
    return readLibertyFile(filename, infer_latches);
  }
  LibertyLibrary *readLiberty(std::string_view filename,
                              bool infer_latches,
                              bool skip_ccs,
                              bool skip_internal_power) override
  {
    four_arg_reads_++;
    return Sta::readLiberty(filename, infer_latches, skip_ccs,
                            skip_internal_power);
  }

  int two_arg_reads_{0};
  int four_arg_reads_{0};
};

class ReadLibertyOverrideTest : public ::testing::Test
{
protected:
  void SetUp() override
  {
    interp_ = Tcl_CreateInterp();
    initSta();
    sta_ = new OverrideSta;
    Sta::setSta(sta_);
    sta_->makeComponents();
    sta_->setTclInterp(interp_);
    ASSERT_EQ(Sta_Init(interp_), TCL_OK);
    lib_path_ = ::testing::TempDir();
    if (!lib_path_.empty() && lib_path_.back() != '/')
      lib_path_.push_back('/');
    lib_path_ += "opensta_read_liberty_override_" + std::to_string(getpid())
      + ".lib";
    std::ofstream out(lib_path_);
    out << kOverrideTestLib;
  }

  void TearDown() override
  {
    std::remove(lib_path_.c_str());
    deleteAllMemory();
    sta_ = nullptr;
    if (interp_ != nullptr) {
      Tcl_DeleteInterp(interp_);
      interp_ = nullptr;
    }
  }

  void evalOk(const std::string &cmd)
  {
    ASSERT_EQ(Tcl_Eval(interp_, cmd.c_str()), TCL_OK)
      << cmd << ": " << Tcl_GetStringResult(interp_);
    EXPECT_STREQ(Tcl_GetStringResult(interp_), "1") << cmd;
  }

  Tcl_Interp *interp_{nullptr};
  OverrideSta *sta_{nullptr};
  std::string lib_path_;
};

// Without -skip, read_liberty_cmd calls the two argument readLiberty.
TEST_F(ReadLibertyOverrideTest, NoSkipCallsTwoArgumentOverride)
{
  evalOk("sta::read_liberty_cmd " + lib_path_ + " 0 0 0");
  EXPECT_EQ(sta_->two_arg_reads_, 1);
  EXPECT_EQ(sta_->four_arg_reads_, 0);
}

// The two argument read_liberty_cmd of stock OpenSTA.
TEST_F(ReadLibertyOverrideTest, TwoArgumentCommand)
{
  evalOk("sta::read_liberty_cmd " + lib_path_ + " 0");
  EXPECT_EQ(sta_->two_arg_reads_, 1);
  EXPECT_EQ(sta_->four_arg_reads_, 0);
}

// With -skip, read_liberty_cmd calls the four argument readLiberty,
// which a subclass can override too.
TEST_F(ReadLibertyOverrideTest, SkipCallsFourArgumentOverride)
{
  evalOk("sta::read_liberty_cmd " + lib_path_ + " 0 0 1");
  EXPECT_EQ(sta_->two_arg_reads_, 0);
  EXPECT_EQ(sta_->four_arg_reads_, 1);
  LibertyLibrary *lib = sta_->network()->findLiberty("test_override");
  ASSERT_NE(lib, nullptr);
  EXPECT_TRUE(lib->internalPowerSkipped());
}

}  // namespace sta
