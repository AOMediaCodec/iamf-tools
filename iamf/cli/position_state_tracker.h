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

#ifndef CLI_POSITION_STATE_TRACKER_H_
#define CLI_POSITION_STATE_TRACKER_H_

#include <cstdint>
#include <optional>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "iamf/cli/parameter_block_queue.h"
#include "iamf/cli/parameter_block_with_data.h"
#include "iamf/cli/resolved_position_data.h"
#include "iamf/obu/param_definitions/param_definition_base.h"
#include "iamf/obu/rendering_config.h"
#include "iamf/obu/types.h"

namespace iamf_tools {

/*!\brief Tracks timestamped object position parameter blocks and segments.
 *
 * Stores validated object position subblocks in chronological order via
 * `ParameterBlockQueue<ResolvedPositionData>`, eagerly resolves
 * `AnimationType::kInterLinear` and `AnimationType::kInterBezier` subblocks
 * into explicit `AnimationType::kLinear` and `AnimationType::kBezier` curves
 * during `AddBlock()`, and populates uncut `PositionSegment` sequences starting
 * in requested timestamp ranges. Per the IAMF specification, all gaps (before,
 * between, or after parameter blocks) fall back to `default_position_` and are
 * emitted as `AnimationType::kStep` segments with that default position data.
 */
class PositionStateTracker {
 public:
  /*!\brief Single contiguous position segment covering a timestamp interval.
   *
   * `position_data` guarantees explicit curves (`AnimationType::kStep`,
   * `AnimationType::kLinear`, or `AnimationType::kBezier` for Cartesian; never
   * `AnimationType::kInterLinear` or `AnimationType::kInterBezier`) matching
   * the tracker's coordinate system, bit depth, and object count. Gaps are
   * emitted directly as `AnimationType::kStep` segments with the tracker's
   * `default_position_`.
   */
  struct PositionSegment {
    uint32_t duration = 0;
    ResolvedPositionData position_data;
  };

  /*!\brief Creates tracker for the given position parameter definition.
   *
   * Validates default position coordinates (IAMF polar bounds for polar
   * parameter definitions; Cartesian defaults are valid by type).
   *
   * \param param_definition Position parameter definition associated with this
   *        tracker.
   * \return Tracker initialized with no queued blocks, or
   *         `absl::InvalidArgumentError` if default polar coordinates are out
   *         of IAMF bounds.
   */
  static absl::StatusOr<PositionStateTracker> Create(
      const PositionParamVariant& param_definition);

  /*!\brief Validates, resolves, and enqueues subblocks from a position block.
   *
   * Eagerly resolves `AnimationType::kInterLinear` (polar and Cartesian) and
   * `AnimationType::kInterBezier` (Cartesian) subblocks into explicit
   * `AnimationType::kLinear` and `AnimationType::kBezier` curves using the
   * immediately preceding contiguous subblock's end position(s) (from an
   * earlier subblock in the same block, a queued entry, or the latest evicted
   * entry), or `default_position_` at stream start or after a gap.
   *
   * Validation and queue capacity checks run completely before mutating
   * internal state; if this method returns an error, no subblocks from `block`
   * are added.
   *
   * \param block Parameter block and its `[start_timestamp, end_timestamp)`
   *        coverage interval.
   * \return `absl::OkStatus()` on success, `absl::InvalidArgumentError` if
   *         `block` is malformed, mismatches the parameter ID or parameter
   *         definition type, or violates chronological ordering, or
   *         `absl::ResourceExhaustedError` if queue capacity would be exceeded.
   */
  absl::Status AddBlock(const ParameterBlockWithData& block);

  /*!\brief Populates position segments starting in `[start_timestamp,
   * end_timestamp)`.
   *
   * Clears `output_segments` on entry, then emits every queued subblock whose
   * start timestamp falls in `[start_timestamp, end_timestamp)` uncut with its
   * full subblock duration (so the final segment may extend past
   * `end_timestamp`, e.g., for multi-frame blocks), together with synthesized
   * `AnimationType::kStep` segments populated with `default_position_` for any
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
  absl::Status FindSegmentsStartingIn(
      InternalTimestamp start_timestamp, InternalTimestamp end_timestamp,
      std::vector<PositionSegment>& output_segments) const;

  /*!\brief Evicts entries ending at or before `cutoff_timestamp`.
   *
   * Retains the chronologically latest evicted entry internally in the queue so
   * monotonicity checks and contiguous `AnimationType::kInterLinear` /
   * `AnimationType::kInterBezier` resolution continue working across eviction
   * boundaries, and records the high-water `cutoff_timestamp` so subsequent
   * `FindSegmentsStartingIn()` calls can verify frame progression across
   * straddling subblocks and reject queries into already-evicted timestamps.
   * Calling `AdvanceTo()` with a timestamp earlier than a previous cutoff is a
   * no-op.
   *
   * \param cutoff_timestamp Timestamp threshold; entries with
   *        `end_timestamp <= cutoff_timestamp` are evicted.
   */
  void AdvanceTo(InternalTimestamp cutoff_timestamp);

 private:
  PositionStateTracker(
      DecodedUleb128 parameter_id,
      ParamDefinition::ParameterDefinitionType param_definition_type,
      ResolvedPositionData default_position);

  DecodedUleb128 parameter_id_;
  ParamDefinition::ParameterDefinitionType param_definition_type_;
  ResolvedPositionData default_position_;
  ParameterBlockQueue<ResolvedPositionData> queue_;
  std::optional<InternalTimestamp> advanced_to_timestamp_;
};

}  // namespace iamf_tools

#endif  // CLI_POSITION_STATE_TRACKER_H_
