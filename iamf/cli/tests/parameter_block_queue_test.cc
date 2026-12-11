/*
 * Copyright (c) 2026, Alliance for Open Media. All rights reserved
 *
 * This source code is subject to the terms of the BSD 3-Clause Clear License
 * and the Alliance for Open Media Patent License 1.0. If the BSD 3-Clause Clear
 * License was not distributed with this source code in the LICENSE file, you
 * can obtain it at www.aomedia.org/license/software-license/bsd-3-c-c. If the
 * Alliance for Open Media Patent License 1.0 was not distributed with this
 * source code in the PATENTS file, you can obtain it at
 * www.aomedia.org/license/patent.
 */

#include "iamf/cli/parameter_block_queue.h"

#include <cstddef>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/status_macros.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "iamf/obu/types.h"

namespace iamf_tools {
namespace {

using ::absl_testing::IsOk;
using ::absl_testing::IsOkAndHolds;
using ::absl_testing::StatusIs;
using ::testing::AllOf;
using ::testing::ElementsAre;
using ::testing::Eq;
using ::testing::IsEmpty;
using ::testing::Optional;
using ::testing::Property;

using IntEntry = ParameterBlockQueue<int>::Entry;

template <typename T>
void AddEntryOrFail(ParameterBlockQueue<T>& queue,
                    InternalTimestamp start_timestamp,
                    InternalTimestamp end_timestamp, T data) {
  absl::StatusOr<typename ParameterBlockQueue<T>::Entry> entry =
      ParameterBlockQueue<T>::Entry::Create(start_timestamp, end_timestamp,
                                            std::move(data));
  ASSERT_THAT(entry, IsOk());
  ASSERT_THAT(queue.AddEntry(*std::move(entry)), IsOk());
}

void AppendEntryOrFail(std::vector<IntEntry>& entries,
                       InternalTimestamp start_timestamp,
                       InternalTimestamp end_timestamp, int data) {
  absl::StatusOr<IntEntry> entry =
      IntEntry::Create(start_timestamp, end_timestamp, data);
  ASSERT_THAT(entry, IsOk());
  entries.push_back(*std::move(entry));
}

template <typename T>
absl::StatusOr<std::vector<typename ParameterBlockQueue<T>::Entry>>
CollectEntriesOverlappingWindow(const ParameterBlockQueue<T>& queue,
                                InternalTimestamp start_timestamp,
                                InternalTimestamp end_timestamp) {
  std::vector<typename ParameterBlockQueue<T>::Entry> entries;
  ABSL_RETURN_IF_ERROR(queue.ForEachEntryOverlappingWindow(
      start_timestamp, end_timestamp,
      [&](const typename ParameterBlockQueue<T>::Entry& entry) {
        entries.push_back(entry);
        return absl::OkStatus();
      }));
  return entries;
}

template <typename T>
auto EntryIs(InternalTimestamp start_timestamp, InternalTimestamp end_timestamp,
             const T& data) {
  using Entry = typename ParameterBlockQueue<T>::Entry;
  return AllOf(
      Property("start_timestamp", &Entry::start_timestamp, Eq(start_timestamp)),
      Property("end_timestamp", &Entry::end_timestamp, Eq(end_timestamp)),
      Property("data", &Entry::data, Eq(data)));
}

TEST(EntryCreate, CreatesValidEntryAndExposesAccessors) {
  const absl::StatusOr<IntEntry> entry = IntEntry::Create(10, 20, 42);

  ASSERT_THAT(entry, IsOk());
  EXPECT_EQ(entry->start_timestamp(), 10);
  EXPECT_EQ(entry->end_timestamp(), 20);
  EXPECT_EQ(entry->data(), 42);
}

TEST(EntryCreate, AcceptsNegativeAndExtremeTimestampBoundaries) {
  constexpr InternalTimestamp kMinTimestamp =
      std::numeric_limits<InternalTimestamp>::min();
  constexpr InternalTimestamp kMaxTimestamp =
      std::numeric_limits<InternalTimestamp>::max();

  const absl::StatusOr<IntEntry> negative_entry = IntEntry::Create(-30, -10, 1);
  const absl::StatusOr<IntEntry> extreme_entry =
      IntEntry::Create(kMinTimestamp, kMaxTimestamp, 99);

  ASSERT_THAT(negative_entry, IsOk());
  EXPECT_EQ(negative_entry->start_timestamp(), -30);
  EXPECT_EQ(negative_entry->end_timestamp(), -10);
  EXPECT_EQ(negative_entry->data(), 1);
  ASSERT_THAT(extreme_entry, IsOk());
  EXPECT_EQ(extreme_entry->start_timestamp(), kMinTimestamp);
  EXPECT_EQ(extreme_entry->end_timestamp(), kMaxTimestamp);
  EXPECT_EQ(extreme_entry->data(), 99);
}

TEST(EntryCreate, RejectsEmptyInterval) {
  constexpr InternalTimestamp kMinTimestamp =
      std::numeric_limits<InternalTimestamp>::min();
  constexpr InternalTimestamp kMaxTimestamp =
      std::numeric_limits<InternalTimestamp>::max();

  EXPECT_THAT(IntEntry::Create(0, 0, 1),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(IntEntry::Create(10, 10, 1),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(IntEntry::Create(kMinTimestamp, kMinTimestamp, 1),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(IntEntry::Create(kMaxTimestamp, kMaxTimestamp, 1),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(EntryCreate, RejectsInvertedInterval) {
  constexpr InternalTimestamp kMinTimestamp =
      std::numeric_limits<InternalTimestamp>::min();
  constexpr InternalTimestamp kMaxTimestamp =
      std::numeric_limits<InternalTimestamp>::max();

  EXPECT_THAT(IntEntry::Create(20, 10, 1),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(IntEntry::Create(-10, -20, 1),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(IntEntry::Create(0, kMinTimestamp, 1),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(IntEntry::Create(kMaxTimestamp, 0, 1),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(IntEntry::Create(kMaxTimestamp, kMinTimestamp, 1),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(ParameterBlockQueue, DefaultConstructedQueueIsEmpty) {
  const ParameterBlockQueue<int> queue;

  EXPECT_TRUE(queue.Empty());
  EXPECT_EQ(queue.Size(), 0u);
}

TEST(AddEntry, AcceptsContiguousEntries) {
  ParameterBlockQueue<int> queue;
  absl::StatusOr<IntEntry> first_entry = IntEntry::Create(0, 10, 100);
  absl::StatusOr<IntEntry> second_entry = IntEntry::Create(10, 20, 200);
  ASSERT_THAT(first_entry, IsOk());
  ASSERT_THAT(second_entry, IsOk());

  const absl::Status first_status = queue.AddEntry(*std::move(first_entry));
  const absl::Status second_status = queue.AddEntry(*std::move(second_entry));

  EXPECT_THAT(first_status, IsOk());
  EXPECT_THAT(second_status, IsOk());
  EXPECT_FALSE(queue.Empty());
  EXPECT_EQ(queue.Size(), 2u);
}

TEST(AddEntry, AcceptsEntriesWithGaps) {
  ParameterBlockQueue<int> queue;
  absl::StatusOr<IntEntry> first_entry = IntEntry::Create(0, 10, 100);
  absl::StatusOr<IntEntry> second_entry = IntEntry::Create(25, 40, 200);
  ASSERT_THAT(first_entry, IsOk());
  ASSERT_THAT(second_entry, IsOk());

  const absl::Status first_status = queue.AddEntry(*std::move(first_entry));
  const absl::Status second_status = queue.AddEntry(*std::move(second_entry));

  EXPECT_THAT(first_status, IsOk());
  EXPECT_THAT(second_status, IsOk());
  EXPECT_EQ(queue.Size(), 2u);
}

TEST(AddEntry, AcceptsNegativeTimestamps) {
  ParameterBlockQueue<int> queue;
  absl::StatusOr<IntEntry> first_entry = IntEntry::Create(-30, -10, 1);
  absl::StatusOr<IntEntry> second_entry = IntEntry::Create(-10, 0, 2);
  absl::StatusOr<IntEntry> third_entry = IntEntry::Create(0, 10, 3);
  ASSERT_THAT(first_entry, IsOk());
  ASSERT_THAT(second_entry, IsOk());
  ASSERT_THAT(third_entry, IsOk());

  const absl::Status first_status = queue.AddEntry(*std::move(first_entry));
  const absl::Status second_status = queue.AddEntry(*std::move(second_entry));
  const absl::Status third_status = queue.AddEntry(*std::move(third_entry));

  EXPECT_THAT(first_status, IsOk());
  EXPECT_THAT(second_status, IsOk());
  EXPECT_THAT(third_status, IsOk());
  EXPECT_EQ(queue.Size(), 3u);
  EXPECT_THAT(queue.FindActiveEntry(-30), Optional(EntryIs(-30, -10, 1)));
  EXPECT_THAT(queue.FindActiveEntry(-10), Optional(EntryIs(-10, 0, 2)));
}

TEST(AddEntry, RejectsOverlappingEntry) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  absl::StatusOr<IntEntry> overlapping_entry = IntEntry::Create(5, 15, 2);
  ASSERT_THAT(overlapping_entry, IsOk());

  const absl::Status status = queue.AddEntry(*std::move(overlapping_entry));

  EXPECT_THAT(status, StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_EQ(queue.Size(), 1u);
}

TEST(AddEntry, RejectsOneTickOverlapWithSecondEntry) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  AddEntryOrFail(queue, 10, 20, 2);
  absl::StatusOr<IntEntry> overlapping_entry = IntEntry::Create(19, 25, 3);
  ASSERT_THAT(overlapping_entry, IsOk());

  const absl::Status status = queue.AddEntry(*std::move(overlapping_entry));

  EXPECT_THAT(status, StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_EQ(queue.Size(), 2u);
}

TEST(AddEntry, AcceptsContiguousEntryAfterRejectedOverlappingEntry) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  absl::StatusOr<IntEntry> overlapping_entry = IntEntry::Create(5, 25, 2);
  ASSERT_THAT(overlapping_entry, IsOk());
  ASSERT_THAT(queue.AddEntry(*std::move(overlapping_entry)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  absl::StatusOr<IntEntry> contiguous_entry = IntEntry::Create(10, 15, 3);
  ASSERT_THAT(contiguous_entry, IsOk());

  const absl::Status status = queue.AddEntry(*std::move(contiguous_entry));

  EXPECT_THAT(status, IsOk());
  EXPECT_EQ(queue.Size(), 2u);
}

TEST(AddEntry, RejectsOutOfOrderEntry) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 10, 20, 1);
  absl::StatusOr<IntEntry> out_of_order_entry = IntEntry::Create(0, 5, 2);
  ASSERT_THAT(out_of_order_entry, IsOk());

  const absl::Status status = queue.AddEntry(*std::move(out_of_order_entry));

  EXPECT_THAT(status, StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_EQ(queue.Size(), 1u);
}

TEST(AddEntry, RejectsEarlierOrOverlappingEntryAfterEvictionEmptiesQueue) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 10, 20, 1);
  queue.EvictExpiredEntries(20);
  ASSERT_TRUE(queue.Empty());
  absl::StatusOr<IntEntry> earlier_entry = IntEntry::Create(0, 5, 2);
  absl::StatusOr<IntEntry> overlapping_entry = IntEntry::Create(15, 25, 3);
  absl::StatusOr<IntEntry> next_valid_entry = IntEntry::Create(20, 30, 4);
  ASSERT_THAT(earlier_entry, IsOk());
  ASSERT_THAT(overlapping_entry, IsOk());
  ASSERT_THAT(next_valid_entry, IsOk());

  const absl::Status earlier_status = queue.AddEntry(*std::move(earlier_entry));
  const absl::Status overlapping_status =
      queue.AddEntry(*std::move(overlapping_entry));
  const absl::Status next_valid_status =
      queue.AddEntry(*std::move(next_valid_entry));

  EXPECT_THAT(earlier_status, StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(overlapping_status, StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(next_valid_status, IsOk());
  EXPECT_EQ(queue.Size(), 1u);
}

TEST(AddEntry, RejectsOverlapWithQueuedEntryAfterPartialEviction) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  AddEntryOrFail(queue, 10, 20, 2);
  queue.EvictExpiredEntries(10);
  ASSERT_EQ(queue.Size(), 1u);
  absl::StatusOr<IntEntry> overlapping_entry = IntEntry::Create(15, 25, 3);
  absl::StatusOr<IntEntry> boundary_overlap_entry = IntEntry::Create(19, 25, 4);
  absl::StatusOr<IntEntry> next_valid_entry = IntEntry::Create(20, 30, 5);
  ASSERT_THAT(overlapping_entry, IsOk());
  ASSERT_THAT(boundary_overlap_entry, IsOk());
  ASSERT_THAT(next_valid_entry, IsOk());

  const absl::Status overlapping_status =
      queue.AddEntry(*std::move(overlapping_entry));
  const absl::Status boundary_overlap_status =
      queue.AddEntry(*std::move(boundary_overlap_entry));

  EXPECT_THAT(overlapping_status, StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(boundary_overlap_status,
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_EQ(queue.Size(), 1u);

  ASSERT_THAT(queue.AddEntry(*std::move(next_valid_entry)), IsOk());
  EXPECT_EQ(queue.Size(), 2u);
}

TEST(AddEntry, RejectsEntryWhenAtMaxEntriesWithoutMutatingQueue) {
  constexpr InternalTimestamp kMaxEntries =
      static_cast<InternalTimestamp>(kMaxParameterBlockQueueEntries);
  ParameterBlockQueue<int> queue;
  for (InternalTimestamp i = 0; i < kMaxEntries; ++i) {
    AddEntryOrFail(queue, i, i + 1, static_cast<int>(i));
  }
  absl::StatusOr<IntEntry> overflow_entry =
      IntEntry::Create(kMaxEntries, kMaxEntries + 1, -1);
  ASSERT_THAT(overflow_entry, IsOk());

  const absl::Status status = queue.AddEntry(*std::move(overflow_entry));

  EXPECT_THAT(status, StatusIs(absl::StatusCode::kResourceExhausted));
  EXPECT_EQ(queue.Size(), kMaxParameterBlockQueueEntries);
  EXPECT_EQ(queue.FindActiveEntry(kMaxEntries), std::nullopt);
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(kMaxEntries + 1),
              Optional(EntryIs(kMaxEntries - 1, kMaxEntries,
                               static_cast<int>(kMaxEntries - 1))));
}

TEST(AddEntry, RejectsOverlappingAndOutOfOrderEntriesWhenAtMaxEntries) {
  constexpr InternalTimestamp kStartTimestamp = 10;
  constexpr InternalTimestamp kMaxEntries =
      static_cast<InternalTimestamp>(kMaxParameterBlockQueueEntries);
  ParameterBlockQueue<int> queue;
  for (InternalTimestamp i = 0; i < kMaxEntries; ++i) {
    AddEntryOrFail(queue, kStartTimestamp + i, kStartTimestamp + i + 1,
                   static_cast<int>(i));
  }
  absl::StatusOr<IntEntry> overlapping_entry = IntEntry::Create(
      kStartTimestamp + kMaxEntries - 1, kStartTimestamp + kMaxEntries + 1, -1);
  absl::StatusOr<IntEntry> out_of_order_entry = IntEntry::Create(0, 5, -2);
  ASSERT_THAT(overlapping_entry, IsOk());
  ASSERT_THAT(out_of_order_entry, IsOk());

  const absl::Status overlapping_status =
      queue.AddEntry(*std::move(overlapping_entry));
  const absl::Status out_of_order_status =
      queue.AddEntry(*std::move(out_of_order_entry));

  EXPECT_THAT(overlapping_status, StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(out_of_order_status,
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_EQ(queue.Size(), kMaxParameterBlockQueueEntries);
}

TEST(AddEntry, AcceptsNewEntryAfterPartialEvictionAndRejectsWhenRefilled) {
  constexpr InternalTimestamp kMaxEntries =
      static_cast<InternalTimestamp>(kMaxParameterBlockQueueEntries);
  ParameterBlockQueue<int> queue;
  for (InternalTimestamp i = 0; i < kMaxEntries; ++i) {
    AddEntryOrFail(queue, i, i + 1, static_cast<int>(i));
  }
  absl::StatusOr<IntEntry> blocked_entry =
      IntEntry::Create(kMaxEntries, kMaxEntries + 1, -1);
  ASSERT_THAT(blocked_entry, IsOk());
  ASSERT_THAT(queue.AddEntry(*std::move(blocked_entry)),
              StatusIs(absl::StatusCode::kResourceExhausted));
  queue.EvictExpiredEntries(1);
  absl::StatusOr<IntEntry> next_entry =
      IntEntry::Create(kMaxEntries, kMaxEntries + 1, -1);
  absl::StatusOr<IntEntry> overflow_entry =
      IntEntry::Create(kMaxEntries + 1, kMaxEntries + 2, -2);
  ASSERT_THAT(next_entry, IsOk());
  ASSERT_THAT(overflow_entry, IsOk());

  const absl::Status next_status = queue.AddEntry(*std::move(next_entry));
  const absl::Status overflow_status =
      queue.AddEntry(*std::move(overflow_entry));

  EXPECT_THAT(next_status, IsOk());
  EXPECT_THAT(overflow_status, StatusIs(absl::StatusCode::kResourceExhausted));
  EXPECT_EQ(queue.Size(), kMaxParameterBlockQueueEntries);
  EXPECT_THAT(queue.FindActiveEntry(kMaxEntries),
              Optional(EntryIs(kMaxEntries, kMaxEntries + 1, -1)));
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(1),
              Optional(EntryIs(0, 1, 0)));
}

TEST(AddEntry, AcceptsNewEntriesAfterFullEvictionFreesCapacity) {
  constexpr InternalTimestamp kMaxEntries =
      static_cast<InternalTimestamp>(kMaxParameterBlockQueueEntries);
  ParameterBlockQueue<int> queue;
  for (InternalTimestamp i = 0; i < kMaxEntries; ++i) {
    AddEntryOrFail(queue, i, i + 1, static_cast<int>(i));
  }
  absl::StatusOr<IntEntry> first_new_entry =
      IntEntry::Create(kMaxEntries, kMaxEntries + 10, -1);
  absl::StatusOr<IntEntry> second_new_entry =
      IntEntry::Create(kMaxEntries + 10, kMaxEntries + 20, -2);
  ASSERT_THAT(first_new_entry, IsOk());
  ASSERT_THAT(second_new_entry, IsOk());

  queue.EvictExpiredEntries(kMaxEntries);
  const bool empty_after_eviction = queue.Empty();
  const absl::Status first_status = queue.AddEntry(*std::move(first_new_entry));
  const absl::Status second_status =
      queue.AddEntry(*std::move(second_new_entry));

  EXPECT_TRUE(empty_after_eviction);
  EXPECT_THAT(first_status, IsOk());
  EXPECT_THAT(second_status, IsOk());
  EXPECT_EQ(queue.Size(), 2u);
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(kMaxEntries),
              Optional(EntryIs(kMaxEntries - 1, kMaxEntries,
                               static_cast<int>(kMaxEntries - 1))));
  EXPECT_THAT(CollectEntriesOverlappingWindow(queue, 0, kMaxEntries + 25),
              IsOkAndHolds(ElementsAre(
                  EntryIs(kMaxEntries, kMaxEntries + 10, -1),
                  EntryIs(kMaxEntries + 10, kMaxEntries + 20, -2))));
}

TEST(FindActiveEntry, ReturnsNulloptForEmptyQueue) {
  const ParameterBlockQueue<int> queue;

  EXPECT_EQ(queue.FindActiveEntry(0), std::nullopt);
}

TEST(FindActiveEntry, ReturnsEntryAtExactStartTimestamp) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 10, 20, 42);

  EXPECT_THAT(queue.FindActiveEntry(10), Optional(EntryIs(10, 20, 42)));
}

TEST(FindActiveEntry, ReturnsEntryAtInteriorTimestamp) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 10, 20, 42);

  EXPECT_THAT(queue.FindActiveEntry(15), Optional(EntryIs(10, 20, 42)));
}

TEST(FindActiveEntry, ReturnsNulloptAtExclusiveEndTimestamp) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 10, 20, 42);

  EXPECT_EQ(queue.FindActiveEntry(20), std::nullopt);
}

TEST(FindActiveEntry, ReturnsNulloptBeforeFirstEntry) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 10, 20, 42);

  EXPECT_EQ(queue.FindActiveEntry(9), std::nullopt);
}

TEST(FindActiveEntry, ReturnsNulloptForTimestampInGap) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  AddEntryOrFail(queue, 20, 30, 2);

  EXPECT_EQ(queue.FindActiveEntry(10), std::nullopt);
  EXPECT_EQ(queue.FindActiveEntry(15), std::nullopt);
}

TEST(FindActiveEntry, ReturnsMatchingEntryAcrossMultipleEntries) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  AddEntryOrFail(queue, 10, 20, 2);
  AddEntryOrFail(queue, 30, 40, 3);

  EXPECT_THAT(queue.FindActiveEntry(5), Optional(EntryIs(0, 10, 1)));
  EXPECT_THAT(queue.FindActiveEntry(10), Optional(EntryIs(10, 20, 2)));
  EXPECT_THAT(queue.FindActiveEntry(39), Optional(EntryIs(30, 40, 3)));
}

TEST(ForEachEntryOverlappingWindow,
     RejectsEmptyIntervalWithoutInvokingVisitor) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 30, 1);
  int visited_count = 0;

