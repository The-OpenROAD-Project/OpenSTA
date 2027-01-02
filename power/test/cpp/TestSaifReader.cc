// Unit tests for SAIF (PORT ...) parsing, zero/missing DURATION handling,
// load-pin disconnect cleanup, ActivitySim clock-load handling, and
// parseSaif handler callbacks.

#include <gtest/gtest.h>
#include <tcl.h>
#include <unistd.h>

#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include "Error.hh"
#include "Network.hh"
#include "NetworkClass.hh"
#include "PowerClass.hh"
#include "Report.hh"
#include "SdcClass.hh"
#include "Sta.hh"
#include "power/Power.hh"
#include "power/SaifReader.hh"

namespace sta {

class SaifScopedTempFile
{
public:
  SaifScopedTempFile(std::string_view suffix,
                     std::string_view contents)
    : path_(::testing::TempDir())
  {
    if (!path_.empty() && path_.back() != '/')
      path_.push_back('/');
    path_ += "opensta_saif_" + std::to_string(getpid()) + "_"
      + std::string(suffix);
    std::ofstream out(path_);
    out << contents;
  }

  SaifScopedTempFile(const SaifScopedTempFile &) = delete;
  SaifScopedTempFile &operator=(const SaifScopedTempFile &) = delete;

  ~SaifScopedTempFile() { std::remove(path_.c_str()); }

  const std::string &path() const { return path_; }

private:
  std::string path_;
};

// Records parseSaif callbacks as strings.
class RecordingSaifHandler : public SaifHandler
{
public:
  void setDivider(char divider) override
  {
    events_.push_back(std::string("divider ") + divider);
  }

  void setTimescale(uint64_t multiplier,
                    std::string &&units) override
  {
    events_.push_back("timescale " + std::to_string(multiplier) + " " + units);
  }

  void setDuration(uint64_t duration) override
  {
    events_.push_back("duration " + std::to_string(duration));
  }

  void instancePush(std::string &&instance_name,
                    std::string &&module_name) override
  {
    events_.push_back("push " + instance_name + " module '" + module_name + "'");
  }

  void instancePop() override { events_.push_back("pop"); }

  void setNetDurations(std::string &&net_name,
                       const SaifStateDurations &durations) override
  {
    std::string event = "net " + net_name;
    for (SaifState state : {SaifState::T0, SaifState::T1, SaifState::TX,
                            SaifState::TC})
      event += " " + std::to_string(durations[static_cast<int>(state)]);
    events_.push_back(event);
  }

  std::vector<std::string> events_;
};

static constexpr const char *kSaifTestLib = R"(
library(test_saif) {
  delay_model : table_lookup ;
  time_unit : "1ns" ;
  voltage_unit : "1V" ;
  current_unit : "1mA" ;
  capacitive_load_unit(1, pf) ;
  nom_process : 1.0 ;
  nom_temperature : 25.0 ;
  nom_voltage : 1.0 ;
  slew_lower_threshold_pct_fall : 30.0 ;
  slew_lower_threshold_pct_rise : 30.0 ;
  slew_upper_threshold_pct_fall : 70.0 ;
  slew_upper_threshold_pct_rise : 70.0 ;
  slew_derate_from_library : 1.0 ;
  input_threshold_pct_fall : 50.0 ;
  input_threshold_pct_rise : 50.0 ;
  output_threshold_pct_fall : 50.0 ;
  output_threshold_pct_rise : 50.0 ;
  cell(BUF1) {
    area : 1.0 ;
    pin(A) { direction : input ; capacitance : 0.01 ; }
    pin(Z) { direction : output ; function : "A" ; }
  }
  cell(DFF1) {
    area : 4.0 ;
    ff(IQ, IQN) { clocked_on : "CK" ; next_state : "D" ; }
    pin(D) { direction : input ; capacitance : 0.01 ; }
    pin(CK) { direction : input ; capacitance : 0.01 ; clock : true ; }
    pin(Q) { direction : output ; function : "IQ" ; }
  }
}
)";

