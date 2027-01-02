#include <gtest/gtest.h>
#include <tcl.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <unistd.h>
#include "MinMax.hh"
#include "Transition.hh"
#include "Scene.hh"
#include "Sta.hh"
#include "Search.hh"
#include "Sdc.hh"
#include "ExceptionPath.hh"
#include "ReportTcl.hh"
#include "Network.hh"
#include "Liberty.hh"
#include "Graph.hh"
#include "Search.hh"
#include "TimingArc.hh"

namespace sta {

// Test fixture that loads a design, creates constraints, and runs
// initial timing so that incremental timing tests can modify the
// netlist and verify timing updates.
class IncrementalTimingTest : public ::testing::Test {
protected:
  void SetUp() override {
    interp_ = Tcl_CreateInterp();
    initSta();
    sta_ = new Sta;
    Sta::setSta(sta_);
    sta_->makeComponents();
    ReportTcl *report = dynamic_cast<ReportTcl*>(sta_->report());
    if (report)
      report->setTclInterp(interp_);

    Scene *corner = sta_->cmdScene();
    const MinMaxAll *min_max = MinMaxAll::all();
    LibertyLibrary *lib = sta_->readLiberty(
      "test/nangate45/Nangate45_typ.lib", false);
    ASSERT_NE(lib, nullptr);

    bool ok = sta_->readVerilog("search/test/search_test1.v");
    ASSERT_TRUE(ok);
    ok = sta_->linkDesign("search_test1", true);
    ASSERT_TRUE(ok);

    // Create clock on 'clk' pin with 10ns period
    Network *network = sta_->cmdNetwork();
    Instance *top = network->topInstance();
    Pin *clk_pin = network->findPin(top, "clk");
    ASSERT_NE(clk_pin, nullptr);

    PinSet *clk_pins = new PinSet(network);
    clk_pins->insert(clk_pin);
    FloatSeq *waveform = new FloatSeq;
    waveform->push_back(0.0f);
    waveform->push_back(5.0f);
    Sdc *sdc = sta_->cmdSdc();
    sta_->makeClock("clk", *clk_pins, false, 10.0f, *waveform, "",
                    sta_->cmdMode());

    Clock *clk = sdc->findClock("clk");
    ASSERT_NE(clk, nullptr);

    // Set input delay on in1 and in2
    Pin *in1 = network->findPin(top, "in1");
    Pin *in2 = network->findPin(top, "in2");
    ASSERT_NE(in1, nullptr);
    ASSERT_NE(in2, nullptr);
    sta_->setInputDelay(in1, RiseFallBoth::riseFall(),
                        clk, RiseFall::rise(), nullptr,
                        false, false, MinMaxAll::all(), false, 0.5f, sdc);
    sta_->setInputDelay(in2, RiseFallBoth::riseFall(),
                        clk, RiseFall::rise(), nullptr,
                        false, false, MinMaxAll::all(), false, 0.5f, sdc);

    // Set output delay on out1
    Pin *out1 = network->findPin(top, "out1");
    ASSERT_NE(out1, nullptr);
    sta_->setOutputDelay(out1, RiseFallBoth::riseFall(),
                         clk, RiseFall::rise(), nullptr,
                         false, false, MinMaxAll::all(), false, 0.5f, sdc);

    // Run full timing
    sta_->updateTiming(true);
  }

  void TearDown() override {
    deleteAllMemory();
    sta_ = nullptr;
    if (interp_)
      Tcl_DeleteInterp(interp_);
    interp_ = nullptr;
  }

  Sta *sta_;
  Tcl_Interp *interp_;
};

////////////////////////////////////////////////////////////////
// Test 1: Replace a buffer with a larger one and verify timing changes,
// then replace back and verify timing returns to original.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, ReplaceCellAndVerifyTiming) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  // Get initial worst slack
  Slack initial_slack = sta_->worstSlack(MinMax::max());
  EXPECT_FALSE(std::isnan(initial_slack));

  // Find buf1 (BUF_X1) instance
  Instance *buf1 = network->findChild(top, "buf1");
  ASSERT_NE(buf1, nullptr);

  // Find larger buffer cell BUF_X4
  LibertyCell *buf_x4 = network->findLibertyCell("BUF_X4");
  ASSERT_NE(buf_x4, nullptr);

  // Replace BUF_X1 with BUF_X4 (larger = faster = better slack)
  sta_->replaceCell(buf1, buf_x4);
  Slack after_upsize_slack = sta_->worstSlack(MinMax::max());
  EXPECT_FALSE(std::isnan(after_upsize_slack));

  // Larger buffer should yield better (larger) or equal slack
  EXPECT_GE(after_upsize_slack, initial_slack);

  // Replace back with BUF_X1
  LibertyCell *buf_x1 = network->findLibertyCell("BUF_X1");
  ASSERT_NE(buf_x1, nullptr);
  sta_->replaceCell(buf1, buf_x1);
  Slack restored_slack = sta_->worstSlack(MinMax::max());

  // Slack should return to original value
  EXPECT_NEAR(restored_slack, initial_slack, 1e-6);
}

////////////////////////////////////////////////////////////////
// Test 2: Replace a cell with a smaller variant and verify
// timing degrades (worse slack).
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, ReplaceCellDownsize) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  // Get initial worst slack
  Slack initial_slack = sta_->worstSlack(MinMax::max());
  (void)initial_slack;

  // Find buf1 and upsize it first so we have room to downsize
  Instance *buf1 = network->findChild(top, "buf1");
  ASSERT_NE(buf1, nullptr);

  LibertyCell *buf_x4 = network->findLibertyCell("BUF_X4");
  ASSERT_NE(buf_x4, nullptr);
  sta_->replaceCell(buf1, buf_x4);
  Slack upsized_slack = sta_->worstSlack(MinMax::max());

  // Now downsize back to BUF_X1
  LibertyCell *buf_x1 = network->findLibertyCell("BUF_X1");
  ASSERT_NE(buf_x1, nullptr);
  sta_->replaceCell(buf1, buf_x1);
  Slack downsized_slack = sta_->worstSlack(MinMax::max());

  // Downsized slack should be worse (smaller) or equal to upsized slack
  EXPECT_LE(downsized_slack, upsized_slack);
}

////////////////////////////////////////////////////////////////
// Test 3: Insert a buffer into an existing path and verify
// timing includes the new buffer (path delay increases).
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, InsertBufferAndVerify) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  // Get initial worst slack
  Slack initial_slack = sta_->worstSlack(MinMax::max());

  // We will insert a buffer between buf1/Z and reg1/D.
  // Current: buf1/Z --[n2]--> reg1/D
  // After:   buf1/Z --[n2]--> new_buf/A, new_buf/Z --[new_net]--> reg1/D

  Instance *reg1 = network->findChild(top, "reg1");
  ASSERT_NE(reg1, nullptr);
  Pin *reg1_d = network->findPin(reg1, "D");
  ASSERT_NE(reg1_d, nullptr);

  // Disconnect reg1/D from net n2
  sta_->disconnectPin(reg1_d);

  // Create a new buffer instance
  LibertyCell *buf_x1 = network->findLibertyCell("BUF_X1");
  ASSERT_NE(buf_x1, nullptr);
  Instance *new_buf = sta_->makeInstance("inserted_buf", buf_x1, top);
  ASSERT_NE(new_buf, nullptr);

  // Create a new net
  Net *new_net = sta_->makeNet("new_net", top);
  ASSERT_NE(new_net, nullptr);

  // Find the existing net n2
  Net *n2 = network->findNet(top, "n2");
  ASSERT_NE(n2, nullptr);

  // Connect new_buf/A to n2 (existing net from buf1/Z)
  LibertyPort *buf_a_port = buf_x1->findLibertyPort("A");
  LibertyPort *buf_z_port = buf_x1->findLibertyPort("Z");
  ASSERT_NE(buf_a_port, nullptr);
  ASSERT_NE(buf_z_port, nullptr);
  sta_->connectPin(new_buf, buf_a_port, n2);

  // Connect new_buf/Z to new_net
  sta_->connectPin(new_buf, buf_z_port, new_net);

  // Connect reg1/D to new_net
  LibertyCell *dff_cell = network->findLibertyCell("DFF_X1");
  ASSERT_NE(dff_cell, nullptr);
  LibertyPort *dff_d_port = dff_cell->findLibertyPort("D");
  ASSERT_NE(dff_d_port, nullptr);
  sta_->connectPin(reg1, dff_d_port, new_net);

  // Check timing after insertion
  Slack after_insert_slack = sta_->worstSlack(MinMax::max());
  EXPECT_FALSE(std::isnan(after_insert_slack));

  // Inserting a buffer adds delay, so slack should degrade
  EXPECT_LE(after_insert_slack, initial_slack);

  // Clean up: reverse the insertion
  // Disconnect new_buf pins and reg1/D
  Pin *new_buf_a = network->findPin(new_buf, "A");
  Pin *new_buf_z = network->findPin(new_buf, "Z");
  Pin *reg1_d_new = network->findPin(reg1, "D");
  ASSERT_NE(new_buf_a, nullptr);
  ASSERT_NE(new_buf_z, nullptr);
  ASSERT_NE(reg1_d_new, nullptr);

  sta_->disconnectPin(reg1_d_new);
  sta_->disconnectPin(new_buf_a);
  sta_->disconnectPin(new_buf_z);
  sta_->deleteInstance(new_buf);
  sta_->deleteNet(new_net);

  // Reconnect reg1/D to n2
  sta_->connectPin(reg1, dff_d_port, n2);

  // Verify timing restores
  Slack restored_slack = sta_->worstSlack(MinMax::max());
  EXPECT_NEAR(restored_slack, initial_slack, 1e-6);
}

////////////////////////////////////////////////////////////////
// Test 4: Remove a buffer from the path and verify timing improves.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, RemoveBufferAndVerify) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  // Current path: and1/ZN --[n1]--> buf1/A, buf1/Z --[n2]--> reg1/D
  // After removing buf1: and1/ZN --[n1]--> reg1/D (shorter path)

  Slack initial_slack = sta_->worstSlack(MinMax::max());

  Instance *buf1 = network->findChild(top, "buf1");
  ASSERT_NE(buf1, nullptr);
  Instance *reg1 = network->findChild(top, "reg1");
  ASSERT_NE(reg1, nullptr);

  // Get the net n1 (and1 output to buf1 input)
  Net *n1 = network->findNet(top, "n1");
  ASSERT_NE(n1, nullptr);

  // Disconnect buf1 pins and reg1/D
  Pin *buf1_a = network->findPin(buf1, "A");
  Pin *buf1_z = network->findPin(buf1, "Z");
  Pin *reg1_d = network->findPin(reg1, "D");
  ASSERT_NE(buf1_a, nullptr);
  ASSERT_NE(buf1_z, nullptr);
  ASSERT_NE(reg1_d, nullptr);

  sta_->disconnectPin(reg1_d);
  sta_->disconnectPin(buf1_a);
  sta_->disconnectPin(buf1_z);

  // Connect reg1/D directly to n1
  LibertyCell *dff_cell = network->findLibertyCell("DFF_X1");
  ASSERT_NE(dff_cell, nullptr);
  LibertyPort *dff_d_port = dff_cell->findLibertyPort("D");
  ASSERT_NE(dff_d_port, nullptr);
  sta_->connectPin(reg1, dff_d_port, n1);

  // Timing should improve (buffer removed from path)
  Slack after_remove_slack = sta_->worstSlack(MinMax::max());
  EXPECT_GE(after_remove_slack, initial_slack);

  // Restore: reconnect buf1
  Pin *reg1_d_new = network->findPin(reg1, "D");
  ASSERT_NE(reg1_d_new, nullptr);
  sta_->disconnectPin(reg1_d_new);

  LibertyCell *buf_x1 = network->findLibertyCell("BUF_X1");
  LibertyPort *buf_a_port = buf_x1->findLibertyPort("A");
  LibertyPort *buf_z_port = buf_x1->findLibertyPort("Z");
  Net *n2 = network->findNet(top, "n2");
  ASSERT_NE(n2, nullptr);

  sta_->connectPin(buf1, buf_a_port, n1);
  sta_->connectPin(buf1, buf_z_port, n2);
  sta_->connectPin(reg1, dff_d_port, n2);

  Slack restored_slack = sta_->worstSlack(MinMax::max());
  EXPECT_NEAR(restored_slack, initial_slack, 1e-6);
}

////////////////////////////////////////////////////////////////
// Test 5: Make multiple edits before retiming to verify combined effect.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, MultipleEditsBeforeRetiming) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  Slack initial_slack = sta_->worstSlack(MinMax::max());

  // Edit 1: Upsize buf1 to BUF_X4
  Instance *buf1 = network->findChild(top, "buf1");
  ASSERT_NE(buf1, nullptr);
  LibertyCell *buf_x4 = network->findLibertyCell("BUF_X4");
  ASSERT_NE(buf_x4, nullptr);
  sta_->replaceCell(buf1, buf_x4);

  // Edit 2: Set output load on out1
  Pin *out1_pin = network->findPin(top, "out1");
  ASSERT_NE(out1_pin, nullptr);
  Port *out1_port = network->findPort(
    network->cell(top), "out1");
  ASSERT_NE(out1_port, nullptr);
  Sdc *sdc = sta_->cmdSdc();
  sta_->setPortExtPinCap(out1_port, RiseFallBoth::riseFall(),
                         MinMaxAll::all(), 0.05f, sdc);

  // Edit 3: Set input slew on in1
  Port *in1_port = network->findPort(
    network->cell(top), "in1");
  ASSERT_NE(in1_port, nullptr);
  sta_->setInputSlew(in1_port, RiseFallBoth::riseFall(),
                     MinMaxAll::all(), 0.1f, sdc);

  // Now run timing once (implicitly via worstSlack)
  Slack combined_slack = sta_->worstSlack(MinMax::max());
  EXPECT_FALSE(std::isnan(combined_slack));

  // The combined effect should differ from initial
  // (upsizing helps, load/slew may hurt -- just verify it's valid)
  EXPECT_NE(combined_slack, initial_slack);
}

