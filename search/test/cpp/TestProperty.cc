// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, The OpenROAD Authors

// OpenROAD fork: unit tests for LibertyCell dont_use property overrides and
// PropertyRegistry handler removal.

#include <gtest/gtest.h>
#include <tcl.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <fstream>
#include <string>
#include <string_view>

#include "Error.hh"
#include "Liberty.hh"
#include "Network.hh"
#include "Property.hh"
#include "Sta.hh"

namespace sta {

static const char *kTestLiberty = R"(
library(test_property_lib) {
  delay_model : table_lookup ;
  time_unit : "1ns" ;
  voltage_unit : "1V" ;
  current_unit : "1mA" ;
  capacitive_load_unit(1, ff) ;
  nom_process : 1.0 ;
  nom_temperature : 25.0 ;
  nom_voltage : 1.1 ;
  slew_lower_threshold_pct_fall : 30.0 ;
  slew_lower_threshold_pct_rise : 30.0 ;
  slew_upper_threshold_pct_fall : 70.0 ;
  slew_upper_threshold_pct_rise : 70.0 ;
  slew_derate_from_library : 1.0 ;
  input_threshold_pct_fall : 50.0 ;
  input_threshold_pct_rise : 50.0 ;
  output_threshold_pct_fall : 50.0 ;
  output_threshold_pct_rise : 50.0 ;
  cell(BUF_X1) {
    area : 1.0 ;
    pin(A) { direction : input ; capacitance : 0.01 ; }
    pin(Z) { direction : output ; function : "A" ; }
  }
  cell(INV_X1) {
    area : 1.0 ;
    pin(A) { direction : input ; capacitance : 0.01 ; }
    pin(ZN) { direction : output ; function : "A'" ; }
  }
  cell(DONT_USE_X1) {
    area : 1.0 ;
    dont_use : true ;
    pin(A) { direction : input ; capacitance : 0.01 ; }
  }
}
)";

class ScopedTempFile
{
public:
  explicit ScopedTempFile(std::string_view contents,
                          std::string_view suffix = ".lib")
    : path_(::testing::TempDir())
  {
    static std::atomic<int> counter{0};
    if (!path_.empty() && path_.back() != '/')
      path_.push_back('/');
    path_ += "opensta_prop_" + std::to_string(getpid()) + "_"
             + std::to_string(counter.fetch_add(1)) + std::string(suffix);
    std::ofstream out(path_);
    out << contents;
  }

  ~ScopedTempFile()
  {
    std::remove(path_.c_str());
  }

  const std::string &path() const { return path_; }

private:
  std::string path_;
};

class PropertyDontUseTest : public ::testing::Test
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

    ScopedTempFile lib_file(kTestLiberty);
    lib_ = sta_->readLiberty(lib_file.path(), false);
    ASSERT_NE(lib_, nullptr);
    buf_x1_ = lib_->findLibertyCell("BUF_X1");
    inv_x1_ = lib_->findLibertyCell("INV_X1");
    dont_use_x1_ = lib_->findLibertyCell("DONT_USE_X1");
    ASSERT_NE(buf_x1_, nullptr);
    ASSERT_NE(inv_x1_, nullptr);
    ASSERT_NE(dont_use_x1_, nullptr);
    ASSERT_FALSE(buf_x1_->dontUse());
    ASSERT_FALSE(inv_x1_->dontUse());
    ASSERT_TRUE(dont_use_x1_->dontUse());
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

  bool getDontUseProp(const LibertyCell *cell)
  {
    PropertyValue val = sta_->properties()->getProperty(cell, "dont_use");
    EXPECT_EQ(val.type(), PropertyValue::Type::bool_);
    return val.boolValue();
  }

  Tcl_Interp *interp_ = nullptr;
  Sta *sta_ = nullptr;
  LibertyLibrary *lib_ = nullptr;
  LibertyCell *buf_x1_ = nullptr;
  LibertyCell *inv_x1_ = nullptr;
  LibertyCell *dont_use_x1_ = nullptr;
};

TEST_F(PropertyDontUseTest, StaticFallbackWithoutHandler)
{
  EXPECT_FALSE(getDontUseProp(buf_x1_));
  EXPECT_FALSE(getDontUseProp(inv_x1_));
  EXPECT_TRUE(getDontUseProp(dont_use_x1_));
}

