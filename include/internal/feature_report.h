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

// Bounded, resumable batch feature reports.
//
// A FeatureReport collects one serialized record per inspected device inside a
// fixed size working buffer. The buffer never grows: a record that does not
// fit is rejected wholesale and the report stops on an explicit boundary so
// that a follow up batch can be collected from a clean state. Every state
// transition is reported explicitly so that callers can tell a full buffer, a
// read failure and a cancellation apart, and so that unknown values can be
// told apart from errors.
#ifndef CPU_FEATURES_INCLUDE_INTERNAL_FEATURE_REPORT_H_
#define CPU_FEATURES_INCLUDE_INTERNAL_FEATURE_REPORT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cpu_features_macros.h"
#include "internal/string_view.h"

CPU_FEATURES_START_CPP_NAMESPACE

// Default capacity, in bytes, of the working buffer of a FeatureReport. Can be
// overridden at compile time, mirroring STACK_LINE_READER_BUFFER_SIZE.
#ifndef FEATURE_REPORT_BUFFER_SIZE
#define FEATURE_REPORT_BUFFER_SIZE 4096
#endif

// The outcome of inspecting a single device.
typedef enum {
  // The device was inspected but at least one capability could not be
  // determined. Distinct from FEATURE_REPORT_DEVICE_ERROR: the probe itself
  // succeeded, the value is merely unknown.
  FEATURE_REPORT_DEVICE_UNKNOWN = 0,
  // Every capability of the device was determined.
  FEATURE_REPORT_DEVICE_OK = 1,
  // The probe failed (e.g. the underlying file could not be read). This is an
  // error, not an unknown value.
  FEATURE_REPORT_DEVICE_ERROR = 2,
} FeatureReportDeviceStatus;

// Why a FeatureReport stopped accepting records.
typedef enum {
  // No boundary was reached yet; more records can be appended.
  FEATURE_REPORT_RUNNING = 0,
  // The working buffer cannot hold the next complete record. The record was
  // not partially written.
  FEATURE_REPORT_BUFFER_FULL = 1,
  // Probing a device failed. Confirmed records already in the buffer are kept.
  FEATURE_REPORT_READ_FAILED = 2,
  // The caller cancelled the batch. Confirmed records already in the buffer
  // are kept.
  FEATURE_REPORT_CANCELLED = 3,
  // Every device of the batch was inspected and recorded.
  FEATURE_REPORT_COMPLETED = 4,
} FeatureReportStopReason;

// A single inspected device, as handed to the report by the caller.
//
// `record` is the serialized capability record of the device. It is copied
// into the working buffer on success, so it only needs to outlive the call.
// `record_size == 0` is a legal empty record and keeps single device / small
// list queries compatible with the previous behavior.
typedef struct {
  const char* record;
  size_t record_size;
  FeatureReportDeviceStatus status;
} FeatureReportDevice;

// The result of appending one device to a report.
typedef struct {
  // FEATURE_REPORT_RUNNING while records are still being accepted, otherwise
  // the boundary that stopped the batch. Once not running, every further call
  // is rejected until FeatureReport_Reset is called.
  FeatureReportStopReason stop_reason;
  // true if the device was copied into the buffer, false if it was rejected.
  // A rejected device is never partially written.
  bool accepted;
  // Index, within the input batch, of the first device that was not recorded.
  // Equals the number of recorded devices and therefore points at the device
  // from which the next batch must resume.
  size_t next_index;
  // Number of complete records currently held in the working buffer.
  size_t record_count;
  // Bytes currently used in the working buffer.
  size_t used_size;
} FeatureReportResult;

// A bounded batch feature report. All the state lives in the struct itself:
// there is no hidden global cache, so reinitializing or resetting a report is
// enough to start the next batch from a clean state.
typedef struct {
  char buffer[FEATURE_REPORT_BUFFER_SIZE];
  size_t used_size;
  size_t record_count;
  FeatureReportStopReason stop_reason;
} FeatureReport;

// Initializes a report to an empty, running state. Always call this before any
// other function. Calling it again on an existing report discards its content
// and starts a clean batch: no data from the previous batch can leak.
void FeatureReport_Initialize(FeatureReport* report);

// Clears a report back to an empty, running state without changing its
// storage. The next batch starts from a clean state; previously recorded
// devices are not inherited.
void FeatureReport_Reset(FeatureReport* report);

// Appends one complete device record.
//
// The record is copied atomically: it is either fully present in the buffer or
// not present at all. The report never exceeds its buffer capacity. When the
// record does not fit, the report stops with FEATURE_REPORT_BUFFER_FULL and
// `next_index` identifies the device to retry with the next batch. A device
// probed with FEATURE_REPORT_DEVICE_ERROR stops the report with
// FEATURE_REPORT_READ_FAILED instead of recording anything for that device.
FeatureReportResult FeatureReport_Append(FeatureReport* report,
                                         const FeatureReportDevice* device);

// Marks the batch as cancelled by the caller. Confirmed records already in the
// buffer are preserved, but no further device is accepted until the report is
// reset. Returns the same view as FeatureReport_GetResult.
FeatureReportResult FeatureReport_Cancel(FeatureReport* report);

// Marks the batch as fully inspected. Only valid while the report is running.
FeatureReportResult FeatureReport_Complete(FeatureReport* report);

// Returns the current, explicit state of the report.
FeatureReportResult FeatureReport_GetResult(const FeatureReport* report);

// Returns a view over the complete records stored in the working buffer. The
// view points at the report's own storage and stays valid until the report is
// reset, reinitialized or destroyed.
StringView FeatureReport_Data(const FeatureReport* report);

// Probes one device of a batch, identified by its index in the input list.
//
// Implementations fill `out_device` with the serialized record of the device.
// Returning false means the device could not be read: the batch stops with
// FEATURE_REPORT_READ_FAILED. Implementations that can read the device but
// cannot determine some capability must return true and report
// FEATURE_REPORT_DEVICE_UNKNOWN, so that unknown values stay distinguishable
// from errors.
typedef bool (*FeatureReportProbeFn)(size_t device_index, void* user_data,
                                     FeatureReportDevice* out_device);

// If provided, consulted before every device, passing that device's index in
// the input list. Returning false cancels the batch with
// FEATURE_REPORT_CANCELLED; already confirmed records are kept.
typedef bool (*FeatureReportShouldContinueFn)(size_t device_index,
                                              void* user_data);

// Drives a bounded inspection of `device_count` devices.
//
// Devices are probed in order and each complete record is appended through
// FeatureReport_Append, so the buffer never grows past its capacity and a
// record is never partially written. The loop stops on the first boundary
// (full buffer, read failure or cancellation) while keeping every confirmed
// record; the returned `next_index` is the index of the first device not
// recorded, i.e. the device from which a follow up batch, run on a reset
// report, must resume. Nothing is cached globally: two runs over the same
// device use the same probe callback and therefore produce the same
// conclusion.
FeatureReportResult FeatureReport_RunBatch(
    FeatureReport* report, size_t device_count, FeatureReportProbeFn probe,
    FeatureReportShouldContinueFn should_continue, void* user_data);

CPU_FEATURES_END_CPP_NAMESPACE

#endif  // CPU_FEATURES_INCLUDE_INTERNAL_FEATURE_REPORT_H_