  const absl::Status status = queue.ForEachEntryOverlappingWindow(
      10, 10, [&](const ParameterBlockQueue<int>::Entry&) {
        ++visited_count;
        return absl::OkStatus();
      });

  EXPECT_THAT(status, StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_EQ(visited_count, 0);
}

TEST(ForEachEntryOverlappingWindow,
     RejectsInvertedIntervalWithoutInvokingVisitor) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 30, 1);
  int visited_count = 0;

  const absl::Status status = queue.ForEachEntryOverlappingWindow(
      20, 10, [&](const ParameterBlockQueue<int>::Entry&) {
        ++visited_count;
        return absl::OkStatus();
      });

  EXPECT_THAT(status, StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_EQ(visited_count, 0);
}

TEST(ForEachEntryOverlappingWindow, VisitsNoEntriesForEmptyQueue) {
  const ParameterBlockQueue<int> queue;

  EXPECT_THAT(CollectEntriesOverlappingWindow(queue, 0, 10),
              IsOkAndHolds(IsEmpty()));
}

TEST(ForEachEntryOverlappingWindow, VisitsSingleSpanningEntryForSubrangeQuery) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 100, 7);

  EXPECT_THAT(CollectEntriesOverlappingWindow(queue, 20, 40),
              IsOkAndHolds(ElementsAre(EntryIs(0, 100, 7))));
}

