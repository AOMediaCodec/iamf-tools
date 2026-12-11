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

#ifndef CLI_MIX_GAIN_STATE_TRACKER_H_
#define CLI_MIX_GAIN_STATE_TRACKER_H_

#include <cstdint>
#include <optional>
#include <vector>

#include "absl/status/status.h"
#include "iamf/cli/parameter_block_queue.h"
#include "iamf/cli/parameter_block_with_data.h"
#include "iamf/common/q_format_or_floating_point.h"
#include "iamf/obu/mix_gain_parameter_data.h"
#include "iamf/obu/param_definitions/mix_gain_param_definition.h"
#include "iamf/obu/types.h"

namespace iamf_tools {

/*!\brief Tracks timestamped mix gain parameter blocks and resolved segments.
 *
 * Stores validated mix gain subblocks in chronological order via
 * `ParameterBlockQueue<MixGainParameterData>`, eagerly resolves
 * `AnimationType::kInterLinear` and `AnimationType::kInterBezier` subblocks
 * into explicit `AnimationType::kLinear` and `AnimationType::kBezier` curves
 * during `AddBlock()`, and populates uncut `MixGainSegment` sequences starting
 * in requested timestamp ranges. Per the IAMF specification, all gaps (before,
 * between, or after parameter blocks) fall back to `default_mix_gain_` and are
 * emitted as `AnimationType::kStep` segments with that default gain.
 */
class MixGainStateTracker {
 public:
  /*!\brief Single contiguous mix gain segment covering a timestamp interval.
   *
   * `mix_gain_parameter_data` is always an explicit curve
   * (`AnimationType::kStep`, `AnimationType::kLinear`, or
   * `AnimationType::kBezier`, never `AnimationType::kInterLinear` or
   * `AnimationType::kInterBezier`). Gaps are emitted directly as
   * `AnimationType::kStep` segments with the tracker's `default_mix_gain_`.
   */
  struct MixGainSegment {
    uint32_t duration = 0;
    MixGainParameterData mix_gain_parameter_data;
  };

  /*!\brief Makes tracker for the given mix gain parameter definition.
   *
   * \param param_definition Mix gain parameter definition associated with this
   *        tracker.
   * \return Tracker initialized with no queued blocks.
   */
  static MixGainStateTracker Make(
      const MixGainParamDefinition& param_definition);

  /*!\brief Validates, resolves, and enqueues subblocks from a mix gain block.
   *
   * Eagerly resolves `AnimationType::kInterLinear` and
   * `AnimationType::kInterBezier` subblocks into explicit
   * `AnimationType::kLinear` and `AnimationType::kBezier` curves using the
   * immediately preceding contiguous subblock's end gain (from an earlier
   * subblock in the same block, a queued entry, or the latest evicted entry),
   * or `default_mix_gain_` at stream start or after a gap.
   *
   * Validation and chronological ordering checks run completely before
   * mutating internal state; if `absl::ResourceExhaustedError` is returned on a
   * multi-subblock block, earlier subblocks from `block` may already have been
   * enqueued.
   *
   * \param block Parameter block and its `[start_timestamp, end_timestamp)`
   *        coverage interval.
   * \return `absl::OkStatus()` on success, `absl::InvalidArgumentError` if
   *         `block` is malformed, mismatches the parameter ID, or violates
   *         chronological ordering, or `absl::ResourceExhaustedError` if queue
   *         capacity would be exceeded.
   */
  absl::Status AddBlock(const ParameterBlockWithData& block);

  /*!\brief Populates mix gain segments starting in `[start_timestamp,
   * end_timestamp)`.
   *
   * Clears `output_segments` on entry, then emits every queued subblock whose
   * start timestamp falls in `[start_timestamp, end_timestamp)` uncut with its
   * full subblock duration (so the final segment may extend past
   * `end_timestamp`, e.g., for multi-frame blocks), together with synthesized
   * `AnimationType::kStep` segments populated with `default_mix_gain_` for any
   * uncovered gaps starting in `[start_timestamp, end_timestamp)`. Callers can
   * reuse the same `output_segments` buffer across calls to avoid per-frame
   * heap allocations in steady state.
   *
   * If a queued subblock started before `start_timestamp` and still straddles
   * `start_timestamp` (`entry.start < start_timestamp < entry.end`), it is
   * treated as already emitted uncut in an earlier window and skipped (resuming
   * at `entry.end`), provided `AdvanceTo(start_timestamp)` has been called. If
   * that earlier-starting subblock covers the entire
   * `[start_timestamp, end_timestamp)` window, leaves `output_segments` empty.
   *
   * \param start_timestamp Inclusive start timestamp of the query window (e.g.,
   *        audio frame start). Must not precede the latest `AdvanceTo()`
   *        cutoff.
   * \param end_timestamp Exclusive end timestamp of the query window (e.g.,
   *        audio frame end).
   * \param output_segments Output vector cleared on entry (and on error) and
   *        populated with ordered segments starting in `[start_timestamp,
   *        end_timestamp)` on success.
   * \return `absl::OkStatus()` on success, or `absl::InvalidArgumentError` if
   *         `start_timestamp >= end_timestamp`, if `start_timestamp` precedes
   *         the latest `AdvanceTo()` cutoff, if `start_timestamp` falls
   *         strictly inside a queued subblock without
   *         `AdvanceTo(start_timestamp)` having been called, or if any gap
   *         duration exceeds `uint32_t`.
   */
  absl::Status GetSegmentsStartingIn(
      InternalTimestamp start_timestamp, InternalTimestamp end_timestamp,
      std::vector<MixGainSegment>& output_segments) const;

  /*!\brief Evicts entries ending at or before `cutoff_timestamp`.
   *
   * Retains the chronologically latest evicted entry internally in the queue so
   * monotonicity checks and contiguous `AnimationType::kInterLinear` /
   * `AnimationType::kInterBezier` resolution continue working across eviction
   * boundaries, and records the high-water `cutoff_timestamp` so subsequent
   * `GetSegmentsStartingIn()` calls can verify frame progression across
   * straddling subblocks and reject queries into already-evicted timestamps.
   * Calling `AdvanceTo()` with a timestamp earlier than a previous cutoff is a
   * no-op.
   *
   * \param cutoff_timestamp Timestamp threshold; entries with
   *        `end_timestamp <= cutoff_timestamp` are evicted.
   */
  void AdvanceTo(InternalTimestamp cutoff_timestamp);

 private:
  MixGainStateTracker(DecodedUleb128 parameter_id,
                      QFormatOrFloatingPoint default_mix_gain);

  DecodedUleb128 parameter_id_;
  QFormatOrFloatingPoint default_mix_gain_;
  ParameterBlockQueue<MixGainParameterData> queue_;
  std::optional<InternalTimestamp> advanced_to_timestamp_;
};

}  // namespace iamf_tools

#endif  // CLI_MIX_GAIN_STATE_TRACKER_H_