////////////////////////////////////////////////////////////////
// Test 6: Verify incremental vs full timing produce the same result.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, IncrementalVsFullConsistency) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  // Make an edit: upsize buf2 to BUF_X4
  Instance *buf2 = network->findChild(top, "buf2");
  ASSERT_NE(buf2, nullptr);
  LibertyCell *buf_x4 = network->findLibertyCell("BUF_X4");
  ASSERT_NE(buf_x4, nullptr);
  sta_->replaceCell(buf2, buf_x4);

  // Run incremental timing
  sta_->updateTiming(false);
  Slack incremental_slack = sta_->worstSlack(MinMax::max());

  // Run full timing
  sta_->updateTiming(true);
  Slack full_slack = sta_->worstSlack(MinMax::max());

  // Both should produce the same result
  EXPECT_NEAR(incremental_slack, full_slack, 1e-6);
}

////////////////////////////////////////////////////////////////
// Test 7: Set output load and verify timing updates incrementally.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, SetLoadIncremental) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  Slack initial_slack = sta_->worstSlack(MinMax::max());

  // Set a large output load on out1
  Port *out1_port = network->findPort(
    network->cell(top), "out1");
  ASSERT_NE(out1_port, nullptr);
  Sdc *sdc = sta_->cmdSdc();
  sta_->setPortExtPinCap(out1_port, RiseFallBoth::riseFall(),
                         MinMaxAll::all(), 0.5f, sdc);

  Slack loaded_slack = sta_->worstSlack(MinMax::max());
  // Large load should degrade timing
  EXPECT_LE(loaded_slack, initial_slack);

  // Reduce the load
  sta_->setPortExtPinCap(out1_port, RiseFallBoth::riseFall(),
                         MinMaxAll::all(), 0.001f, sdc);

  Slack reduced_load_slack = sta_->worstSlack(MinMax::max());
  // Reduced load should improve timing relative to large load
  EXPECT_GE(reduced_load_slack, loaded_slack);
}

////////////////////////////////////////////////////////////////
// Test 8: Replace a cell and change clock period, verify both
// changes are reflected in timing.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, ClockConstraintAfterEdit) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  Slack initial_slack = sta_->worstSlack(MinMax::max());
  (void)initial_slack;

  // Edit: Replace buf1 with BUF_X4
  Instance *buf1 = network->findChild(top, "buf1");
  ASSERT_NE(buf1, nullptr);
  LibertyCell *buf_x4 = network->findLibertyCell("BUF_X4");
  ASSERT_NE(buf_x4, nullptr);
  sta_->replaceCell(buf1, buf_x4);

  Slack after_replace_slack = sta_->worstSlack(MinMax::max());

  // Now tighten the clock period (smaller period = tighter timing)
  Pin *clk_pin = network->findPin(top, "clk");
  ASSERT_NE(clk_pin, nullptr);
  PinSet *clk_pins = new PinSet(network);
  clk_pins->insert(clk_pin);
  FloatSeq *tight_waveform = new FloatSeq;
  tight_waveform->push_back(0.0f);
  tight_waveform->push_back(1.0f);  // 2ns period
  sta_->makeClock("clk", *clk_pins, false, 2.0f, *tight_waveform, "",
                  sta_->cmdMode());

  Slack tight_slack = sta_->worstSlack(MinMax::max());

  // Tighter clock should give worse slack
  EXPECT_LT(tight_slack, after_replace_slack);

  // Now loosen the clock period significantly
  PinSet *clk_pins2 = new PinSet(network);
  clk_pins2->insert(clk_pin);
  FloatSeq *loose_waveform = new FloatSeq;
  loose_waveform->push_back(0.0f);
  loose_waveform->push_back(50.0f);  // 100ns period
  sta_->makeClock("clk", *clk_pins2, false, 100.0f, *loose_waveform, "",
                  sta_->cmdMode());

  Slack loose_slack = sta_->worstSlack(MinMax::max());

  // Looser clock should give better slack than tight clock
  EXPECT_GT(loose_slack, tight_slack);
}

////////////////////////////////////////////////////////////////
// Test 9: Replace AND gate with larger variant (AND2_X4)
// and verify timing improves due to stronger drive.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, ReplaceAndGateWithLargerVariant) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  Slack initial_slack = sta_->worstSlack(MinMax::max());

  // Find and1 instance (AND2_X1) and replace with AND2_X4
  Instance *and1 = network->findChild(top, "and1");
  ASSERT_NE(and1, nullptr);

  LibertyCell *and2_x4 = network->findLibertyCell("AND2_X4");
  ASSERT_NE(and2_x4, nullptr);

  sta_->replaceCell(and1, and2_x4);
  Slack after_slack = sta_->worstSlack(MinMax::max());
  EXPECT_FALSE(std::isnan(after_slack));

  // Larger AND gate has stronger drive, should improve or maintain slack
  EXPECT_GE(after_slack, initial_slack);

  // Replace back and verify restoration
  LibertyCell *and2_x1 = network->findLibertyCell("AND2_X1");
  ASSERT_NE(and2_x1, nullptr);
  sta_->replaceCell(and1, and2_x1);
  Slack restored_slack = sta_->worstSlack(MinMax::max());
  EXPECT_NEAR(restored_slack, initial_slack, 1e-6);
}

////////////////////////////////////////////////////////////////
// Test 10: Chain of replacements: upsize -> downsize -> upsize
// and verify timing is consistent after each step.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, ChainedReplacementsConsistency) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  Instance *buf1 = network->findChild(top, "buf1");
  ASSERT_NE(buf1, nullptr);

  LibertyCell *buf_x1 = network->findLibertyCell("BUF_X1");
  LibertyCell *buf_x2 = network->findLibertyCell("BUF_X2");
  LibertyCell *buf_x4 = network->findLibertyCell("BUF_X4");
  ASSERT_NE(buf_x1, nullptr);
  ASSERT_NE(buf_x2, nullptr);
  ASSERT_NE(buf_x4, nullptr);

  // Step 1: Upsize to BUF_X4
  sta_->replaceCell(buf1, buf_x4);
  Slack slack_x4 = sta_->worstSlack(MinMax::max());

  // Step 2: Downsize to BUF_X2
  sta_->replaceCell(buf1, buf_x2);
  Slack slack_x2 = sta_->worstSlack(MinMax::max());

  // BUF_X4 should be at least as good as BUF_X2
  EXPECT_GE(slack_x4, slack_x2);

  // Step 3: Upsize again to BUF_X4
  sta_->replaceCell(buf1, buf_x4);
  Slack slack_x4_again = sta_->worstSlack(MinMax::max());

  // Same cell should produce same slack
  EXPECT_NEAR(slack_x4, slack_x4_again, 1e-6);

  // Step 4: Return to original
  sta_->replaceCell(buf1, buf_x1);
  Slack slack_original = sta_->worstSlack(MinMax::max());

  // X2 should be between X1 and X4
  EXPECT_GE(slack_x2, slack_original);
  EXPECT_LE(slack_x2, slack_x4);
}

////////////////////////////////////////////////////////////////
// Test 11: Replace all cells on the combinational path
// (and1 + buf1) and verify cumulative timing effect.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, ReplaceAllCellsOnPath) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  Slack initial_slack = sta_->worstSlack(MinMax::max());

  // Upsize and1 to AND2_X4
  Instance *and1 = network->findChild(top, "and1");
  ASSERT_NE(and1, nullptr);
  LibertyCell *and2_x4 = network->findLibertyCell("AND2_X4");
  ASSERT_NE(and2_x4, nullptr);
  sta_->replaceCell(and1, and2_x4);

  Slack after_and_slack = sta_->worstSlack(MinMax::max());

  // Also upsize buf1 to BUF_X4
  Instance *buf1 = network->findChild(top, "buf1");
  ASSERT_NE(buf1, nullptr);
  LibertyCell *buf_x4 = network->findLibertyCell("BUF_X4");
  ASSERT_NE(buf_x4, nullptr);
  sta_->replaceCell(buf1, buf_x4);

  Slack after_both_slack = sta_->worstSlack(MinMax::max());

  // Both upsized should be at least as good as just and1 upsized
  EXPECT_GE(after_both_slack, initial_slack);
  // Cumulative improvement: both should be better than initial
  EXPECT_GE(after_and_slack, initial_slack);
  EXPECT_GE(after_both_slack, initial_slack);
}

////////////////////////////////////////////////////////////////
// Test 12: Set timing derate (cell delay) after initial timing
// and verify setup slack degrades for late derate > 1.0.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, TimingDerateAffectsSlack) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  Sdc *sdc = sta_->cmdSdc();
  // Timing derate requires OCV analysis mode to distinguish early/late.
  sta_->setAnalysisType(AnalysisType::ocv, sdc);

  // Add significant load to make gate delays visible for derating
  Port *out1_port = network->findPort(network->cell(top), "out1");
  ASSERT_NE(out1_port, nullptr);
  sta_->setPortExtPinCap(out1_port, RiseFallBoth::riseFall(),
                         MinMaxAll::all(), 0.5f, sdc);
  sta_->updateTiming(true);

  Slack initial_slack = sta_->worstSlack(MinMax::max());
  EXPECT_FALSE(std::isnan(initial_slack));

  // Apply a large cell delay derate on data paths for late analysis
  sta_->setTimingDerate(TimingDerateType::cell_delay,
                        PathClkOrData::data,
                        RiseFallBoth::riseFall(),
                        EarlyLate::late(),
                        5.0f, sdc);

  Slack derated_slack = sta_->worstSlack(MinMax::max());
  EXPECT_FALSE(std::isnan(derated_slack));

  // Late derate > 1.0 increases data path delay, worsening setup slack
  // With 0.5pF load, gate delays are significant enough that 5x derate
  // should produce a visible effect on slack
  EXPECT_LE(derated_slack, initial_slack);

  // Remove the derate and verify slack restores
  sta_->unsetTimingDerate(sdc);
  Slack restored_slack = sta_->worstSlack(MinMax::max());
  EXPECT_NEAR(restored_slack, initial_slack, 1e-6);
}

////////////////////////////////////////////////////////////////
// Test 13: Set clock uncertainty and verify setup slack degrades.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, ClockUncertaintyDegradeSetupSlack) {
  Slack initial_slack = sta_->worstSlack(MinMax::max());

  Clock *clk = sta_->cmdSdc()->findClock("clk");
  ASSERT_NE(clk, nullptr);

  // Add 0.5ns setup uncertainty -- eats into the timing margin
  sta_->setClockUncertainty(clk, SetupHoldAll::max(), 0.5f);

  Slack after_slack = sta_->worstSlack(MinMax::max());
  EXPECT_FALSE(std::isnan(after_slack));

  // Uncertainty reduces available margin, slack should worsen
  EXPECT_LT(after_slack, initial_slack);

  // The slack difference should be approximately 0.5ns
  float slack_diff = initial_slack - after_slack;
  EXPECT_NEAR(slack_diff, 0.5f, 0.01f);

  // Remove uncertainty
  sta_->removeClockUncertainty(clk, SetupHoldAll::max());
  Slack restored_slack = sta_->worstSlack(MinMax::max());
  EXPECT_NEAR(restored_slack, initial_slack, 1e-6);
}

////////////////////////////////////////////////////////////////
// Test 14: Set input transition (slew) on port and verify
// path delay changes.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, InputSlewChangesPathDelay) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  Slack initial_slack = sta_->worstSlack(MinMax::max());

  Sdc *sdc = sta_->cmdSdc();
  // Set a very large input slew on in1 (1ns)
  Port *in1_port = network->findPort(network->cell(top), "in1");
  ASSERT_NE(in1_port, nullptr);
  sta_->setInputSlew(in1_port, RiseFallBoth::riseFall(),
                     MinMaxAll::all(), 1.0f, sdc);

  Slack after_slack = sta_->worstSlack(MinMax::max());
  EXPECT_FALSE(std::isnan(after_slack));

  // Large input slew increases gate delays downstream, worsening slack
  EXPECT_LE(after_slack, initial_slack);

  // Now set a small slew (fast transition)
  sta_->setInputSlew(in1_port, RiseFallBoth::riseFall(),
                     MinMaxAll::all(), 0.001f, sdc);

  Slack fast_slack = sta_->worstSlack(MinMax::max());
  // Fast slew should give better timing than slow slew
  EXPECT_GE(fast_slack, after_slack);
}

////////////////////////////////////////////////////////////////
// Test 15: Disable timing on the AND cell and verify the
// path through it is no longer constrained (slack improves
// dramatically or becomes unconstrained).
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, DisableCellTimingExcludesPath) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  // Check pin slack on reg1/D (endpoint of the input path through and1)
  Instance *reg1 = network->findChild(top, "reg1");
  ASSERT_NE(reg1, nullptr);
  Pin *reg1_d = network->findPin(reg1, "D");
  ASSERT_NE(reg1_d, nullptr);

  Slack initial_pin_slack = sta_->slack(reg1_d, RiseFallBoth::riseFall(), sta_->makeSceneSeq(sta_->cmdScene()), MinMax::max());
  EXPECT_FALSE(std::isnan(initial_pin_slack));

  // Find and1 instance and disable timing through it
  Instance *and1 = network->findChild(top, "and1");
  ASSERT_NE(and1, nullptr);

  // Disable all timing arcs through and1 instance
  Sdc *sdc = sta_->cmdSdc();
  sta_->disable(and1, nullptr, nullptr, sdc);

  // After disabling and1, the path in1/in2 -> and1 -> buf1 -> reg1 is broken.
  // The pin slack at reg1/D should become unconstrained (NaN/INF) or improve
  // significantly because no constrained path reaches it.
  Slack after_disable_pin_slack = sta_->slack(reg1_d, RiseFallBoth::riseFall(), sta_->makeSceneSeq(sta_->cmdScene()), MinMax::max());
  // Either unconstrained (NaN/very large) or much better than before
  if (std::isnan(after_disable_pin_slack) == false) {
    EXPECT_GT(after_disable_pin_slack, initial_pin_slack);
  }
  // else: NaN means unconstrained, which is expected

  // Re-enable timing through and1
  sta_->removeDisable(and1, nullptr, nullptr, sdc);
  Slack restored_pin_slack = sta_->slack(reg1_d, RiseFallBoth::riseFall(), sta_->makeSceneSeq(sta_->cmdScene()), MinMax::max());
  EXPECT_NEAR(restored_pin_slack, initial_pin_slack, 1e-6);
}