TEST(ForEachEntryOverlappingWindow,
     VisitsMultipleContiguousEntriesWithinWindow) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  AddEntryOrFail(queue, 10, 20, 2);
  AddEntryOrFail(queue, 20, 30, 3);
  AddEntryOrFail(queue, 30, 40, 4);

  EXPECT_THAT(
      CollectEntriesOverlappingWindow(queue, 10, 30),
      IsOkAndHolds(ElementsAre(EntryIs(10, 20, 2), EntryIs(20, 30, 3))));
}

TEST(ForEachEntryOverlappingWindow,
     IncludesPartiallyOverlappingStartAndEndEntries) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  AddEntryOrFail(queue, 10, 20, 2);
  AddEntryOrFail(queue, 20, 30, 3);

  EXPECT_THAT(CollectEntriesOverlappingWindow(queue, 5, 25),
              IsOkAndHolds(ElementsAre(EntryIs(0, 10, 1), EntryIs(10, 20, 2),
                                       EntryIs(20, 30, 3))));
}

TEST(ForEachEntryOverlappingWindow, ExcludesEntriesStrictlyAfterQueryEnd) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  AddEntryOrFail(queue, 10, 20, 2);
  AddEntryOrFail(queue, 25, 35, 3);

  EXPECT_THAT(CollectEntriesOverlappingWindow(queue, 5, 15),
              IsOkAndHolds(ElementsAre(EntryIs(0, 10, 1), EntryIs(10, 20, 2))));
}

