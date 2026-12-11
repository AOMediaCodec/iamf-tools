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

#ifndef CLI_PARAMETER_BLOCK_QUEUE_H_
#define CLI_PARAMETER_BLOCK_QUEUE_H_

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <optional>
#include <utility>
#include <vector>

#include "absl/functional/function_ref.h"
#include "absl/status/status.h"
#include "absl/status/status_macros.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "iamf/obu/types.h"

namespace iamf_tools {

// TODO(b/592770071): Investigate whether it is worth restricting this limit
// further (and reconsidering front `erase()` if kept large).
/*!\brief Maximum number of queued entries to bound memory usage.
 *
 * Matches the parser's `SubblockSchedule::kMaxNumSubblocks` limit (192000) so
 * any single parsed parameter block can be enqueued while still preventing
 * unbounded memory growth on untrusted bitstreams.
 */
inline constexpr size_t kMaxParameterBlockQueueEntries = 192000;

/*!\brief Chronological queue of timestamped parameter entries.
 *
 * Stores non-overlapping entries covering half-open `[start_timestamp,
 * end_timestamp)` intervals in increasing timestamp order, bounded to at most
 * `kMaxParameterBlockQueueEntries` queued entries at a time.
 * Parameter-specific policy (such as curve interpolation, default values, and
 * fallback rules) belongs in the owning tracker rather than in this queue.
 *
 * \tparam T Value-typed payload stored for each timestamp interval.
 */
template <typename T>
class ParameterBlockQueue {
 public:
  /*!\brief Single immutable timestamped entry stored in the queue.
   *
   * Enforces the invariant `start_timestamp() < end_timestamp()`.
   */
  class Entry {
   public:
    /*!\brief Creates a validated timestamped entry.
     *
     * \param start_timestamp Inclusive start timestamp of the entry.
     * \param end_timestamp Exclusive end timestamp of the entry.
     * \param data Payload associated with `[start_timestamp, end_timestamp)`.
     * \return Validated `Entry` on success, or `absl::InvalidArgumentError` if
     *         `start_timestamp >= end_timestamp`.
     */
    static absl::StatusOr<Entry> Create(InternalTimestamp start_timestamp,
                                        InternalTimestamp end_timestamp,
                                        T data) {
      if (start_timestamp >= end_timestamp) {
        return absl::InvalidArgumentError(
            absl::StrCat("Entry start_timestamp (", start_timestamp,
                         ") must be strictly less than end_timestamp (",
                         end_timestamp, ")."));
      }
      return Entry(start_timestamp, end_timestamp, std::move(data));
    }

    /*!\brief Returns inclusive start timestamp of the entry. */
    InternalTimestamp start_timestamp() const { return start_timestamp_; }

    /*!\brief Returns exclusive end timestamp of the entry. */
    InternalTimestamp end_timestamp() const { return end_timestamp_; }

    /*!\brief Returns const reference to the entry payload. */
    const T& data() const { return data_; }

   private:
    Entry(InternalTimestamp start_timestamp, InternalTimestamp end_timestamp,
          T data)
        : start_timestamp_(start_timestamp),
          end_timestamp_(end_timestamp),
          data_(std::move(data)) {}

    InternalTimestamp start_timestamp_;
    InternalTimestamp end_timestamp_;
    T data_;
  };

  /*!\brief Constructs empty queue. */
  ParameterBlockQueue() = default;

  /*!\brief Appends validated timestamped entry to the queue.
   *
   * Entries must not overlap or precede previously added entries
   * (`entry.start_timestamp() >= last_entry.end_timestamp()`), and the queue
   * must have fewer than `kMaxParameterBlockQueueEntries` queued entries.
   *
   * \param entry Validated timestamped entry to append.
   * \return `absl::OkStatus()` on success, `absl::InvalidArgumentError` if the
   *         entry overlaps or precedes a previously added entry, or
   *         `absl::ResourceExhaustedError` if the queue is already at
   *         `kMaxParameterBlockQueueEntries` capacity.
   */
  absl::Status AddEntry(Entry entry) {
    const std::optional<InternalTimestamp> last_end_timestamp =
        GetLastEndTimestamp();
    if (last_end_timestamp.has_value() &&
        entry.start_timestamp() < *last_end_timestamp) {
      return absl::InvalidArgumentError(
          absl::StrCat("Entry start_timestamp (", entry.start_timestamp(),
                       ") overlaps or precedes previous end_timestamp (",
                       *last_end_timestamp, ")."));
    }

    if (entries_.size() >= kMaxParameterBlockQueueEntries) {
      return absl::ResourceExhaustedError(
          absl::StrCat("ParameterBlockQueue capacity (",
                       kMaxParameterBlockQueueEntries, ") exceeded."));
    }

    entries_.push_back(std::move(entry));
    return absl::OkStatus();
  }