////////////////////////////////////////////////////////////////
// Test 16: Disconnect and reconnect a pin, verify timing restores.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, DisconnectReconnectPinRestoresTiming) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  // Use pin slack at reg1/D to track the specific input path
  Instance *reg1 = network->findChild(top, "reg1");
  ASSERT_NE(reg1, nullptr);
  Pin *reg1_d = network->findPin(reg1, "D");
  ASSERT_NE(reg1_d, nullptr);

  Slack initial_pin_slack = sta_->slack(reg1_d, RiseFallBoth::riseFall(), sta_->makeSceneSeq(sta_->cmdScene()), MinMax::max());
  EXPECT_FALSE(std::isnan(initial_pin_slack));

  // Disconnect reg1/D from n2 and reconnect it
  sta_->disconnectPin(reg1_d);

  // Reconnect reg1/D to n2
  Net *n2 = network->findNet(top, "n2");
  ASSERT_NE(n2, nullptr);
  LibertyCell *dff_cell = network->findLibertyCell("DFF_X1");
  ASSERT_NE(dff_cell, nullptr);
  LibertyPort *dff_d_port = dff_cell->findLibertyPort("D");
  ASSERT_NE(dff_d_port, nullptr);
  sta_->connectPin(reg1, dff_d_port, n2);

  // After disconnect/reconnect to same net, timing should restore
  Slack restored_pin_slack = sta_->slack(reg1_d, RiseFallBoth::riseFall(), sta_->makeSceneSeq(sta_->cmdScene()), MinMax::max());
  // The pin slack should be restored to close to the initial value
  // after reconnecting to the same net
  EXPECT_FALSE(std::isnan(restored_pin_slack));
  EXPECT_NEAR(restored_pin_slack, initial_pin_slack, 1e-6);
}

////////////////////////////////////////////////////////////////
// Test 17: Connect reg1/D to a different net (n1 instead of n2),
// bypassing buf1, and verify timing updates for new topology.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, ConnectPinToDifferentNet) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  // Add significant output load on buf1 output (net n2) to make
  // the buf1 delay visible when bypassing it.
  Port *out1_port = network->findPort(network->cell(top), "out1");
  ASSERT_NE(out1_port, nullptr);
  sta_->setPortExtPinCap(out1_port, RiseFallBoth::riseFall(),
                         MinMaxAll::all(), 0.1f, sta_->cmdSdc());
  sta_->updateTiming(true);

  // Track pin slack at reg1/D for the input path
  Instance *reg1 = network->findChild(top, "reg1");
  ASSERT_NE(reg1, nullptr);
  Pin *reg1_d = network->findPin(reg1, "D");
  ASSERT_NE(reg1_d, nullptr);

  Slack initial_pin_slack = sta_->slack(reg1_d, RiseFallBoth::riseFall(), sta_->makeSceneSeq(sta_->cmdScene()), MinMax::max());
  EXPECT_FALSE(std::isnan(initial_pin_slack));

  // Current: and1/ZN --[n1]--> buf1/A, buf1/Z --[n2]--> reg1/D
  // Change to: reg1/D connected to n1 (bypass buf1)

  sta_->disconnectPin(reg1_d);

  Net *n1 = network->findNet(top, "n1");
  ASSERT_NE(n1, nullptr);
  LibertyCell *dff_cell = network->findLibertyCell("DFF_X1");
  ASSERT_NE(dff_cell, nullptr);
  LibertyPort *dff_d_port = dff_cell->findLibertyPort("D");
  ASSERT_NE(dff_d_port, nullptr);
  sta_->connectPin(reg1, dff_d_port, n1);

  // After bypassing buf1, the path is shorter so pin slack should improve
  reg1_d = network->findPin(reg1, "D");
  ASSERT_NE(reg1_d, nullptr);
  Slack bypassed_pin_slack = sta_->slack(reg1_d, RiseFallBoth::riseFall(), sta_->makeSceneSeq(sta_->cmdScene()), MinMax::max());
  EXPECT_FALSE(std::isnan(bypassed_pin_slack));
  // Shorter path should improve slack at this pin
  EXPECT_GE(bypassed_pin_slack, initial_pin_slack);

  // Restore: reconnect reg1/D to n2
  reg1_d = network->findPin(reg1, "D");
  ASSERT_NE(reg1_d, nullptr);
  sta_->disconnectPin(reg1_d);

  Net *n2 = network->findNet(top, "n2");
  ASSERT_NE(n2, nullptr);
  sta_->connectPin(reg1, dff_d_port, n2);

  // After restoring, pin slack should return to original
  reg1_d = network->findPin(reg1, "D");
  ASSERT_NE(reg1_d, nullptr);
  Slack restored_pin_slack = sta_->slack(reg1_d, RiseFallBoth::riseFall(), sta_->makeSceneSeq(sta_->cmdScene()), MinMax::max());
  EXPECT_NEAR(restored_pin_slack, initial_pin_slack, 1e-3);
}

////////////////////////////////////////////////////////////////
// Test 18: Annotate net wire capacitance and verify it increases
// delay through the path.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, NetWireCapAnnotation) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  Slack initial_slack = sta_->worstSlack(MinMax::max());

  // Annotate large wire cap on net n1 (and1 output)
  Net *n1 = network->findNet(top, "n1");
  ASSERT_NE(n1, nullptr);
  Sdc *sdc = sta_->cmdSdc();
  sta_->setNetWireCap(n1, false,
                      MinMaxAll::all(), 0.5f, sdc);

  Slack after_cap_slack = sta_->worstSlack(MinMax::max());
  EXPECT_FALSE(std::isnan(after_cap_slack));

  // Large wire cap should slow down and1's output, degrading slack
  EXPECT_LT(after_cap_slack, initial_slack);

  // Reduce the cap
  sta_->setNetWireCap(n1, false,
                      MinMaxAll::all(), 0.001f, sdc);

  Slack small_cap_slack = sta_->worstSlack(MinMax::max());
  // Smaller cap should be better than large cap
  EXPECT_GT(small_cap_slack, after_cap_slack);
}

////////////////////////////////////////////////////////////////
// Test 19: Set annotated slew on a vertex and verify
// delay calculation uses the annotation.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, AnnotatedSlewAffectsDelay) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  Slack initial_slack = sta_->worstSlack(MinMax::max());

  // Get the graph vertex for and1/ZN (driver pin)
  Instance *and1 = network->findChild(top, "and1");
  ASSERT_NE(and1, nullptr);
  Pin *and1_zn = network->findPin(and1, "ZN");
  ASSERT_NE(and1_zn, nullptr);

  Graph *graph = sta_->ensureGraph();
  ASSERT_NE(graph, nullptr);
  Vertex *and1_zn_vertex = graph->pinDrvrVertex(and1_zn);
  ASSERT_NE(and1_zn_vertex, nullptr);

  // Annotate a very large slew (2.0ns) on the and1 output
  sta_->setAnnotatedSlew(and1_zn, sta_->cmdMode(),
                         MinMaxAll::all(), RiseFallBoth::riseFall(),
                         2.0f);

  Slack after_slew_slack = sta_->worstSlack(MinMax::max());
  EXPECT_FALSE(std::isnan(after_slew_slack));

  // Large slew annotation on and1 output should increase downstream
  // delay through buf1, degrading timing
  EXPECT_LT(after_slew_slack, initial_slack);

  // Remove annotations and verify restoration
  sta_->removeDelaySlewAnnotations();
  // Need full timing update after removing annotations
  sta_->updateTiming(true);
  Slack restored_slack = sta_->worstSlack(MinMax::max());
  EXPECT_NEAR(restored_slack, initial_slack, 1e-6);
}

////////////////////////////////////////////////////////////////
// Test 20: Annotate arc delay on an edge and verify it affects timing.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, ArcDelayAnnotation) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  Slack initial_slack = sta_->worstSlack(MinMax::max());

  // Find buf1 instance and get its timing arcs
  Instance *buf1 = network->findChild(top, "buf1");
  ASSERT_NE(buf1, nullptr);
  Pin *buf1_a = network->findPin(buf1, "A");
  Pin *buf1_z = network->findPin(buf1, "Z");
  ASSERT_NE(buf1_a, nullptr);
  ASSERT_NE(buf1_z, nullptr);

  Graph *graph = sta_->ensureGraph();
  ASSERT_NE(graph, nullptr);

  Vertex *buf1_a_vertex = graph->pinLoadVertex(buf1_a);
  ASSERT_NE(buf1_a_vertex, nullptr);

  // Find an edge from buf1/A to buf1/Z and annotate a large delay
  bool found_edge = false;
  VertexOutEdgeIterator edge_iter(buf1_a_vertex, graph);
  while (edge_iter.hasNext()) {
    Edge *edge = edge_iter.next();
    TimingArcSet *arc_set = edge->timingArcSet();
    for (TimingArc *arc : arc_set->arcs()) {
      // Annotate a large delay (5ns) on this arc
      sta_->setAnnotatedDelay(edge, arc, sta_->cmdMode(),
                              MinMaxAll::all(), 5.0f);
      found_edge = true;
    }
  }
  ASSERT_TRUE(found_edge);

  Slack annotated_slack = sta_->worstSlack(MinMax::max());
  EXPECT_FALSE(std::isnan(annotated_slack));

  // A 5ns delay annotation on buf1 should significantly worsen slack
  EXPECT_LT(annotated_slack, initial_slack);

  // Remove annotations and restore
  sta_->removeDelaySlewAnnotations();
  sta_->updateTiming(true);
  Slack restored_slack = sta_->worstSlack(MinMax::max());
  EXPECT_NEAR(restored_slack, initial_slack, 1e-6);
}

////////////////////////////////////////////////////////////////
// Test 21: Verify that multiple incremental edit-query cycles
// produce results consistent with a final full timing update.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, RapidEditQueryCycles) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  Instance *buf1 = network->findChild(top, "buf1");
  ASSERT_NE(buf1, nullptr);
  Instance *and1 = network->findChild(top, "and1");
  ASSERT_NE(and1, nullptr);

  LibertyCell *buf_x1 = network->findLibertyCell("BUF_X1");
  LibertyCell *buf_x2 = network->findLibertyCell("BUF_X2");
  LibertyCell *buf_x4 = network->findLibertyCell("BUF_X4");
  LibertyCell *and2_x2 = network->findLibertyCell("AND2_X2");
  ASSERT_NE(buf_x1, nullptr);
  ASSERT_NE(buf_x2, nullptr);
  ASSERT_NE(buf_x4, nullptr);
  ASSERT_NE(and2_x2, nullptr);

  // Cycle 1: Edit buf1 -> BUF_X2, query
  sta_->replaceCell(buf1, buf_x2);
  Slack slack1 = sta_->worstSlack(MinMax::max());
  EXPECT_FALSE(std::isnan(slack1));

  // Cycle 2: Edit and1 -> AND2_X2, query
  sta_->replaceCell(and1, and2_x2);
  Slack slack2 = sta_->worstSlack(MinMax::max());
  EXPECT_FALSE(std::isnan(slack2));

  // Cycle 3: Edit buf1 -> BUF_X4, query
  sta_->replaceCell(buf1, buf_x4);
  Slack slack3 = sta_->worstSlack(MinMax::max());
  EXPECT_FALSE(std::isnan(slack3));

  // Now do a full timing update and verify consistency
  sta_->updateTiming(true);
  Slack full_slack = sta_->worstSlack(MinMax::max());

  // The last incremental result should match full timing
  EXPECT_NEAR(slack3, full_slack, 1e-6);
}

////////////////////////////////////////////////////////////////
// Test 22: Verify TNS (total negative slack) updates
// incrementally after edits.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, TnsUpdatesIncrementally) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  Slack initial_tns = sta_->totalNegativeSlack(MinMax::max());
  EXPECT_FALSE(std::isnan(initial_tns));
  // TNS is <= 0 by definition (sum of negative slacks)
  EXPECT_LE(initial_tns, 0.0f);

  // Tighten the clock severely to create violations
  Pin *clk_pin = network->findPin(top, "clk");
  ASSERT_NE(clk_pin, nullptr);
  PinSet *clk_pins = new PinSet(network);
  clk_pins->insert(clk_pin);
  FloatSeq *tight_waveform = new FloatSeq;
  tight_waveform->push_back(0.0f);
  tight_waveform->push_back(0.2f);  // 0.4ns period (very tight)
  sta_->makeClock("clk", *clk_pins, false, 0.4f, *tight_waveform, "",
                  sta_->cmdMode());

  Slack tight_tns = sta_->totalNegativeSlack(MinMax::max());
  // Very tight clock should create large negative TNS
  EXPECT_LT(tight_tns, initial_tns);

  // Upsize cells to partially improve TNS
  Instance *buf1 = network->findChild(top, "buf1");
  ASSERT_NE(buf1, nullptr);
  LibertyCell *buf_x4 = network->findLibertyCell("BUF_X4");
  ASSERT_NE(buf_x4, nullptr);
  sta_->replaceCell(buf1, buf_x4);

  Slack improved_tns = sta_->totalNegativeSlack(MinMax::max());
  // Upsizing should improve (make less negative) TNS
  EXPECT_GE(improved_tns, tight_tns);

  // Verify incremental TNS matches full timing
  sta_->updateTiming(true);
  Slack full_tns = sta_->totalNegativeSlack(MinMax::max());
  EXPECT_NEAR(improved_tns, full_tns, 1e-6);
}

////////////////////////////////////////////////////////////////
// Test 23: Verify arrival time at specific pins after an edit.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, ArrivalTimeAtPinAfterEdit) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  // Get initial arrival at reg1/D
  Instance *reg1 = network->findChild(top, "reg1");
  ASSERT_NE(reg1, nullptr);
  Pin *reg1_d = network->findPin(reg1, "D");
  ASSERT_NE(reg1_d, nullptr);

  Arrival initial_arrival = sta_->arrival(reg1_d, RiseFallBoth::rise(),
                                          MinMax::max());
  EXPECT_FALSE(std::isnan(initial_arrival));
  EXPECT_GT(initial_arrival, 0.0f);

  // Upsize buf1 to reduce delay to reg1/D
  Instance *buf1 = network->findChild(top, "buf1");
  ASSERT_NE(buf1, nullptr);
  LibertyCell *buf_x4 = network->findLibertyCell("BUF_X4");
  ASSERT_NE(buf_x4, nullptr);
  sta_->replaceCell(buf1, buf_x4);

  Arrival after_arrival = sta_->arrival(reg1_d, RiseFallBoth::rise(),
                                       MinMax::max());
  EXPECT_FALSE(std::isnan(after_arrival));

  // Faster buffer means earlier arrival at reg1/D
  EXPECT_LE(after_arrival, initial_arrival);

  // Restore and verify arrival restores
  LibertyCell *buf_x1 = network->findLibertyCell("BUF_X1");
  ASSERT_NE(buf_x1, nullptr);
  sta_->replaceCell(buf1, buf_x1);

  Arrival restored_arrival = sta_->arrival(reg1_d, RiseFallBoth::rise(),
                                           MinMax::max());
  EXPECT_NEAR(restored_arrival, initial_arrival, 1e-6);
}