TEST(ForEachEntryOverlappingWindow, VisitsEntriesOnBothSidesOfGap) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  AddEntryOrFail(queue, 20, 30, 2);

  EXPECT_THAT(CollectEntriesOverlappingWindow(queue, 5, 25),
              IsOkAndHolds(ElementsAre(EntryIs(0, 10, 1), EntryIs(20, 30, 2))));
}

TEST(ForEachEntryOverlappingWindow,
     VisitsNoEntriesForQueryInGapOrOutsideRange) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 10, 20, 1);
  AddEntryOrFail(queue, 30, 40, 2);

  EXPECT_THAT(CollectEntriesOverlappingWindow(queue, 0, 5),
              IsOkAndHolds(IsEmpty()));
  EXPECT_THAT(CollectEntriesOverlappingWindow(queue, 0, 10),
              IsOkAndHolds(IsEmpty()));
  EXPECT_THAT(CollectEntriesOverlappingWindow(queue, 20, 30),
              IsOkAndHolds(IsEmpty()));
  EXPECT_THAT(CollectEntriesOverlappingWindow(queue, 22, 28),
              IsOkAndHolds(IsEmpty()));
  EXPECT_THAT(CollectEntriesOverlappingWindow(queue, 40, 50),
              IsOkAndHolds(IsEmpty()));
}