TEST_F(PropertyDontUseTest, HandlerOverridesStaticDontUse)
{
  sta_->properties()->defineProperty(
      "dont_use",
      [this](const LibertyCell *cell,
             Sta *) -> PropertyValue {
        if (cell == buf_x1_)
          return PropertyValue(true);
        else if (cell == dont_use_x1_)
          return PropertyValue(false);
        else
          return PropertyValue(cell->dontUse());
      });

  EXPECT_TRUE(getDontUseProp(buf_x1_));
  EXPECT_FALSE(getDontUseProp(inv_x1_));
  EXPECT_FALSE(getDontUseProp(dont_use_x1_));
  // Underlying Liberty attributes remain unchanged.
  EXPECT_FALSE(buf_x1_->dontUse());
  EXPECT_TRUE(dont_use_x1_->dontUse());

  // Unrelated built-in LibertyCell properties remain unaffected.
  PropertyValue name_val = sta_->properties()->getProperty(buf_x1_, "name");
  EXPECT_EQ(name_val.type(), PropertyValue::Type::string);
  EXPECT_EQ(name_val.stringValue(), "BUF_X1");
}

TEST_F(PropertyDontUseTest, HandlerReturningNoneFallsBackToStatic)
{
  sta_->properties()->defineProperty(
      "dont_use",
      [this](const LibertyCell *cell,
             Sta *) -> PropertyValue {
        if (cell == buf_x1_)
          return PropertyValue(true);
        else
          return PropertyValue();
      });

  EXPECT_TRUE(getDontUseProp(buf_x1_));
  EXPECT_FALSE(getDontUseProp(inv_x1_));
  EXPECT_TRUE(getDontUseProp(dont_use_x1_));
}

TEST_F(PropertyDontUseTest, EmptyHandlerUnregistersDontUseOverride)
{
  sta_->properties()->defineProperty(
      "dont_use",
      [](const LibertyCell *cell,
         Sta *) -> PropertyValue {
        return PropertyValue(!cell->dontUse());
      });
  ASSERT_TRUE(getDontUseProp(buf_x1_));
  ASSERT_FALSE(getDontUseProp(dont_use_x1_));

  sta_->properties()->defineProperty(
      "dont_use",
      PropertyRegistry<const LibertyCell *>::PropertyHandler{});
  EXPECT_FALSE(getDontUseProp(buf_x1_));
  EXPECT_TRUE(getDontUseProp(dont_use_x1_));

  // Unregistering again when absent is a safe no-op.
  sta_->properties()->defineProperty(
      "dont_use",
      PropertyRegistry<const LibertyCell *>::PropertyHandler{});
  EXPECT_FALSE(getDontUseProp(buf_x1_));
  EXPECT_TRUE(getDontUseProp(dont_use_x1_));
}

TEST_F(PropertyDontUseTest, EmptyHandlerUnregistersCustomProperty)
{
  sta_->properties()->defineProperty(
      "custom_tag",
      [](const LibertyCell *,
         Sta *) -> PropertyValue {
        return PropertyValue(std::string("live"));
      });
  PropertyValue val = sta_->properties()->getProperty(buf_x1_, "custom_tag");
  EXPECT_EQ(val.type(), PropertyValue::Type::string);
  EXPECT_EQ(val.stringValue(), "live");

  sta_->properties()->defineProperty(
      "custom_tag",
      PropertyRegistry<const LibertyCell *>::PropertyHandler{});
  EXPECT_THROW(sta_->properties()->getProperty(buf_x1_, "custom_tag"),
               Exception);
}

TEST_F(PropertyDontUseTest, HasPropertyWorksForOtherRegistryTypes)
{
  PropertyRegistry<const Instance *> inst_registry;
  EXPECT_FALSE(inst_registry.hasProperty("custom"));
  inst_registry.defineProperty(
      "custom",
      [](const Instance *, Sta *) -> PropertyValue {
        return PropertyValue(true);
      });
  EXPECT_TRUE(inst_registry.hasProperty("custom"));
  inst_registry.defineProperty(
      "custom",
      PropertyRegistry<const Instance *>::PropertyHandler{});
  EXPECT_FALSE(inst_registry.hasProperty("custom"));

  PropertyRegistry<const Pin *> pin_registry;
  EXPECT_FALSE(pin_registry.hasProperty("flag"));
  pin_registry.defineProperty(
      "flag",
      [](const Pin *, Sta *) -> PropertyValue {
        return PropertyValue(false);
      });
  EXPECT_TRUE(pin_registry.hasProperty("flag"));
  pin_registry.defineProperty(
      "flag",
      PropertyRegistry<const Pin *>::PropertyHandler{});
  EXPECT_FALSE(pin_registry.hasProperty("flag"));

  // Verify defineProperty and hasProperty instantiate cleanly for types
  // not instantiated inside Property.cc (including in -c opt builds).
  PropertyRegistry<int> int_registry;
  EXPECT_FALSE(int_registry.hasProperty("count"));
  int_registry.defineProperty(
      "count",
      [](int, Sta *) -> PropertyValue {
        return PropertyValue(true);
      });
  EXPECT_TRUE(int_registry.hasProperty("count"));
  int_registry.defineProperty(
      "count",
      PropertyRegistry<int>::PropertyHandler{});
  EXPECT_FALSE(int_registry.hasProperty("count"));
}