////////////////////////////////////////////////////////////////
// Test 24: Verify hold (min) slack after cell replacement.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, HoldSlackAfterCellReplacement) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  Slack initial_hold_slack = sta_->worstSlack(MinMax::min());
  EXPECT_FALSE(std::isnan(initial_hold_slack));

  // Upsize buf1 -- this makes the path faster, which can help hold
  // violations (hold requires minimum delay) or worsen them depending
  // on the design. Either way, the value should be valid.
  Instance *buf1 = network->findChild(top, "buf1");
  ASSERT_NE(buf1, nullptr);
  LibertyCell *buf_x4 = network->findLibertyCell("BUF_X4");
  ASSERT_NE(buf_x4, nullptr);
  sta_->replaceCell(buf1, buf_x4);

  Slack after_hold_slack = sta_->worstSlack(MinMax::min());
  EXPECT_FALSE(std::isnan(after_hold_slack));

  // Faster cell should worsen hold timing (data arrives earlier)
  EXPECT_LE(after_hold_slack, initial_hold_slack);

  // Restore
  LibertyCell *buf_x1 = network->findLibertyCell("BUF_X1");
  ASSERT_NE(buf_x1, nullptr);
  sta_->replaceCell(buf1, buf_x1);
  Slack restored_hold_slack = sta_->worstSlack(MinMax::min());
  EXPECT_NEAR(restored_hold_slack, initial_hold_slack, 1e-6);
}

////////////////////////////////////////////////////////////////
// Test 25: Check both setup and hold after multiple edits.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, SetupAndHoldAfterEdits) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  Slack initial_setup = sta_->worstSlack(MinMax::max());
  Slack initial_hold = sta_->worstSlack(MinMax::min());

  // Edit 1: Add 0.3ns clock uncertainty for both setup and hold
  Clock *clk = sta_->cmdSdc()->findClock("clk");
  ASSERT_NE(clk, nullptr);
  sta_->setClockUncertainty(clk, SetupHoldAll::all(), 0.3f);

  Slack setup_after_unc = sta_->worstSlack(MinMax::max());
  Slack hold_after_unc = sta_->worstSlack(MinMax::min());

  // Setup uncertainty eats into margin from the top
  EXPECT_LT(setup_after_unc, initial_setup);
  // Hold uncertainty eats into margin from the bottom
  EXPECT_LT(hold_after_unc, initial_hold);

  // Edit 2: Upsize buf1 to offset some of the setup degradation
  Instance *buf1 = network->findChild(top, "buf1");
  ASSERT_NE(buf1, nullptr);
  LibertyCell *buf_x4 = network->findLibertyCell("BUF_X4");
  ASSERT_NE(buf_x4, nullptr);
  sta_->replaceCell(buf1, buf_x4);

  Slack setup_after_both = sta_->worstSlack(MinMax::max());
  Slack hold_after_both = sta_->worstSlack(MinMax::min());

  // Upsizing helps setup (but may hurt hold)
  EXPECT_GE(setup_after_both, setup_after_unc);
  // Valid results
  EXPECT_FALSE(std::isnan(setup_after_both));
  EXPECT_FALSE(std::isnan(hold_after_both));
}

////////////////////////////////////////////////////////////////
// Test 26: Verify incremental vs full consistency after multiple
// heterogeneous edits (cell swap + constraint change).
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, IncrementalVsFullAfterMixedEdits) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  // Edit 1: Replace buf2 with BUF_X4
  Instance *buf2 = network->findChild(top, "buf2");
  ASSERT_NE(buf2, nullptr);
  LibertyCell *buf_x4 = network->findLibertyCell("BUF_X4");
  ASSERT_NE(buf_x4, nullptr);
  sta_->replaceCell(buf2, buf_x4);

  // Edit 2: Add output load
  Port *out1_port = network->findPort(network->cell(top), "out1");
  ASSERT_NE(out1_port, nullptr);
  sta_->setPortExtPinCap(out1_port, RiseFallBoth::riseFall(),
                         MinMaxAll::all(), 0.1f, sta_->cmdSdc());

  // Edit 3: Add clock uncertainty
  Clock *clk = sta_->cmdSdc()->findClock("clk");
  ASSERT_NE(clk, nullptr);
  sta_->setClockUncertainty(clk, SetupHoldAll::max(), 0.2f);

  // Get incremental result
  sta_->updateTiming(false);
  Slack inc_setup = sta_->worstSlack(MinMax::max());
  Slack inc_tns = sta_->totalNegativeSlack(MinMax::max());

  // Get full timing result
  sta_->updateTiming(true);
  Slack full_setup = sta_->worstSlack(MinMax::max());
  Slack full_tns = sta_->totalNegativeSlack(MinMax::max());

  EXPECT_NEAR(inc_setup, full_setup, 1e-6);
  EXPECT_NEAR(inc_tns, full_tns, 1e-6);
}

////////////////////////////////////////////////////////////////
// Test 27: Set input delay to different values and verify
// arrival times update correctly.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, InputDelayChangeUpdatesTiming) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  Slack initial_slack = sta_->worstSlack(MinMax::max());

  // Change input delay on in1 from 0.5ns to 3.0ns
  Pin *in1 = network->findPin(top, "in1");
  ASSERT_NE(in1, nullptr);
  Clock *clk = sta_->cmdSdc()->findClock("clk");
  ASSERT_NE(clk, nullptr);

  Sdc *sdc = sta_->cmdSdc();
  sta_->setInputDelay(in1, RiseFallBoth::riseFall(),
                      clk, RiseFall::rise(), nullptr,
                      false, false, MinMaxAll::all(), false, 3.0f, sdc);

  Slack large_delay_slack = sta_->worstSlack(MinMax::max());
  EXPECT_FALSE(std::isnan(large_delay_slack));

  // Larger input delay means data arrives later, worsening setup slack
  EXPECT_LT(large_delay_slack, initial_slack);

  // Set it very small
  sta_->setInputDelay(in1, RiseFallBoth::riseFall(),
                      clk, RiseFall::rise(), nullptr,
                      false, false, MinMaxAll::all(), false, 0.01f, sdc);

  Slack small_delay_slack = sta_->worstSlack(MinMax::max());
  // Smaller input delay should give better slack
  EXPECT_GT(small_delay_slack, large_delay_slack);
}

////////////////////////////////////////////////////////////////
// Test 28: Set output delay to different values and verify
// timing updates.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, OutputDelayChangeUpdatesTiming) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  Slack initial_slack = sta_->worstSlack(MinMax::max());

  // Increase output delay on out1 from 0.5ns to 5.0ns
  Pin *out1 = network->findPin(top, "out1");
  ASSERT_NE(out1, nullptr);
  Clock *clk = sta_->cmdSdc()->findClock("clk");
  ASSERT_NE(clk, nullptr);

  Sdc *sdc = sta_->cmdSdc();
  sta_->setOutputDelay(out1, RiseFallBoth::riseFall(),
                       clk, RiseFall::rise(), nullptr,
                       false, false, MinMaxAll::all(), false, 5.0f, sdc);

  Slack large_out_delay_slack = sta_->worstSlack(MinMax::max());
  EXPECT_FALSE(std::isnan(large_out_delay_slack));

  // Larger output delay reduces available path time, worsening slack
  EXPECT_LT(large_out_delay_slack, initial_slack);

  // Set a very small output delay
  sta_->setOutputDelay(out1, RiseFallBoth::riseFall(),
                       clk, RiseFall::rise(), nullptr,
                       false, false, MinMaxAll::all(), false, 0.01f, sdc);

  Slack small_out_delay_slack = sta_->worstSlack(MinMax::max());
  EXPECT_GT(small_out_delay_slack, large_out_delay_slack);
}

////////////////////////////////////////////////////////////////
// Test 29: Set clock latency and verify it shifts arrival/required
// times at register pins.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, ClockLatencyAffectsTiming) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();
  (void)top;

  Slack initial_slack = sta_->worstSlack(MinMax::max());

  Clock *clk = sta_->cmdSdc()->findClock("clk");
  ASSERT_NE(clk, nullptr);

  Sdc *sdc = sta_->cmdSdc();
  // Add 1ns source latency to clock
  sta_->setClockLatency(clk, nullptr, RiseFallBoth::riseFall(),
                        MinMaxAll::all(), 1.0f, sdc);

  Slack latency_slack = sta_->worstSlack(MinMax::max());
  EXPECT_FALSE(std::isnan(latency_slack));

  // Clock latency applied to both source and capture should not change
  // setup slack (it cancels out for same-clock paths). But it does
  // shift arrivals.
  // For same-clock paths, latency cancels, so slack should be similar.
  EXPECT_NEAR(latency_slack, initial_slack, 0.01f);

  // Remove latency
  sta_->removeClockLatency(clk, nullptr, sdc);
  Slack restored_slack = sta_->worstSlack(MinMax::max());
  EXPECT_NEAR(restored_slack, initial_slack, 1e-6);
}

TEST_F(IncrementalTimingTest, PinClockLatencyIncrementalMatchesFullInvalid) {
  Network *net = sta_->cmdNetwork();
  Instance *top = net->topInstance();
  Instance *reg1 = net->findChild(top, "reg1");
  ASSERT_NE(reg1, nullptr);
  Pin *reg1_ck = net->findPin(reg1, "CK");
  ASSERT_NE(reg1_ck, nullptr);
  Pin *out1 = net->findPin(top, "out1");
  ASSERT_NE(out1, nullptr);
  Sdc *sdc = sta_->cmdSdc();
  Clock *clk = sdc->findClock("clk");
  ASSERT_NE(clk, nullptr);
  const MinMax *mx = MinMax::max();
  const MinMax *mn = MinMax::min();
  const RiseFallBoth *rf = RiseFallBoth::riseFall();
  const SceneSeq sc = sta_->makeSceneSeq(sta_->cmdScene());

  auto set_lat = [&](float delay, Sdc *target_sdc) {
    sta_->setClockLatency(clk, reg1_ck, rf, MinMaxAll::all(), delay, target_sdc);
  };
  auto check = [&](bool expect_incr) {
    EXPECT_EQ(sta_->search()->requiredsExist(), expect_incr);
    sta_->findRequireds();
    Slack wm = sta_->worstSlack(mx);
    Slack tm = sta_->totalNegativeSlack(mx);
    Slack wn = sta_->worstSlack(mn);
    Slack tn = sta_->totalNegativeSlack(mn);
    std::vector<std::pair<Vertex *, std::array<float, 4>>> vs;
    for (VertexIterator vi(sta_->graph()); vi.hasNext();) {
      Vertex *v = vi.next();
      vs.push_back({v, {sta_->required(v, rf, sc, mx),
                        sta_->required(v, rf, sc, mn),
                        sta_->slack(v, mx),
                        sta_->slack(v, mn)}});
    }
    sta_->arrivalsInvalid();
    sta_->findRequireds();
    EXPECT_FLOAT_EQ(wm, sta_->worstSlack(mx));
    EXPECT_FLOAT_EQ(tm, sta_->totalNegativeSlack(mx));
    EXPECT_FLOAT_EQ(wn, sta_->worstSlack(mn));
    EXPECT_FLOAT_EQ(tn, sta_->totalNegativeSlack(mn));
    for (const auto &[v, a] : vs) {
      EXPECT_FLOAT_EQ(a[0], sta_->required(v, rf, sc, mx));
      EXPECT_FLOAT_EQ(a[1], sta_->required(v, rf, sc, mn));
      EXPECT_FLOAT_EQ(a[2], sta_->slack(v, mx));
      EXPECT_FLOAT_EQ(a[3], sta_->slack(v, mn));
    }
  };

  sta_->findRequireds();
  set_lat(0.25f, sdc);
  check(true);
  sta_->removeClockLatency(clk, reg1_ck, sdc);
  check(true);

  sta_->setPropagatedClock(clk, sta_->cmdMode());
  sta_->findRequireds();
  // First latency on a propagated clock switches propagated -> ideal and falls
  // back so upstream clock-network requireds cannot go stale.
  set_lat(0.25f, sdc);
  check(false);
  // Subsequent latency updates on the now-ideal pin take the incremental path.
  set_lat(0.35f, sdc);
  check(true);
  sta_->removeClockLatency(clk, reg1_ck, sdc);
  check(true);

  sta_->findRequireds();
  sta_->search()->requiredsInvalid();
  set_lat(0.25f, sdc);
  check(false);
  sta_->removeClockLatency(clk, reg1_ck, sdc);
  check(true);

  sta_->removePropagatedClock(clk, sta_->cmdMode());
  sta_->setPropagatedClock(reg1_ck, sta_->cmdMode());
  sta_->findRequireds();
  set_lat(0.10f, sdc);
  check(false);

  AnalysisCorner *corner = sta_->makeAnalysisCorner("c1");
  sta_->setSceneAnalysisCorner(sta_->cmdScene(), corner);
  sta_->setCmdAnalysisCorner(corner);
  sta_->findRequireds();
  set_lat(0.20f, sta_->cmdCornerSdc());
  check(false);
  sta_->setCmdAnalysisCorner(nullptr);

  sta_->setOutputDelay(out1, rf, clk, RiseFall::rise(), reg1_ck,
                       false, false, MinMaxAll::all(), false, 0.5f, sdc);
  sta_->findRequireds();
  set_lat(0.30f, sdc);
  check(false);
}