  /*!\brief Atomically appends validated timestamped entries to the queue.
   *
   * Entries must be chronologically ordered without overlap both relative to
   * previously added entries (`entries[0].start_timestamp() >=
   * last_entry.end_timestamp()`) and within `entries`
   * (`entries[i].start_timestamp() >= entries[i - 1].end_timestamp()`), and
   * the total queued count must not exceed `kMaxParameterBlockQueueEntries`.
   * On any error, no entries are appended.
   *
   * \param entries Validated timestamped entries to append atomically.
   * \return `absl::OkStatus()` on success, `absl::ResourceExhaustedError` if
   *         appending `entries` would exceed `kMaxParameterBlockQueueEntries`,
   *         or `absl::InvalidArgumentError` if any entry overlaps or precedes a
   *         prior entry.
   */
  absl::Status AddEntries(std::vector<Entry> entries) {
    const size_t remaining_capacity =
        kMaxParameterBlockQueueEntries - entries_.size();
    if (entries.size() > remaining_capacity) {
      return absl::ResourceExhaustedError(
          absl::StrCat("Adding ", entries.size(),
                       " entries would exceed ParameterBlockQueue capacity (",
                       kMaxParameterBlockQueueEntries,
                       "; current size: ", entries_.size(), ")."));
    }

    std::optional<InternalTimestamp> last_end_timestamp = GetLastEndTimestamp();
    for (const Entry& entry : entries) {
      if (last_end_timestamp.has_value() &&
          entry.start_timestamp() < *last_end_timestamp) {
        return absl::InvalidArgumentError(
            absl::StrCat("Entry start_timestamp (", entry.start_timestamp(),
                         ") overlaps or precedes previous end_timestamp (",
                         *last_end_timestamp, ")."));
      }
      last_end_timestamp = entry.end_timestamp();
    }

    entries_.insert(entries_.end(), std::make_move_iterator(entries.begin()),
                    std::make_move_iterator(entries.end()));
    return absl::OkStatus();
  }

  /*!\brief Evicts expired entries from the front of the queue.
   *
   * Removes every entry satisfying `entry.end_timestamp() <= cutoff_timestamp`
   * from the front of the queue while retaining the chronologically latest
   * evicted entry internally for monotonicity checks and
   * `FindLatestEntryEndingAtOrBefore()` lookups.
   *
   * \param cutoff_timestamp Timestamp threshold; entries with
   *        `end_timestamp() <= cutoff_timestamp` are evicted.
   */
  void EvictExpiredEntries(InternalTimestamp cutoff_timestamp) {
    const ConstIterator first_unexpired =
        FindFirstEntryEndingAfter(cutoff_timestamp);
    if (first_unexpired == entries_.cbegin()) {
      return;
    }
    const size_t evicted_count =
        static_cast<size_t>(std::distance(entries_.cbegin(), first_unexpired));
    last_evicted_entry_.emplace(std::move(entries_[evicted_count - 1]));
    entries_.erase(entries_.cbegin(), first_unexpired);
  }

  /*!\brief Finds active entry covering `target_timestamp`.
   *
   * \param target_timestamp Timestamp to query (`start_timestamp() <=
   *        target_timestamp < end_timestamp()`).
   * \return Copy of matching entry on success, or `std::nullopt` if no queued
   *         entry covers `target_timestamp`.
   */
  std::optional<Entry> FindActiveEntry(
      InternalTimestamp target_timestamp) const {
    const ConstIterator it = FindFirstEntryEndingAfter(target_timestamp);
    if (it == entries_.end() || it->start_timestamp() > target_timestamp) {
      return std::nullopt;
    }
    return *it;
  }

