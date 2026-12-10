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
#include "iamf/cli/resolved_position_data.h"

#include <cstdint>
#include <optional>
#include <utility>

#include "absl/status/status.h"
#include "absl/status/status_macros.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "iamf/common/utils/validation_utils.h"
#include "iamf/obu/animated_parameter_data.h"
#include "iamf/obu/cartesian_position_data.h"
#include "iamf/obu/polar_position_data.h"
#include "iamf/obu/types.h"

namespace iamf_tools {
namespace {

constexpr int16_t kMinAzimuth = -180;
constexpr int16_t kMaxAzimuth = 180;
constexpr int8_t kMinElevation = -90;
constexpr int8_t kMaxElevation = 90;
constexpr uint8_t kMinDistance = 0;
constexpr uint8_t kMaxDistance = 127;
constexpr int16_t kMinCartesian8Bit = -128;
constexpr int16_t kMaxCartesian8Bit = 127;

template <typename T>
absl::Status ValidateAxis(const AnimatedParameterData<T>& axis,
                          AnimationType animation_type, T min_val, T max_val,
                          absl::string_view animation_type_label,
                          absl::string_view range_label) {
  ABSL_RETURN_IF_ERROR(ValidateEqual(axis.animation_type(), animation_type,
                                     animation_type_label));
  return axis.ValidateRange(min_val, max_val, range_label);
}

absl::Status ValidatePolarPosition(AnimationType animation_type,
                                   const PolarPosition& position) {
  ABSL_RETURN_IF_ERROR(ValidateAxis(position.azimuth, animation_type,
                                    kMinAzimuth, kMaxAzimuth,
                                    "azimuth animation_type", "azimuth"));
  ABSL_RETURN_IF_ERROR(ValidateAxis(position.elevation, animation_type,
                                    kMinElevation, kMaxElevation,
                                    "elevation animation_type", "elevation"));
  return ValidateAxis(position.distance, animation_type, kMinDistance,
                      kMaxDistance, "distance animation_type", "distance");
}

absl::Status ValidateCartesianPosition(AnimationType animation_type,
                                       CartesianBitDepth bit_depth,
                                       const CartesianPosition& position) {
  ABSL_RETURN_IF_ERROR(ValidateEqual(position.x.animation_type(),
                                     animation_type, "x animation_type"));
  ABSL_RETURN_IF_ERROR(ValidateEqual(position.y.animation_type(),
                                     animation_type, "y animation_type"));
  ABSL_RETURN_IF_ERROR(ValidateEqual(position.z.animation_type(),
                                     animation_type, "z animation_type"));
  if (bit_depth == CartesianBitDepth::k8Bit) {
    ABSL_RETURN_IF_ERROR(
        position.x.ValidateRange(kMinCartesian8Bit, kMaxCartesian8Bit, "x"));
    ABSL_RETURN_IF_ERROR(
        position.y.ValidateRange(kMinCartesian8Bit, kMaxCartesian8Bit, "y"));
    return position.z.ValidateRange(kMinCartesian8Bit, kMaxCartesian8Bit, "z");
  }
  return absl::OkStatus();
}

}  // namespace

absl::StatusOr<ResolvedPolarPositions> ResolvedPolarPositions::Create(
    PolarPosition first_position,
    std::optional<PolarPosition> second_position) {
  const AnimationType animation_type = first_position.azimuth.animation_type();
  if (animation_type != AnimationType::kStep &&
      animation_type != AnimationType::kLinear) {
    return absl::InvalidArgumentError(
        absl::StrCat("Unsupported polar animation_type: ",
                     static_cast<DecodedUleb128>(animation_type)));
  }
  ABSL_RETURN_IF_ERROR(ValidatePolarPosition(animation_type, first_position));
  if (second_position.has_value()) {
    ABSL_RETURN_IF_ERROR(
        ValidatePolarPosition(animation_type, *second_position));
  }
  return ResolvedPolarPositions(std::move(first_position),
                                std::move(second_position));
}

absl::StatusOr<ResolvedCartesianPositions> ResolvedCartesianPositions::Create(
    CartesianBitDepth bit_depth, CartesianPosition first_position,
    std::optional<CartesianPosition> second_position) {
  if (bit_depth != CartesianBitDepth::k8Bit &&
      bit_depth != CartesianBitDepth::k16Bit) {
    return absl::InvalidArgumentError(
        absl::StrCat("Invalid bit_depth: ", static_cast<int>(bit_depth)));
  }
  const AnimationType animation_type = first_position.x.animation_type();
  if (animation_type != AnimationType::kStep &&
      animation_type != AnimationType::kLinear &&
      animation_type != AnimationType::kBezier) {
    return absl::InvalidArgumentError(
        absl::StrCat("Unsupported Cartesian animation_type: ",
                     static_cast<DecodedUleb128>(animation_type)));
  }
  ABSL_RETURN_IF_ERROR(
      ValidateCartesianPosition(animation_type, bit_depth, first_position));
  if (second_position.has_value()) {
    ABSL_RETURN_IF_ERROR(
        ValidateCartesianPosition(animation_type, bit_depth, *second_position));
  }
  return ResolvedCartesianPositions(bit_depth, std::move(first_position),
                                    std::move(second_position));
}

}  // namespace iamf_tools
