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
#include "iamf/cli/animated_parameters_manager.h"

#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/status/status_macros.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "iamf/cli/mix_gain_state_tracker.h"
#include "iamf/cli/parameter_block_with_data.h"
#include "iamf/cli/position_state_tracker.h"
#include "iamf/common/utils/validation_utils.h"
#include "iamf/obu/param_definitions/cart16_param_definition.h"
#include "iamf/obu/param_definitions/cart8_param_definition.h"
#include "iamf/obu/param_definitions/demixing_param_definition.h"
#include "iamf/obu/param_definitions/dual_cart16_param_definition.h"
#include "iamf/obu/param_definitions/dual_cart8_param_definition.h"
#include "iamf/obu/param_definitions/dual_polar_param_definition.h"
#include "iamf/obu/param_definitions/extended_param_definition.h"
#include "iamf/obu/param_definitions/mix_gain_param_definition.h"
#include "iamf/obu/param_definitions/momentary_loudness_param_definition.h"
#include "iamf/obu/param_definitions/param_definition_variant.h"
#include "iamf/obu/param_definitions/polar_param_definition.h"
#include "iamf/obu/param_definitions/recon_gain_param_definition.h"
#include "iamf/obu/parameter_block.h"
#include "iamf/obu/types.h"

namespace iamf_tools {

AnimatedParametersManager::AnimatedParametersManager(
    absl::flat_hash_map<DecodedUleb128, MixGainStateTracker> mix_gain_trackers,
    absl::flat_hash_map<DecodedUleb128, PositionStateTracker> position_trackers)
    : mix_gain_trackers_(std::move(mix_gain_trackers)),
      position_trackers_(std::move(position_trackers)) {}

absl::StatusOr<AnimatedParametersManager> AnimatedParametersManager::Create(
    const absl::flat_hash_map<DecodedUleb128, ParamDefinitionVariant>&
        param_definitions) {
  absl::flat_hash_map<DecodedUleb128, MixGainStateTracker> mix_gain_trackers;
  absl::flat_hash_map<DecodedUleb128, PositionStateTracker> position_trackers;
  for (const auto& [id, variant] : param_definitions) {
    ABSL_RETURN_IF_ERROR(std::visit(
        [&](const auto& def) -> absl::Status {
          using T = std::decay_t<decltype(def)>;
          ABSL_RETURN_IF_ERROR(
              ValidateEqual(id, def.GetParameterId(), "parameter_id"));
          if constexpr (std::is_same_v<T, MixGainParamDefinition>) {
            mix_gain_trackers.emplace(id, MixGainStateTracker::Make(def));
          } else if constexpr (std::is_same_v<T, PolarParamDefinition> ||
                               std::is_same_v<T, Cart8ParamDefinition> ||
                               std::is_same_v<T, Cart16ParamDefinition> ||
                               std::is_same_v<T, DualPolarParamDefinition> ||
                               std::is_same_v<T, DualCart8ParamDefinition> ||
                               std::is_same_v<T, DualCart16ParamDefinition>) {
            ABSL_ASSIGN_OR_RETURN(PositionStateTracker tracker,
                                  PositionStateTracker::Create(def));
            position_trackers.emplace(id, std::move(tracker));
          } else {
            static_assert(std::is_same_v<T, DemixingParamDefinition> ||
                          std::is_same_v<T, ReconGainParamDefinition> ||
                          std::is_same_v<T, MomentaryLoudnessParamDefinition> ||
                          std::is_same_v<T, ExtendedParamDefinition>);
          }
          return absl::OkStatus();
        },
        variant));
  }
  return AnimatedParametersManager(std::move(mix_gain_trackers),
                                   std::move(position_trackers));
}

bool AnimatedParametersManager::Contains(DecodedUleb128 parameter_id) const {
  return mix_gain_trackers_.contains(parameter_id) ||
         position_trackers_.contains(parameter_id);
}

absl::Status AnimatedParametersManager::AddParameterBlock(
    const ParameterBlockWithData& parameter_block) {
  ABSL_RETURN_IF_ERROR(
      ValidateNotNull(parameter_block.obu, "ParameterBlockWithData.obu"));
  const DecodedUleb128 parameter_id = parameter_block.obu->parameter_id_;
  if (auto it = mix_gain_trackers_.find(parameter_id);
      it != mix_gain_trackers_.end()) {
    return it->second.AddBlock(parameter_block);
  }
  if (auto it = position_trackers_.find(parameter_id);
      it != position_trackers_.end()) {
    return it->second.AddBlock(parameter_block);
  }
  return absl::NotFoundError(
      absl::StrCat("Unknown parameter ID: ", parameter_id));
}

absl::Status AnimatedParametersManager::FindMixGainSegmentsStartingIn(
    DecodedUleb128 parameter_id, InternalTimestamp start_timestamp,
    InternalTimestamp end_timestamp,
    std::vector<MixGainStateTracker::MixGainSegment>& output_segments) const {
  output_segments.clear();
  const auto it = mix_gain_trackers_.find(parameter_id);
  if (it == mix_gain_trackers_.end()) {
    return absl::NotFoundError(
        absl::StrCat("Unknown mix gain parameter ID: ", parameter_id));
  }
  return it->second.GetSegmentsStartingIn(start_timestamp, end_timestamp,
                                          output_segments);
}

absl::Status AnimatedParametersManager::FindPositionSegmentsStartingIn(
    DecodedUleb128 parameter_id, InternalTimestamp start_timestamp,
    InternalTimestamp end_timestamp,
    std::vector<PositionStateTracker::PositionSegment>& output_segments) const {
  output_segments.clear();
  const auto it = position_trackers_.find(parameter_id);
  if (it == position_trackers_.end()) {
    return absl::NotFoundError(
        absl::StrCat("Unknown position parameter ID: ", parameter_id));
  }
  return it->second.FindSegmentsStartingIn(start_timestamp, end_timestamp,
                                           output_segments);
}

void AnimatedParametersManager::AdvanceTo(InternalTimestamp cutoff_timestamp) {
  for (auto& [unused_id, tracker] : mix_gain_trackers_) {
    tracker.AdvanceTo(cutoff_timestamp);
  }
  for (auto& [unused_id, tracker] : position_trackers_) {
    tracker.AdvanceTo(cutoff_timestamp);
  }
}

}  // namespace iamf_tools