  /*!\brief Visits all entries overlapping `[start_timestamp, end_timestamp)`.
   *
   * Invokes `visitor` once per overlapping entry in chronological order without
   * allocating or copying. Stops early and returns the error if `visitor`
   * returns a non-OK status.
   *
   * \param start_timestamp Inclusive start of the query interval.
   * \param end_timestamp Exclusive end of the query interval.
   * \param visitor Callback invoked for each overlapping entry. Must not mutate
   *        this queue.
   * \return `absl::OkStatus()` on success, `absl::InvalidArgumentError` if
   *         `start_timestamp >= end_timestamp`, or the first non-OK status
   *         returned by `visitor`.
   */
  absl::Status ForEachEntryOverlappingWindow(
      InternalTimestamp start_timestamp, InternalTimestamp end_timestamp,
      absl::FunctionRef<absl::Status(const Entry&)> visitor) const {
    if (start_timestamp >= end_timestamp) {
      return absl::InvalidArgumentError(absl::StrCat(
          "Query start_timestamp (", start_timestamp,
          ") must be strictly less than end_timestamp (", end_timestamp, ")."));
    }

    for (ConstIterator it = FindFirstEntryEndingAfter(start_timestamp);
         it != entries_.end() && it->start_timestamp() < end_timestamp; ++it) {
      ABSL_RETURN_IF_ERROR(visitor(*it));
    }
    return absl::OkStatus();
  }

  /*!\brief Finds latest entry ending at or before `timestamp`.
   *
   * Searches currently queued entries first, then falls back to the latest
   * evicted entry if its `end_timestamp() <= timestamp`.
   *
   * \param timestamp Inclusive upper bound on `entry.end_timestamp()`.
   * \return Copy of chronologically latest entry satisfying
   *         `entry.end_timestamp() <= timestamp`, or `std::nullopt` if no
   *         queued or retained evicted entry ends at or before `timestamp`.
   */
  std::optional<Entry> FindLatestEntryEndingAtOrBefore(
      InternalTimestamp timestamp) const {
    const ConstIterator it = FindFirstEntryEndingAfter(timestamp);
    if (it != entries_.begin()) {
      return *std::prev(it);
    }
    if (last_evicted_entry_.has_value() &&
        last_evicted_entry_->end_timestamp() <= timestamp) {
      return last_evicted_entry_;
    }
    return std::nullopt;
  }

  /*!\brief Returns true if a queued entry covers `target_timestamp`.
   *
   * \param target_timestamp Timestamp to check.
   * \return `true` if an entry satisfies `start_timestamp() <= target_timestamp
   *         < end_timestamp()`; `false` otherwise.
   */
  bool AnyEntryAvailable(InternalTimestamp target_timestamp) const {
    const ConstIterator it = FindFirstEntryEndingAfter(target_timestamp);
    return it != entries_.end() && it->start_timestamp() <= target_timestamp;
  }

  /*!\brief Returns true if no entries are currently queued. */
  bool Empty() const { return entries_.empty(); }

  /*!\brief Returns number of entries currently queued. */
  size_t Size() const { return entries_.size(); }

 private:
  using ConstIterator = typename std::vector<Entry>::const_iterator;

  std::optional<InternalTimestamp> GetLastEndTimestamp() const {
    if (!entries_.empty()) {
      return entries_.back().end_timestamp();
    }
    if (last_evicted_entry_.has_value()) {
      return last_evicted_entry_->end_timestamp();
    }
    return std::nullopt;
  }

  ConstIterator FindFirstEntryEndingAfter(InternalTimestamp timestamp) const {
    return std::upper_bound(
        entries_.begin(), entries_.end(), timestamp,
        [](InternalTimestamp query_timestamp, const Entry& entry) {
          return query_timestamp < entry.end_timestamp();
        });
  }

  std::vector<Entry> entries_;
  // Retains the chronologically latest evicted entry so monotonicity checks and
  // `FindLatestEntryEndingAtOrBefore()` lookups work seamlessly after eviction.
  std::optional<Entry> last_evicted_entry_;
};

}  // namespace iamf_tools

#endif  // CLI_PARAMETER_BLOCK_QUEUE_H_
