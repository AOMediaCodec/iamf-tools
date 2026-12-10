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
#include <variant>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "iamf/obu/animated_parameter_data.h"
#include "iamf/obu/cartesian_position_data.h"
#include "iamf/obu/polar_position_data.h"

namespace iamf_tools {
namespace {

using ::absl_testing::IsOkAndHolds;
using ::absl_testing::StatusIs;
using ::testing::AllOf;
using ::testing::Property;

// Creates a polar position with step animation on all axes.
PolarPosition MakeStepPolar(int16_t azimuth, int8_t elevation,
                            uint8_t distance) {
  return {.azimuth = AnimatedParameterData<int16_t>::MakeStep(azimuth),
          .elevation = AnimatedParameterData<int8_t>::MakeStep(elevation),
          .distance = AnimatedParameterData<uint8_t>::MakeStep(distance)};
}

// Creates a polar position with linear animation on all axes.
PolarPosition MakeLinearPolar(int16_t start_azimuth, int16_t end_azimuth,
                              int8_t start_elevation, int8_t end_elevation,
                              uint8_t start_distance, uint8_t end_distance) {
  return {
      .azimuth = AnimatedParameterData<int16_t>::MakeLinear(start_azimuth,
                                                            end_azimuth),
      .elevation = AnimatedParameterData<int8_t>::MakeLinear(start_elevation,
                                                             end_elevation),
      .distance = AnimatedParameterData<uint8_t>::MakeLinear(start_distance,
                                                             end_distance),
  };
}

// Creates a Cartesian position with step animation on all axes.
CartesianPosition MakeStepCartesian(int16_t x, int16_t y, int16_t z) {
  return {.x = AnimatedParameterData<int16_t>::MakeStep(x),
          .y = AnimatedParameterData<int16_t>::MakeStep(y),
          .z = AnimatedParameterData<int16_t>::MakeStep(z)};
}

// Creates a Cartesian position applying the same curve to x, y, and z.
CartesianPosition MakeUniformCartesian(AnimatedParameterData<int16_t> curve) {
  return {.x = curve, .y = curve, .z = curve};
}

// Matches a StatusOr<ResolvedPolarPositions> with the expected positions.
auto PolarPositionsAre(
    const PolarPosition& first_position,
    std::optional<PolarPosition> second_position = std::nullopt) {
  return IsOkAndHolds(AllOf(
      Property(&ResolvedPolarPositions::first_position, first_position),
      Property(&ResolvedPolarPositions::second_position, second_position)));
}

// Matches a StatusOr<ResolvedCartesianPositions> with the expected fields.
auto CartesianPositionsAre(
    CartesianBitDepth bit_depth, const CartesianPosition& first_position,
    std::optional<CartesianPosition> second_position = std::nullopt) {
  return IsOkAndHolds(AllOf(
      Property(&ResolvedCartesianPositions::bit_depth, bit_depth),
      Property(&ResolvedCartesianPositions::first_position, first_position),
      Property(&ResolvedCartesianPositions::second_position, second_position)));
}

TEST(ResolvedPolarPositionsCreate, AcceptsStepAtBoundariesAndLinear) {
  const PolarPosition min_step = MakeStepPolar(-180, -90, 0);
  const PolarPosition max_step = MakeStepPolar(180, 90, 127);
  const PolarPosition linear_first =
      MakeLinearPolar(-180, 180, -90, 90, 0, 127);
  const PolarPosition linear_second =
      MakeLinearPolar(45, -45, 30, -30, 10, 100);

  const auto dual = ResolvedPolarPositions::Create(linear_first, linear_second);

  EXPECT_THAT(ResolvedPolarPositions::Create(min_step),
              PolarPositionsAre(min_step));
  EXPECT_THAT(ResolvedPolarPositions::Create(max_step),
              PolarPositionsAre(max_step));
  EXPECT_THAT(ResolvedPolarPositions::Create(linear_first),
              PolarPositionsAre(linear_first));
  ASSERT_THAT(dual, PolarPositionsAre(linear_first, linear_second));
  EXPECT_TRUE(std::holds_alternative<ResolvedPolarPositions>(
      ResolvedPositionData(*dual)));
}

TEST(ResolvedPolarPositionsCreate, RejectsUnsupportedAndMismatchedAnimTypes) {
  const PolarPosition step_position = MakeStepPolar(0, 0, 0);
  const PolarPosition linear_position = MakeLinearPolar(0, 10, 0, 10, 0, 10);
  const PolarPosition bezier_position{
      .azimuth = AnimatedParameterData<int16_t>::MakeBezier(0, 10, 5, 128),
      .elevation = AnimatedParameterData<int8_t>::MakeBezier(0, 10, 5, 128),
      .distance = AnimatedParameterData<uint8_t>::MakeBezier(0, 10, 5, 128)};
  const PolarPosition inter_linear_position{
      .azimuth = AnimatedParameterData<int16_t>::MakeInterLinear(10),
      .elevation = AnimatedParameterData<int8_t>::MakeInterLinear(10),
      .distance = AnimatedParameterData<uint8_t>::MakeInterLinear(10)};
  const PolarPosition inter_bezier_position{
      .azimuth = AnimatedParameterData<int16_t>::MakeInterBezier(10, 5, 128),
      .elevation = AnimatedParameterData<int8_t>::MakeInterBezier(10, 5, 128),
      .distance = AnimatedParameterData<uint8_t>::MakeInterBezier(10, 5, 128)};
  const PolarPosition mismatched_azimuth{
      linear_position.azimuth, step_position.elevation, step_position.distance};
  const PolarPosition mismatched_elevation{
      step_position.azimuth, linear_position.elevation, step_position.distance};
  const PolarPosition mismatched_distance{
      step_position.azimuth, step_position.elevation, linear_position.distance};

  EXPECT_THAT(ResolvedPolarPositions::Create(bezier_position),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(ResolvedPolarPositions::Create(inter_linear_position),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(ResolvedPolarPositions::Create(inter_bezier_position),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(ResolvedPolarPositions::Create(mismatched_elevation),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(ResolvedPolarPositions::Create(mismatched_distance),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(ResolvedPolarPositions::Create(step_position, mismatched_azimuth),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(ResolvedPolarPositionsCreate, RejectsOutOfRangeCoordinates) {
  const PolarPosition valid_position = MakeStepPolar(0, 0, 0);

  EXPECT_THAT(ResolvedPolarPositions::Create(MakeStepPolar(-181, 0, 0)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(ResolvedPolarPositions::Create(MakeStepPolar(181, 0, 0)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(ResolvedPolarPositions::Create(MakeStepPolar(0, -91, 0)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(ResolvedPolarPositions::Create(MakeStepPolar(0, 91, 0)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(ResolvedPolarPositions::Create(MakeStepPolar(0, 0, 128)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(
      ResolvedPolarPositions::Create(MakeLinearPolar(0, 181, 0, 0, 0, 0)),
      StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(
      ResolvedPolarPositions::Create(MakeLinearPolar(0, 0, 0, -91, 0, 0)),
      StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(
      ResolvedPolarPositions::Create(MakeLinearPolar(0, 0, 0, 0, 0, 128)),
      StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(
      ResolvedPolarPositions::Create(valid_position, MakeStepPolar(181, 0, 0)),
      StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(ResolvedCartesianPositionsCreate, Accepts8BitAnd16BitAtBoundaries) {
  const CartesianPosition step_8bit = MakeStepCartesian(-128, 0, 127);
  const CartesianPosition linear_first = MakeUniformCartesian(
      AnimatedParameterData<int16_t>::MakeLinear(-128, 127));
  const CartesianPosition linear_second = MakeUniformCartesian(
      AnimatedParameterData<int16_t>::MakeLinear(127, -128));
  const CartesianPosition bezier_8bit = MakeUniformCartesian(
      AnimatedParameterData<int16_t>::MakeBezier(-128, 127, 0, 64));
  const CartesianPosition bezier_16bit{
      .x = AnimatedParameterData<int16_t>::MakeBezier(-32768, 32767, 1000, 128),
      .y = AnimatedParameterData<int16_t>::MakeBezier(32767, -32768, -1000, 64),
      .z = AnimatedParameterData<int16_t>::MakeBezier(-129, 128, 0, 255)};
  const CartesianPosition step_16bit_first =
      MakeStepCartesian(-32768, 0, 32767);
  const CartesianPosition step_16bit_second =
      MakeStepCartesian(32767, -1000, -32768);

  const auto dual_16bit = ResolvedCartesianPositions::Create(
      CartesianBitDepth::k16Bit, step_16bit_first, step_16bit_second);

  EXPECT_THAT(
      ResolvedCartesianPositions::Create(CartesianBitDepth::k8Bit, step_8bit),
      CartesianPositionsAre(CartesianBitDepth::k8Bit, step_8bit));
  EXPECT_THAT(ResolvedCartesianPositions::Create(CartesianBitDepth::k8Bit,
                                                 linear_first, linear_second),
              CartesianPositionsAre(CartesianBitDepth::k8Bit, linear_first,
                                    linear_second));
  EXPECT_THAT(
      ResolvedCartesianPositions::Create(CartesianBitDepth::k8Bit, bezier_8bit),
      CartesianPositionsAre(CartesianBitDepth::k8Bit, bezier_8bit));
  EXPECT_THAT(ResolvedCartesianPositions::Create(CartesianBitDepth::k16Bit,
                                                 bezier_16bit),
              CartesianPositionsAre(CartesianBitDepth::k16Bit, bezier_16bit));
  ASSERT_THAT(dual_16bit,
              CartesianPositionsAre(CartesianBitDepth::k16Bit, step_16bit_first,
                                    step_16bit_second));
  EXPECT_TRUE(std::holds_alternative<ResolvedCartesianPositions>(
      ResolvedPositionData(*dual_16bit)));
}

TEST(ResolvedCartesianPositionsCreate, RejectsInvalidBitDepthAndAnimTypes) {
  const CartesianPosition step_position = MakeStepCartesian(0, 0, 0);
  const auto linear_curve = AnimatedParameterData<int16_t>::MakeLinear(0, 10);
  const CartesianPosition mismatched_x{linear_curve, step_position.y,
                                       step_position.z};
  const CartesianPosition mismatched_y{step_position.x, linear_curve,
                                       step_position.z};
  const CartesianPosition mismatched_z{
      step_position.x, step_position.y,
      AnimatedParameterData<int16_t>::MakeBezier(0, 10, 5, 128)};

  EXPECT_THAT(ResolvedCartesianPositions::Create(
                  static_cast<CartesianBitDepth>(2), step_position),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(ResolvedCartesianPositions::Create(
                  CartesianBitDepth::k8Bit,
                  MakeUniformCartesian(
                      AnimatedParameterData<int16_t>::MakeInterLinear(10))),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(
      ResolvedCartesianPositions::Create(
          CartesianBitDepth::k8Bit,
          MakeUniformCartesian(
              AnimatedParameterData<int16_t>::MakeInterBezier(10, 5, 128))),
      StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(ResolvedCartesianPositions::Create(CartesianBitDepth::k8Bit,
                                                 mismatched_y),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(ResolvedCartesianPositions::Create(CartesianBitDepth::k8Bit,
                                                 mismatched_z),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(ResolvedCartesianPositions::Create(CartesianBitDepth::k8Bit,
                                                 step_position, mismatched_x),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(ResolvedCartesianPositionsCreate, RejectsOutOfRange8BitCoordinates) {
  const CartesianPosition valid_position = MakeStepCartesian(0, 0, 0);

  EXPECT_THAT(ResolvedCartesianPositions::Create(CartesianBitDepth::k8Bit,
                                                 MakeStepCartesian(-129, 0, 0)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(ResolvedCartesianPositions::Create(CartesianBitDepth::k8Bit,
                                                 MakeStepCartesian(128, 0, 0)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(ResolvedCartesianPositions::Create(CartesianBitDepth::k8Bit,
                                                 MakeStepCartesian(0, -129, 0)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(ResolvedCartesianPositions::Create(CartesianBitDepth::k8Bit,
                                                 MakeStepCartesian(0, 128, 0)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(ResolvedCartesianPositions::Create(CartesianBitDepth::k8Bit,
                                                 MakeStepCartesian(0, 0, -129)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(ResolvedCartesianPositions::Create(CartesianBitDepth::k8Bit,
                                                 MakeStepCartesian(0, 0, 128)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(ResolvedCartesianPositions::Create(
                  CartesianBitDepth::k8Bit,
                  MakeUniformCartesian(
                      AnimatedParameterData<int16_t>::MakeLinear(0, 128))),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(
      ResolvedCartesianPositions::Create(
          CartesianBitDepth::k8Bit,
          MakeUniformCartesian(
              AnimatedParameterData<int16_t>::MakeBezier(0, 0, -129, 64))),
      StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(ResolvedCartesianPositions::Create(CartesianBitDepth::k8Bit,
                                                 valid_position,
                                                 MakeStepCartesian(128, 0, 0)),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

}  // namespace
}  // namespace iamf_tools
