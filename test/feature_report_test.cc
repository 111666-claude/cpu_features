// Copyright 2026 Google LLC
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//    http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "internal/feature_report.h"

#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "internal/string_view.h"

namespace cpu_features {
namespace {

bool operator==(const StringView& a, const StringView& b) {
  return CpuFeatures_StringView_IsEquals(a, b);
}

std::string ToString(StringView view) { return {view.ptr, view.size}; }

FeatureReportDevice MakeDevice(
    const std::string& record,
    FeatureReportDeviceStatus status = FEATURE_REPORT_DEVICE_OK) {
  FeatureReportDevice device;
  device.record = record.data();
  device.record_size = record.size();
  device.status = status;
  return device;
}

// A tiny buffer makes boundary conditions cheap to trigger.
constexpr size_t kSmallBufferSize = 32;

class SmallBufferReport : public ::testing::Test {
 protected:
  FeatureReport report_;

  void SetUp() override {
    ASSERT_EQ(sizeof(report_.buffer), kSmallBufferSize);
    FeatureReport_Initialize(&report_);
  }

  FeatureReportResult Append(
      const std::string& record,
      FeatureReportDeviceStatus status = FEATURE_REPORT_DEVICE_OK) {
    FeatureReportDevice device = MakeDevice(record, status);
    return FeatureReport_Append(&report_, &device);
  }
};

TEST_F(SmallBufferReport, StartsCleanAndRunning) {
  const FeatureReportResult result = FeatureReport_GetResult(&report_);
  EXPECT_EQ(result.stop_reason, FEATURE_REPORT_RUNNING);
  EXPECT_EQ(result.next_index, 0u);
  EXPECT_EQ(result.record_count, 0u);
  EXPECT_EQ(result.used_size, 0u);
  EXPECT_EQ(ToString(FeatureReport_Data(&report_)), "");
}

TEST_F(SmallBufferReport, SingleAndSmallListStayCompatible) {
  // Ordinary single device query: one small record is accepted unchanged.
  const std::string record = "device0";
  FeatureReportResult result = Append(record);
  EXPECT_TRUE(result.accepted);
  EXPECT_EQ(result.stop_reason, FEATURE_REPORT_RUNNING);
  EXPECT_EQ(result.record_count, 1u);
  EXPECT_EQ(result.used_size, record.size());
  EXPECT_EQ(ToString(FeatureReport_Data(&report_)), record);

  // A small list of records is accumulated verbatim, in order.
  result = Append("device1");
  EXPECT_TRUE(result.accepted);
  result = Append("2");
  EXPECT_TRUE(result.accepted);
  EXPECT_EQ(result.stop_reason, FEATURE_REPORT_RUNNING);
  EXPECT_EQ(result.record_count, 3u);
  EXPECT_EQ(ToString(FeatureReport_Data(&report_)), "device0device12");
}

TEST_F(SmallBufferReport, EmptyRecordIsAcceptedAndKeepsCount) {
  FeatureReportResult result = Append("");
  EXPECT_TRUE(result.accepted);
  EXPECT_EQ(result.record_count, 1u);
  EXPECT_EQ(result.used_size, 0u);
  EXPECT_EQ(ToString(FeatureReport_Data(&report_)), "");

  result = Append("abc");
  EXPECT_TRUE(result.accepted);
  EXPECT_EQ(result.record_count, 2u);
  EXPECT_EQ(ToString(FeatureReport_Data(&report_)), "abc");
}

TEST_F(SmallBufferReport, StopsAtBufferBoundaryWithoutPartialWrite) {
  ASSERT_TRUE(Append("0123456789").accepted);
  // 10 bytes used, 22 left. A 24 byte record does not fit.
  const std::string too_big(24, 'X');
  const FeatureReportResult full = Append(too_big);

  EXPECT_FALSE(full.accepted);
  EXPECT_EQ(full.stop_reason, FEATURE_REPORT_BUFFER_FULL);
  // Explicit stop position: the rejected device keeps index 1.
  EXPECT_EQ(full.next_index, 1u);
  EXPECT_EQ(full.record_count, 1u);
  // No bytes of the rejected record leaked into the buffer.
  EXPECT_EQ(full.used_size, 10u);
  EXPECT_EQ(ToString(FeatureReport_Data(&report_)), "0123456789");
}

TEST_F(SmallBufferReport, ExactFitDoesNotOverflow) {
  const std::string exact(sizeof(report_.buffer), 'E');
  const FeatureReportResult result = Append(exact);
  EXPECT_TRUE(result.accepted);
  EXPECT_EQ(result.used_size, kSmallBufferSize);
  EXPECT_EQ(result.stop_reason, FEATURE_REPORT_RUNNING);

  // Even a small record must now be refused through the boundary.
  const FeatureReportResult next = Append("more");
  EXPECT_FALSE(next.accepted);
  EXPECT_EQ(next.stop_reason, FEATURE_REPORT_BUFFER_FULL);
  EXPECT_EQ(next.next_index, 1u);
  EXPECT_EQ(next.used_size, kSmallBufferSize);
}

TEST_F(SmallBufferReport, StoppedReportRejectsUntilReset) {
  ASSERT_TRUE(Append("keep").accepted);
  ASSERT_EQ(Append(std::string(40, 'Z')).stop_reason,
            FEATURE_REPORT_BUFFER_FULL);

  // Nothing is mixed in after the boundary, even for small records.
  FeatureReportResult rejected = Append("x");
  EXPECT_FALSE(rejected.accepted);
  EXPECT_EQ(rejected.stop_reason, FEATURE_REPORT_BUFFER_FULL);
  EXPECT_EQ(rejected.record_count, 1u);

  // The next batch starts from a clean state and does not inherit records.
  FeatureReport_Reset(&report_);
  const FeatureReportResult fresh = FeatureReport_GetResult(&report_);
  EXPECT_EQ(fresh.stop_reason, FEATURE_REPORT_RUNNING);
  EXPECT_EQ(fresh.record_count, 0u);
  EXPECT_EQ(fresh.used_size, 0u);
  EXPECT_EQ(ToString(FeatureReport_Data(&report_)), "");

  ASSERT_TRUE(Append("new").accepted);
  EXPECT_EQ(ToString(FeatureReport_Data(&report_)), "new");
}

TEST_F(SmallBufferReport, ReadFailureIsDistinctFromUnknown) {
  // Unknown is a successful probe with an undetermined value: it is recorded.
  FeatureReportResult unknown = Append("u", FEATURE_REPORT_DEVICE_UNKNOWN);
  EXPECT_TRUE(unknown.accepted);
  EXPECT_EQ(unknown.stop_reason, FEATURE_REPORT_RUNNING);

  // Error is a failed probe: it stops the batch without adding a record.
  FeatureReportResult error = Append("e", FEATURE_REPORT_DEVICE_ERROR);
  EXPECT_FALSE(error.accepted);
  EXPECT_EQ(error.stop_reason, FEATURE_REPORT_READ_FAILED);
  EXPECT_EQ(error.next_index, 1u);
  EXPECT_EQ(error.record_count, 1u);
  EXPECT_EQ(ToString(FeatureReport_Data(&report_)), "u");

  // The failure boundary is sticky until reset.
  error = Append("x");
  EXPECT_FALSE(error.accepted);
  EXPECT_EQ(error.stop_reason, FEATURE_REPORT_READ_FAILED);
}

TEST_F(SmallBufferReport, CancellationKeepsConfirmedRecords) {
  ASSERT_TRUE(Append("a").accepted);
  ASSERT_TRUE(Append("b").accepted);

  const FeatureReportResult cancelled = FeatureReport_Cancel(&report_);
  EXPECT_EQ(cancelled.stop_reason, FEATURE_REPORT_CANCELLED);
  EXPECT_EQ(cancelled.record_count, 2u);
  EXPECT_EQ(ToString(FeatureReport_Data(&report_)), "ab");

  // No further device can be mixed into the cancelled batch.
  const FeatureReportResult rejected = Append("c");
  EXPECT_FALSE(rejected.accepted);
  EXPECT_EQ(rejected.stop_reason, FEATURE_REPORT_CANCELLED);
  EXPECT_EQ(ToString(FeatureReport_Data(&report_)), "ab");
}

TEST_F(SmallBufferReport, CompleteMarksEndOfBatch) {
  ASSERT_TRUE(Append("only").accepted);
  const FeatureReportResult completed = FeatureReport_Complete(&report_);
  EXPECT_EQ(completed.stop_reason, FEATURE_REPORT_COMPLETED);
  EXPECT_EQ(completed.record_count, 1u);
}

// ---------------------------------------------------------------------------
// FeatureReport_RunBatch
// ---------------------------------------------------------------------------

struct BatchContext {
  std::vector<std::string> records;
  // Indices whose probe must report a read failure.
  std::vector<size_t> failing_indices;
  // If >= 0, the batch is cancelled before probing this index.
  int cancel_before = -1;
  // Number of probes performed, used to prove no hidden caching.
  int probe_calls = 0;
};

bool Probe(size_t index, void* user_data, FeatureReportDevice* out_device) {
  BatchContext* context = static_cast<BatchContext*>(user_data);
  ++context->probe_calls;
  for (size_t failing : context->failing_indices) {
    if (failing == index) return false;
  }
  *out_device = MakeDevice(context->records[index]);
  return true;
}

bool ShouldContinue(size_t index, void* user_data) {
  (void)index;
  (void)user_data;
  return true;
}

bool CancelAt(size_t index, void* user_data) {
  const BatchContext* context = static_cast<BatchContext*>(user_data);
  return context->cancel_before < 0 ||
         static_cast<size_t>(context->cancel_before) != index;
}

TEST_F(SmallBufferReport, RunBatchProcessesWholeSmallList) {
  BatchContext context;
  context.records = {"a", "bb", "ccc"};
  const FeatureReportResult result = FeatureReport_RunBatch(
      &report_, context.records.size(), Probe, ShouldContinue, &context);
  EXPECT_EQ(result.stop_reason, FEATURE_REPORT_COMPLETED);
  EXPECT_EQ(result.next_index, 3u);
  EXPECT_EQ(result.record_count, 3u);
  EXPECT_EQ(ToString(FeatureReport_Data(&report_)), "abbccc");
}

TEST_F(SmallBufferReport, RunBatchResumesFromBoundaryWithCleanReport) {
  BatchContext context;
  // Four 10 byte records: only three fit in a 32 byte working buffer.
  context.records = {"0123456789", "0123456789", "0123456789", "0123456789"};

  FeatureReportResult first = FeatureReport_RunBatch(
      &report_, context.records.size(), Probe, ShouldContinue, &context);
  EXPECT_EQ(first.stop_reason, FEATURE_REPORT_BUFFER_FULL);
  EXPECT_EQ(first.record_count, 3u);
  // Explicit resume position: the fourth device was not consumed.
  EXPECT_EQ(first.next_index, 3u);
  EXPECT_EQ(first.used_size, 30u);

  // Next batch starts from a clean state, resuming at the reported index.
  FeatureReport_Reset(&report_);
  const size_t resume = first.next_index;
  BatchContext second_context;
  for (size_t i = resume; i < context.records.size(); ++i)
    second_context.records.push_back(context.records[i]);
  const FeatureReportResult second =
      FeatureReport_RunBatch(&report_, second_context.records.size(), Probe,
                             ShouldContinue, &second_context);
  EXPECT_EQ(second.stop_reason, FEATURE_REPORT_COMPLETED);
  EXPECT_EQ(second.record_count, 1u);
  EXPECT_EQ(ToString(FeatureReport_Data(&report_)), "0123456789");
}

TEST_F(SmallBufferReport, RunBatchStopsOnReadFailureAndKeepsRecords) {
  BatchContext context;
  context.records = {"a", "b", "c", "d"};
  context.failing_indices = {2};
  const FeatureReportResult result = FeatureReport_RunBatch(
      &report_, context.records.size(), Probe, ShouldContinue, &context);
  EXPECT_EQ(result.stop_reason, FEATURE_REPORT_READ_FAILED);
  EXPECT_EQ(result.next_index, 2u);
  EXPECT_EQ(result.record_count, 2u);
  EXPECT_EQ(ToString(FeatureReport_Data(&report_)), "ab");
  // Devices after the failure were not probed.
  EXPECT_EQ(context.probe_calls, 3);
}

TEST_F(SmallBufferReport, RunBatchStopsOnCancellationAndKeepsRecords) {
  BatchContext context;
  context.records = {"a", "b", "c"};
  context.cancel_before = 1;
  const FeatureReportResult result = FeatureReport_RunBatch(
      &report_, context.records.size(), Probe, CancelAt, &context);
  EXPECT_EQ(result.stop_reason, FEATURE_REPORT_CANCELLED);
  EXPECT_EQ(result.next_index, 1u);
  EXPECT_EQ(result.record_count, 1u);
  EXPECT_EQ(ToString(FeatureReport_Data(&report_)), "a");
}

TEST_F(SmallBufferReport, RepeatedProbesAreConsistentAndNotCached) {
  BatchContext context;
  context.records = {"same-device"};

  for (int run = 0; run < 3; ++run) {
    FeatureReport local;
    FeatureReport_Initialize(&local);
    const FeatureReportResult result =
        FeatureReport_RunBatch(&local, 1, Probe, ShouldContinue, &context);
    EXPECT_EQ(result.stop_reason, FEATURE_REPORT_COMPLETED);
    EXPECT_EQ(ToString(FeatureReport_Data(&local)), "same-device");
  }
  // Every run actually probed again: no result was inherited from a cache.
  EXPECT_EQ(context.probe_calls, 3);
}

}  // namespace
}  // namespace cpu_features