class SaifReaderTest : public ::testing::Test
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

  void loadDesign(std::string_view verilog,
                  const char *top_module)
  {
    SaifScopedTempFile lib_file("test.lib", kSaifTestLib);
    ASSERT_NE(sta_->readLiberty(lib_file.path(), false), nullptr);
    SaifScopedTempFile vlog_file("test.v", verilog);
    ASSERT_TRUE(sta_->readVerilog(vlog_file.path()));
    ASSERT_TRUE(sta_->linkDesign(top_module, true));
    sta_->ensureGraph();
  }

  void makeClock(std::string_view port_name,
                 float period_s)
  {
    Network *network = sta_->network();
    Pin *clk_pin = network->findPin(network->topInstance(), port_name);
    ASSERT_NE(clk_pin, nullptr);
    PinSet clk_pins(network);
    clk_pins.insert(clk_pin);
    FloatSeq waveform{0.0f, period_s * 0.5f};
    sta_->makeClock("clk", clk_pins, false, period_s, waveform, "",
                    sta_->cmdMode());
  }

  void expectSaif(std::string_view pin_name,
                  float expected_density,
                  float expected_duty)
  {
    Network *network = sta_->network();
    Power *power = sta_->power();
    Pin *pin = network->findPin(pin_name);
    ASSERT_NE(pin, nullptr) << "Missing pin " << pin_name;
    ASSERT_TRUE(power->hasUserActivity(pin)) << "Unannotated pin " << pin_name;
    const PwrActivity &act = power->userActivity(pin);
    EXPECT_EQ(act.origin(), PwrActivityOrigin::saif) << pin_name;
    EXPECT_NEAR(act.density(), expected_density, expected_density * 1e-4f)
        << pin_name;
    EXPECT_NEAR(act.duty(), expected_duty, 1e-4f) << pin_name;
  }

  void checkClockLoadIgnoresActivityInFullMode(PwrActivityOrigin origin)
  {
    constexpr const char *kVerilog = R"(
module top (
  input wire clk,
  input wire d,
  output wire q
);
  DFF1 ff1 (.CK(clk), .D(d), .Q(q));
endmodule
)";
    loadDesign(kVerilog, "top");
    // 10 ns period => clock frequency 100 MHz, clock toggle density 2e8 / s.
    makeClock("clk", 10.0e-9f);

    // Annotate `d` via NET so this test isolates ActivitySim::loadSignal.
    constexpr const char *kSaif = R"(
(SAIFILE
  (SAIFVERSION "2.0")
  (TIMESCALE 1 ns)
  (DURATION 1000)
  (INSTANCE top
    (NET
      (d (T0 500) (T1 500) (TX 0) (TC 50))
    )
  )
)
)";
    SaifScopedTempFile saif_file("clk_load.saif", kSaif);
    ASSERT_TRUE(readSaif(saif_file.path().c_str(), "top", sta_));

    Network *network = sta_->network();
    Power *power = sta_->power();
    Pin *ff1_ck = network->findPin("ff1/CK");
    Pin *ff1_q = network->findPin("ff1/Q");
    ASSERT_NE(ff1_ck, nullptr);
    ASSERT_NE(ff1_q, nullptr);

    // Annotate the clock load pin with zero activity (density 0 vs clock
    // driver 2e8). In full ActivitySim mode, clock loads must still follow
    // the real clock network rather than spawning an independent source.
    power->setUserActivity(ff1_ck, 0.0f, 0.0f, origin);
    power->setActivityMode(PwrActivityMode::full);

    PowerResult total;
    PowerResult seq;
    PowerResult comb;
    PowerResult clk;
    PowerResult macro;
    PowerResult pad;
    sta_->power(sta_->cmdScene(), total, seq, comb, clk, macro, pad);

    const PwrActivity q_act = power->pinActivity(ff1_q, sta_->cmdScene());
    EXPECT_GT(q_act.density(), 1.0e7f);
    EXPECT_NEAR(q_act.duty(), 0.5f, 0.1f);
  }

  Sta *sta_{nullptr};
  Tcl_Interp *interp_{nullptr};
};

TEST_F(SaifReaderTest, PortBlockAnnotatesTopPorts)
{
  constexpr const char *kVerilog = R"(
module top (
  input wire clk,
  input wire a,
  input wire [3:0] bus,
  output wire [1:0] out_y
);
  BUF1 u0 (.A(a), .Z(out_y[0]));
  BUF1 u1 (.A(bus[2]), .Z(out_y[1]));
endmodule
)";
  loadDesign(kVerilog, "top");
  makeClock("clk", 10.0e-9f);

  // TIMESCALE 1 ps, DURATION 1000 => 1 ns window.
  // density = TC / (1000 * 1e-12) = TC * 1e9, duty = T1 / 1000.
  constexpr const char *kSaif = R"(
(SAIFILE
  (SAIFVERSION "2.0")
  (DIRECTION "backward")
  (DESIGN "top")
  (TIMESCALE 1 ps)
  (DURATION 1000)
  (INSTANCE tb
    (INSTANCE top
      (PORT
        (a (T0 400) (T1 600) (TX 0) (TC 40))
        (bus\[2\] (T0 750) (T1 250) (TX 0) (TC 20))
      )
    )
  )
)
)";
  SaifScopedTempFile saif_file("port_block.saif", kSaif);
  ASSERT_TRUE(readSaif(saif_file.path().c_str(), "tb/top", sta_));

  expectSaif("a", 40.0e9f, 0.6f);
  expectSaif("u0/A", 40.0e9f, 0.6f);
  expectSaif("bus[2]", 20.0e9f, 0.25f);
  expectSaif("u1/A", 20.0e9f, 0.25f);
}

