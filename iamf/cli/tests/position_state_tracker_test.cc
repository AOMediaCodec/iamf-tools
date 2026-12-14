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
#include <limits>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "iamf/cli/resolved_position_data.h"
#include "iamf/obu/animated_parameter_data.h"
#include "iamf/obu/cartesian_position_data.h"
#include "iamf/obu/obu_header.h"
#include "iamf/obu/param_definitions/cart16_param_definition.h"
#include "iamf/obu/param_definitions/cart8_param_definition.h"
#include "iamf/obu/param_definitions/dual_cart16_param_definition.h"
#include "iamf/obu/param_definitions/dual_cart8_param_definition.h"
#include "iamf/obu/param_definitions/dual_polar_param_definition.h"
#include "iamf/obu/param_definitions/mix_gain_param_definition.h"
#include "iamf/obu/param_definitions/param_definition_base.h"
#include "iamf/obu/param_definitions/polar_param_definition.h"
#include "iamf/obu/param_definitions/subblock_schedule.h"
#include "iamf/obu/parameter_block.h"
#include "iamf/obu/parameter_data.h"
#include "iamf/obu/polar_position_data.h"
#include "iamf/obu/types.h"

namespace iamf_tools {
namespace {

using ::absl_testing::IsOk;
using ::absl_testing::IsOkAndHolds;
using ::absl_testing::StatusIs;
using ::testing::AllOf;
using ::testing::ElementsAre;
using ::testing::Field;
using ::testing::IsEmpty;
using ::testing::Property;
using ::testing::VariantWith;
using enum AnimationType;
using enum CartesianBitDepth;
using PositionSegment = PositionStateTracker::PositionSegment;
using SubblockOr = absl::StatusOr<std::unique_ptr<ParameterData>>;
constexpr InternalTimestamp kMaxTimestamp =
    std::numeric_limits<InternalTimestamp>::max();
constexpr uint32_t kMaxUint32 = std::numeric_limits<uint32_t>::max();
constexpr InternalTimestamp kExceedsUint32 =
    static_cast<InternalTimestamp>(kMaxUint32) + 1;

ParamDefinition::BaseArgs MakeBaseArgs(DecodedUleb128 parameter_id = 1) {
  return {.parameter_id = parameter_id, .parameter_rate = 48000};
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

struct BezierPoint {
  int16_t end;
  int16_t control;
  uint8_t relative_time;
};

PolarPosition LinearPolar(int16_t start_az, int16_t end_az, int8_t start_el,
                          int8_t end_el, uint8_t start_dist, uint8_t end_dist) {
  return {AnimatedParameterData<int16_t>::MakeLinear(start_az, end_az),
          AnimatedParameterData<int8_t>::MakeLinear(start_el, end_el),
          AnimatedParameterData<uint8_t>::MakeLinear(start_dist, end_dist)};
}

PolarPosition InterLinearPolar(int16_t azimuth, int8_t elevation,
                               uint8_t distance) {
  return {AnimatedParameterData<int16_t>::MakeInterLinear(azimuth),
          AnimatedParameterData<int8_t>::MakeInterLinear(elevation),
          AnimatedParameterData<uint8_t>::MakeInterLinear(distance)};
}

CartesianPosition LinearCartesian(int16_t x0, int16_t x1, int16_t y0,
                                  int16_t y1, int16_t z0, int16_t z1) {
  return {AnimatedParameterData<int16_t>::MakeLinear(x0, x1),
          AnimatedParameterData<int16_t>::MakeLinear(y0, y1),
          AnimatedParameterData<int16_t>::MakeLinear(z0, z1)};
}

CartesianPosition InterLinearCartesian(int16_t x, int16_t y, int16_t z) {
  return {AnimatedParameterData<int16_t>::MakeInterLinear(x),
          AnimatedParameterData<int16_t>::MakeInterLinear(y),
          AnimatedParameterData<int16_t>::MakeInterLinear(z)};
}

CartesianPosition BezierCartesian(int16_t x0, BezierPoint x, int16_t y0,
                                  BezierPoint y, int16_t z0, BezierPoint z) {
  return {AnimatedParameterData<int16_t>::MakeBezier(x0, x.end, x.control,
                                                     x.relative_time),
          AnimatedParameterData<int16_t>::MakeBezier(y0, y.end, y.control,
                                                     y.relative_time),
          AnimatedParameterData<int16_t>::MakeBezier(z0, z.end, z.control,
                                                     z.relative_time)};
}

CartesianPosition InterBezierCartesian(BezierPoint x, BezierPoint y,
                                       BezierPoint z) {
  return {AnimatedParameterData<int16_t>::MakeInterBezier(x.end, x.control,
                                                          x.relative_time),
          AnimatedParameterData<int16_t>::MakeInterBezier(y.end, y.control,
                                                          y.relative_time),
          AnimatedParameterData<int16_t>::MakeInterBezier(z.end, z.control,
                                                          z.relative_time)};
}

auto PolarStepFactory(std::vector<PolarPosition> positions) {
  return [positions = std::move(positions),
          index = size_t{0}]() mutable -> SubblockOr {
    if (index >= positions.size()) {
      return absl::InternalError("Not enough step polar positions.");
    }
    absl::StatusOr<PolarPositionData> data =
        PolarPositionData::Create(kStep, positions[index++]);
    if (!data.ok()) {
      return data.status();
    }
    return std::make_unique<PolarPositionData>(*std::move(data));
  };
}

absl::StatusOr<std::vector<PositionSegment>> QuerySegmentsStartingIn(
    const PositionStateTracker& tracker, InternalTimestamp start_timestamp,
    InternalTimestamp end_timestamp) {
  std::vector<PositionSegment> segments;
  if (const absl::Status status = tracker.FindSegmentsStartingIn(
          start_timestamp, end_timestamp, segments);
      !status.ok()) {
    return status;
  }
  return segments;
}

template <typename ParamDef>
absl::StatusOr<std::vector<PositionSegment>> QueryDefaultSegments(
    const ParamDef& param_def, InternalTimestamp start_timestamp,
    InternalTimestamp end_timestamp) {
  absl::StatusOr<PositionStateTracker> tracker =
      PositionStateTracker::Create(param_def);
  if (!tracker.ok()) {
    return tracker.status();
  }
  return QuerySegmentsStartingIn(*tracker, start_timestamp, end_timestamp);
}

auto PolarSegmentIs(uint32_t duration, const PolarPosition& first,
                    std::optional<PolarPosition> second = std::nullopt) {
  return AllOf(
      Field(&PositionSegment::duration, duration),
      Field(&PositionSegment::position_data,
            VariantWith<ResolvedPolarPositions>(AllOf(
                Property(&ResolvedPolarPositions::first_position, first),
                Property(&ResolvedPolarPositions::second_position, second)))));
}

auto CartesianSegmentIs(
    uint32_t duration, CartesianBitDepth bit_depth,
    const CartesianPosition& first,
    std::optional<CartesianPosition> second = std::nullopt) {
  return AllOf(
      Field(&PositionSegment::duration, duration),
      Field(&PositionSegment::position_data,
            VariantWith<ResolvedCartesianPositions>(AllOf(
                Property(&ResolvedCartesianPositions::bit_depth, bit_depth),
                Property(&ResolvedCartesianPositions::first_position, first),
                Property(&ResolvedCartesianPositions::second_position,
                         second)))));
}

template <typename T>
SubblockOr ToSubblock(absl::StatusOr<T> data) {
  if (!data.ok()) {
    return data.status();
  }
  return std::make_unique<T>(*std::move(data));
}

auto StepPolarFactory(bool is_dual) {
  return [is_dual]() -> SubblockOr {
    const PolarPosition pos;
    return ToSubblock(is_dual ? PolarPositionData::CreateDual(kStep, pos, pos)
                              : PolarPositionData::Create(kStep, pos));
  };
}

auto StepCartesianFactory(CartesianBitDepth bit_depth, bool is_dual) {
  return [bit_depth, is_dual]() -> SubblockOr {
    const CartesianPosition pos = MakeStepCartesian(10, 10, 10);
    return ToSubblock(
        is_dual ? CartesianPositionData::CreateDual(kStep, bit_depth, pos, pos)
                : CartesianPositionData::Create(kStep, bit_depth, pos));
  };
}

template <typename SubblockFn>
absl::Status AddBlockWith(PositionStateTracker& tracker,
                          const ParamDefinition& param_def,
                          const SubblockSchedule* schedule,
                          InternalTimestamp start_timestamp,
                          InternalTimestamp end_timestamp,
                          SubblockFn make_subblock) {
  std::unique_ptr<ParameterBlockObu> obu =
      schedule
          ? ParameterBlockObu::CreateMode1(ObuHeader{}, param_def, *schedule)
          : ParameterBlockObu::CreateMode0(ObuHeader{}, param_def);
  if (obu == nullptr) {
    return absl::InternalError("ParameterBlockObu creation failed");
  }
  for (std::unique_ptr<ParameterData>& slot : obu->subblocks_) {
    SubblockOr subblock = make_subblock();
    if (!subblock.ok()) {
      return absl::InternalError(subblock.status().message());
    }
    slot = *std::move(subblock);
  }
  return tracker.AddBlock({std::move(obu), start_timestamp, end_timestamp});
}

absl::Status AddPolarStepBlock(PositionStateTracker& tracker,
                               const PolarParamDefinition& def,
                               InternalTimestamp start_timestamp,
                               InternalTimestamp end_timestamp,
                               const PolarPosition& position) {
  const auto duration =
      static_cast<DecodedUleb128>(end_timestamp - start_timestamp);
  absl::StatusOr<SubblockSchedule> schedule =
      SubblockSchedule::CreateWithConstantSubblockDuration(duration, duration);
  if (!schedule.ok()) {
    return schedule.status();
  }
  return AddBlockWith(tracker, def, &*schedule, start_timestamp, end_timestamp,
                      PolarStepFactory({position}));
}

template <typename Position, typename MakeData>
absl::Status AddPositionBlock(PositionStateTracker& tracker,
                              const ParamDefinition& param_def,
                              InternalTimestamp start_timestamp,
                              DecodedUleb128 subblock_duration,
                              const std::vector<Position>& first_positions,
                              const std::vector<Position>& second_positions,
                              MakeData make_data) {
  const auto total_duration =
      static_cast<DecodedUleb128>(subblock_duration * first_positions.size());
  absl::StatusOr<SubblockSchedule> schedule =
      SubblockSchedule::CreateWithConstantSubblockDuration(total_duration,
                                                           subblock_duration);
  if (!schedule.ok()) {
    return schedule.status();
  }
  size_t index = 0;
  return AddBlockWith(
      tracker, param_def, &*schedule, start_timestamp,
      start_timestamp + static_cast<InternalTimestamp>(total_duration), [&]() {
        const size_t current = index++;
        return make_data(
            first_positions[current],
            second_positions.empty() ? nullptr : &second_positions[current]);
      });
}

absl::Status AddPolarBlock(
    PositionStateTracker& tracker, const ParamDefinition& param_def,
    InternalTimestamp start_timestamp, DecodedUleb128 subblock_duration,
    const std::vector<PolarPosition>& first_positions,
    const std::vector<PolarPosition>& second_positions = {}) {
  return AddPositionBlock(
      tracker, param_def, start_timestamp, subblock_duration, first_positions,
      second_positions,
      [](const PolarPosition& first, const PolarPosition* second) {
        const AnimationType animation_type = first.azimuth.animation_type();
        return ToSubblock(
            second
                ? PolarPositionData::CreateDual(animation_type, first, *second)
                : PolarPositionData::Create(animation_type, first));
      });
}

absl::Status AddCartesianBlock(
    PositionStateTracker& tracker, const ParamDefinition& param_def,
    InternalTimestamp start_timestamp, DecodedUleb128 subblock_duration,
    const std::vector<CartesianPosition>& first_positions,
    const std::vector<CartesianPosition>& second_positions = {}) {
  const CartesianBitDepth bit_depth =
      (param_def.GetType() == ParamDefinition::kParameterDefinitionCart8 ||
       param_def.GetType() == ParamDefinition::kParameterDefinitionDualCart8)
          ? k8Bit
          : k16Bit;
  return AddPositionBlock(
      tracker, param_def, start_timestamp, subblock_duration, first_positions,
      second_positions,
      [bit_depth](const CartesianPosition& first,
                  const CartesianPosition* second) {
        const AnimationType animation_type = first.x.animation_type();
        return ToSubblock(second
                              ? CartesianPositionData::CreateDual(
                                    animation_type, bit_depth, first, *second)
                              : CartesianPositionData::Create(
                                    animation_type, bit_depth, first));
      });
}

TEST(PositionStateTrackerCreate, AcceptsAllSixParamTypesAtBoundaries) {
  PolarParamDefinition polar_min(MakeBaseArgs());
  polar_min.default_azimuth_ = -180;
  polar_min.default_elevation_ = -90;
  PolarParamDefinition polar_max(MakeBaseArgs());
  polar_max.default_azimuth_ = 180;
  polar_max.default_elevation_ = 90;
  polar_max.default_distance_ = 127;
  DualPolarParamDefinition dual_polar(MakeBaseArgs());
  dual_polar.default_first_azimuth_ = -180;
  dual_polar.default_second_distance_ = 127;
  Cart8ParamDefinition cart8(MakeBaseArgs());
  cart8.default_x_ = -128;
  DualCart8ParamDefinition dual_cart8(MakeBaseArgs());
  dual_cart8.default_second_z_ = 127;
  Cart16ParamDefinition cart16(MakeBaseArgs());
  cart16.default_x_ = -32768;
  DualCart16ParamDefinition dual_cart16(MakeBaseArgs());
  dual_cart16.default_second_z_ = 32767;

  EXPECT_THAT(PositionStateTracker::Create(polar_min), IsOk());
  EXPECT_THAT(PositionStateTracker::Create(polar_max), IsOk());
  EXPECT_THAT(PositionStateTracker::Create(dual_polar), IsOk());
  EXPECT_THAT(PositionStateTracker::Create(cart8), IsOk());
  EXPECT_THAT(PositionStateTracker::Create(dual_cart8), IsOk());
  EXPECT_THAT(PositionStateTracker::Create(cart16), IsOk());
  EXPECT_THAT(PositionStateTracker::Create(dual_cart16), IsOk());
}

TEST(PositionStateTrackerCreate, RejectsOutOfRangePolarDefaults) {
  auto make_polar = [](int16_t azimuth, int8_t elevation, uint8_t distance) {
    PolarParamDefinition def(MakeBaseArgs());
    def.default_azimuth_ = azimuth;
    def.default_elevation_ = elevation;
    def.default_distance_ = distance;
    return def;
  };
  DualPolarParamDefinition bad_first_az(MakeBaseArgs());
  bad_first_az.default_first_azimuth_ = -181;
  DualPolarParamDefinition bad_second_el(MakeBaseArgs());
  bad_second_el.default_second_elevation_ = 91;
  DualPolarParamDefinition bad_second_dist(MakeBaseArgs());
  bad_second_dist.default_second_distance_ = 128;

  EXPECT_THAT(PositionStateTracker::Create(make_polar(-181, 0, 0)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(PositionStateTracker::Create(make_polar(181, 0, 0)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(PositionStateTracker::Create(make_polar(0, -91, 0)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(PositionStateTracker::Create(make_polar(0, 91, 0)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(PositionStateTracker::Create(make_polar(0, 0, 128)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(PositionStateTracker::Create(bad_first_az),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(PositionStateTracker::Create(bad_second_el),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(PositionStateTracker::Create(bad_second_dist),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(PositionStateTrackerAddBlock, AcceptsStepBlocksAcrossAllTypesAndModes) {
  absl::StatusOr<SubblockSchedule> const_sched =
      SubblockSchedule::CreateWithConstantSubblockDuration(100, 40);
  absl::StatusOr<SubblockSchedule> var_sched =
      SubblockSchedule::CreateWithVariableSubblockDuration({30, 70});
  ASSERT_THAT(const_sched, IsOk());
  ASSERT_THAT(var_sched, IsOk());
  ParamDefinition::BaseArgs mode0_args = MakeBaseArgs();
  mode0_args.schedule = *const_sched;
  const PolarParamDefinition mode0_def(mode0_args);
  absl::StatusOr<PositionStateTracker> mode0 =
      PositionStateTracker::Create(mode0_def);
  ASSERT_THAT(mode0, IsOk());

  // Mode 0: negative timestamps, contiguous, gapped, and max boundary.
  const auto step = StepPolarFactory(false);
  EXPECT_THAT(AddBlockWith(*mode0, mode0_def, nullptr, -100, 0, step), IsOk());
  EXPECT_THAT(AddBlockWith(*mode0, mode0_def, nullptr, 0, 100, step), IsOk());
  EXPECT_THAT(AddBlockWith(*mode0, mode0_def, nullptr, 250, 350, step), IsOk());
  EXPECT_THAT(AddBlockWith(*mode0, mode0_def, nullptr, kMaxTimestamp - 100,
                           kMaxTimestamp, step),
              IsOk());
  EXPECT_THAT(AddBlockWith(*mode0, mode0_def, nullptr, kMaxTimestamp - 100,
                           kMaxTimestamp, step),
              StatusIs(absl::StatusCode::kInvalidArgument));

  // Mode 1 variable subblocks across all 6 PositionParamVariant types.
  auto check_mode1 = [&](const auto& def, auto subblock_fn) {
    absl::StatusOr<PositionStateTracker> tracker =
        PositionStateTracker::Create(def);
    ASSERT_THAT(tracker, IsOk());
    EXPECT_THAT(AddBlockWith(*tracker, def, &*var_sched, 0, 100, subblock_fn),
                IsOk());
  };
  check_mode1(PolarParamDefinition(MakeBaseArgs()), StepPolarFactory(false));
  check_mode1(DualPolarParamDefinition(MakeBaseArgs()), StepPolarFactory(true));
  check_mode1(Cart8ParamDefinition(MakeBaseArgs()),
              StepCartesianFactory(k8Bit, false));
  check_mode1(DualCart8ParamDefinition(MakeBaseArgs()),
              StepCartesianFactory(k8Bit, true));
  check_mode1(Cart16ParamDefinition(MakeBaseArgs()),
              StepCartesianFactory(k16Bit, false));
  check_mode1(DualCart16ParamDefinition(MakeBaseArgs()),
              StepCartesianFactory(k16Bit, true));
}

TEST(PositionStateTrackerAddBlock, RejectsMalformedHeadersAndTimestamps) {
  absl::StatusOr<SubblockSchedule> schedule =
      SubblockSchedule::CreateWithConstantSubblockDuration(100, 100);
  ASSERT_THAT(schedule, IsOk());
  const PolarParamDefinition polar_def(MakeBaseArgs());
  const Cart8ParamDefinition cart8_def(MakeBaseArgs());
  absl::StatusOr<PositionStateTracker> polar =
      PositionStateTracker::Create(polar_def);
  absl::StatusOr<PositionStateTracker> cart8 =
      PositionStateTracker::Create(cart8_def);
  ASSERT_THAT(polar, IsOk());
  ASSERT_THAT(cart8, IsOk());
  const auto polar_step = StepPolarFactory(false);

  EXPECT_THAT(polar->AddBlock({nullptr, 0, 100}),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*polar, PolarParamDefinition(MakeBaseArgs(2)),
                           &*schedule, 0, 100, polar_step),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*polar, DualPolarParamDefinition(MakeBaseArgs()),
                           &*schedule, 0, 100, StepPolarFactory(true)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*polar, MixGainParamDefinition(MakeBaseArgs()),
                           &*schedule, 0, 100, polar_step),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(
      AddBlockWith(*cart8, Cart16ParamDefinition(MakeBaseArgs()), &*schedule, 0,
                   100, StepCartesianFactory(k16Bit, false)),
      StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*polar, polar_def, &*schedule, 100, 100, polar_step),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*polar, polar_def, &*schedule, 200, 100, polar_step),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*polar, polar_def, &*schedule, 0, 99, polar_step),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*polar, polar_def, &*schedule, kMaxTimestamp - 99,
                           kMaxTimestamp, polar_step),
              StatusIs(absl::StatusCode::kInvalidArgument));

  std::unique_ptr<ParameterBlockObu> obu =
      ParameterBlockObu::CreateMode1(ObuHeader{}, polar_def, *schedule);
  ASSERT_NE(obu, nullptr);
  obu->subblocks_.pop_back();
  EXPECT_THAT(polar->AddBlock({std::move(obu), 0, 100}),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(PositionStateTrackerAddBlock, RejectsMalformedSubblocks) {
  absl::StatusOr<SubblockSchedule> schedule =
      SubblockSchedule::CreateWithConstantSubblockDuration(100, 100);
  ASSERT_THAT(schedule, IsOk());
  const PolarParamDefinition polar_def(MakeBaseArgs());
  const DualPolarParamDefinition dual_polar_def(MakeBaseArgs());
  const Cart8ParamDefinition cart8_def(MakeBaseArgs());
  const DualCart8ParamDefinition dual_cart8_def(MakeBaseArgs());
  const Cart16ParamDefinition cart16_def(MakeBaseArgs());
  absl::StatusOr<PositionStateTracker> polar =
      PositionStateTracker::Create(polar_def);
  absl::StatusOr<PositionStateTracker> dual_polar =
      PositionStateTracker::Create(dual_polar_def);
  absl::StatusOr<PositionStateTracker> cart8 =
      PositionStateTracker::Create(cart8_def);
  absl::StatusOr<PositionStateTracker> dual_cart8 =
      PositionStateTracker::Create(dual_cart8_def);
  absl::StatusOr<PositionStateTracker> cart16 =
      PositionStateTracker::Create(cart16_def);
  ASSERT_THAT(polar, IsOk());
  ASSERT_THAT(dual_polar, IsOk());
  ASSERT_THAT(cart8, IsOk());
  ASSERT_THAT(dual_cart8, IsOk());
  ASSERT_THAT(cart16, IsOk());

  EXPECT_THAT(AddBlockWith(*polar, polar_def, &*schedule, 0, 100,
                           []() -> SubblockOr { return nullptr; }),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*polar, polar_def, &*schedule, 0, 100,
                           StepPolarFactory(true)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*dual_polar, dual_polar_def, &*schedule, 0, 100,
                           StepPolarFactory(false)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*cart8, cart8_def, &*schedule, 0, 100,
                           StepCartesianFactory(k16Bit, false)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*cart16, cart16_def, &*schedule, 0, 100,
                           StepCartesianFactory(k8Bit, false)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*cart8, cart8_def, &*schedule, 0, 100,
                           StepCartesianFactory(k8Bit, true)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*dual_cart8, dual_cart8_def, &*schedule, 0, 100,
                           StepCartesianFactory(k8Bit, false)),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(PositionStateTrackerAddBlock, RejectsOrderAndMidBlockFailuresAtomically) {
  absl::StatusOr<SubblockSchedule> schedule =
      SubblockSchedule::CreateWithVariableSubblockDuration({50, 50});
  ASSERT_THAT(schedule, IsOk());
  const PolarParamDefinition def(MakeBaseArgs());
  absl::StatusOr<PositionStateTracker> tracker =
      PositionStateTracker::Create(def);
  ASSERT_THAT(tracker, IsOk());
  const auto step = StepPolarFactory(false);
  ASSERT_THAT(AddBlockWith(*tracker, def, &*schedule, 100, 200, step), IsOk());

  EXPECT_THAT(AddBlockWith(*tracker, def, &*schedule, 199, 299, step),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*tracker, def, &*schedule, 0, 100, step),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*tracker, def, &*schedule, 200, 300,
                           [i = 0, step]() mutable -> SubblockOr {
                             return i++ == 0 ? step() : SubblockOr(nullptr);
                           }),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*tracker, def, &*schedule, 200, 300, step), IsOk());
  constexpr InternalTimestamp kMinTimestamp =
      std::numeric_limits<InternalTimestamp>::min();
  EXPECT_THAT(AddBlockWith(*tracker, def, &*schedule, kMaxTimestamp - 75,
                           kMinTimestamp + 24, step),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*tracker, def, &*schedule, kMaxTimestamp - 100,
                           kMaxTimestamp, step),
              IsOk());
}

TEST(PositionStateTrackerFindSegmentsStartingIn,
     ReturnsDefaultSegmentsAcrossAllSixParamTypes) {
  PolarParamDefinition polar_def(MakeBaseArgs());
  polar_def.default_azimuth_ = -45;
  polar_def.default_elevation_ = 30;
  polar_def.default_distance_ = 64;
  DualPolarParamDefinition dual_polar_def(MakeBaseArgs());
  dual_polar_def.default_first_azimuth_ = 90;
  dual_polar_def.default_first_elevation_ = -15;
  dual_polar_def.default_first_distance_ = 10;
  dual_polar_def.default_second_azimuth_ = -90;
  dual_polar_def.default_second_elevation_ = 45;
  dual_polar_def.default_second_distance_ = 100;
  Cart8ParamDefinition cart8_def(MakeBaseArgs());
  cart8_def.default_x_ = -64;
  cart8_def.default_y_ = 32;
  cart8_def.default_z_ = 16;
  DualCart8ParamDefinition dual_cart8_def(MakeBaseArgs());
  dual_cart8_def.default_first_x_ = 10;
  dual_cart8_def.default_first_y_ = -20;
  dual_cart8_def.default_first_z_ = 30;
  dual_cart8_def.default_second_x_ = -40;
  dual_cart8_def.default_second_y_ = 50;
  dual_cart8_def.default_second_z_ = -60;
  Cart16ParamDefinition cart16_def(MakeBaseArgs());
  cart16_def.default_x_ = -1000;
  cart16_def.default_y_ = 2000;
  cart16_def.default_z_ = -3000;
  DualCart16ParamDefinition dual_cart16_def(MakeBaseArgs());
  dual_cart16_def.default_first_x_ = 100;
  dual_cart16_def.default_first_y_ = -200;
  dual_cart16_def.default_first_z_ = 300;
  dual_cart16_def.default_second_x_ = -400;
  dual_cart16_def.default_second_y_ = 500;
  dual_cart16_def.default_second_z_ = -600;
  const PolarPosition expected_polar = MakeStepPolar(-45, 30, 64);

  EXPECT_THAT(
      QueryDefaultSegments(polar_def, 0, kMaxUint32),
      IsOkAndHolds(ElementsAre(PolarSegmentIs(kMaxUint32, expected_polar))));
  EXPECT_THAT(QueryDefaultSegments(polar_def, -480, 480),
              IsOkAndHolds(ElementsAre(PolarSegmentIs(960, expected_polar))));
  EXPECT_THAT(
      QueryDefaultSegments(dual_polar_def, 0, 960),
      IsOkAndHolds(ElementsAre(PolarSegmentIs(960, MakeStepPolar(90, -15, 10),
                                              MakeStepPolar(-90, 45, 100)))));
  EXPECT_THAT(QueryDefaultSegments(cart8_def, 0, 960),
              IsOkAndHolds(ElementsAre(CartesianSegmentIs(
                  960, k8Bit, MakeStepCartesian(-64, 32, 16)))));
  EXPECT_THAT(QueryDefaultSegments(dual_cart8_def, 0, 960),
              IsOkAndHolds(ElementsAre(
                  CartesianSegmentIs(960, k8Bit, MakeStepCartesian(10, -20, 30),
                                     MakeStepCartesian(-40, 50, -60)))));
  EXPECT_THAT(QueryDefaultSegments(cart16_def, 0, 960),
              IsOkAndHolds(ElementsAre(CartesianSegmentIs(
                  960, k16Bit, MakeStepCartesian(-1000, 2000, -3000)))));
  EXPECT_THAT(QueryDefaultSegments(dual_cart16_def, 0, 960),
              IsOkAndHolds(ElementsAre(CartesianSegmentIs(
                  960, k16Bit, MakeStepCartesian(100, -200, 300),
                  MakeStepCartesian(-400, 500, -600)))));
}

TEST(PositionStateTrackerFindSegmentsStartingIn,
     EmitsGapsAndBlocksWithoutHoldingLastValue) {
  absl::StatusOr<SubblockSchedule> schedule =
      SubblockSchedule::CreateWithConstantSubblockDuration(200, 200);
  ASSERT_THAT(schedule, IsOk());
  PolarParamDefinition def(MakeBaseArgs());
  def.default_azimuth_ = -30;
  def.default_elevation_ = 15;
  def.default_distance_ = 50;
  absl::StatusOr<PositionStateTracker> tracker =
      PositionStateTracker::Create(def);
  ASSERT_THAT(tracker, IsOk());
  const PolarPosition default_pos = MakeStepPolar(-30, 15, 50);
  const PolarPosition pos1 = MakeStepPolar(45, -10, 80);
  const PolarPosition pos2 = MakeStepPolar(120, 60, 20);
  ASSERT_THAT(AddBlockWith(*tracker, def, &*schedule, 100, 300,
                           PolarStepFactory({pos1})),
              IsOk());
  ASSERT_THAT(AddBlockWith(*tracker, def, &*schedule, 500, 700,
                           PolarStepFactory({pos2})),
              IsOk());
  const DualCart8ParamDefinition cart_def(MakeBaseArgs());
  absl::StatusOr<PositionStateTracker> cart_tracker =
      PositionStateTracker::Create(cart_def);
  ASSERT_THAT(cart_tracker, IsOk());
  const CartesianPosition cart1 = MakeStepCartesian(10, -20, 30);
  const CartesianPosition cart2 = MakeStepCartesian(-40, 50, -60);
  ASSERT_THAT(AddBlockWith(*cart_tracker, cart_def, &*schedule, 0, 200,
                           [&]() -> SubblockOr {
                             absl::StatusOr<CartesianPositionData> data =
                                 CartesianPositionData::CreateDual(
                                     kStep, k8Bit, cart1, cart2);
                             if (!data.ok()) {
                               return data.status();
                             }
                             return std::make_unique<CartesianPositionData>(
                                 *std::move(data));
                           }),
              IsOk());

  EXPECT_THAT(QuerySegmentsStartingIn(*tracker, 0, 960),
              IsOkAndHolds(ElementsAre(
                  PolarSegmentIs(100, default_pos), PolarSegmentIs(200, pos1),
                  PolarSegmentIs(200, default_pos), PolarSegmentIs(200, pos2),
                  PolarSegmentIs(260, default_pos))));
  EXPECT_THAT(QuerySegmentsStartingIn(*tracker, 100, 300),
              IsOkAndHolds(ElementsAre(PolarSegmentIs(200, pos1))));
  EXPECT_THAT(QuerySegmentsStartingIn(*tracker, 700, 960),
              IsOkAndHolds(ElementsAre(PolarSegmentIs(260, default_pos))));
  EXPECT_THAT(
      QuerySegmentsStartingIn(*cart_tracker, 0, 200),
      IsOkAndHolds(ElementsAre(CartesianSegmentIs(200, k8Bit, cart1, cart2))));
}

TEST(PositionStateTrackerFindSegmentsStartingIn, EmitsUncutMultiFrameSegments) {
  absl::StatusOr<SubblockSchedule> schedule =
      SubblockSchedule::CreateWithVariableSubblockDuration({400, 1000, 600});
  ASSERT_THAT(schedule, IsOk());
  const PolarParamDefinition def(MakeBaseArgs());
  absl::StatusOr<PositionStateTracker> tracker =
      PositionStateTracker::Create(def);
  ASSERT_THAT(tracker, IsOk());
  const PolarPosition pos1 = MakeStepPolar(10, 5, 10);
  const PolarPosition pos2 = MakeStepPolar(20, -5, 20);
  const PolarPosition pos3 = MakeStepPolar(-30, 15, 30);
  ASSERT_THAT(AddBlockWith(*tracker, def, &*schedule, 1000, 3000,
                           PolarStepFactory({pos1, pos2, pos3})),
              IsOk());
  const PositionStateTracker& const_tracker = *tracker;

  EXPECT_THAT(QuerySegmentsStartingIn(const_tracker, 1000, 1960),
              IsOkAndHolds(ElementsAre(PolarSegmentIs(400, pos1),
                                       PolarSegmentIs(1000, pos2))));
}

TEST(PositionStateTrackerFindSegmentsStartingIn,
     RejectsMidSubblockStartGapOverflowAndClearsOutput) {
  absl::StatusOr<SubblockSchedule> schedule =
      SubblockSchedule::CreateWithConstantSubblockDuration(960, 960);
  ASSERT_THAT(schedule, IsOk());
  const PolarParamDefinition def(MakeBaseArgs());
  absl::StatusOr<PositionStateTracker> empty =
      PositionStateTracker::Create(def);
  absl::StatusOr<PositionStateTracker> tracker =
      PositionStateTracker::Create(def);
  absl::StatusOr<ResolvedPolarPositions> stale_pos =
      ResolvedPolarPositions::Create(MakeStepPolar(170, 80, 120));
  ASSERT_THAT(empty, IsOk());
  ASSERT_THAT(tracker, IsOk());
  ASSERT_THAT(stale_pos, IsOk());
  const PolarPosition pos1 = MakeStepPolar(30, 15, 40);
  const PolarPosition pos2 = MakeStepPolar(-60, -20, 80);
  ASSERT_THAT(
      AddBlockWith(*tracker, def, &*schedule, 0, 960, PolarStepFactory({pos1})),
      IsOk());
  ASSERT_THAT(
      AddBlockWith(*tracker, def, &*schedule, 960 + kExceedsUint32,
                   960 + kExceedsUint32 + 960, PolarStepFactory({pos2})),
      IsOk());
  std::vector<PositionSegment> output_segments = {{123, *stale_pos}};

  EXPECT_THAT(tracker->FindSegmentsStartingIn(0, 960, output_segments), IsOk());
  EXPECT_THAT(output_segments, ElementsAre(PolarSegmentIs(960, pos1)));
  EXPECT_THAT(tracker->FindSegmentsStartingIn(960, 960, output_segments),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(output_segments, IsEmpty());
  EXPECT_THAT(QuerySegmentsStartingIn(*empty, 960, 480),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(QuerySegmentsStartingIn(*tracker, 480, 960),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(
      QuerySegmentsStartingIn(
          *empty, std::numeric_limits<InternalTimestamp>::min(), kMaxTimestamp),
      StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(QuerySegmentsStartingIn(*empty, 0, kExceedsUint32),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(tracker->FindSegmentsStartingIn(0, 960 + kExceedsUint32 + 960,
                                              output_segments),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(output_segments, IsEmpty());
  EXPECT_THAT(
      tracker->FindSegmentsStartingIn(0, 960 + kExceedsUint32, output_segments),
      StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(output_segments, IsEmpty());
}

TEST(PositionStateTrackerAdvanceTo,
     EnforcesMonotonicCutoffOnQueriesAndAddBlock) {
  const PolarParamDefinition def(MakeBaseArgs());
  absl::StatusOr<PositionStateTracker> tracker =
      PositionStateTracker::Create(def);
  absl::StatusOr<ResolvedPolarPositions> stale_pos =
      ResolvedPolarPositions::Create(MakeStepPolar(170, 80, 120));
  ASSERT_THAT(tracker, IsOk());
  ASSERT_THAT(stale_pos, IsOk());
  const PolarPosition pos1 = MakeStepPolar(30, 15, 40);
  const PolarPosition pos2 = MakeStepPolar(-60, -20, 80);

  tracker->AdvanceTo(-480);
  tracker->AdvanceTo(-960);
  EXPECT_THAT(QuerySegmentsStartingIn(*tracker, -481, 0),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddPolarStepBlock(*tracker, def, -481, 0, pos1),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddPolarStepBlock(*tracker, def, -480, 0, pos1), IsOk());
  EXPECT_THAT(QuerySegmentsStartingIn(*tracker, -480, 0),
              IsOkAndHolds(ElementsAre(PolarSegmentIs(480, pos1))));

  tracker->AdvanceTo(960);
  EXPECT_THAT(QuerySegmentsStartingIn(*tracker, 0, 960),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddPolarStepBlock(*tracker, def, 959, 1919, pos1),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddPolarStepBlock(*tracker, def, 960, 1920, pos1), IsOk());
  EXPECT_THAT(QuerySegmentsStartingIn(*tracker, 960, 1920),
              IsOkAndHolds(ElementsAre(PolarSegmentIs(960, pos1))));

  tracker->AdvanceTo(480);
  std::vector<PositionSegment> output_segments = {{123, *stale_pos}};
  EXPECT_THAT(tracker->FindSegmentsStartingIn(480, 960, output_segments),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(output_segments, IsEmpty());
  EXPECT_THAT(AddPolarStepBlock(*tracker, def, 480, 1440, pos2),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(QuerySegmentsStartingIn(*tracker, 960, 1920),
              IsOkAndHolds(ElementsAre(PolarSegmentIs(960, pos1))));
}

TEST(PositionStateTrackerAdvanceTo,
     SkipsStraddlingSubblocksAndEmitsRemainderOrEmpty) {
  absl::StatusOr<SubblockSchedule> multi_sched =
      SubblockSchedule::CreateWithVariableSubblockDuration({500, 900, 520});
  ASSERT_THAT(multi_sched, IsOk());
  const PolarParamDefinition def(MakeBaseArgs());
  absl::StatusOr<PositionStateTracker> tracker1 =
      PositionStateTracker::Create(def);
  absl::StatusOr<PositionStateTracker> tracker2 =
      PositionStateTracker::Create(def);
  ASSERT_THAT(tracker1, IsOk());
  ASSERT_THAT(tracker2, IsOk());
  const PolarPosition pos1 = MakeStepPolar(10, 5, 10);
  const PolarPosition pos2 = MakeStepPolar(20, -5, 20);
  const PolarPosition pos3 = MakeStepPolar(-30, 15, 30);
  ASSERT_THAT(AddBlockWith(*tracker1, def, &*multi_sched, 0, 1920,
                           PolarStepFactory({pos1, pos2, pos3})),
              IsOk());
  ASSERT_THAT(AddPolarStepBlock(*tracker2, def, 0, 2880, pos1), IsOk());
  const PositionStateTracker& const_tracker1 = *tracker1;

  EXPECT_THAT(QuerySegmentsStartingIn(*tracker1, 0, 960),
              IsOkAndHolds(ElementsAre(PolarSegmentIs(500, pos1),
                                       PolarSegmentIs(900, pos2))));
  tracker1->AdvanceTo(960);
  EXPECT_THAT(QuerySegmentsStartingIn(const_tracker1, 960, 1920),
              IsOkAndHolds(ElementsAre(PolarSegmentIs(520, pos3))));

  EXPECT_THAT(QuerySegmentsStartingIn(*tracker2, 0, 960),
              IsOkAndHolds(ElementsAre(PolarSegmentIs(2880, pos1))));
  tracker2->AdvanceTo(960);
  EXPECT_THAT(QuerySegmentsStartingIn(*tracker2, 960, 1920),
              IsOkAndHolds(IsEmpty()));
  tracker2->AdvanceTo(1920);
  EXPECT_THAT(QuerySegmentsStartingIn(*tracker2, 1920, 2880),
              IsOkAndHolds(IsEmpty()));
}

TEST(PositionStateTrackerAdvanceTo,
     EmitsDefaultGapAfterStraddlingSubblockEndsMidFrame) {
  PolarParamDefinition def(MakeBaseArgs());
  def.default_azimuth_ = -45;
  def.default_elevation_ = 20;
  def.default_distance_ = 60;
  absl::StatusOr<PositionStateTracker> trailing =
      PositionStateTracker::Create(def);
  absl::StatusOr<PositionStateTracker> interior =
      PositionStateTracker::Create(def);
  ASSERT_THAT(trailing, IsOk());
  ASSERT_THAT(interior, IsOk());
  const PolarPosition default_pos = MakeStepPolar(-45, 20, 60);
  const PolarPosition pos1 = MakeStepPolar(15, -10, 30);
  const PolarPosition pos2 = MakeStepPolar(90, 40, 100);
  ASSERT_THAT(AddPolarStepBlock(*trailing, def, 0, 1400, pos1), IsOk());
  ASSERT_THAT(AddPolarStepBlock(*interior, def, 0, 1200, pos1), IsOk());
  ASSERT_THAT(AddPolarStepBlock(*interior, def, 1500, 1920, pos2), IsOk());

  trailing->AdvanceTo(960);
  interior->AdvanceTo(960);

  EXPECT_THAT(QuerySegmentsStartingIn(*trailing, 960, 1920),
              IsOkAndHolds(ElementsAre(PolarSegmentIs(520, default_pos))));
  EXPECT_THAT(QuerySegmentsStartingIn(*interior, 960, 1920),
              IsOkAndHolds(ElementsAre(PolarSegmentIs(300, default_pos),
                                       PolarSegmentIs(420, pos2))));
}

TEST(PositionStateTrackerAdvanceTo,
     EnforcesExactCutoffBoundaryAndRejectsSkippedFrameStraddle) {
  const PolarParamDefinition def(MakeBaseArgs());
  absl::StatusOr<PositionStateTracker> boundary =
      PositionStateTracker::Create(def);
  absl::StatusOr<PositionStateTracker> skipped =
      PositionStateTracker::Create(def);
  ASSERT_THAT(boundary, IsOk());
  ASSERT_THAT(skipped, IsOk());
  const PolarPosition pos1 = MakeStepPolar(25, 10, 40);
  const PolarPosition pos2 = MakeStepPolar(-75, -30, 90);
  ASSERT_THAT(AddPolarStepBlock(*boundary, def, 0, 960, pos1), IsOk());
  ASSERT_THAT(AddPolarStepBlock(*boundary, def, 960, 1920, pos2), IsOk());
  ASSERT_THAT(AddPolarStepBlock(*skipped, def, 0, 2880, pos1), IsOk());

  boundary->AdvanceTo(959);
  EXPECT_THAT(QuerySegmentsStartingIn(*boundary, 959, 960),
              IsOkAndHolds(IsEmpty()));
  EXPECT_THAT(QuerySegmentsStartingIn(*boundary, 960, 1920),
              IsOkAndHolds(ElementsAre(PolarSegmentIs(960, pos2))));

  boundary->AdvanceTo(960);
  EXPECT_THAT(QuerySegmentsStartingIn(*boundary, 959, 960),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(QuerySegmentsStartingIn(*boundary, 960, 1920),
              IsOkAndHolds(ElementsAre(PolarSegmentIs(960, pos2))));

  skipped->AdvanceTo(960);
  EXPECT_THAT(QuerySegmentsStartingIn(*skipped, 1920, 2880),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(PositionStateTrackerInterResolution,
     ResolvesFromDefaultsAtStreamStartAndAfterGap) {
  PolarParamDefinition polar_def(MakeBaseArgs());
  polar_def.default_azimuth_ = -45;
  polar_def.default_elevation_ = 30;
  polar_def.default_distance_ = 64;
  Cart16ParamDefinition cart_def(MakeBaseArgs());
  cart_def.default_x_ = -1000;
  cart_def.default_y_ = 2000;
  cart_def.default_z_ = -3000;
  absl::StatusOr<PositionStateTracker> polar =
      PositionStateTracker::Create(polar_def);
  absl::StatusOr<PositionStateTracker> cart =
      PositionStateTracker::Create(cart_def);
  ASSERT_THAT(polar, IsOk());
  ASSERT_THAT(cart, IsOk());

  ASSERT_THAT(AddPolarBlock(*polar, polar_def, 0, 960,
                            {InterLinearPolar(90, -15, 100)}),
              IsOk());
  ASSERT_THAT(AddPolarBlock(*polar, polar_def, 1920, 960,
                            {InterLinearPolar(-150, 75, 110)}),
              IsOk());
  ASSERT_THAT(AddCartesianBlock(
                  *cart, cart_def, 0, 960,
                  {InterBezierCartesian({4000, 1500, 64}, {-5000, -1200, 128},
                                        {6000, 2500, 192})}),
              IsOk());
  ASSERT_THAT(AddCartesianBlock(*cart, cart_def, 1920, 960,
                                {InterLinearCartesian(7000, -8000, 9000)}),
              IsOk());

  EXPECT_THAT(
      QuerySegmentsStartingIn(*polar, 0, 2880),
      IsOkAndHolds(ElementsAre(
          PolarSegmentIs(960, LinearPolar(-45, 90, 30, -15, 64, 100)),
          PolarSegmentIs(960, MakeStepPolar(-45, 30, 64)),
          PolarSegmentIs(960, LinearPolar(-45, -150, 30, 75, 64, 110)))));
  EXPECT_THAT(QuerySegmentsStartingIn(*cart, 0, 2880),
              IsOkAndHolds(ElementsAre(
                  CartesianSegmentIs(960, k16Bit,
                                     BezierCartesian(-1000, {4000, 1500, 64},
                                                     2000, {-5000, -1200, 128},
                                                     -3000, {6000, 2500, 192})),
                  CartesianSegmentIs(960, k16Bit,
                                     MakeStepCartesian(-1000, 2000, -3000)),
                  CartesianSegmentIs(960, k16Bit,
                                     LinearCartesian(-1000, 7000, 2000, -8000,
                                                     -3000, 9000)))));
}

TEST(PositionStateTrackerInterResolution,
     ChainsWithinAndAcrossContiguousBlocks) {
  const Cart8ParamDefinition cart_def(MakeBaseArgs());
  const PolarParamDefinition polar_def(MakeBaseArgs());
  absl::StatusOr<PositionStateTracker> cart =
      PositionStateTracker::Create(cart_def);
  absl::StatusOr<PositionStateTracker> polar =
      PositionStateTracker::Create(polar_def);
  ASSERT_THAT(cart, IsOk());
  ASSERT_THAT(polar, IsOk());

  ASSERT_THAT(
      AddCartesianBlock(
          *cart, cart_def, 0, 480,
          {MakeStepCartesian(-10, 20, -30), InterLinearCartesian(40, -50, 60),
           InterBezierCartesian({-70, 15, 50}, {80, -25, 110},
                                {-90, 35, 200})}),
      IsOk());
  ASSERT_THAT(AddCartesianBlock(*cart, cart_def, 1440, 960,
                                {InterLinearCartesian(100, -110, 120)}),
              IsOk());
  ASSERT_THAT(AddPolarBlock(
                  *polar, polar_def, 0, 480,
                  {MakeStepPolar(-120, 45, 30), InterLinearPolar(60, -30, 95)}),
              IsOk());
  ASSERT_THAT(AddPolarBlock(*polar, polar_def, 960, 960,
                            {InterLinearPolar(150, 75, 12)}),
              IsOk());

  EXPECT_THAT(
      QuerySegmentsStartingIn(*cart, 0, 2400),
      IsOkAndHolds(ElementsAre(
          CartesianSegmentIs(480, k8Bit, MakeStepCartesian(-10, 20, -30)),
          CartesianSegmentIs(480, k8Bit,
                             LinearCartesian(-10, 40, 20, -50, -30, 60)),
          CartesianSegmentIs(
              480, k8Bit,
              BezierCartesian(40, {-70, 15, 50}, -50, {80, -25, 110}, 60,
                              {-90, 35, 200})),
          CartesianSegmentIs(960, k8Bit,
                             LinearCartesian(-70, 100, 80, -110, -90, 120)))));
  EXPECT_THAT(QuerySegmentsStartingIn(*polar, 0, 1920),
              IsOkAndHolds(ElementsAre(
                  PolarSegmentIs(480, MakeStepPolar(-120, 45, 30)),
                  PolarSegmentIs(480, LinearPolar(-120, 60, 45, -30, 30, 95)),
                  PolarSegmentIs(960, LinearPolar(60, 150, -30, 75, 95, 12)))));
}

TEST(PositionStateTrackerInterResolution,
     ResolvesDualPolarAndDualCartesianIndependently) {
  DualPolarParamDefinition polar_def(MakeBaseArgs());
  polar_def.default_first_azimuth_ = 30;
  polar_def.default_first_elevation_ = 15;
  polar_def.default_first_distance_ = 20;
  polar_def.default_second_azimuth_ = -110;
  polar_def.default_second_elevation_ = -40;
  polar_def.default_second_distance_ = 80;
  DualCart16ParamDefinition cart_def(MakeBaseArgs());
  cart_def.default_first_x_ = 100;
  cart_def.default_first_y_ = -200;
  cart_def.default_first_z_ = 300;
  cart_def.default_second_x_ = -400;
  cart_def.default_second_y_ = 500;
  cart_def.default_second_z_ = -600;
  absl::StatusOr<PositionStateTracker> polar =
      PositionStateTracker::Create(polar_def);
  absl::StatusOr<PositionStateTracker> cart =
      PositionStateTracker::Create(cart_def);
  ASSERT_THAT(polar, IsOk());
  ASSERT_THAT(cart, IsOk());

  ASSERT_THAT(
      AddPolarBlock(
          *polar, polar_def, 0, 960,
          {InterLinearPolar(90, -25, 55), InterLinearPolar(-160, 50, 10)},
          {InterLinearPolar(-35, 65, 120), InterLinearPolar(140, -80, 45)}),
      IsOk());
  ASSERT_THAT(AddCartesianBlock(
                  *cart, cart_def, 0, 960,
                  {InterBezierCartesian({1000, 400, 40}, {-2000, -800, 100},
                                        {3000, 1200, 160}),
                   InterLinearCartesian(-700, 800, -900)},
                  {InterBezierCartesian({-4000, -1500, 60}, {5000, 2200, 140},
                                        {-6000, -2800, 220}),
                   InterLinearCartesian(1100, -1200, 1300)}),
              IsOk());

  EXPECT_THAT(QuerySegmentsStartingIn(*polar, 0, 1920),
              IsOkAndHolds(ElementsAre(
                  PolarSegmentIs(960, LinearPolar(30, 90, 15, -25, 20, 55),
                                 LinearPolar(-110, -35, -40, 65, 80, 120)),
                  PolarSegmentIs(960, LinearPolar(90, -160, -25, 50, 55, 10),
                                 LinearPolar(-35, 140, 65, -80, 120, 45)))));
  EXPECT_THAT(
      QuerySegmentsStartingIn(*cart, 0, 1920),
      IsOkAndHolds(ElementsAre(
          CartesianSegmentIs(
              960, k16Bit,
              BezierCartesian(100, {1000, 400, 40}, -200, {-2000, -800, 100},
                              300, {3000, 1200, 160}),
              BezierCartesian(-400, {-4000, -1500, 60}, 500, {5000, 2200, 140},
                              -600, {-6000, -2800, 220})),
          CartesianSegmentIs(
              960, k16Bit, LinearCartesian(1000, -700, -2000, 800, 3000, -900),
              LinearCartesian(-4000, 1100, 5000, -1200, -6000, 1300)))));
}

TEST(PositionStateTrackerInterResolution,
     ResolvesContiguousBlockAcrossEviction) {
  PolarParamDefinition polar_def(MakeBaseArgs());
  polar_def.default_azimuth_ = -20;
  polar_def.default_elevation_ = 10;
  polar_def.default_distance_ = 40;
  absl::StatusOr<PositionStateTracker> polar =
      PositionStateTracker::Create(polar_def);
  ASSERT_THAT(polar, IsOk());

  ASSERT_THAT(
      AddPolarBlock(*polar, polar_def, 0, 960, {InterLinearPolar(80, -35, 90)}),
      IsOk());
  polar->AdvanceTo(960);
  ASSERT_THAT(AddPolarBlock(*polar, polar_def, 960, 960,
                            {InterLinearPolar(-140, 55, 15)}),
              IsOk());
  EXPECT_THAT(QuerySegmentsStartingIn(*polar, 960, 1920),
              IsOkAndHolds(ElementsAre(PolarSegmentIs(
                  960, LinearPolar(80, -140, -35, 55, 90, 15)))));
}

}  // namespace
}  // namespace iamf_tools