TEST(ForEachEntryOverlappingWindow, PropagatesVisitorErrorAndStopsIteration) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  AddEntryOrFail(queue, 10, 20, 2);
  AddEntryOrFail(queue, 20, 30, 3);
  std::vector<int> visited_values;

  const absl::Status status = queue.ForEachEntryOverlappingWindow(
      0, 30, [&](const IntEntry& entry) -> absl::Status {
        visited_values.push_back(entry.data());
        if (entry.data() == 2) {
          return absl::AbortedError("stop");
        }
        return absl::OkStatus();
      });

  EXPECT_THAT(status, StatusIs(absl::StatusCode::kAborted));
  EXPECT_THAT(visited_values, ElementsAre(1, 2));
}

TEST(AnyEntryAvailable, ReturnsFalseForEmptyQueue) {
  const ParameterBlockQueue<int> queue;

  EXPECT_FALSE(queue.AnyEntryAvailable(0));
}

TEST(AnyEntryAvailable, ReturnsTrueAtStartAndInteriorAndFalseAtEndOrGap) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 10, 20, 1);
  AddEntryOrFail(queue, 30, 40, 2);

  EXPECT_FALSE(queue.AnyEntryAvailable(9));
  EXPECT_TRUE(queue.AnyEntryAvailable(10));
  EXPECT_TRUE(queue.AnyEntryAvailable(15));
  EXPECT_FALSE(queue.AnyEntryAvailable(20));
  EXPECT_FALSE(queue.AnyEntryAvailable(25));
  EXPECT_TRUE(queue.AnyEntryAvailable(30));
}