TEST_F(SaifReaderTest, PortBlockAnnotatesHierarchicalAndLeafInstances)
{
  constexpr const char *kVerilog = R"(
module sub (
  input wire in,
  output wire out
);
  BUF1 u_sub (.A(in), .Z(out));
endmodule

module top (
  input wire clk,
  input wire a,
  input wire b,
  output wire y_hier,
  output wire y_leaf
);
  wire n_hier;
  BUF1 u_drv (.A(a), .Z(n_hier));
  sub u_hier (.in(n_hier), .out(y_hier));
  BUF1 u_leaf (.A(b), .Z(y_leaf));
endmodule
)";
  loadDesign(kVerilog, "top");
  makeClock("clk", 10.0e-9f);

  constexpr const char *kSaif = R"(
(SAIFILE
  (SAIFVERSION "2.0")
  (DIRECTION "backward")
  (TIMESCALE 1 ps)
  (DURATION 1000)
  (INSTANCE top
    (INSTANCE u_hier
      (PORT
        (in (T0 300) (T1 700) (TX 0) (TC 30))
      )
    )
    (INSTANCE u_leaf
      (PORT
        (A (T0 800) (T1 200) (TX 0) (TC 15))
      )
    )
  )
)
)";
  SaifScopedTempFile saif_file("hier_leaf_port.saif", kSaif);
  ASSERT_TRUE(readSaif(saif_file.path().c_str(), "top", sta_));

  // Hierarchical PORT resolves the flat net, annotating driver and load.
  expectSaif("u_drv/Z", 30.0e9f, 0.7f);
  expectSaif("u_hier/u_sub/A", 30.0e9f, 0.7f);

  // Leaf PORT resolves via findPin and annotates only that leaf pin.
  expectSaif("u_leaf/A", 15.0e9f, 0.2f);
  Pin *b_port = sta_->network()->findPin("b");
  ASSERT_NE(b_port, nullptr);
  EXPECT_FALSE(sta_->power()->hasUserActivity(b_port));
}

TEST_F(SaifReaderTest, ZeroOrMissingDurationWarnsAndDoesNotAnnotate)
{
  constexpr const char *kVerilog = R"(
module top (input wire a, output wire y);
  BUF1 u0 (.A(a), .Z(y));
endmodule
)";
  loadDesign(kVerilog, "top");

  // Use NET records so zero/missing DURATION is tested independently of PORT.
  constexpr const char *kZeroDurSaif = R"(
(SAIFILE
  (SAIFVERSION "2.0")
  (TIMESCALE 1 ps)
  (DURATION 0)
  (INSTANCE top
    (NET
      (a (T0 0) (T1 0) (TX 0) (TC 10))
    )
  )
)
)";
  SaifScopedTempFile zero_saif("zero_dur.saif", kZeroDurSaif);
  sta_->report()->redirectStringBegin();
  ASSERT_TRUE(readSaif(zero_saif.path().c_str(), "top", sta_));
  std::string zero_out = sta_->report()->redirectStringEnd();
  EXPECT_NE(zero_out.find("Warning 1863:"), std::string::npos) << zero_out;

  Network *network = sta_->network();
  Power *power = sta_->power();
  Pin *a_pin = network->findPin("a");
  ASSERT_NE(a_pin, nullptr);
  EXPECT_FALSE(power->hasUserActivity(a_pin));

  PowerResult total;
  PowerResult seq;
  PowerResult comb;
  PowerResult clk;
  PowerResult macro;
  PowerResult pad;
  sta_->power(sta_->cmdScene(), total, seq, comb, clk, macro, pad);
  EXPECT_TRUE(std::isfinite(total.total()));

  constexpr const char *kMissingDurSaif = R"(
(SAIFILE
  (SAIFVERSION "2.0")
  (TIMESCALE 1 ps)
  (INSTANCE top
    (NET
      (a (T0 0) (T1 0) (TX 0) (TC 10))
    )
  )
)
)";
  SaifScopedTempFile missing_saif("missing_dur.saif", kMissingDurSaif);
  sta_->report()->redirectStringBegin();
  ASSERT_TRUE(readSaif(missing_saif.path().c_str(), "top", sta_));
  std::string missing_out = sta_->report()->redirectStringEnd();
  EXPECT_NE(missing_out.find("Warning 1863:"), std::string::npos)
      << missing_out;
  EXPECT_FALSE(power->hasUserActivity(a_pin));
}

TEST_F(SaifReaderTest, DisconnectPinBeforeClearsNetInheritedSaifAndVcdOnly)
{
  constexpr const char *kVerilog = R"(
module top (
  input wire a,
  input wire b,
  input wire c,
  output wire y1,
  output wire y2,
  output wire y3
);
  BUF1 u1 (.A(a), .Z(y1));
  BUF1 u2 (.A(b), .Z(y2));
  BUF1 u3 (.A(c), .Z(y3));
endmodule
)";
  loadDesign(kVerilog, "top");

  // Use NET so this test isolates disconnectPinBefore from PORT parsing.
  constexpr const char *kSaif = R"(
