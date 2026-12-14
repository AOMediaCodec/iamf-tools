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
#include "iamf/cli/position_state_tracker.h"

#include <cstdint>
#include <utility>
#include <variant>
#include <vector>

#include "absl/functional/overload.h"
#include "absl/status/status.h"
#include "absl/status/status_macros.h"
#include "absl/status/statusor.h"
#include "iamf/cli/parameter_block_with_data.h"
#include "iamf/cli/resolved_position_data.h"
#include "iamf/obu/animated_parameter_data.h"
#include "iamf/obu/cartesian_position_data.h"
#include "iamf/obu/param_definitions/cart16_param_definition.h"
#include "iamf/obu/param_definitions/cart8_param_definition.h"
#include "iamf/obu/param_definitions/dual_cart16_param_definition.h"
#include "iamf/obu/param_definitions/dual_cart8_param_definition.h"
#include "iamf/obu/param_definitions/dual_polar_param_definition.h"
#include "iamf/obu/param_definitions/param_definition_base.h"
#include "iamf/obu/param_definitions/polar_param_definition.h"
#include "iamf/obu/polar_position_data.h"
#include "iamf/obu/rendering_config.h"
#include "iamf/obu/types.h"

namespace iamf_tools {
namespace {

PolarPosition MakeStepPolar(int16_t azimuth, int8_t elevation,
                            uint8_t distance) {
  return {.azimuth = AnimatedParameterData<int16_t>::MakeStep(azimuth),
          .elevation = AnimatedParameterData<int8_t>::MakeStep(elevation),
          .distance = AnimatedParameterData<uint8_t>::MakeStep(distance)};
}

CartesianPosition MakeStepCartesian(int16_t x, int16_t y, int16_t z) {
  return {.x = AnimatedParameterData<int16_t>::MakeStep(x),
          .y = AnimatedParameterData<int16_t>::MakeStep(y),
          .z = AnimatedParameterData<int16_t>::MakeStep(z)};
}

absl::StatusOr<ResolvedPositionData> CreateDefaultPosition(
    const PositionParamVariant& param_definition) {
  return std::visit(
      absl::Overload{
          [](const PolarParamDefinition& def)
              -> absl::StatusOr<ResolvedPositionData> {
            return ResolvedPolarPositions::Create(
                MakeStepPolar(def.default_azimuth_, def.default_elevation_,
                              def.default_distance_));
          },
          [](const DualPolarParamDefinition& def)
              -> absl::StatusOr<ResolvedPositionData> {
            return ResolvedPolarPositions::Create(
                MakeStepPolar(def.default_first_azimuth_,
                              def.default_first_elevation_,
                              def.default_first_distance_),
                MakeStepPolar(def.default_second_azimuth_,
                              def.default_second_elevation_,
                              def.default_second_distance_));
          },
          [](const Cart8ParamDefinition& def)
              -> absl::StatusOr<ResolvedPositionData> {
            return ResolvedCartesianPositions::Create(
                CartesianBitDepth::k8Bit,
                MakeStepCartesian(def.default_x_, def.default_y_,
                                  def.default_z_));
          },
          [](const DualCart8ParamDefinition& def)
              -> absl::StatusOr<ResolvedPositionData> {
            return ResolvedCartesianPositions::Create(
                CartesianBitDepth::k8Bit,
                MakeStepCartesian(def.default_first_x_, def.default_first_y_,
                                  def.default_first_z_),
                MakeStepCartesian(def.default_second_x_, def.default_second_y_,
                                  def.default_second_z_));
          },
          [](const Cart16ParamDefinition& def)
              -> absl::StatusOr<ResolvedPositionData> {
            return ResolvedCartesianPositions::Create(
                CartesianBitDepth::k16Bit,
                MakeStepCartesian(def.default_x_, def.default_y_,
                                  def.default_z_));
          },
          [](const DualCart16ParamDefinition& def)
              -> absl::StatusOr<ResolvedPositionData> {
            return ResolvedCartesianPositions::Create(
                CartesianBitDepth::k16Bit,
                MakeStepCartesian(def.default_first_x_, def.default_first_y_,
                                  def.default_first_z_),
                MakeStepCartesian(def.default_second_x_, def.default_second_y_,
                                  def.default_second_z_));
          }},
      param_definition);
}

}  // namespace

PositionStateTracker::PositionStateTracker(
    DecodedUleb128 parameter_id,
    ParamDefinition::ParameterDefinitionType param_definition_type,
    ResolvedPositionData default_position)
    : parameter_id_(parameter_id),
      param_definition_type_(param_definition_type),
      default_position_(std::move(default_position)) {}

absl::StatusOr<PositionStateTracker> PositionStateTracker::Create(
    const PositionParamVariant& param_definition) {
  ABSL_ASSIGN_OR_RETURN(ResolvedPositionData default_position,
                        CreateDefaultPosition(param_definition));
  const ParamDefinition* base_def = std::visit(
      [](const ParamDefinition& def) { return &def; }, param_definition);
  return PositionStateTracker(base_def->GetParameterId(), base_def->GetType(),
                              std::move(default_position));
}

absl::Status PositionStateTracker::AddBlock(
    const ParameterBlockWithData& /*block*/) {
  // Implemented in a follow-up CL.
  static_cast<void>(parameter_id_);
  static_cast<void>(param_definition_type_);
  static_cast<void>(queue_);
  return absl::UnimplementedError("AddBlock is not yet implemented.");
}

absl::Status PositionStateTracker::FindSegmentsStartingIn(
    InternalTimestamp /*start_timestamp*/, InternalTimestamp /*end_timestamp*/,
    std::vector<PositionSegment>& output_segments) const {
  // Implemented in a follow-up CL.
  output_segments.clear();
  static_cast<void>(default_position_);
  static_cast<void>(advanced_to_timestamp_);
  return absl::UnimplementedError(
      "FindSegmentsStartingIn is not yet implemented.");
}

void PositionStateTracker::AdvanceTo(InternalTimestamp /*cutoff_timestamp*/) {
  // Implemented in a follow-up CL.
}

}  // namespace iamf_tools
