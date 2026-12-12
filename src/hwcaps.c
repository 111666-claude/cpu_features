// Copyright 2017 Google LLC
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

#include "internal/hwcaps.h"

#include <stdbool.h>
#include <stdint.h>

// Returns true only when `reg` was successfully read (not in the unknown
// state) and every bit of `mask` is set. A zero mask never matches, and a
// register that could not be read never matches, so a failed probe cannot
// fabricate a supported feature.
static bool IsSet(const uint64_t mask,
                  const HardwareCapabilitiesRegister reg) {
  if (mask == 0) return false;
  if (!reg.present) return false;
  return (reg.value & mask) == mask;
}

bool CpuFeatures_IsHwCapsSet(const HardwareCapabilities hwcaps_mask,
                             const HardwareCapabilities hwcaps) {
  return IsSet(hwcaps_mask.hwcaps.value, hwcaps.hwcaps) ||
         IsSet(hwcaps_mask.hwcaps2.value, hwcaps.hwcaps2);
}