TEST_F(PropertyDontUseTest, EmptyHandlerRejectsClearingUserProperty)
{
  sta_->properties()->defineProperty<LibertyCell>("liberty_cell",
                                                  "user_tag",
                                                  "string");
  sta_->properties()->setProperty(buf_x1_, "liberty_cell", "user_tag", "keep");

  EXPECT_THROW(
      sta_->properties()->defineProperty(
          "user_tag",
          PropertyRegistry<const LibertyCell *>::PropertyHandler{}),
      Exception);

  EXPECT_TRUE(sta_->properties()->isUserProperty("liberty_cell", "user_tag"));
  PropertyValue val = sta_->properties()->getProperty(buf_x1_, "user_tag");
  EXPECT_EQ(val.type(), PropertyValue::Type::string);
  EXPECT_EQ(val.stringValue(), "keep");
  PropertyValue unset_val = sta_->properties()->getProperty(inv_x1_, "user_tag");
  EXPECT_EQ(unset_val.type(), PropertyValue::Type::none);

  sta_->properties()->setProperty(inv_x1_, "liberty_cell", "user_tag", "other");
  PropertyValue inv_val = sta_->properties()->getProperty(inv_x1_, "user_tag");
  EXPECT_EQ(inv_val.type(), PropertyValue::Type::string);
  EXPECT_EQ(inv_val.stringValue(), "other");

  // Clearing an external handler with the same name on a different object type
  // is allowed and leaves the liberty_cell user property intact.
  sta_->properties()->defineProperty(
      "user_tag",
      [](const Instance *, Sta *) -> PropertyValue {
        return PropertyValue(std::string("inst_ext"));
      });
  EXPECT_NO_THROW(sta_->properties()->defineProperty(
      "user_tag",
      PropertyRegistry<const Instance *>::PropertyHandler{}));
  EXPECT_TRUE(sta_->properties()->isUserProperty("liberty_cell", "user_tag"));
  EXPECT_EQ(sta_->properties()->getProperty(buf_x1_, "user_tag").stringValue(),
            "keep");
}

TEST_F(PropertyDontUseTest, UserStringPropertyIntactAfterRejectedClear)
{
  static const char *kTestVerilog = R"(
module top (input a, output z1, output z2);
  BUF_X1 u1 (.A(a), .Z(z1));
  BUF_X1 u2 (.A(a), .Z(z2));
endmodule
)";
  ScopedTempFile verilog_file(kTestVerilog, ".v");
  ASSERT_TRUE(sta_->readVerilog(verilog_file.path()));
  ASSERT_TRUE(sta_->linkDesign("top", true));

  const Instance *u1 = sta_->cmdNetwork()->findInstance("u1");
  const Instance *u2 = sta_->cmdNetwork()->findInstance("u2");
  ASSERT_NE(u1, nullptr);
  ASSERT_NE(u2, nullptr);

  sta_->properties()->defineProperty<Instance>("instance",
                                               "user_attr",
                                               "string");
  sta_->properties()->setProperty(u1, "instance", "user_attr", "val1");

  EXPECT_THROW(
      sta_->properties()->defineProperty(
          "user_attr",
          PropertyRegistry<const Instance *>::PropertyHandler{}),
      Exception);

  EXPECT_TRUE(sta_->properties()->isUserProperty("instance", "user_attr"));
  EXPECT_EQ(sta_->properties()->stringProperty(u1, "user_attr"), "val1");
  EXPECT_EQ(sta_->properties()->stringProperty(u2, "user_attr"), "");
}

} // namespace sta
