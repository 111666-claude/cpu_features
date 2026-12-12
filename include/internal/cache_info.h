// Copyright 2024 Google LLC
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

// Single entry point shared by every cache probing backend so that the cache
// summary and the per-level list always describe the same topology.
//
// CacheInfo_InsertLevel validates every descriptor, keeps the levels in a
// canonical, probe-order-independent order and bounds the levels array.
// Insertion shifts existing entries aside, it never overwrites them, so a
// level already recorded (including descriptors reported more than once by a
// probe such as CPUID leaf 2, where each occurrence denotes a separate
// hardware instance) is always preserved. Feeding the same descriptors again
// therefore yields an identical CacheInfo, and a failed probe simply
// contributes nothing instead of corrupting the data gathered by previous
// stages.

#ifndef CPU_FEATURES_INCLUDE_INTERNAL_CACHE_INFO_H_
#define CPU_FEATURES_INCLUDE_INTERNAL_CACHE_INFO_H_

#include <stdbool.h>
#include <stddef.h>

#include "cpu_features_cache_info.h"
#include "cpu_features_macros.h"

CPU_FEATURES_START_CPP_NAMESPACE

// A level is reported as long as the probe identified what kind of cache or
// TLB it is; an unknown hierarchy level is kept with the
// CPU_FEATURES_CACHE_UNKNOWN sentinel rather than dropped, since the rest of
// the descriptor still carries information. Only descriptors lacking any
// recognizable type (an unrecognized CPUID byte, which maps to a
// zero-initialized CacheLevelInfo, or an explicit NULL entry) are rejected so
// they cannot inflate CacheInfo::size with meaningless entries.
inline static bool CacheLevelInfo_IsValid(const CacheLevelInfo* level) {
  return level != NULL && level->cache_type != CPU_FEATURE_CACHE_NULL;
}

// Returns the index of the first level matching (level, cache_type), or -1.
inline static int CacheInfo_FindLevel(const CacheInfo* cache_info, int level,
                                      CacheType cache_type) {
  for (int i = 0; i < cache_info->size; ++i) {
    if (cache_info->levels[i].level == level &&
        cache_info->levels[i].cache_type == cache_type) {
      return i;
    }
  }
  return -1;
}

// Canonical ordering: first by hierarchy level, then by cache type. It does
// not depend on the order in which probing stages happen to run, which is what
// makes repeated reads report the same level order. Descriptors that compare
// equal (e.g. a leaf 2 byte listed twice for two separate hardware instances)
// keep their relative insertion order: the ordering is stable.
inline static bool CacheLevelInfo_ComesBefore(const CacheLevelInfo* a,
                                              const CacheLevelInfo* b) {
  if (a->level != b->level) return a->level < b->level;
  return (int)a->cache_type < (int)b->cache_type;
}

// Records a level in the topology.
//
// * Invalid descriptors are ignored, so an unrecognized or incomplete probe
//   result never appears as an all-zero level.
// * The entry is inserted in canonical (level, cache_type) order by shifting
//   existing entries aside; an existing level is never overwritten.
// * The levels array is bounded: once full, extra valid descriptors are
//   reported as rejected instead of overflowing it.
//
// Returns true when the level was added, false when it was rejected or
// dropped.
inline static bool CacheInfo_InsertLevel(CacheInfo* cache_info,
                                         const CacheLevelInfo* level) {
  if (!CacheLevelInfo_IsValid(level)) return false;
  if (cache_info->size >= CPU_FEATURES_MAX_CACHE_LEVEL) return false;

  int insert_at = cache_info->size;
  while (insert_at > 0 &&
         CacheLevelInfo_ComesBefore(level, &cache_info->levels[insert_at - 1]))
    --insert_at;
  for (int i = cache_info->size; i > insert_at; --i)
    cache_info->levels[i] = cache_info->levels[i - 1];
  cache_info->levels[insert_at] = *level;
  ++cache_info->size;
  return true;
}

CPU_FEATURES_END_CPP_NAMESPACE

#endif  // CPU_FEATURES_INCLUDE_INTERNAL_CACHE_INFO_H_