TEST_F(IncrementalTimingTest, PinClockLatencyOverlayOutputRefPinFallback) {
  Network *net = sta_->cmdNetwork();
  Instance *top = net->topInstance();
  Instance *reg1 = net->findChild(top, "reg1");
  ASSERT_NE(reg1, nullptr);
  Pin *reg1_ck = net->findPin(reg1, "CK");
  Pin *out1 = net->findPin(top, "out1");
  ASSERT_NE(reg1_ck, nullptr);
  ASSERT_NE(out1, nullptr);
  Sdc *sdc = sta_->cmdSdc();
  Clock *clk = sdc->findClock("clk");
  ASSERT_NE(clk, nullptr);
  const RiseFallBoth *rf = RiseFallBoth::riseFall();

  AnalysisCorner *corner = sta_->makeAnalysisCorner("c_out_ref");
  sta_->setSceneAnalysisCorner(sta_->cmdScene(), corner);
  sta_->setCmdAnalysisCorner(corner);
  sta_->setOutputDelay(out1, rf, clk, RiseFall::rise(), reg1_ck,
                       false, false, MinMaxAll::all(), false, 0.5f,
                       sta_->cmdCornerSdc());
  sta_->setCmdAnalysisCorner(nullptr);

  sta_->findRequireds();
  sta_->setClockLatency(clk, reg1_ck, rf, MinMaxAll::all(), 0.25f, sdc);
  EXPECT_FALSE(sta_->search()->requiredsExist());
  sta_->findRequireds();
  const Slack hold_wns = sta_->worstSlack(MinMax::min());
  const Slack setup_wns = sta_->worstSlack(MinMax::max());
  sta_->arrivalsInvalid();
  sta_->findRequireds();
  EXPECT_FLOAT_EQ(hold_wns, sta_->worstSlack(MinMax::min()));
  EXPECT_FLOAT_EQ(setup_wns, sta_->worstSlack(MinMax::max()));
}

TEST_F(IncrementalTimingTest, PinClockLatencyOverlayInputRefPinFallback) {
  Network *net = sta_->cmdNetwork();
  Instance *top = net->topInstance();
  Instance *reg1 = net->findChild(top, "reg1");
  Instance *buf1 = net->findChild(top, "buf1");
  ASSERT_NE(reg1, nullptr);
  ASSERT_NE(buf1, nullptr);
  Pin *reg1_ck = net->findPin(reg1, "CK");
  Pin *buf1_z = net->findPin(buf1, "Z");
  Pin *reg1_d = net->findPin(reg1, "D");
  ASSERT_NE(reg1_ck, nullptr);
  ASSERT_NE(buf1_z, nullptr);
  ASSERT_NE(reg1_d, nullptr);
  Sdc *sdc = sta_->cmdSdc();
  Clock *clk = sdc->findClock("clk");
  ASSERT_NE(clk, nullptr);
  const RiseFallBoth *rf = RiseFallBoth::riseFall();

  AnalysisCorner *corner = sta_->makeAnalysisCorner("c_in_ref");
  sta_->setSceneAnalysisCorner(sta_->cmdScene(), corner);
  sta_->setCmdAnalysisCorner(corner);
  sta_->setInputDelay(buf1_z, rf, clk, RiseFall::rise(), reg1_ck,
                      false, false, MinMaxAll::all(), false, 0.5f,
                      sta_->cmdCornerSdc());
  sta_->setCmdAnalysisCorner(nullptr);

  sta_->findRequireds();
  sta_->setClockLatency(clk, reg1_ck, rf, MinMaxAll::all(), 0.25f, sdc);
  EXPECT_FALSE(sta_->search()->requiredsExist());
  sta_->findRequireds();
  const SceneSeq sc = sta_->makeSceneSeq(sta_->cmdScene());
  const Slack buf1_slack = sta_->slack(buf1_z, rf, sc, MinMax::max());
  const Slack reg1_d_slack = sta_->slack(reg1_d, rf, sc, MinMax::max());
  sta_->arrivalsInvalid();
  sta_->findRequireds();
  EXPECT_FLOAT_EQ(buf1_slack, sta_->slack(buf1_z, rf, sc, MinMax::max()));
  EXPECT_FLOAT_EQ(reg1_d_slack, sta_->slack(reg1_d, rf, sc, MinMax::max()));
}

TEST_F(IncrementalTimingTest, PinClockLatencyTagCapFallback) {
  Network *net = sta_->cmdNetwork();
  Instance *top = net->topInstance();
  Instance *reg1 = net->findChild(top, "reg1");
  Instance *buf1 = net->findChild(top, "buf1");
  ASSERT_NE(reg1, nullptr);
  ASSERT_NE(buf1, nullptr);
  Pin *reg1_ck = net->findPin(reg1, "CK");
  Pin *in1 = net->findPin(top, "in1");
  Pin *buf1_z = net->findPin(buf1, "Z");
  ASSERT_NE(reg1_ck, nullptr);
  ASSERT_NE(in1, nullptr);
  ASSERT_NE(buf1_z, nullptr);
  Sdc *sdc = sta_->cmdSdc();
  Clock *clk = sdc->findClock("clk");
  ASSERT_NE(clk, nullptr);
  const RiseFallBoth *rf = RiseFallBoth::riseFall();
  Search *search = sta_->search();

  // Part 1: repeated distinct latency updates grow tag_next_ to the cap and
  // trigger full invalidation (deleteTags() resets tag_next_ to 0).
  sta_->findRequireds();
  ASSERT_GT(search->fullSearchTagNext(), 0u);
  bool fell_back = false;
  for (int i = 1; i <= 2000 && !fell_back; ++i) {
    sta_->setClockLatency(clk, reg1_ck, rf, MinMaxAll::all(),
                          0.001f * static_cast<float>(i), sdc);
    if (!search->requiredsExist()) {
      fell_back = true;
      EXPECT_EQ(search->tagNext(), 0u);
    }
    else
      sta_->findRequireds();
  }
  EXPECT_TRUE(fell_back);

  // Part 2: filter tag churn (report_checks -from) advances tag_next_ even
  // while deleteFilterTags() keeps live tagCount() small; setClockLatency
  // must still hit the cap against tag_next_.
  sta_->findRequireds();
  const SceneSeq sc = sta_->makeSceneSeq(sta_->cmdScene());
  StringSeq group_names;
  for (int i = 0; i < 2000 && search->tagNext() < 4096u; ++i) {
    PinSet *from_pins = new PinSet(net);
    from_pins->insert(in1);
    ExceptionFrom *from = sta_->makeExceptionFrom(from_pins, nullptr, nullptr,
                                                  rf, sdc);
    PinSet *thru_pins = new PinSet(net);
    thru_pins->insert(buf1_z);
    ExceptionThruSeq *thrus = new ExceptionThruSeq;
    thrus->push_back(sta_->makeExceptionThru(thru_pins, nullptr, nullptr,
                                             rf, sdc));
    sta_->findPathEnds(from, thrus, nullptr, false, sc, MinMaxAll::max(),
                       1, 1, false, false, -INF, INF, false, group_names,
                       true, false, false, false, false, false);
  }
  ASSERT_GE(search->tagNext(), 4096u);
  ASSERT_LT(search->tagCount(), 4096u);
  sta_->setClockLatency(clk, reg1_ck, rf, MinMaxAll::all(), 0.777f, sdc);
  EXPECT_FALSE(search->requiredsExist());
  EXPECT_EQ(search->tagNext(), 0u);
}

////////////////////////////////////////////////////////////////
// Test 30: Verify pin slack query at specific pins after edit.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, PinSlackQueryAfterEdit) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  // Get pin slack at buf1/Z
  Instance *buf1 = network->findChild(top, "buf1");
  ASSERT_NE(buf1, nullptr);
  Pin *buf1_z = network->findPin(buf1, "Z");
  ASSERT_NE(buf1_z, nullptr);

  Slack initial_pin_slack = sta_->slack(buf1_z, RiseFallBoth::riseFall(), sta_->makeSceneSeq(sta_->cmdScene()), MinMax::max());
  EXPECT_FALSE(std::isnan(initial_pin_slack));

  // Also check worst slack correlation
  Slack initial_worst = sta_->worstSlack(MinMax::max());
  // Pin slack at buf1/Z should be >= worst slack (worst is the minimum)
  EXPECT_GE(initial_pin_slack, initial_worst);

  // Upsize buf1
  LibertyCell *buf_x4 = network->findLibertyCell("BUF_X4");
  ASSERT_NE(buf_x4, nullptr);
  sta_->replaceCell(buf1, buf_x4);

  Slack after_pin_slack = sta_->slack(buf1_z, RiseFallBoth::riseFall(), sta_->makeSceneSeq(sta_->cmdScene()), MinMax::max());
  EXPECT_FALSE(std::isnan(after_pin_slack));

  // Upsizing should improve the slack at this pin
  EXPECT_GE(after_pin_slack, initial_pin_slack);
}

////////////////////////////////////////////////////////////////
// Test 31: Verify slew at a vertex updates after cell replacement.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, VertexSlewUpdatesAfterReplace) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  // Get slew at buf1/Z (output of BUF_X1)
  Instance *buf1 = network->findChild(top, "buf1");
  ASSERT_NE(buf1, nullptr);
  Pin *buf1_z = network->findPin(buf1, "Z");
  ASSERT_NE(buf1_z, nullptr);

  Graph *graph = sta_->ensureGraph();
  ASSERT_NE(graph, nullptr);
  Vertex *buf1_z_vertex = graph->pinDrvrVertex(buf1_z);
  ASSERT_NE(buf1_z_vertex, nullptr);

  Slew initial_slew = sta_->slew(buf1_z_vertex, RiseFallBoth::rise(),
                                  sta_->makeSceneSeq(sta_->cmdScene()), MinMax::max());
  EXPECT_FALSE(std::isnan(initial_slew));
  EXPECT_GT(initial_slew, 0.0f);

  // Replace buf1 with BUF_X4 (stronger driver = faster slew)
  LibertyCell *buf_x4 = network->findLibertyCell("BUF_X4");
  ASSERT_NE(buf_x4, nullptr);
  sta_->replaceCell(buf1, buf_x4);

  // Need to refetch the vertex since the graph may be rebuilt
  graph = sta_->ensureGraph();
  buf1_z = network->findPin(buf1, "Z");
  buf1_z_vertex = graph->pinDrvrVertex(buf1_z);
  ASSERT_NE(buf1_z_vertex, nullptr);

  Slew after_slew = sta_->slew(buf1_z_vertex, RiseFallBoth::rise(),
                                sta_->makeSceneSeq(sta_->cmdScene()), MinMax::max());
  EXPECT_FALSE(std::isnan(after_slew));

  // Stronger driver (BUF_X4) should produce faster (smaller) slew
  EXPECT_LE(after_slew, initial_slew);
}

////////////////////////////////////////////////////////////////
// Test 32: Replace buf2 (output path) and verify output path timing.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, OutputPathCellReplacement) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  Slack initial_slack = sta_->worstSlack(MinMax::max());

  // buf2 is on the output path: reg1/Q -> buf2 -> out1
  Instance *buf2 = network->findChild(top, "buf2");
  ASSERT_NE(buf2, nullptr);

  // Get pin slack at out1 before edit
  Pin *out1_pin = network->findPin(top, "out1");
  ASSERT_NE(out1_pin, nullptr);
  Slack out1_slack_before = sta_->slack(out1_pin, RiseFallBoth::riseFall(), sta_->makeSceneSeq(sta_->cmdScene()), MinMax::max());

  // Replace buf2 with BUF_X4
  LibertyCell *buf_x4 = network->findLibertyCell("BUF_X4");
  ASSERT_NE(buf_x4, nullptr);
  sta_->replaceCell(buf2, buf_x4);

  Slack out1_slack_after = sta_->slack(out1_pin, RiseFallBoth::riseFall(), sta_->makeSceneSeq(sta_->cmdScene()), MinMax::max());
  EXPECT_FALSE(std::isnan(out1_slack_after));

  // BUF_X4 is faster, out1 slack should improve
  EXPECT_GE(out1_slack_after, out1_slack_before);

  // Also check worst slack
  Slack after_worst = sta_->worstSlack(MinMax::max());
  EXPECT_GE(after_worst, initial_slack);
}

////////////////////////////////////////////////////////////////
// Test 33: Endpoint violation count changes with clock period.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, EndpointViolationCountChanges) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  // With 10ns clock, there should be no or few violations
  int initial_violations = sta_->endpointViolationCount(MinMax::max());
  EXPECT_GE(initial_violations, 0);

  // Tighten the clock to create violations
  Pin *clk_pin = network->findPin(top, "clk");
  ASSERT_NE(clk_pin, nullptr);
  PinSet *clk_pins = new PinSet(network);
  clk_pins->insert(clk_pin);
  FloatSeq *tight_waveform = new FloatSeq;
  tight_waveform->push_back(0.0f);
  tight_waveform->push_back(0.1f);  // 0.2ns period
  sta_->makeClock("clk", *clk_pins, false, 0.2f, *tight_waveform, "",
                  sta_->cmdMode());

  int tight_violations = sta_->endpointViolationCount(MinMax::max());
  // Very tight clock should cause violations
  EXPECT_GT(tight_violations, initial_violations);

  // Loosen the clock
  PinSet *clk_pins2 = new PinSet(network);
  clk_pins2->insert(clk_pin);
  FloatSeq *loose_waveform = new FloatSeq;
  loose_waveform->push_back(0.0f);
  loose_waveform->push_back(50.0f);
  sta_->makeClock("clk", *clk_pins2, false, 100.0f, *loose_waveform, "",
                  sta_->cmdMode());

  int loose_violations = sta_->endpointViolationCount(MinMax::max());
  // Loose clock should have fewer violations
  EXPECT_LT(loose_violations, tight_violations);
}

////////////////////////////////////////////////////////////////
// Test 34: Net slack query updates incrementally.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, NetSlackUpdatesIncrementally) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  // Get net slack on n2 (buf1/Z -> reg1/D)
  Net *n2 = network->findNet(top, "n2");
  ASSERT_NE(n2, nullptr);

  Slack initial_net_slack = sta_->slack(n2, MinMax::max());
  EXPECT_FALSE(std::isnan(initial_net_slack));

  // Upsize buf1 to improve the path through n2
  Instance *buf1 = network->findChild(top, "buf1");
  ASSERT_NE(buf1, nullptr);
  LibertyCell *buf_x4 = network->findLibertyCell("BUF_X4");
  ASSERT_NE(buf_x4, nullptr);
  sta_->replaceCell(buf1, buf_x4);

  Slack after_net_slack = sta_->slack(n2, MinMax::max());
  EXPECT_FALSE(std::isnan(after_net_slack));

  // Net slack on n2 should improve after upsizing buf1
  EXPECT_GE(after_net_slack, initial_net_slack);
}

