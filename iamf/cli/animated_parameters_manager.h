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

#ifndef CLI_ANIMATED_PARAMETERS_MANAGER_H_
#define CLI_ANIMATED_PARAMETERS_MANAGER_H_

#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "iamf/cli/mix_gain_state_tracker.h"
#include "iamf/cli/parameter_block_with_data.h"
#include "iamf/cli/position_state_tracker.h"
#include "iamf/obu/param_definitions/param_definition_variant.h"
#include "iamf/obu/types.h"

namespace iamf_tools {

/*!\brief Manages animated mix gain and object position parameter trackers.
 *
 * Routes incoming parameter blocks by parameter ID to per-parameter
 * `MixGainStateTracker` and `PositionStateTracker` instances, queries resolved
 * segments starting in requested timestamp ranges, and advances eviction
 * cutoffs across all registered animated parameters. Non-animated parameter
 * definitions are ignored at construction.
 */
class AnimatedParametersManager {
 public:
  /*!\brief Creates manager from descriptor parameter definitions.
   *
   * Registers `MixGainStateTracker` for each `MixGainParamDefinition` and
   * `PositionStateTracker` for each position definition
   * (`PolarParamDefinition`, `Cart8ParamDefinition`, `Cart16ParamDefinition`,
   * `DualPolarParamDefinition`, `DualCart8ParamDefinition`,
   * `DualCart16ParamDefinition`). Ignores non-animated definitions
   * (`DemixingParamDefinition`, `ReconGainParamDefinition`,
   * `MomentaryLoudnessParamDefinition`, `ExtendedParamDefinition`).
   *
   * \param param_definitions Map from parameter ID to parameter definition
   *        variant.
   * \return Manager initialized with trackers for all animated parameter
   *         definitions, or `absl::InvalidArgumentError` if any map key
   *         mismatches its definition's `GetParameterId()` or if any position
   *         parameter definition fails validation.
   */
  static absl::StatusOr<AnimatedParametersManager> Create(
      const absl::flat_hash_map<DecodedUleb128, ParamDefinitionVariant>&
          param_definitions);

  /*!\brief Checks whether `parameter_id` is a registered animated parameter.
   *
   * \param parameter_id Parameter ID to check.
   * \return `true` if `parameter_id` is registered as a mix gain or position
   *         parameter, `false` otherwise.
   */
  bool Contains(DecodedUleb128 parameter_id) const;

  /*!\brief Routes and adds parameter block to its registered tracker.
   *
   * Validates `parameter_block.obu` is non-null and routes `parameter_block` to
   * the tracker matching `parameter_block.obu->parameter_id_`.
   *
   * \param parameter_block Parameter block and its `[start_timestamp,
   *        end_timestamp)` coverage interval.
   * \return `absl::OkStatus()` on success, `absl::InvalidArgumentError` if
   *         `parameter_block.obu` is null or the target tracker rejects the
   *         block, `absl::NotFoundError` if the parameter ID is not registered,
   *         or `absl::ResourceExhaustedError` if queue capacity would be
   *         exceeded.
   */
  absl::Status AddParameterBlock(const ParameterBlockWithData& parameter_block);

  /*!\brief Populates mix gain segments starting in `[start_timestamp,
   * end_timestamp)`.
   *
   * Clears `output_segments` on entry and on error, looks up the mix gain
   * tracker for `parameter_id`, and delegates to
   * `MixGainStateTracker::GetSegmentsStartingIn()`.
   *
   * \param parameter_id Registered mix gain parameter ID.
   * \param start_timestamp Inclusive start timestamp of the query window.
   * \param end_timestamp Exclusive end timestamp of the query window.
   * \param output_segments Output vector cleared on entry and on error, and
   *        populated with ordered mix gain segments starting in
   *        `[start_timestamp, end_timestamp)` on success.
   * \return `absl::OkStatus()` on success, `absl::NotFoundError` if
   *         `parameter_id` is not a registered mix gain parameter, or errors
   *         propagated from `MixGainStateTracker::GetSegmentsStartingIn()`.
   */
  absl::Status FindMixGainSegmentsStartingIn(
      DecodedUleb128 parameter_id, InternalTimestamp start_timestamp,
      InternalTimestamp end_timestamp,
      std::vector<MixGainStateTracker::MixGainSegment>& output_segments) const;

  /*!\brief Populates position segments starting in `[start_timestamp,
   * end_timestamp)`.
   *
   * Clears `output_segments` on entry and on error, looks up the position
   * tracker for `parameter_id`, and delegates to
   * `PositionStateTracker::FindSegmentsStartingIn()`.
   *
   * \param parameter_id Registered position parameter ID.
   * \param start_timestamp Inclusive start timestamp of the query window.
   * \param end_timestamp Exclusive end timestamp of the query window.
   * \param output_segments Output vector cleared on entry and on error, and
   *        populated with ordered position segments starting in
   *        `[start_timestamp, end_timestamp)` on success.
   * \return `absl::OkStatus()` on success, `absl::NotFoundError` if
   *         `parameter_id` is not a registered position parameter, or errors
   *         propagated from `PositionStateTracker::FindSegmentsStartingIn()`.
   */
  absl::Status FindPositionSegmentsStartingIn(
      DecodedUleb128 parameter_id, InternalTimestamp start_timestamp,
      InternalTimestamp end_timestamp,
      std::vector<PositionStateTracker::PositionSegment>& output_segments)
      const;

  /*!\brief Evicts entries ending at or before `cutoff_timestamp`.
   *
   * Advances eviction cutoffs across all registered mix gain and position
   * trackers.
   *
   * \param cutoff_timestamp Timestamp threshold; entries with
   *        `end_timestamp <= cutoff_timestamp` are evicted.
   */
  void AdvanceTo(InternalTimestamp cutoff_timestamp);

 private:
  AnimatedParametersManager(
      absl::flat_hash_map<DecodedUleb128, MixGainStateTracker>
          mix_gain_trackers,
      absl::flat_hash_map<DecodedUleb128, PositionStateTracker>
          position_trackers);

  absl::flat_hash_map<DecodedUleb128, MixGainStateTracker> mix_gain_trackers_;
  absl::flat_hash_map<DecodedUleb128, PositionStateTracker> position_trackers_;
};

}  // namespace iamf_tools

#endif  // CLI_ANIMATED_PARAMETERS_MANAGER_H_