(SAIFILE
  (SAIFVERSION "2.0")
  (TIMESCALE 1 ns)
  (DURATION 100)
  (INSTANCE top
    (NET
      (a (T0 40) (T1 60) (TX 0) (TC 20))
    )
  )
)
)";
  SaifScopedTempFile saif_file("disc.saif", kSaif);
  ASSERT_TRUE(readSaif(saif_file.path().c_str(), "top", sta_));

  Network *network = sta_->network();
  Power *power = sta_->power();

  Pin *a_port = network->findPin("a");
  Pin *u1_a = network->findPin("u1/A");
  Pin *u1_z = network->findPin("u1/Z");
  Pin *u2_a = network->findPin("u2/A");
  Pin *u3_a = network->findPin("u3/A");
  ASSERT_NE(a_port, nullptr);
  ASSERT_NE(u1_a, nullptr);
  ASSERT_NE(u1_z, nullptr);
  ASSERT_NE(u2_a, nullptr);
  ASSERT_NE(u3_a, nullptr);

  // Mark u1/Z (driver) as saif, u2/A (load) as user, u3/A (load) as vcd.
  power->setUserActivity(u1_z, 5.0e7f, 0.5f, PwrActivityOrigin::saif);
  power->setUserActivity(u2_a, 3.0e7f, 0.4f, PwrActivityOrigin::user);
  power->setUserActivity(u3_a, 4.0e7f, 0.3f, PwrActivityOrigin::vcd);

  ASSERT_TRUE(power->hasUserActivity(a_port));
  ASSERT_TRUE(power->hasUserActivity(u1_a));
  ASSERT_TRUE(power->hasUserActivity(u1_z));
  ASSERT_TRUE(power->hasUserActivity(u2_a));
  ASSERT_TRUE(power->hasUserActivity(u3_a));

  sta_->disconnectPin(u1_a);
  sta_->disconnectPin(u1_z);
  sta_->disconnectPin(u2_a);
  sta_->disconnectPin(u3_a);

  // Pure load pins with net-inherited SAIF/VCD annotations are cleared.
  EXPECT_FALSE(power->hasUserActivity(u1_a));
  EXPECT_FALSE(power->hasUserActivity(u3_a));

  // Primary input port, driver pin, and explicit user-annotated load stay.
  EXPECT_TRUE(power->hasUserActivity(a_port));
  EXPECT_TRUE(power->hasUserActivity(u1_z));
  EXPECT_TRUE(power->hasUserActivity(u2_a));
  EXPECT_EQ(power->userActivity(u2_a).origin(), PwrActivityOrigin::user);
}

TEST_F(SaifReaderTest, ParseSaifCallsHandler)
{
  constexpr const char *kSaif = R"(
(SAIFILE
  (SAIFVERSION "2.0")
  (DIRECTION "backward")
  (DESIGN "top")
  (DIVIDER . )
  (TIMESCALE 10 ps)
  (DURATION 1000)
  (INSTANCE tb
    (INSTANCE "sub" u_sub
      (NET
        (n1 (T0 400) (T1 600) (TX 0) (TC 40))
      )
      (PORT
        (in (T0 300) (T1 500) (TX 200) (TC 30))
      )
    )
    (NET
      (n2 (T0 1000) (T1 0) (TX 0) (TC 0))
    )
  )
)
)";
  SaifScopedTempFile saif_file("handler.saif", kSaif);
  RecordingSaifHandler handler;
  ASSERT_TRUE(parseSaif(saif_file.path().c_str(), &handler, sta_->report()));

  std::vector<std::string> expected = {
    "divider .",
    "timescale 10 ps",
    "duration 1000",
    "push tb module ''",
    "push u_sub module 'sub'",
    "net n1 400 600 0 40",
    "net in 300 500 200 30",
    "pop",
    "net n2 1000 0 0 0",
    "pop",
  };
  EXPECT_EQ(handler.events_, expected);

  RecordingSaifHandler missing_handler;
  EXPECT_THROW(parseSaif("missing_file.saif", &missing_handler, sta_->report()),
               FileNotReadable);
}

TEST_F(SaifReaderTest, ActivitySimFullModeIgnoresSaifOnClockLoad)
{
  checkClockLoadIgnoresActivityInFullMode(PwrActivityOrigin::saif);
}

TEST_F(SaifReaderTest, ActivitySimFullModeIgnoresUserActivityOnClockLoad)
{
  checkClockLoadIgnoresActivityInFullMode(PwrActivityOrigin::user);
}

}  // namespace sta