TEST(AnyEntryAvailable, ReturnsFalseAfterEntryIsEvicted) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  AddEntryOrFail(queue, 10, 20, 2);

  queue.EvictExpiredEntries(10);

  EXPECT_FALSE(queue.AnyEntryAvailable(5));
  EXPECT_TRUE(queue.AnyEntryAvailable(10));
}

TEST(EvictExpiredEntries, LeavesEmptyQueueUnchanged) {
  ParameterBlockQueue<int> queue;

  queue.EvictExpiredEntries(100);

  EXPECT_TRUE(queue.Empty());
  EXPECT_EQ(queue.Size(), 0u);
  EXPECT_EQ(queue.FindLatestEntryEndingAtOrBefore(100), std::nullopt);
}

TEST(EvictExpiredEntries, DoesNotEvictEntriesEndingAfterCutoff) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 100, 1);

  queue.EvictExpiredEntries(50);

  EXPECT_EQ(queue.Size(), 1u);
  EXPECT_EQ(queue.FindLatestEntryEndingAtOrBefore(50), std::nullopt);
  EXPECT_THAT(queue.FindActiveEntry(50), Optional(EntryIs(0, 100, 1)));
}

TEST(EvictExpiredEntries, DoesNotEvictEntryOneTickBeforeEndBoundary) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);

  queue.EvictExpiredEntries(9);

  EXPECT_EQ(queue.Size(), 1u);
  EXPECT_EQ(queue.FindLatestEntryEndingAtOrBefore(9), std::nullopt);
  EXPECT_THAT(queue.FindActiveEntry(9), Optional(EntryIs(0, 10, 1)));
}

TEST(EvictExpiredEntries, EvictsAndRetainsEntryAtExactEndBoundary) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  AddEntryOrFail(queue, 10, 20, 2);

  queue.EvictExpiredEntries(10);

  EXPECT_EQ(queue.Size(), 1u);
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(10),
              Optional(EntryIs(0, 10, 1)));
  EXPECT_THAT(queue.FindActiveEntry(10), Optional(EntryIs(10, 20, 2)));
}

TEST(EvictExpiredEntries, EvictsMultipleEntriesAndRetainsLatestEvicted) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  AddEntryOrFail(queue, 10, 20, 2);
  AddEntryOrFail(queue, 20, 30, 3);
  AddEntryOrFail(queue, 30, 40, 4);

  queue.EvictExpiredEntries(25);

  EXPECT_EQ(queue.Size(), 2u);
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(25),
              Optional(EntryIs(10, 20, 2)));
  EXPECT_THAT(queue.FindActiveEntry(20), Optional(EntryIs(20, 30, 3)));
  EXPECT_THAT(queue.FindActiveEntry(30), Optional(EntryIs(30, 40, 4)));
}

TEST(EvictExpiredEntries, EvictsAllEntriesAndEmptiesQueue) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  AddEntryOrFail(queue, 10, 20, 2);
  AddEntryOrFail(queue, 20, 30, 3);

  queue.EvictExpiredEntries(30);

  EXPECT_TRUE(queue.Empty());
  EXPECT_EQ(queue.Size(), 0u);
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(30),
              Optional(EntryIs(20, 30, 3)));
}

TEST(EvictExpiredEntries,
     PreservesLastEvictedEntryOnRepeatEvictionWithSameOrSmallerCutoff) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  AddEntryOrFail(queue, 10, 20, 2);
  queue.EvictExpiredEntries(10);
  ASSERT_THAT(queue.FindLatestEntryEndingAtOrBefore(10),
              Optional(EntryIs(0, 10, 1)));

  queue.EvictExpiredEntries(10);
  queue.EvictExpiredEntries(5);

  EXPECT_EQ(queue.Size(), 1u);
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(10),
              Optional(EntryIs(0, 10, 1)));
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(15),
              Optional(EntryIs(0, 10, 1)));
}

TEST(EvictExpiredEntries,
     PreservesLastEvictedEntryOnRepeatEvictionWhenQueueIsEmpty) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  queue.EvictExpiredEntries(10);
  ASSERT_TRUE(queue.Empty());

  queue.EvictExpiredEntries(10);
  queue.EvictExpiredEntries(5);

  EXPECT_TRUE(queue.Empty());
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(10),
              Optional(EntryIs(0, 10, 1)));
}

TEST(FindLatestEntryEndingAtOrBefore, ReturnsNulloptForEmptyQueue) {
  const ParameterBlockQueue<int> queue;

  EXPECT_EQ(queue.FindLatestEntryEndingAtOrBefore(0), std::nullopt);
}

TEST(FindLatestEntryEndingAtOrBefore,
     ReturnsNulloptWhenAllQueuedEntriesEndAfterTimestamp) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 10, 20, 1);
  AddEntryOrFail(queue, 20, 30, 2);

  EXPECT_EQ(queue.FindLatestEntryEndingAtOrBefore(0), std::nullopt);
  EXPECT_EQ(queue.FindLatestEntryEndingAtOrBefore(10), std::nullopt);
  EXPECT_EQ(queue.FindLatestEntryEndingAtOrBefore(19), std::nullopt);
}