////////////////////////////////////////////////////////////////
// Test 35: Clock latency insertion delay affects timing check.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, ClockInsertionDelayAffectsTiming) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  // Clock insertion for same-clock paths cancels in slack calculation.
  // Verify that arrival/required times shift by the insertion amount
  // even though slack remains the same.
  Instance *reg1 = network->findChild(top, "reg1");
  ASSERT_NE(reg1, nullptr);
  Pin *reg1_d = network->findPin(reg1, "D");
  ASSERT_NE(reg1_d, nullptr);

  Graph *graph = sta_->ensureGraph();
  ASSERT_NE(graph, nullptr);
  Vertex *reg1_d_vertex = graph->pinLoadVertex(reg1_d);
  ASSERT_NE(reg1_d_vertex, nullptr);

  Arrival initial_arrival = sta_->arrival(reg1_d, RiseFallBoth::rise(),
                                          MinMax::max());
  Required initial_required = sta_->required(reg1_d_vertex, RiseFallBoth::riseFall(),
                                                    sta_->makeSceneSeq(sta_->cmdScene()), MinMax::max());
  Slack initial_slack = sta_->worstSlack(MinMax::max());
  EXPECT_FALSE(std::isnan(initial_arrival));
  EXPECT_FALSE(std::isnan(initial_required));

  Clock *clk = sta_->cmdSdc()->findClock("clk");
  ASSERT_NE(clk, nullptr);

  Sdc *sdc = sta_->cmdSdc();
  // Add 1ns source insertion delay to the clock
  sta_->setClockInsertion(clk, nullptr, RiseFallBoth::riseFall(),
                          MinMaxAll::all(), EarlyLateAll::all(), 1.0f, sdc);

  Arrival after_arrival = sta_->arrival(reg1_d, RiseFallBoth::rise(),
                                       MinMax::max());
  Required after_required = sta_->required(reg1_d_vertex, RiseFallBoth::riseFall(),
                                           sta_->makeSceneSeq(sta_->cmdScene()), MinMax::max());
  Slack after_slack = sta_->worstSlack(MinMax::max());

  // For same-clock paths, insertion shifts both arrival and required
  // by the same amount, so slack should stay the same
  EXPECT_NEAR(after_slack, initial_slack, 0.01f);

  // But arrival should shift by the insertion delay (1ns)
  // The arrival includes the clock insertion on the launch side
  EXPECT_NEAR(after_arrival - initial_arrival, 1.0f, 0.01f);

  // And required should also shift (capture side)
  EXPECT_NEAR(after_required - initial_required, 1.0f, 0.01f);

  // Remove insertion delay
  sta_->removeClockInsertion(clk, nullptr, sdc);
  Slack restored_slack = sta_->worstSlack(MinMax::max());
  EXPECT_NEAR(restored_slack, initial_slack, 1e-6);
}

////////////////////////////////////////////////////////////////
// Test 36: Verify timing with drive resistance set on input port.
////////////////////////////////////////////////////////////////

TEST_F(IncrementalTimingTest, DriveResistanceAffectsTiming) {
  Network *network = sta_->cmdNetwork();
  Instance *top = network->topInstance();

  Slack initial_slack = sta_->worstSlack(MinMax::max());

  Sdc *sdc = sta_->cmdSdc();
  // Set a large drive resistance on in1 (slow driver)
  Port *in1_port = network->findPort(network->cell(top), "in1");
  ASSERT_NE(in1_port, nullptr);
  sta_->setDriveResistance(in1_port, RiseFallBoth::riseFall(),
                           MinMaxAll::all(), 1000.0f, sdc);

  Slack after_slack = sta_->worstSlack(MinMax::max());
  EXPECT_FALSE(std::isnan(after_slack));

  // High drive resistance means slow input transition, degrading timing
  EXPECT_LE(after_slack, initial_slack);

  // Set a very low drive resistance (fast driver)
  sta_->setDriveResistance(in1_port, RiseFallBoth::riseFall(),
                           MinMaxAll::all(), 0.001f, sdc);

  Slack fast_slack = sta_->worstSlack(MinMax::max());
  // Fast driver should give better timing
  EXPECT_GE(fast_slack, after_slack);
}

TEST_F(IncrementalTimingTest, BulkDeleteInvalidatedBuffersPreservesTiming) {
  Network *network = sta_->cmdNetwork();
  Search *search = sta_->search();
  Instance *top = network->topInstance();
  Net *n2 = network->findNet(top, "n2");
  Instance *reg1 = network->findChild(top, "reg1");
  Pin *reg1_d = network->findPin(reg1, "D");
  LibertyCell *buf_x1 = network->findLibertyCell("BUF_X1");
  ASSERT_TRUE(n2 && reg1_d && buf_x1);
  LibertyPort *in_port = buf_x1->findLibertyPort("A");
  LibertyPort *out_port = buf_x1->findLibertyPort("Z");

  auto spliceChain = [&](const char *prefix, int count,
                         std::vector<Instance *> &bufs,
                         std::vector<Net *> &nets) {
    bufs.clear();
    nets.clear();
    sta_->disconnectPin(reg1_d);
    Net *prev_net = n2;
    for (int i = 0; i < count; ++i) {
      Instance *buf = sta_->makeInstance(
          (std::string(prefix) + "_buf_" + std::to_string(i)).c_str(),
          buf_x1, top);
      Net *next_net = sta_->makeNet(
          (std::string(prefix) + "_net_" + std::to_string(i)).c_str(), top);
      sta_->connectPin(buf, in_port, prev_net);
      sta_->connectPin(buf, out_port, next_net);
      bufs.push_back(buf);
      nets.push_back(next_net);
      prev_net = next_net;
    }
    sta_->connectPin(reg1, network->port(reg1_d), prev_net);
    sta_->worstSlack(MinMax::max());
    sta_->totalNegativeSlack(MinMax::max());
    EXPECT_TRUE(search->arrivalsValid());
  };

  auto makeIsolatedChain = [&](const char *prefix, int count,
                               std::vector<Instance *> &bufs,
                               std::vector<Net *> &nets) {
    bufs.clear();
    nets.clear();
    Net *prev_net = sta_->makeNet((std::string(prefix) + "_in").c_str(), top);
    nets.push_back(prev_net);
    for (int i = 0; i < count; ++i) {
      Instance *buf = sta_->makeInstance(
          (std::string(prefix) + "_buf_" + std::to_string(i)).c_str(),
          buf_x1, top);
      Net *next_net = sta_->makeNet(
          (std::string(prefix) + "_net_" + std::to_string(i)).c_str(), top);
      sta_->connectPin(buf, in_port, prev_net);
      sta_->connectPin(buf, out_port, next_net);
      bufs.push_back(buf);
      nets.push_back(next_net);
      prev_net = next_net;
    }
    sta_->worstSlack(MinMax::max());
    sta_->totalNegativeSlack(MinMax::max());
    EXPECT_TRUE(search->arrivalsValid());
  };

  auto checkExactCleanResolve = [&]() {
    Slack inc_wns = sta_->worstSlack(MinMax::max());
    Slack inc_tns = sta_->totalNegativeSlack(MinMax::max());
    Arrival inc_arr = sta_->arrival(reg1_d, RiseFallBoth::rise(), MinMax::max());
    EXPECT_TRUE(search->arrivalsValid());
    search->arrivalsInvalid();
    sta_->updateTiming(true);
    EXPECT_EQ(inc_wns, sta_->worstSlack(MinMax::max()));
    EXPECT_EQ(inc_tns, sta_->totalNegativeSlack(MinMax::max()));
    EXPECT_EQ(inc_arr, sta_->arrival(reg1_d, RiseFallBoth::rise(), MinMax::max()));
  };

  std::vector<Instance *> bufs;
  std::vector<Net *> nets;

  // 1. <= 32 linear path: delete all invalidated vertices until empty.
  makeIsolatedChain("lin", 8, bufs, nets);
  for (Instance *buf : bufs) {
    search->arrivalInvalid(buf);
    search->requiredInvalid(buf);
  }
  EXPECT_FALSE(search->arrivalsValid());
  for (Instance *buf : bufs)
    sta_->deleteInstance(buf);
  for (Net *net : nets)
    sta_->deleteNet(net);
  EXPECT_TRUE(search->arrivalsValid());
  checkExactCleanResolve();

  // 2. Bulk > 32 indexed path + mid-batch push + findClkArrivals over
  // tombstones in enqueueInvalidClks, verified against clean full re-solve.
  spliceChain("blk", 40, bufs, nets);
  for (Instance *buf : bufs) {
    search->arrivalInvalid(buf);
    search->requiredInvalid(buf);
  }
  sta_->disconnectPin(reg1_d);
  for (size_t i = 0; i < bufs.size(); ++i) {
    if (i == bufs.size() / 2) {
      search->arrivalInvalid(reg1);
      search->requiredInvalid(reg1);
    }
    sta_->deleteInstance(bufs[i]);
    sta_->deleteNet(nets[i]);
  }
  sta_->connectPin(reg1, network->port(reg1_d), n2);
  EXPECT_FALSE(search->arrivalsValid());
  search->findClkArrivals();
  checkExactCleanResolve();

  // 3. Delete -> create new instances (recycling Vertex*) -> invalidate ->
  // delete to empty across two indexed batches -> verify clean re-solve.
  for (const char *tag : {"rec1", "rec2"}) {
    makeIsolatedChain(tag, 40, bufs, nets);
    for (Instance *buf : bufs) {
      search->arrivalInvalid(buf);
      search->requiredInvalid(buf);
    }
    EXPECT_FALSE(search->arrivalsValid());
    for (Instance *buf : bufs)
      sta_->deleteInstance(buf);
    for (Net *net : nets)
      sta_->deleteNet(net);
    EXPECT_TRUE(search->arrivalsValid());
  }
  checkExactCleanResolve();

  // 4. Enter deferred-erase mode (>32 entries, >24 erases while queue stays
  // non-empty), invalidate new buffers while deferred erases are live (reusing
  // freed Vertex* addresses), delete all remaining buffers, and assert
  // arrivalsValid().
  makeIsolatedChain("live1", 40, bufs, nets);
  for (Instance *buf : bufs) {
    search->arrivalInvalid(buf);
    search->requiredInvalid(buf);
  }
  // Delete 15 buffers (30 vertices > 24 erases) so deferred mode is active
  // while 25 buffers remain pending.
  for (size_t i = 0; i < 15; ++i)
    sta_->deleteInstance(bufs[i]);
  EXPECT_FALSE(search->arrivalsValid());

  // Create and invalidate new buffers while deferred erases are active.
  std::vector<Instance *> live_bufs;
  std::vector<Net *> live_nets;
  Net *prev_net = sta_->makeNet("live2_in", top);
  live_nets.push_back(prev_net);
  for (int i = 0; i < 10; ++i) {
    Instance *buf = sta_->makeInstance(
        ("live2_buf_" + std::to_string(i)).c_str(), buf_x1, top);
    Net *next_net = sta_->makeNet(
        ("live2_net_" + std::to_string(i)).c_str(), top);
    sta_->connectPin(buf, in_port, prev_net);
    sta_->connectPin(buf, out_port, next_net);
    live_bufs.push_back(buf);
    live_nets.push_back(next_net);
    prev_net = next_net;
    search->arrivalInvalid(buf);
    search->requiredInvalid(buf);
  }
  EXPECT_FALSE(search->arrivalsValid());

  for (size_t i = 15; i < bufs.size(); ++i)
    sta_->deleteInstance(bufs[i]);
  for (Instance *buf : live_bufs)
    sta_->deleteInstance(buf);
  for (Net *net : nets)
    sta_->deleteNet(net);
  for (Net *net : live_nets)
    sta_->deleteNet(net);
  EXPECT_TRUE(search->arrivalsValid());
  checkExactCleanResolve();
}

// Coverage for port-delay and exception cleanup on pin deletion.
TEST_F(IncrementalTimingTest, DeletePinCleansPortDelays) {
  Network *network = sta_->cmdNetwork();
  Sdc *sdc = sta_->cmdSdc();
  Instance *top = network->topInstance();
  Clock *clk = sdc->findClock("clk");
  LibertyCell *buf_x1 = network->findLibertyCell("BUF_X1");
  ASSERT_TRUE(clk && buf_x1);

  Instance *tmp_buf = sta_->makeInstance("tmp_pd_buf", buf_x1, top);
  Net *tmp_in = sta_->makeNet("tmp_pd_in", top);
  Net *tmp_out = sta_->makeNet("tmp_pd_out", top);
  sta_->connectPin(tmp_buf, buf_x1->findLibertyPort("A"), tmp_in);
  sta_->connectPin(tmp_buf, buf_x1->findLibertyPort("Z"), tmp_out);
  Pin *buf_a = network->findPin(tmp_buf, "A");
  Pin *buf_z = network->findPin(tmp_buf, "Z");
  ASSERT_TRUE(buf_a && buf_z);

  sta_->setInputDelay(buf_z, RiseFallBoth::riseFall(), clk, RiseFall::rise(),
                      nullptr, false, false, MinMaxAll::all(), false, 0.25f, sdc);
  sta_->setOutputDelay(buf_a, RiseFallBoth::riseFall(), clk, RiseFall::rise(),
                       nullptr, false, false, MinMaxAll::all(), false, 0.25f, sdc);
  PinSet *thru_pins = new PinSet(network);
  thru_pins->insert(buf_z);
  ExceptionThruSeq *thrus = new ExceptionThruSeq;
  thrus->push_back(sta_->makeExceptionThru(thru_pins, nullptr, nullptr,
                                           RiseFallBoth::riseFall(), sdc));
  sta_->makeFalsePath(nullptr, thrus, nullptr, MinMaxAll::all(), "", sdc);

  EXPECT_TRUE(sdc->hasPortDelays(buf_z));
  EXPECT_TRUE(sdc->hasPortDelays(buf_a));
  EXPECT_TRUE(sdc->isInputDelayInternal(buf_z));
  const size_t base_in_cnt = sdc->inputDelayPinMap().size();
  const size_t base_out_cnt = sdc->outputDelaysPinMap().size();
  const size_t base_in_delays = sdc->inputDelays().size();
  const size_t base_out_delays = sdc->outputDelays().size();
  const size_t base_exc_cnt = sdc->exceptions().size();
  ASSERT_GE(base_exc_cnt, 1u);
  sta_->updateTiming(false);

  sta_->deleteInstance(tmp_buf);
  sta_->deleteNet(tmp_in);
  sta_->deleteNet(tmp_out);
  EXPECT_EQ(sdc->inputDelayPinMap().size(), base_in_cnt - 1);
  EXPECT_EQ(sdc->outputDelaysPinMap().size(), base_out_cnt - 1);
  EXPECT_EQ(sdc->inputDelays().size(), base_in_delays - 1);
  EXPECT_EQ(sdc->outputDelays().size(), base_out_delays - 1);
  EXPECT_EQ(sdc->exceptions().size(), base_exc_cnt - 1);
  EXPECT_FALSE(std::isnan(sta_->worstSlack(MinMax::max())));
}

