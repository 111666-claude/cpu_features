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

#include <string.h>

#include "internal/string_view.h"

// Size, in bytes, of the capacity left in a report's working buffer.
static size_t CapacityLeft(const FeatureReport* report) {
  return sizeof(report->buffer) - report->used_size;
}

static FeatureReportResult MakeResult(const FeatureReport* report) {
  FeatureReportResult result;
  result.stop_reason = report->stop_reason;
  result.accepted = false;
  result.next_index = report->record_count;
  result.record_count = report->record_count;
  result.used_size = report->used_size;
  return result;
}

void FeatureReport_Initialize(FeatureReport* report) {
  report->used_size = 0;
  report->record_count = 0;
  report->stop_reason = FEATURE_REPORT_RUNNING;
}

void FeatureReport_Reset(FeatureReport* report) {
  FeatureReport_Initialize(report);
}

FeatureReportResult FeatureReport_Append(FeatureReport* report,
                                         const FeatureReportDevice* device) {
  FeatureReportResult result = MakeResult(report);

  // Once a boundary was reached every further device is rejected until the
  // report is explicitly reset: batches must not silently mix with the next
  // one.
  if (report->stop_reason != FEATURE_REPORT_RUNNING) return result;

  // A failed probe stops the batch but never destroys confirmed records.
  if (device == NULL || device->status == FEATURE_REPORT_DEVICE_ERROR) {
    report->stop_reason = FEATURE_REPORT_READ_FAILED;
    result.stop_reason = report->stop_reason;
    return result;
  }

  // An empty record is legal but has no bytes to copy.
  const size_t record_size = device->record_size;
  if (record_size != 0) {
    if (device->record == NULL) {
      report->stop_reason = FEATURE_REPORT_READ_FAILED;
      result.stop_reason = report->stop_reason;
      return result;
    }
    // Bounded: a record that does not fit is rejected as a whole. The buffer
    // is left untouched so no partial record is ever observable.
    if (record_size > CapacityLeft(report)) {
      report->stop_reason = FEATURE_REPORT_BUFFER_FULL;
      result.stop_reason = report->stop_reason;
      return result;
    }
    memcpy(report->buffer + report->used_size, device->record, record_size);
    report->used_size += record_size;
  }

  report->record_count += 1;
  result.accepted = true;
  result.next_index = report->record_count;
  result.record_count = report->record_count;
  result.used_size = report->used_size;
  return result;
}

FeatureReportResult FeatureReport_Cancel(FeatureReport* report) {
  if (report->stop_reason == FEATURE_REPORT_RUNNING)
    report->stop_reason = FEATURE_REPORT_CANCELLED;
  return MakeResult(report);
}

FeatureReportResult FeatureReport_Complete(FeatureReport* report) {
  if (report->stop_reason == FEATURE_REPORT_RUNNING)
    report->stop_reason = FEATURE_REPORT_COMPLETED;
  return MakeResult(report);
}

FeatureReportResult FeatureReport_GetResult(const FeatureReport* report) {
  return MakeResult(report);
}

StringView FeatureReport_Data(const FeatureReport* report) {
  return view(report->buffer, report->used_size);
}

FeatureReportResult FeatureReport_RunBatch(
    FeatureReport* report, size_t device_count, FeatureReportProbeFn probe,
    FeatureReportShouldContinueFn should_continue, void* user_data) {
  FeatureReportResult result = MakeResult(report);
  if (report->stop_reason != FEATURE_REPORT_RUNNING) return result;
  if (probe == NULL) {
    report->stop_reason = FEATURE_REPORT_READ_FAILED;
    return MakeResult(report);
  }

  size_t index = 0;
  while (index < device_count) {
    if (should_continue != NULL && !should_continue(index, user_data)) {
      report->stop_reason = FEATURE_REPORT_CANCELLED;
      break;
    }

    FeatureReportDevice device;
    if (!probe(index, user_data, &device)) {
      report->stop_reason = FEATURE_REPORT_READ_FAILED;
      break;
    }

    result = FeatureReport_Append(report, &device);
    if (!result.accepted) {
      // The report set the boundary itself (buffer full). The rejected device
      // was not consumed and is the first device of the next batch.
      break;
    }
    ++index;
  }

  if (report->stop_reason == FEATURE_REPORT_RUNNING)
    report->stop_reason = FEATURE_REPORT_COMPLETED;
  result = MakeResult(report);
  // next_index is the first device not recorded.
  result.next_index = index;
  return result;
}