TEST(FindLatestEntryEndingAtOrBefore,
     ReturnsLatestQualifyingQueuedEntryAtAndAfterEndBoundaries) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  AddEntryOrFail(queue, 10, 20, 2);
  AddEntryOrFail(queue, 30, 40, 3);

  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(10),
              Optional(EntryIs(0, 10, 1)));
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(19),
              Optional(EntryIs(0, 10, 1)));
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(20),
              Optional(EntryIs(10, 20, 2)));
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(39),
              Optional(EntryIs(10, 20, 2)));
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(40),
              Optional(EntryIs(30, 40, 3)));
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(100),
              Optional(EntryIs(30, 40, 3)));
}

TEST(FindLatestEntryEndingAtOrBefore,
     ReturnsEvictedEntryAfterSingleEvictionAndPrefersNewerQueuedEntry) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  AddEntryOrFail(queue, 10, 20, 2);
  queue.EvictExpiredEntries(10);

  EXPECT_EQ(queue.FindLatestEntryEndingAtOrBefore(9), std::nullopt);
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(10),
              Optional(EntryIs(0, 10, 1)));
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(19),
              Optional(EntryIs(0, 10, 1)));
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(20),
              Optional(EntryIs(10, 20, 2)));
}

TEST(FindLatestEntryEndingAtOrBefore,
     ReturnsLatestEvictedEntryAfterMultiEntryEvictionAndPrefersQueuedEntry) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  AddEntryOrFail(queue, 10, 20, 2);
  AddEntryOrFail(queue, 20, 30, 3);
  queue.EvictExpiredEntries(25);

  EXPECT_EQ(queue.FindLatestEntryEndingAtOrBefore(19), std::nullopt);
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(20),
              Optional(EntryIs(10, 20, 2)));
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(25),
              Optional(EntryIs(10, 20, 2)));
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(30),
              Optional(EntryIs(20, 30, 3)));
}

TEST(FindLatestEntryEndingAtOrBefore,
     ReturnsLastEvictedEntryWhenQueueIsEmptyAfterFullEviction) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  queue.EvictExpiredEntries(10);
  ASSERT_TRUE(queue.Empty());

  EXPECT_EQ(queue.FindLatestEntryEndingAtOrBefore(9), std::nullopt);
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(10),
              Optional(EntryIs(0, 10, 1)));
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(100),
              Optional(EntryIs(0, 10, 1)));
}

TEST(FindLatestEntryEndingAtOrBefore,
     ReturnsLastEvictedEntryAfterFullEvictionAndSubsequentAddEntry) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  queue.EvictExpiredEntries(10);
  ASSERT_TRUE(queue.Empty());
  AddEntryOrFail(queue, 20, 30, 2);

  EXPECT_EQ(queue.FindLatestEntryEndingAtOrBefore(9), std::nullopt);
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(10),
              Optional(EntryIs(0, 10, 1)));
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(15),
              Optional(EntryIs(0, 10, 1)));
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(29),
              Optional(EntryIs(0, 10, 1)));
  EXPECT_THAT(queue.FindLatestEntryEndingAtOrBefore(30),
              Optional(EntryIs(20, 30, 2)));
}