// Verify that when a gate arc's previous delay is negative, a subsequent
// delay-calc update still sets delay_changed and notifies Search.
TEST_F(IncrementalTimingTest, NegativePrevGateDelayUpdatesIncremental) {
  Network *network = sta_->cmdNetwork();
  Sdc *sdc = sta_->cmdSdc();
  Graph *graph = sta_->ensureGraph();
  Pin *clk_pin = network->findPin("clk");
  Pin *out1 = network->findPin("out1");
  Pin *buf2_a = network->findPin("buf2/A");
  Pin *buf2_z = network->findPin("buf2/Z");
  ASSERT_TRUE(clk_pin && out1 && buf2_a && buf2_z);

  PinSet clk_pins(network);
  clk_pins.insert(clk_pin);
  sta_->makeClock("clk", clk_pins, false, 10.0e-9f, {0.0f, 5.0e-9f}, "",
                  sta_->cmdMode());
  sta_->setOutputDelay(out1, RiseFallBoth::riseFall(), sdc->findClock("clk"),
                       RiseFall::rise(), nullptr, false, false,
                       MinMaxAll::all(), false, 0.5e-9f, sdc);

  Vertex *buf2_a_v = graph->pinLoadVertex(buf2_a);
  Vertex *buf2_z_v = graph->pinDrvrVertex(buf2_z);
  Edge *gate_edge = nullptr;
  for (VertexOutEdgeIterator it(buf2_a_v, graph); it.hasNext(); ) {
    Edge *edge = it.next();
    if (!edge->isWire() && edge->to(graph) == buf2_z_v)
      gate_edge = edge;
  }
  ASSERT_NE(gate_edge, nullptr);

  // Seed a negative previous gate delay on buf2/A -> buf2/Z.
  ASSERT_TRUE(sta_->setAnnotatedDelay(buf2_a_v, buf2_z_v,
                                      RiseFallBoth::riseFall(), sta_->cmdMode(),
                                      MinMaxAll::all(), -1.0e-10f));
  sta_->updateTiming(true);

  // Clear the annotation flags without invalidating Search so GraphDelayCalc
  // sees a negative prev_gate_delay when recomputing from the Liberty table.
  gate_edge->setDelayAnnotated(false);
  for (const Scene *scene : sta_->scenes()) {
    for (const MinMax *mm : MinMax::range()) {
      DcalcAPIndex ap = scene->dcalcAnalysisPtIndex(mm);
      for (const TimingArc *arc : gate_edge->timingArcSet()->arcs())
        graph->setArcDelayAnnotated(gate_edge, arc, ap, false);
    }
  }

  sta_->setAnnotatedSlew(buf2_a, sta_->cmdMode(), MinMaxAll::all(),
                         RiseFallBoth::riseFall(), 1.0e-9f);

  const MinMax *max = MinMax::max();
  const SceneSeq scenes = sta_->makeSceneSeq(sta_->cmdScene());
  float incr_arr[2], incr_req[2];
  for (const RiseFall *rf : RiseFall::range()) {
    size_t i = rf->index();
    incr_arr[i] = delayAsFloat(sta_->arrival(buf2_z_v, rf->asRiseFallBoth(),
                                             scenes, max));
    incr_req[i] = delayAsFloat(sta_->required(buf2_a_v, rf->asRiseFallBoth(),
                                              scenes, max));
  }
  sta_->updateTiming(true);
  for (const RiseFall *rf : RiseFall::range()) {
    size_t i = rf->index();
    EXPECT_NEAR(incr_arr[i],
                delayAsFloat(sta_->arrival(buf2_z_v, rf->asRiseFallBoth(),
                                           scenes, max)),
                1e-14f);
    EXPECT_NEAR(incr_req[i],
                delayAsFloat(sta_->required(buf2_a_v, rf->asRiseFallBoth(),
                                            scenes, max)),
                1e-14f);
  }
}

// Verify that a wire-only delay change with unchanged driver arrival marks
// the driver pin required-invalid immediately after delay calculation (needed
// so incremental updates preserving unchanged-tag requireds recompute it).
TEST_F(IncrementalTimingTest, WireDelayChangeUpdatesDriverRequired) {
  Network *network = sta_->cmdNetwork();
  Sdc *sdc = sta_->cmdSdc();
  Graph *graph = sta_->ensureGraph();
  Pin *clk_pin = network->findPin("clk");
  Pin *out1 = network->findPin("out1");
  Pin *buf2_a = network->findPin("buf2/A");
  Pin *buf2_z = network->findPin("buf2/Z");
  ASSERT_TRUE(clk_pin && out1 && buf2_a && buf2_z);

  // Re-constrain clk/out1 in SI seconds so ps wire deltas exceed float ULP.
  PinSet clk_pins(network);
  clk_pins.insert(clk_pin);
  sta_->makeClock("clk", clk_pins, false, 10.0e-9f, {0.0f, 5.0e-9f}, "",
                  sta_->cmdMode());
  sta_->setOutputDelay(out1, RiseFallBoth::riseFall(), sdc->findClock("clk"),
                       RiseFall::rise(), nullptr, false, false,
                       MinMaxAll::all(), false, 0.5e-9f, sdc);

  Vertex *buf2_z_v = graph->pinDrvrVertex(buf2_z);
  // Fix buf2 gate delay so input slew changes only buf2/Z->out1 wire delay.
  ASSERT_TRUE(sta_->setAnnotatedDelay(graph->pinLoadVertex(buf2_a), buf2_z_v,
                                      RiseFallBoth::riseFall(), sta_->cmdMode(),
                                      MinMaxAll::all(), 1.0e-10f));
  Edge *wire_edge = nullptr;
  for (VertexOutEdgeIterator it(buf2_z_v, graph); it.hasNext(); ) {
    Edge *edge = it.next();
    if (edge->isWire() && edge->to(graph) == graph->pinLoadVertex(out1))
      wire_edge = edge;
  }
  ASSERT_NE(wire_edge, nullptr);

  for (const RiseFall *rf : RiseFall::range()) {
    sta_->makePiElmore(buf2_z, rf, MinMaxAll::all(), 1e-13f, 500.0f, 1e-13f);
    sta_->setElmore(buf2_z, out1, rf, MinMaxAll::all(), 5e-10f);
  }
  sta_->updateTiming(true);
  const MinMax *max = MinMax::max();
  const SceneSeq scenes = sta_->makeSceneSeq(sta_->cmdScene());
  DcalcAPIndex ap_max = sta_->cmdScene()->dcalcAnalysisPtIndex(max);
  auto req = [&](const RiseFall *rf) {
    return delayAsFloat(sta_->required(buf2_z_v, rf->asRiseFallBoth(),
                                       scenes, max));
  };
  float init_wire[2], incr_req[2], incr_slack[2];
  for (const RiseFall *rf : RiseFall::range()) {
    init_wire[rf->index()] =
      delayAsFloat(graph->wireArcDelay(wire_edge, rf, ap_max));
    ASSERT_FALSE(std::isnan(delayAsFloat(sta_->slack(buf2_z_v, rf, max))));
  }

  // Change input slew without changing arrival at buf2/A or buf2/Z.
  sta_->setAnnotatedSlew(buf2_a, sta_->cmdMode(), MinMaxAll::all(),
                         RiseFallBoth::riseFall(), 1.0e-9f);
  sta_->findDelays();
  EXPECT_TRUE(buf2_z_v->bfsInQueue(BfsIndex::required_invalid));

  for (const RiseFall *rf : RiseFall::range()) {
    size_t i = rf->index();
    incr_req[i] = req(rf);
    incr_slack[i] = delayAsFloat(sta_->slack(buf2_z_v, rf, max));
    float incr_wire = delayAsFloat(graph->wireArcDelay(wire_edge, rf, ap_max));
    ASSERT_GT(std::fabs(incr_wire - init_wire[i]), 1e-13f);
  }
  sta_->updateTiming(true);
  for (const RiseFall *rf : RiseFall::range()) {
    EXPECT_NEAR(incr_req[rf->index()], req(rf), 1e-14f);
    EXPECT_NEAR(incr_slack[rf->index()],
                delayAsFloat(sta_->slack(buf2_z_v, rf, max)), 1e-14f);
  }
}

struct ScopedTempVerilog
{
  std::string path;

  explicit ScopedTempVerilog(const std::string &contents)
  {
    const char *dir = std::getenv("TMPDIR");
    path = std::string((dir && dir[0]) ? dir : "/tmp")
      + "/sta_incr_test_" + std::to_string(getpid()) + ".v";
    std::ofstream(path) << contents;
  }
  ~ScopedTempVerilog() { std::remove(path.c_str()); }
};

// Verify that when parallel drivers share a net, re-evaluating one driver
// notifies Search when sibling drivers' gate delays change.
TEST(IncrementalTimingStandaloneTest, ParallelDriverDelayChangeUpdatesIncremental) {
  ScopedTempVerilog v(
    "module top (clk, in1, in2, out1);\n"
    "  input clk, in1, in2;\n"
    "  output out1;\n"
    "  wire a1, a2, n1;\n"
    "  BUF_X1 i1 (.A(in1), .Z(a1));\n"
    "  BUF_X1 i2 (.A(in2), .Z(a2));\n"
    "  BUF_X2 p1 (.A(a1), .Z(n1));\n"
    "  BUF_X2 p2 (.A(a2), .Z(n1));\n"
    "  BUF_X1 b3 (.A(n1), .Z(out1));\n"
    "endmodule\n");

  Tcl_Interp *interp = Tcl_CreateInterp();
  initSta();
  Sta *sta = new Sta;
  Sta::setSta(sta);
  sta->makeComponents();
  ReportTcl *report = dynamic_cast<ReportTcl*>(sta->report());
  if (report)
    report->setTclInterp(interp);

  ASSERT_NE(sta->readLiberty("test/nangate45/Nangate45_typ.lib", false), nullptr);
  ASSERT_TRUE(sta->readVerilog(v.path.c_str()));
  ASSERT_TRUE(sta->linkDesign("top", true));

  Network *network = sta->cmdNetwork();
  Sdc *sdc = sta->cmdSdc();
  Graph *graph = sta->ensureGraph();
  Pin *clk_pin = network->findPin("clk");
  Pin *in1 = network->findPin("in1");
  Pin *in2 = network->findPin("in2");
  Pin *out1 = network->findPin("out1");
  Pin *p1_a = network->findPin("p1/A");
  Pin *p2_z = network->findPin("p2/Z");
  ASSERT_TRUE(clk_pin && in1 && in2 && out1 && p1_a && p2_z);

  PinSet clk_pins(network);
  clk_pins.insert(clk_pin);
  sta->makeClock("clk", clk_pins, false, 1.0e-9f, {0.0f, 0.5e-9f}, "",
                 sta->cmdMode());
  Clock *clk = sdc->findClock("clk");
  ASSERT_NE(clk, nullptr);
  for (Pin *in_pin : {in1, in2}) {
    sta->setInputDelay(in_pin, RiseFallBoth::riseFall(), clk, RiseFall::rise(),
                       nullptr, false, false, MinMaxAll::all(), false,
                       0.1e-9f, sdc);
  }
  sta->setOutputDelay(out1, RiseFallBoth::riseFall(), clk, RiseFall::rise(),
                      nullptr, false, false, MinMaxAll::all(), false,
                      0.2e-9f, sdc);

  sta->updateTiming(true);
  Vertex *p2_z_v = graph->pinDrvrVertex(p2_z);
  ASSERT_NE(p2_z_v, nullptr);
  ASSERT_FALSE(std::isnan(delayAsFloat(sta->slack(p2_z_v, RiseFall::rise(),
                                                  MinMax::min()))));

  sta->setAnnotatedSlew(p1_a, sta->cmdMode(), MinMaxAll::all(),
                        RiseFallBoth::riseFall(), 0.3e-9f);

  const SceneSeq scenes = sta->makeSceneSeq(sta->cmdScene());
  float incr_arr = delayAsFloat(sta->arrival(
    p2_z_v, RiseFall::rise()->asRiseFallBoth(), scenes, MinMax::min()));
  float incr_slack = delayAsFloat(sta->slack(
    p2_z_v, RiseFall::rise(), MinMax::min()));

  sta->updateTiming(true);
  float full_arr = delayAsFloat(sta->arrival(
    p2_z_v, RiseFall::rise()->asRiseFallBoth(), scenes, MinMax::min()));
  float full_slack = delayAsFloat(sta->slack(
    p2_z_v, RiseFall::rise(), MinMax::min()));

  EXPECT_NEAR(incr_arr, full_arr, 1e-14f);
  EXPECT_NEAR(incr_slack, full_slack, 1e-14f);

  deleteAllMemory();
  Tcl_DeleteInterp(interp);
}

