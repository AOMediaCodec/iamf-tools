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

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

#include "absl/functional/overload.h"
#include "absl/status/status.h"
#include "absl/status/status_macros.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "iamf/cli/parameter_block_queue.h"
#include "iamf/cli/parameter_block_with_data.h"
#include "iamf/cli/resolved_position_data.h"
#include "iamf/common/utils/validation_utils.h"
#include "iamf/obu/animated_parameter_data.h"
#include "iamf/obu/cartesian_position_data.h"
#include "iamf/obu/param_definitions/cart16_param_definition.h"
#include "iamf/obu/param_definitions/cart8_param_definition.h"
#include "iamf/obu/param_definitions/dual_cart16_param_definition.h"
#include "iamf/obu/param_definitions/dual_cart8_param_definition.h"
#include "iamf/obu/param_definitions/dual_polar_param_definition.h"
#include "iamf/obu/param_definitions/param_definition_base.h"
#include "iamf/obu/param_definitions/polar_param_definition.h"
#include "iamf/obu/parameter_block.h"
#include "iamf/obu/parameter_data.h"
#include "iamf/obu/polar_position_data.h"
#include "iamf/obu/rendering_config.h"
#include "iamf/obu/types.h"

namespace iamf_tools {
namespace {

using ParamDefType = ParamDefinition::ParameterDefinitionType;
using PositionEntry = ParameterBlockQueue<ResolvedPositionData>::Entry;
using enum AnimationType;
using enum CartesianBitDepth;
using enum ParamDefinition::ParameterDefinitionType;
constexpr InternalTimestamp kMaxTimestamp =
    std::numeric_limits<InternalTimestamp>::max();

bool IsPolarType(ParamDefType param_type) {
  return param_type == kParameterDefinitionPolar ||
         param_type == kParameterDefinitionDualPolar;
}

bool IsDualType(ParamDefType param_type) {
  return param_type == kParameterDefinitionDualPolar ||
         param_type == kParameterDefinitionDualCart8 ||
         param_type == kParameterDefinitionDualCart16;
}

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

absl::Status ValidateBlockHeader(const ParameterBlockWithData& block,
                                 DecodedUleb128 expected_parameter_id,
                                 ParamDefType expected_type) {
  ABSL_RETURN_IF_ERROR(
      ValidateNotNull(block.obu, "ParameterBlockWithData.obu"));
  const ParameterBlockObu& obu = *block.obu;
  ABSL_RETURN_IF_ERROR(
      ValidateEqual(obu.parameter_id_, expected_parameter_id, "parameter_id"));
  ABSL_RETURN_IF_ERROR(ValidateEqual(obu.GetParamDefinitionType(),
                                     expected_type, "param_definition_type"));
  const auto block_duration = static_cast<InternalTimestamp>(obu.GetDuration());
  if (block.start_timestamp > kMaxTimestamp - block_duration) {
    return absl::InvalidArgumentError("Block end timestamp overflows.");
  }
  ABSL_RETURN_IF_ERROR(ValidateEqual(block.start_timestamp + block_duration,
                                     block.end_timestamp,
                                     "block end_timestamp"));
  // TODO(b/596073915): Remove once `ParameterBlockObu` aligns `subblocks_` size
  // with `GetNumSubblocks()` at construction.
  return ValidateContainerSizeEqual("subblocks_", obu.subblocks_,
                                    static_cast<size_t>(obu.GetNumSubblocks()));
}

// TODO(b/596073915): Remove null and `param_definition_` compatibility checks
// once `ParameterBlockObu` is valid by construction.
absl::Status ValidateSubblocks(const ParameterBlockObu& obu,
                               ParamDefType expected_type) {
  const bool is_polar = IsPolarType(expected_type);
  const bool expected_is_dual = IsDualType(expected_type);
  const int expected_depth =
      static_cast<int>((expected_type == kParameterDefinitionCart8 ||
                        expected_type == kParameterDefinitionDualCart8)
                           ? k8Bit
                           : k16Bit);
  for (const auto& subblock : obu.subblocks_) {
    ABSL_RETURN_IF_ERROR(ValidateNotNull(subblock, "subblock parameter data"));
    AnimationType animation_type;
    if (is_polar) {
      // `GetParamDefinitionType()` verified polar subblocks without RTTI.
      const auto* polar_data =
          static_cast<const PolarPositionData*>(subblock.get());
      ABSL_RETURN_IF_ERROR(
          ValidateEqual(polar_data->is_dual(), expected_is_dual, "is_dual"));
      animation_type = polar_data->animation_type();
    } else {
      const auto* cartesian_data =
          static_cast<const CartesianPositionData*>(subblock.get());
      ABSL_RETURN_IF_ERROR(
          ValidateEqual(static_cast<int>(cartesian_data->bit_depth()),
                        expected_depth, "bit_depth"));
      ABSL_RETURN_IF_ERROR(ValidateEqual(cartesian_data->is_dual(),
                                         expected_is_dual, "is_dual"));
      animation_type = cartesian_data->animation_type();
    }
    if (animation_type != kStep) {
      // Only `kStep` is supported at this stage; linear and bezier curves will
      // be supported once `kInterLinear` and `kInterBezier` resolution is
      // implemented.
      return absl::UnimplementedError(
          "Inter-block animation is not yet implemented.");
    }
  }
  return absl::OkStatus();
}

absl::Status ValidateNotBeforeCutoff(
    InternalTimestamp timestamp,
    std::optional<InternalTimestamp> advanced_to_timestamp,
    absl::string_view context) {
  if (!advanced_to_timestamp.has_value()) {
    return absl::OkStatus();
  }
  return Validate(timestamp, std::greater_equal<InternalTimestamp>{},
                  *advanced_to_timestamp, context);
}

absl::StatusOr<ResolvedPositionData> ResolveStepSubblock(
    const ParameterData& subblock, bool is_polar) {
  if (is_polar) {
    const auto* polar_data = static_cast<const PolarPositionData*>(&subblock);
    return ResolvedPolarPositions::Create(polar_data->first_position(),
                                          polar_data->second_position());
  }
  const auto* cartesian_data =
      static_cast<const CartesianPositionData*>(&subblock);
  return ResolvedCartesianPositions::Create(cartesian_data->bit_depth(),
                                            cartesian_data->first_position(),
                                            cartesian_data->second_position());
}

absl::Status AppendDefaultGapSegment(
    InternalTimestamp gap_start, InternalTimestamp gap_end,
    const ResolvedPositionData& default_position,
    std::vector<PositionStateTracker::PositionSegment>& output_segments) {
  const uint64_t duration =
      static_cast<uint64_t>(gap_end) - static_cast<uint64_t>(gap_start);
  ABSL_RETURN_IF_ERROR(
      Validate(duration, std::less_equal<uint64_t>{},
               static_cast<uint64_t>(std::numeric_limits<uint32_t>::max()),
               "gap duration <= "));
  output_segments.push_back(PositionStateTracker::PositionSegment{
      .duration = static_cast<uint32_t>(duration),
      .position_data = default_position,
  });
  return absl::OkStatus();
}

absl::Status AppendOverlappingEntry(
    const PositionEntry& entry, InternalTimestamp start_timestamp,
    std::optional<InternalTimestamp> advanced_to_timestamp,
    const ResolvedPositionData& default_position, InternalTimestamp& cursor,
    std::vector<PositionStateTracker::PositionSegment>& output_segments) {
  if (entry.start_timestamp() < start_timestamp) {
    // Only an entry already emitted uncut in an earlier frame may straddle
    // `start_timestamp`; require an exact `AdvanceTo(start_timestamp)` cutoff
    // to catch skipped frames, then resume scanning at its end.
    if (advanced_to_timestamp != start_timestamp) {
      return absl::InvalidArgumentError(
          "Query starts strictly inside a queued subblock without matching "
          "AdvanceTo cutoff.");
    }
    cursor = entry.end_timestamp();
    return absl::OkStatus();
  }
  if (entry.start_timestamp() > cursor) {
    ABSL_RETURN_IF_ERROR(AppendDefaultGapSegment(
        cursor, entry.start_timestamp(), default_position, output_segments));
  }
  // `AddBlock()` derives each entry's span from a `DecodedUleb128` (`uint32_t`)
  // subblock duration, so the difference always fits in `uint32_t`.
  output_segments.push_back(PositionStateTracker::PositionSegment{
      .duration = static_cast<uint32_t>(entry.end_timestamp() -
                                        entry.start_timestamp()),
      .position_data = entry.data(),
  });
  cursor = entry.end_timestamp();
  return absl::OkStatus();
}

absl::Status AppendSegmentsStartingIn(
    const ParameterBlockQueue<ResolvedPositionData>& queue,
    const ResolvedPositionData& default_position,
    InternalTimestamp start_timestamp, InternalTimestamp end_timestamp,
    std::optional<InternalTimestamp> advanced_to_timestamp,
    std::vector<PositionStateTracker::PositionSegment>& output_segments) {
  InternalTimestamp cursor = start_timestamp;
  ABSL_RETURN_IF_ERROR(queue.ForEachEntryOverlappingWindow(
      start_timestamp, end_timestamp, [&](const PositionEntry& entry) {
        return AppendOverlappingEntry(entry, start_timestamp,
                                      advanced_to_timestamp, default_position,
                                      cursor, output_segments);
      }));
  if (cursor < end_timestamp) {
    ABSL_RETURN_IF_ERROR(AppendDefaultGapSegment(
        cursor, end_timestamp, default_position, output_segments));
  }
  return absl::OkStatus();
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
    const ParameterBlockWithData& block) {
  ABSL_RETURN_IF_ERROR(
      ValidateBlockHeader(block, parameter_id_, param_definition_type_));
  const ParameterBlockObu& obu = *block.obu;
  ABSL_RETURN_IF_ERROR(ValidateNotBeforeCutoff(block.start_timestamp,
                                               advanced_to_timestamp_,
                                               "block start_timestamp >= "));
  if (obu.subblocks_.size() > kMaxParameterBlockQueueEntries - queue_.Size()) {
    return absl::ResourceExhaustedError("Queue capacity exceeded.");
  }
  ABSL_RETURN_IF_ERROR(ValidateSubblocks(obu, param_definition_type_));
  // Subblocks are contiguous with positive durations, so `queue_.AddEntry()`
  // on subblock 0 enforces monotonicity atomically before mutating `queue_`.
  const bool is_polar = IsPolarType(param_definition_type_);
  InternalTimestamp cursor = block.start_timestamp;
  for (int i = 0; i < static_cast<int>(obu.subblocks_.size()); ++i) {
    ABSL_ASSIGN_OR_RETURN(const DecodedUleb128 subblock_duration,
                          obu.GetSubblockDuration(i));
    const InternalTimestamp subblock_end =
        cursor + static_cast<InternalTimestamp>(subblock_duration);
    ABSL_ASSIGN_OR_RETURN(ResolvedPositionData resolved_data,
                          ResolveStepSubblock(*obu.subblocks_[i], is_polar));
    ABSL_ASSIGN_OR_RETURN(
        PositionEntry entry,
        PositionEntry::Create(cursor, subblock_end, std::move(resolved_data)));
    ABSL_RETURN_IF_ERROR(queue_.AddEntry(std::move(entry)));
    cursor = subblock_end;
  }
  return absl::OkStatus();
}

absl::Status PositionStateTracker::FindSegmentsStartingIn(
    InternalTimestamp start_timestamp, InternalTimestamp end_timestamp,
    std::vector<PositionSegment>& output_segments) const {
  output_segments.clear();
  ABSL_RETURN_IF_ERROR(Validate(start_timestamp, std::less<InternalTimestamp>{},
                                end_timestamp, "query start_timestamp < "));
  ABSL_RETURN_IF_ERROR(ValidateNotBeforeCutoff(
      start_timestamp, advanced_to_timestamp_, "query start_timestamp >= "));
  const absl::Status status = AppendSegmentsStartingIn(
      queue_, default_position_, start_timestamp, end_timestamp,
      advanced_to_timestamp_, output_segments);
  if (!status.ok()) {
    output_segments.clear();
  }
  return status;
}

void PositionStateTracker::AdvanceTo(InternalTimestamp cutoff_timestamp) {
  if (advanced_to_timestamp_.has_value() &&
      cutoff_timestamp <= *advanced_to_timestamp_) {
    return;
  }
  advanced_to_timestamp_ = cutoff_timestamp;
  // TODO(b/597062419): Add unit tests verifying capacity reclamation via
  // `EvictExpiredEntries()` once `ParameterBlockQueue` supports a runtime
  // capacity limit.
  queue_.EvictExpiredEntries(cutoff_timestamp);
}

}  // namespace iamf_tools