TEST(ParameterBlockQueue, HandlesExtremeTimestampBoundaries) {
  constexpr InternalTimestamp kMinTimestamp =
      std::numeric_limits<InternalTimestamp>::min();
  constexpr InternalTimestamp kMaxTimestamp =
      std::numeric_limits<InternalTimestamp>::max();
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, kMinTimestamp, kMaxTimestamp, 99);
  absl::StatusOr<IntEntry> post_max_entry =
      IntEntry::Create(kMaxTimestamp - 1, kMaxTimestamp, 100);
  ASSERT_THAT(post_max_entry, IsOk());

  const std::optional<IntEntry> active_at_min =
      queue.FindActiveEntry(kMinTimestamp);
  const std::optional<IntEntry> active_at_max =
      queue.FindActiveEntry(kMaxTimestamp);
  const auto overlapping =
      CollectEntriesOverlappingWindow(queue, kMinTimestamp, kMaxTimestamp);
  const std::optional<IntEntry> latest_before_eviction_at_min =
      queue.FindLatestEntryEndingAtOrBefore(kMinTimestamp);
  const std::optional<IntEntry> latest_before_eviction_before_max =
      queue.FindLatestEntryEndingAtOrBefore(kMaxTimestamp - 1);
  const std::optional<IntEntry> latest_before_eviction_at_max =
      queue.FindLatestEntryEndingAtOrBefore(kMaxTimestamp);
  queue.EvictExpiredEntries(kMinTimestamp);
  const size_t size_after_min_eviction = queue.Size();
  queue.EvictExpiredEntries(kMaxTimestamp);
  const std::optional<IntEntry> latest_after_eviction_at_min =
      queue.FindLatestEntryEndingAtOrBefore(kMinTimestamp);
  const std::optional<IntEntry> latest_after_eviction_before_max =
      queue.FindLatestEntryEndingAtOrBefore(kMaxTimestamp - 1);
  const std::optional<IntEntry> latest_after_eviction_at_max =
      queue.FindLatestEntryEndingAtOrBefore(kMaxTimestamp);
  const absl::Status post_max_add = queue.AddEntry(*std::move(post_max_entry));

  EXPECT_THAT(active_at_min,
              Optional(EntryIs(kMinTimestamp, kMaxTimestamp, 99)));
  EXPECT_EQ(active_at_max, std::nullopt);
  EXPECT_THAT(
      overlapping,
      IsOkAndHolds(ElementsAre(EntryIs(kMinTimestamp, kMaxTimestamp, 99))));
  EXPECT_EQ(latest_before_eviction_at_min, std::nullopt);
  EXPECT_EQ(latest_before_eviction_before_max, std::nullopt);
  EXPECT_THAT(latest_before_eviction_at_max,
              Optional(EntryIs(kMinTimestamp, kMaxTimestamp, 99)));
  EXPECT_EQ(size_after_min_eviction, 1u);
  EXPECT_TRUE(queue.Empty());
  EXPECT_EQ(latest_after_eviction_at_min, std::nullopt);
  EXPECT_EQ(latest_after_eviction_before_max, std::nullopt);
  EXPECT_THAT(latest_after_eviction_at_max,
              Optional(EntryIs(kMinTimestamp, kMaxTimestamp, 99)));
  EXPECT_THAT(post_max_add, StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(AddEntries, AcceptsEmptyContiguousAndGappedBatches) {
  ParameterBlockQueue<int> queue;
  std::vector<IntEntry> first_batch;
  AppendEntryOrFail(first_batch, 0, 10, 1);
  AppendEntryOrFail(first_batch, 10, 20, 2);
  AppendEntryOrFail(first_batch, 30, 40, 3);
  std::vector<IntEntry> second_batch;
  AppendEntryOrFail(second_batch, 40, 50, 4);
  AppendEntryOrFail(second_batch, 50, 60, 5);

  EXPECT_THAT(queue.AddEntries({}), IsOk());
  EXPECT_TRUE(queue.Empty());
  EXPECT_THAT(queue.AddEntries(std::move(first_batch)), IsOk());
  EXPECT_THAT(queue.AddEntries(std::move(second_batch)), IsOk());

  EXPECT_EQ(queue.Size(), 5u);
  EXPECT_THAT(CollectEntriesOverlappingWindow(queue, 0, 60),
              IsOkAndHolds(ElementsAre(EntryIs(0, 10, 1), EntryIs(10, 20, 2),
                                       EntryIs(30, 40, 3), EntryIs(40, 50, 4),
                                       EntryIs(50, 60, 5))));
}

TEST(AddEntries, RejectsOverlappingAndIntraBatchOutOfOrderAtomically) {
  ParameterBlockQueue<int> queue;
  AddEntryOrFail(queue, 0, 10, 1);
  AddEntryOrFail(queue, 10, 20, 2);
  std::vector<IntEntry> overlaps_existing;
  AppendEntryOrFail(overlaps_existing, 19, 25, 3);
  AppendEntryOrFail(overlaps_existing, 25, 30, 4);
  std::vector<IntEntry> intra_batch_overlap;
  AppendEntryOrFail(intra_batch_overlap, 20, 30, 5);
  AppendEntryOrFail(intra_batch_overlap, 29, 40, 6);

  EXPECT_THAT(queue.AddEntries(std::move(overlaps_existing)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(queue.AddEntries(std::move(intra_batch_overlap)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_EQ(queue.Size(), 2u);
  EXPECT_EQ(queue.FindActiveEntry(20), std::nullopt);

  queue.EvictExpiredEntries(20);
  ASSERT_TRUE(queue.Empty());
  std::vector<IntEntry> overlaps_evicted;
  AppendEntryOrFail(overlaps_evicted, 19, 25, 7);

  EXPECT_THAT(queue.AddEntries(std::move(overlaps_evicted)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_TRUE(queue.Empty());
}

TEST(AddEntries, EnforcesBatchCapacityAtomically) {
  constexpr InternalTimestamp kFillCount =
      static_cast<InternalTimestamp>(kMaxParameterBlockQueueEntries) - 2;
  ParameterBlockQueue<int> queue;
  for (InternalTimestamp i = 0; i < kFillCount; ++i) {
    AddEntryOrFail(queue, i, i + 1, static_cast<int>(i));
  }
  std::vector<IntEntry> overlapping_overflow_batch;
  std::vector<IntEntry> overflow_batch;
  for (InternalTimestamp i = 0; i < 3; ++i) {
    AppendEntryOrFail(overlapping_overflow_batch, kFillCount - 1 + i,
                      kFillCount + i, static_cast<int>(i));
    AppendEntryOrFail(overflow_batch, kFillCount + i, kFillCount + 1 + i,
                      static_cast<int>(i));
  }
  std::vector<IntEntry> exact_fit_batch;
  for (InternalTimestamp i = 0; i < 2; ++i) {
    AppendEntryOrFail(exact_fit_batch, kFillCount + i, kFillCount + 1 + i,
                      static_cast<int>(i));
  }

  EXPECT_THAT(queue.AddEntries(std::move(overlapping_overflow_batch)),
              StatusIs(absl::StatusCode::kResourceExhausted));
  EXPECT_THAT(queue.AddEntries(std::move(overflow_batch)),
              StatusIs(absl::StatusCode::kResourceExhausted));
  EXPECT_EQ(queue.Size(), kMaxParameterBlockQueueEntries - 2);
  EXPECT_EQ(queue.FindActiveEntry(kFillCount), std::nullopt);

  EXPECT_THAT(queue.AddEntries(std::move(exact_fit_batch)), IsOk());
  EXPECT_EQ(queue.Size(), kMaxParameterBlockQueueEntries);
}

}  // namespace
}  // namespace iamf_tools
