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

#include "gtest/gtest.h"

#include "hwcaps_for_testing.h"
#include "internal/hwcaps.h"

namespace cpu_features {
namespace {

// A convenience mask selecting one bit in each register.
static HardwareCapabilities MakeMask() {
  HardwareCapabilities mask = {0};
  mask.hwcaps.value = UINT64_C(1) << 0;
  mask.hwcaps2.value = UINT64_C(1) << 2;
  return mask;
}

TEST(HwcapsTest, UnknownRegisterNeverMatchesEvenWithBitsSet) {
  // Failure must not fabricate a feature: an unknown register carries no
  // authoritative value, so even a non-zero raw value must not match.
  HardwareCapabilities caps = {0};
  caps.hwcaps = {UINT64_MAX, /*present=*/false};
  caps.hwcaps2 = {UINT64_MAX, /*present=*/false};
  EXPECT_FALSE(CpuFeatures_IsHwCapsSet(MakeMask(), caps));
}

TEST(HwcapsTest, PresentButClearIsUnavailable) {
  // A successful read that reports the bits clear is an authoritative
  // "unavailable" and must not match.
  HardwareCapabilities caps = {0};
  caps.hwcaps = {0, /*present=*/true};
  caps.hwcaps2 = {0, /*present=*/true};
  EXPECT_FALSE(CpuFeatures_IsHwCapsSet(MakeMask(), caps));
}

TEST(HwcapsTest, PresentAndSetIsSupported) {
  HardwareCapabilities caps = {0};
  caps.hwcaps = {UINT64_C(1) << 0, /*present=*/true};
  caps.hwcaps2 = {UINT64_C(1) << 2, /*present=*/true};
  EXPECT_TRUE(CpuFeatures_IsHwCapsSet(MakeMask(), caps));
}

TEST(HwcapsTest, PresentButMissingRequiredBitDoesNotMatch) {
  // Present with some unrelated bits set, but not the requested bit.
  HardwareCapabilities caps = {0};
  caps.hwcaps = {UINT64_C(1) << 1, /*present=*/true};
  caps.hwcaps2 = {UINT64_C(1) << 3, /*present=*/true};
  EXPECT_FALSE(CpuFeatures_IsHwCapsSet(MakeMask(), caps));
}

TEST(HwcapsTest, OneUnknownRegisterDoesNotBlockTheOther) {
  // Masks test a single register; an unknown hwcaps must not suppress a
  // supported feature reported through the present hwcaps2, and vice versa.
  HardwareCapabilities caps = {0};
  caps.hwcaps = {0, /*present=*/false};
  caps.hwcaps2 = {UINT64_C(1) << 2, /*present=*/true};
  EXPECT_TRUE(CpuFeatures_IsHwCapsSet(MakeMask(), caps));

  caps.hwcaps = {UINT64_C(1) << 0, /*present=*/true};
  caps.hwcaps2 = {UINT64_MAX, /*present=*/false};
  EXPECT_TRUE(CpuFeatures_IsHwCapsSet(MakeMask(), caps));
}

TEST(HwcapsTest, ZeroMaskNeverMatches) {
  HardwareCapabilities caps = {0};
  caps.hwcaps = {UINT64_MAX, /*present=*/true};
  caps.hwcaps2 = {UINT64_MAX, /*present=*/true};
  const HardwareCapabilities zero_mask = {0};
  EXPECT_FALSE(CpuFeatures_IsHwCapsSet(zero_mask, caps));
}

TEST(HwcapsTest, ResetLeavesEveryRegisterUnknown) {
  // Reset models a fresh probe after a failure: no stale present/value state
  // may be inherited by the next reader.
  SetHardwareCapabilities(0xdeadbeef, 0xfeedface);
  ResetHwcaps();
  const HardwareCapabilities caps = CpuFeatures_GetHardwareCapabilities();
  EXPECT_FALSE(caps.hwcaps.present);
  EXPECT_FALSE(caps.hwcaps2.present);
  EXPECT_EQ(caps.hwcaps.value, 0u);
  EXPECT_EQ(caps.hwcaps2.value, 0u);
}

TEST(HwcapsTest, ExplicitRegisterTriState) {
  ResetHwcaps();
  // hwcaps failed (unknown) while hwcaps2 was read successfully.
  SetHardwareCapabilitiesRegister(/*is_hwcaps2=*/false, UINT64_MAX,
                                  /*present=*/false);
  SetHardwareCapabilitiesRegister(/*is_hwcaps2=*/true, UINT64_C(1) << 2,
                                  /*present=*/true);
  HardwareCapabilities caps = CpuFeatures_GetHardwareCapabilities();
  EXPECT_FALSE(caps.hwcaps.present);
  EXPECT_TRUE(caps.hwcaps2.present);
  // The hwcaps2 feature is supported; an hwcaps-only mask must stay unknown.
  HardwareCapabilities hwcaps_only_mask = {0};
  hwcaps_only_mask.hwcaps.value = UINT64_C(1) << 0;
  EXPECT_FALSE(CpuFeatures_IsHwCapsSet(hwcaps_only_mask, caps));
  EXPECT_TRUE(CpuFeatures_IsHwCapsSet(MakeMask(), caps));
}

// Repeated reads of the same device state must yield a stable conclusion, and
// toggling the state (failure -> recovery) must change the conclusion exactly
// once, without inheriting the previous failed result.
TEST(HwcapsTest, RepeatedProbesAreStableAndRecoveryClearsUnknown) {
  HardwareCapabilities mask = MakeMask();

  // Failure: both registers unknown.
  ResetHwcaps();
  for (int i = 0; i < 3; ++i) {
    const HardwareCapabilities caps = CpuFeatures_GetHardwareCapabilities();
    EXPECT_FALSE(caps.hwcaps.present);
    EXPECT_FALSE(caps.hwcaps2.present);
    EXPECT_FALSE(CpuFeatures_IsHwCapsSet(mask, caps));
  }

  // Recovery: a fresh successful read marks the registers present.
  SetHardwareCapabilities(UINT64_C(1) << 0, UINT64_C(1) << 2);
  for (int i = 0; i < 3; ++i) {
    const HardwareCapabilities caps = CpuFeatures_GetHardwareCapabilities();
    EXPECT_TRUE(caps.hwcaps.present);
    EXPECT_TRUE(caps.hwcaps2.present);
    EXPECT_TRUE(CpuFeatures_IsHwCapsSet(mask, caps));
  }

  // Another failure must clear the recovered result instead of keeping it.
  ResetHwcaps();
  const HardwareCapabilities caps = CpuFeatures_GetHardwareCapabilities();
  EXPECT_FALSE(caps.hwcaps.present);
  EXPECT_FALSE(caps.hwcaps2.present);
  EXPECT_FALSE(CpuFeatures_IsHwCapsSet(mask, caps));
}

}  // namespace
}  // namespace cpu_features
