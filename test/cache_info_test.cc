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

// Unit tests for the shared cache topology builder. These exercise the
// invariants that every probing backend relies on: unknown values stay
// distinguishable from zero, distinct (level, cache_type) levels never
// overwrite each other, insertion order is canonical, the levels array cannot
// overflow and building the same descriptors twice yields the same topology.

#include "internal/cache_info.h"

#include "gtest/gtest.h"

namespace cpu_features {
namespace {

static CacheLevelInfo MakeLevel(int level, CacheType type) {
  return (CacheLevelInfo){.level = level,
                          .cache_type = type,
                          .cache_size = 4096,
                          .ways = 4,
                          .line_size = 64,
                          .tlb_entries = 64,
                          .partitioning = 1};
}

TEST(CacheInfoTest, EmptyByDefault) {
  CacheInfo info = (CacheInfo){0};
  EXPECT_EQ(info.size, 0);
  EXPECT_EQ(CacheInfo_FindLevel(&info, 1, CPU_FEATURE_CACHE_DATA), -1);
}

TEST(CacheInfoTest, UnknownSentinelIsNotZero) {
  // The whole point of the sentinel: callers must be able to tell an
  // unavailable field apart from a legitimate zero value.
  EXPECT_NE(CPU_FEATURES_CACHE_UNKNOWN, 0);
  CacheLevelInfo level = MakeLevel(1, CPU_FEATURE_CACHE_DATA);
  level.ways = CPU_FEATURES_CACHE_UNKNOWN;
  level.partitioning = 0;  // legitimately zero: no sector partitioning
  EXPECT_TRUE(CacheLevelInfo_IsValid(&level));
  EXPECT_NE(level.ways, level.partitioning);
}

TEST(CacheInfoTest, NullAndZeroEntriesAreRejected) {
  CacheInfo info = (CacheInfo){0};
  const CacheLevelInfo null_entry = MakeLevel(1, CPU_FEATURE_CACHE_NULL);
  EXPECT_FALSE(CacheInfo_InsertLevel(&info, &null_entry));
  const CacheLevelInfo zero_entry = (CacheLevelInfo){0};
  EXPECT_FALSE(CacheInfo_InsertLevel(&info, &zero_entry));
  EXPECT_FALSE(CacheInfo_InsertLevel(&info, NULL));
  EXPECT_EQ(info.size, 0);
}

TEST(CacheInfoTest, UnknownLevelButKnownTypeIsKept) {
  CacheInfo info = (CacheInfo){0};
  CacheLevelInfo tlb =
      MakeLevel(CPU_FEATURES_CACHE_UNKNOWN, CPU_FEATURE_CACHE_TLB);
  EXPECT_TRUE(CacheInfo_InsertLevel(&info, &tlb));
  ASSERT_EQ(info.size, 1);
  EXPECT_EQ(info.levels[0].level, CPU_FEATURES_CACHE_UNKNOWN);
  EXPECT_EQ(info.levels[0].cache_type, CPU_FEATURE_CACHE_TLB);
}

TEST(CacheInfoTest, LevelsAreInsertedInCanonicalOrder) {
  CacheInfo info = (CacheInfo){0};
  // Feed levels out of order.
  CacheLevelInfo l3 = MakeLevel(3, CPU_FEATURE_CACHE_UNIFIED);
  CacheLevelInfo l1d = MakeLevel(1, CPU_FEATURE_CACHE_DATA);
  CacheLevelInfo l2 = MakeLevel(2, CPU_FEATURE_CACHE_UNIFIED);
  CacheLevelInfo l1i = MakeLevel(1, CPU_FEATURE_CACHE_INSTRUCTION);
  ASSERT_TRUE(CacheInfo_InsertLevel(&info, &l3));
  ASSERT_TRUE(CacheInfo_InsertLevel(&info, &l1d));
  ASSERT_TRUE(CacheInfo_InsertLevel(&info, &l2));
  ASSERT_TRUE(CacheInfo_InsertLevel(&info, &l1i));

  ASSERT_EQ(info.size, 4);
  EXPECT_EQ(info.levels[0].level, 1);
  EXPECT_EQ(info.levels[0].cache_type, CPU_FEATURE_CACHE_DATA);
  EXPECT_EQ(info.levels[1].level, 1);
  EXPECT_EQ(info.levels[1].cache_type, CPU_FEATURE_CACHE_INSTRUCTION);
  EXPECT_EQ(info.levels[2].level, 2);
  EXPECT_EQ(info.levels[2].cache_type, CPU_FEATURE_CACHE_UNIFIED);
  EXPECT_EQ(info.levels[3].level, 3);
  EXPECT_EQ(info.levels[3].cache_type, CPU_FEATURE_CACHE_UNIFIED);
}

TEST(CacheInfoTest, SameLevelDescriptorsAreAllPreserved) {
  CacheInfo info = (CacheInfo){0};
  CacheLevelInfo first = MakeLevel(2, CPU_FEATURE_CACHE_UNIFIED);
  first.cache_size = 256 * 1024;
  CacheLevelInfo duplicate = MakeLevel(2, CPU_FEATURE_CACHE_UNIFIED);
  duplicate.cache_size = 8 * 1024 * 1024;  // a second hardware instance
  ASSERT_TRUE(CacheInfo_InsertLevel(&info, &first));
  // A repeated descriptor is a separate hardware instance (CPUID leaf 2 lists
  // one descriptor per instance): it must be preserved instead of clobbering
  // or replacing the first entry.
  EXPECT_TRUE(CacheInfo_InsertLevel(&info, &duplicate));
  ASSERT_EQ(info.size, 2);
  EXPECT_EQ(info.levels[0].cache_size, 256 * 1024);
  EXPECT_EQ(info.levels[1].cache_size, 8 * 1024 * 1024);
  EXPECT_EQ(CacheInfo_FindLevel(&info, 2, CPU_FEATURE_CACHE_UNIFIED), 0);
}

TEST(CacheInfoTest, InsertionNeverOverwritesAnExistingLevel) {
  CacheInfo info = (CacheInfo){0};
  CacheLevelInfo l1d = MakeLevel(1, CPU_FEATURE_CACHE_DATA);
  CacheLevelInfo l2 = MakeLevel(2, CPU_FEATURE_CACHE_UNIFIED);
  CacheLevelInfo l1i = MakeLevel(1, CPU_FEATURE_CACHE_INSTRUCTION);
  ASSERT_TRUE(CacheInfo_InsertLevel(&info, &l1d));
  ASSERT_TRUE(CacheInfo_InsertLevel(&info, &l2));
  // Inserting between the two entries shifts l2 aside instead of overwriting
  // either slot.
  ASSERT_TRUE(CacheInfo_InsertLevel(&info, &l1i));
  ASSERT_EQ(info.size, 3);
  EXPECT_EQ(info.levels[0].cache_type, CPU_FEATURE_CACHE_DATA);
  EXPECT_EQ(info.levels[1].cache_type, CPU_FEATURE_CACHE_INSTRUCTION);
  EXPECT_EQ(info.levels[2].cache_type, CPU_FEATURE_CACHE_UNIFIED);
}

TEST(CacheInfoTest, SameLevelDifferentTypesCoexist) {
  CacheInfo info = (CacheInfo){0};
  CacheLevelInfo l1d = MakeLevel(1, CPU_FEATURE_CACHE_DATA);
  CacheLevelInfo l1i = MakeLevel(1, CPU_FEATURE_CACHE_INSTRUCTION);
  ASSERT_TRUE(CacheInfo_InsertLevel(&info, &l1d));
  ASSERT_TRUE(CacheInfo_InsertLevel(&info, &l1i));
  EXPECT_EQ(info.size, 2);
  EXPECT_NE(CacheInfo_FindLevel(&info, 1, CPU_FEATURE_CACHE_DATA), -1);
  EXPECT_NE(CacheInfo_FindLevel(&info, 1, CPU_FEATURE_CACHE_INSTRUCTION), -1);
}

TEST(CacheInfoTest, CapacityIsBounded) {
  CacheInfo info = (CacheInfo){0};
  // Only CPU_FEATURES_MAX_CACHE_LEVEL levels can be stored; generate more
  // distinct (level, type) pairs than the array can hold.
  int inserted = 0;
  for (int level = 1; level <= CPU_FEATURES_MAX_CACHE_LEVEL + 2; ++level) {
    CacheLevelInfo data = MakeLevel(level, CPU_FEATURE_CACHE_DATA);
    if (CacheInfo_InsertLevel(&info, &data)) ++inserted;
  }
  EXPECT_EQ(info.size, CPU_FEATURES_MAX_CACHE_LEVEL);
  EXPECT_EQ(inserted, CPU_FEATURES_MAX_CACHE_LEVEL);
  // The retained entries stay sorted, proving no out-of-bounds write happened.
  for (int i = 1; i < info.size; ++i)
    EXPECT_LE(info.levels[i - 1].level, info.levels[i].level);
}

TEST(CacheInfoTest, SameDescriptorsProduceSameTopology) {
  const CacheLevelInfo descriptors[] = {
      MakeLevel(3, CPU_FEATURE_CACHE_UNIFIED),
      MakeLevel(1, CPU_FEATURE_CACHE_INSTRUCTION),
      MakeLevel(1, CPU_FEATURE_CACHE_DATA),
      MakeLevel(2, CPU_FEATURE_CACHE_UNIFIED),
      MakeLevel(2, CPU_FEATURE_CACHE_UNIFIED),  // separate instance
  };
  const int count = (int)(sizeof(descriptors) / sizeof(descriptors[0]));

  CacheInfo first = (CacheInfo){0};
  CacheInfo second = (CacheInfo){0};
  // Insert in reverse order into the second topology.
  for (const CacheLevelInfo& d : descriptors) CacheInfo_InsertLevel(&first, &d);
  for (int i = count - 1; i >= 0; --i)
    CacheInfo_InsertLevel(&second, &descriptors[i]);

  // The two repeated L2 descriptors are both kept, in the same order in both
  // topologies.
  ASSERT_EQ(first.size, count);
  ASSERT_EQ(second.size, count);
  for (int i = 0; i < first.size; ++i) {
    EXPECT_EQ(first.levels[i].level, second.levels[i].level);
    EXPECT_EQ(first.levels[i].cache_type, second.levels[i].cache_type);
  }
}

}  // namespace
}  // namespace cpu_features