// Verify that arrival updates with unchanged tags preserve required times on
// interior vertices (avoiding requiredInvalid) while still invalidating
// endpoints and falling back when incremental delay tolerance is non-zero.
TEST_F(IncrementalTimingTest, PreserveRequiredsOnUnchangedTagArrivals) {
  Network *network = sta_->cmdNetwork();
  Sdc *sdc = sta_->cmdSdc();
  Graph *graph = sta_->ensureGraph();
  Pin *clk_pin = network->findPin("clk");
  Pin *in1 = network->findPin("in1");
  Pin *in2 = network->findPin("in2");
  Pin *out1 = network->findPin("out1");
  Pin *buf1_a = network->findPin("buf1/A");
  Pin *buf1_z = network->findPin("buf1/Z");
  Pin *reg1_d = network->findPin("reg1/D");
  ASSERT_TRUE(clk_pin && in1 && in2 && out1 && buf1_a && buf1_z && reg1_d);

  // Re-constrain in SI seconds so ps changes exceed float rounding ULP.
  PinSet clk_pins(network);
  clk_pins.insert(clk_pin);
  sta_->makeClock("clk", clk_pins, false, 10.0e-9f, {0.0f, 5.0e-9f}, "",
                  sta_->cmdMode());
  Clock *clk = sdc->findClock("clk");
  ASSERT_NE(clk, nullptr);
  for (Pin *in_pin : {in1, in2}) {
    sta_->setInputDelay(in_pin, RiseFallBoth::riseFall(), clk, RiseFall::rise(),
                        nullptr, false, false, MinMaxAll::all(), false,
                        0.5e-9f, sdc);
  }
  sta_->setOutputDelay(out1, RiseFallBoth::riseFall(), clk, RiseFall::rise(),
                       nullptr, false, false, MinMaxAll::all(), false,
                       0.5e-9f, sdc);

  Vertex *buf1_z_v = graph->pinDrvrVertex(buf1_z);
  Vertex *reg1_d_v = graph->pinLoadVertex(reg1_d);
  ASSERT_TRUE(buf1_z_v && reg1_d_v);

  sta_->updateTiming(true);
  const SceneSeq scenes = sta_->makeSceneSeq(sta_->cmdScene());
  float orig_req_max[2];
  for (const RiseFall *rf : RiseFall::range()) {
    orig_req_max[rf->index()] =
      delayAsFloat(sta_->required(buf1_z_v, rf->asRiseFallBoth(),
                                  scenes, MinMax::max()));
  }

  // Change in1 input delay: arrivals change along buf1/Z -> reg1/D with
  // unchanged tags and unchanged delays.
  sta_->setInputDelay(in1, RiseFallBoth::riseFall(), clk, RiseFall::rise(),
                      nullptr, false, false, MinMaxAll::all(), false, 1.5e-9f,
                      sdc);
  sta_->search()->findAllArrivals();

  // Interior vertex requireds are preserved (not queued for requiredInvalid);
  // endpoint reg1/D is still invalidated.
  EXPECT_FALSE(buf1_z_v->bfsInQueue(BfsIndex::required_invalid));
  EXPECT_TRUE(reg1_d_v->bfsInQueue(BfsIndex::required_invalid));
  for (const RiseFall *rf : RiseFall::range()) {
    EXPECT_NEAR(delayAsFloat(sta_->required(buf1_z_v, rf->asRiseFallBoth(),
                                            scenes, MinMax::max())),
                orig_req_max[rf->index()], 1e-14f);
  }

  // Incremental slacks match full updateTiming(true) for both max and min.
  float incr_buf1[2][2], incr_reg1[2][2];
  for (const MinMax *mm : MinMax::range()) {
    for (const RiseFall *rf : RiseFall::range()) {
      incr_buf1[mm->index()][rf->index()] =
        delayAsFloat(sta_->slack(buf1_z_v, rf, mm));
      incr_reg1[mm->index()][rf->index()] =
        delayAsFloat(sta_->slack(reg1_d_v, rf, mm));
    }
  }
  sta_->updateTiming(true);
  for (const MinMax *mm : MinMax::range()) {
    for (const RiseFall *rf : RiseFall::range()) {
      EXPECT_NEAR(incr_buf1[mm->index()][rf->index()],
                  delayAsFloat(sta_->slack(buf1_z_v, rf, mm)), 1e-14f);
      EXPECT_NEAR(incr_reg1[mm->index()][rf->index()],
                  delayAsFloat(sta_->slack(reg1_d_v, rf, mm)), 1e-14f);
    }
  }

  // Combined delay + arrival change keeps incremental slacks accurate.
  sta_->setAnnotatedSlew(buf1_a, sta_->cmdMode(), MinMaxAll::all(),
                         RiseFallBoth::riseFall(), 0.2e-9f);
  sta_->setInputDelay(in1, RiseFallBoth::riseFall(), clk, RiseFall::rise(),
                      nullptr, false, false, MinMaxAll::all(), false, 1.8e-9f,
                      sdc);
  float combo_buf1 = delayAsFloat(sta_->slack(buf1_z_v, RiseFall::rise(),
                                              MinMax::max()));
  sta_->updateTiming(true);
  EXPECT_NEAR(combo_buf1,
              delayAsFloat(sta_->slack(buf1_z_v, RiseFall::rise(),
                                       MinMax::max())),
              1e-14f);

  // Non-zero incremental delay tolerance disables preservation and falls back
  // to invalidating interior vertex requireds.
  sta_->setIncrementalDelayTolerance(0.01f);
  sta_->setInputDelay(in1, RiseFallBoth::riseFall(), clk, RiseFall::rise(),
                      nullptr, false, false, MinMaxAll::all(), false, 2.0e-9f,
                      sdc);
  sta_->search()->findAllArrivals();
  EXPECT_TRUE(buf1_z_v->bfsInQueue(BfsIndex::required_invalid));
  float tol_slack = delayAsFloat(sta_->slack(buf1_z_v, RiseFall::rise(),
                                             MinMax::max()));
  sta_->setIncrementalDelayTolerance(0.0f);
  sta_->updateTiming(true);
  EXPECT_NEAR(tol_slack,
              delayAsFloat(sta_->slack(buf1_z_v, RiseFall::rise(),
                                       MinMax::max())),
              1e-14f);
}

// Verify that requiredsInvalid() (e.g. from set_clock_groups) after a delay
// change and arrival update keeps queued delay-change requireds valid, and
// deleteVertexBefore safely drops vertices still in invalid_requireds_.
TEST(IncrementalTimingStandaloneTest, ClockGroupsAfterDelayChangeUpdatesRequired) {
  ScopedTempVerilog v(
    "module top (clk, in1, out1);\n"
    "  input clk, in1;\n"
    "  output out1;\n"
    "  wire n1, n2;\n"
    "  BUF_X1 b1 (.A(in1), .Z(n1));\n"
    "  BUF_X1 b2 (.A(n1), .Z(n2));\n"
    "  BUF_X1 b3 (.A(n2), .Z(out1));\n"
    "endmodule\n");

  Tcl_Interp *interp = Tcl_CreateInterp();
  initSta();
  Sta *sta = new Sta;
  Sta::setSta(sta);
  sta->makeComponents();
  ReportTcl *report = dynamic_cast<ReportTcl*>(sta->report());
  if (report)
    report->setTclInterp(interp);

  ASSERT_NE(sta->readLiberty("test/nangate45/Nangate45_typ.lib", false), nullptr);
  ASSERT_TRUE(sta->readVerilog(v.path.c_str()));
  ASSERT_TRUE(sta->linkDesign("top", true));

  Network *network = sta->cmdNetwork();
  Sdc *sdc = sta->cmdSdc();
  Graph *graph = sta->ensureGraph();
  Pin *clk_pin = network->findPin("clk");
  Pin *in1 = network->findPin("in1");
  Pin *out1 = network->findPin("out1");
  Pin *b1_a = network->findPin("b1/A");
  Port *out1_port = network->port(out1);
  ASSERT_TRUE(clk_pin && in1 && out1 && b1_a && out1_port);

  PinSet clk_pins(network);
  clk_pins.insert(clk_pin);
  sta->makeClock("clk", clk_pins, false, 1.0e-9f, {0.0f, 0.5e-9f}, "",
                 sta->cmdMode());
  PinSet vclk_pins(network);
  sta->makeClock("vclk", vclk_pins, false, 2.0e-9f, {0.0f, 1.0e-9f}, "",
                 sta->cmdMode());
  Clock *clk = sdc->findClock("clk");
  Clock *vclk = sdc->findClock("vclk");
  ASSERT_TRUE(clk && vclk);
  sta->setInputDelay(in1, RiseFallBoth::riseFall(), clk, RiseFall::rise(),
                     nullptr, false, false, MinMaxAll::all(), false, 0.1e-9f,
                     sdc);
  sta->setOutputDelay(out1, RiseFallBoth::riseFall(), clk, RiseFall::rise(),
                      nullptr, false, false, MinMaxAll::all(), false, 0.2e-9f,
                      sdc);

  Vertex *b1_a_v = graph->pinLoadVertex(b1_a);
  ASSERT_NE(b1_a_v, nullptr);
  ASSERT_FALSE(std::isnan(delayAsFloat(sta->slack(b1_a_v, RiseFall::rise(),
                                                  MinMax::max()))));

  // Change output load -> findAllArrivals (keeps b1/A required queued),
  // then requiredsInvalid via makeClockGroups before findRequireds runs.
  sta->setPortExtPinCap(out1_port, RiseFallBoth::riseFall(), MinMaxAll::all(),
                        2.0e-14f, sdc);
  sta->findDelays();
  sta->search()->findAllArrivals();
  ClockGroups *cg = sta->makeClockGroups("cg", false, false, true, false, "",
                                         sdc);
  ClockSet *g1 = new ClockSet;
  g1->insert(clk);
  sta->makeClockGroup(cg, g1, sdc);
  ClockSet *g2 = new ClockSet;
  g2->insert(vclk);
  sta->makeClockGroup(cg, g2, sdc);

  float incr_max = delayAsFloat(sta->slack(b1_a_v, RiseFall::rise(),
                                           MinMax::max()));
  sta->updateTiming(true);
  float full_max = delayAsFloat(sta->slack(b1_a_v, RiseFall::rise(),
                                           MinMax::max()));
  EXPECT_NEAR(incr_max, full_max, 1e-14f);

  // Also ensure deleteVertexBefore handles queued invalid_requireds_ when
  // requireds_exist_ is false after requiredsInvalid().
  sta->setPortExtPinCap(out1_port, RiseFallBoth::riseFall(), MinMaxAll::all(),
                        1.0e-14f, sdc);
  sta->findDelays();
  sta->removeClockGroupsAsynchronous("cg", sdc);
  Instance *b3_inst = network->findInstance("b3");
  ASSERT_NE(b3_inst, nullptr);
  sta->deleteInstance(b3_inst);
  EXPECT_FALSE(std::isnan(delayAsFloat(sta->slack(b1_a_v, RiseFall::rise(),
                                                  MinMax::max()))));

  deleteAllMemory();
  Tcl_DeleteInterp(interp);
}

// Verify that raising incremental delay tolerance and resetting it back to 0
// does not leave previously skipped delay updates with stale required times.
TEST(IncrementalTimingStandaloneTest, ToleranceResetDoesNotLeaveStaleRequireds) {
  ScopedTempVerilog v(
    "module top (clk, in1, out1);\n"
    "  input clk, in1;\n"
    "  output out1;\n"
    "  wire n1, n2;\n"
    "  BUF_X1 b1 (.A(in1), .Z(n1));\n"
    "  BUF_X1 b2 (.A(n1), .Z(n2));\n"
    "  BUF_X1 b3 (.A(n2), .Z(out1));\n"
    "endmodule\n");

  Tcl_Interp *interp = Tcl_CreateInterp();
  initSta();
  Sta *sta = new Sta;
  Sta::setSta(sta);
  sta->makeComponents();
  ReportTcl *report = dynamic_cast<ReportTcl*>(sta->report());
  if (report)
    report->setTclInterp(interp);

  ASSERT_NE(sta->readLiberty("test/nangate45/Nangate45_typ.lib", false), nullptr);
  ASSERT_TRUE(sta->readVerilog(v.path.c_str()));
  ASSERT_TRUE(sta->linkDesign("top", true));

  Network *network = sta->cmdNetwork();
  Sdc *sdc = sta->cmdSdc();
  Graph *graph = sta->ensureGraph();
  Pin *clk_pin = network->findPin("clk");
  Pin *in1 = network->findPin("in1");
  Pin *out1 = network->findPin("out1");
  Pin *b2_a = network->findPin("b2/A");
  ASSERT_TRUE(clk_pin && in1 && out1 && b2_a);

  PinSet clk_pins(network);
  clk_pins.insert(clk_pin);
  sta->makeClock("clk", clk_pins, false, 1.0e-9f, {0.0f, 0.5e-9f}, "",
                 sta->cmdMode());
  Clock *clk = sdc->findClock("clk");
  ASSERT_NE(clk, nullptr);
  sta->setInputDelay(in1, RiseFallBoth::riseFall(), clk, RiseFall::rise(),
                     nullptr, false, false, MinMaxAll::all(), false, 0.1e-9f,
                     sdc);
  sta->setOutputDelay(out1, RiseFallBoth::riseFall(), clk, RiseFall::rise(),
                      nullptr, false, false, MinMaxAll::all(), false, 0.2e-9f,
                      sdc);

  Vertex *b2_a_v = graph->pinLoadVertex(b2_a);
  ASSERT_NE(b2_a_v, nullptr);
  sta->setAnnotatedSlew(b2_a, sta->cmdMode(), MinMaxAll::all(),
                        RiseFallBoth::riseFall(), 0.010e-9f);
  ASSERT_FALSE(std::isnan(delayAsFloat(sta->slack(b2_a_v, RiseFall::rise(),
                                                  MinMax::max()))));

  // Small slew change under tol = 0.5 modifies b2 delay without notifying.
  sta->setIncrementalDelayTolerance(0.5f);
  sta->setAnnotatedSlew(b2_a, sta->cmdMode(), MinMaxAll::all(),
                        RiseFallBoth::riseFall(), 0.014e-9f);
  ASSERT_FALSE(std::isnan(delayAsFloat(sta->slack(b2_a_v, RiseFall::rise(),
                                                  MinMax::max()))));

  // Reset tolerance to 0 and change arrival: slack must still match full update.
  sta->setIncrementalDelayTolerance(0.0f);
  sta->setInputDelay(in1, RiseFallBoth::riseFall(), clk, RiseFall::rise(),
                     nullptr, false, false, MinMaxAll::all(), false, 0.15e-9f,
                     sdc);
  float incr_max = delayAsFloat(sta->slack(b2_a_v, RiseFall::rise(),
                                           MinMax::max()));
  float incr_min = delayAsFloat(sta->slack(b2_a_v, RiseFall::rise(),
                                           MinMax::min()));
  sta->updateTiming(true);
  EXPECT_NEAR(incr_max,
              delayAsFloat(sta->slack(b2_a_v, RiseFall::rise(), MinMax::max())),
              1e-14f);
  EXPECT_NEAR(incr_min,
              delayAsFloat(sta->slack(b2_a_v, RiseFall::rise(), MinMax::min())),
              1e-14f);

  deleteAllMemory();
  Tcl_DeleteInterp(interp);
}

} // namespace sta
