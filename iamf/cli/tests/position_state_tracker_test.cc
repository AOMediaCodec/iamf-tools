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

auto PolarFactory(AnimationType animation_type, bool is_dual) {
  return [animation_type, is_dual]() -> SubblockOr {
    PolarPosition pos;
    if (animation_type != kStep) {
      pos = {AnimatedParameterData<int16_t>::MakeInterLinear(10),
             AnimatedParameterData<int8_t>::MakeInterLinear(5),
             AnimatedParameterData<uint8_t>::MakeInterLinear(1)};
    }
    absl::StatusOr<PolarPositionData> data =
        is_dual ? PolarPositionData::CreateDual(animation_type, pos, pos)
                : PolarPositionData::Create(animation_type, pos);
    if (!data.ok()) {
      return data.status();
    }
    return std::make_unique<PolarPositionData>(*std::move(data));
  };
}

auto CartesianFactory(AnimationType animation_type, CartesianBitDepth bit_depth,
                      bool is_dual) {
  return [animation_type, bit_depth, is_dual]() -> SubblockOr {
    const AnimatedParameterData<int16_t> curve =
        animation_type == kStep ? AnimatedParameterData<int16_t>::MakeStep(10)
        : animation_type == kInterLinear
            ? AnimatedParameterData<int16_t>::MakeInterLinear(10)
            : AnimatedParameterData<int16_t>::MakeInterBezier(10, 5, 128);
    const CartesianPosition pos{curve, curve, curve};
    absl::StatusOr<CartesianPositionData> data =
        is_dual ? CartesianPositionData::CreateDual(animation_type, bit_depth,
                                                    pos, pos)
                : CartesianPositionData::Create(animation_type, bit_depth, pos);
    if (!data.ok()) {
      return data.status();
    }
    return std::make_unique<CartesianPositionData>(*std::move(data));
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
  const auto step = PolarFactory(kStep, false);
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
  check_mode1(PolarParamDefinition(MakeBaseArgs()), PolarFactory(kStep, false));
  check_mode1(DualPolarParamDefinition(MakeBaseArgs()),
              PolarFactory(kStep, true));
  check_mode1(Cart8ParamDefinition(MakeBaseArgs()),
              CartesianFactory(kStep, k8Bit, false));
  check_mode1(DualCart8ParamDefinition(MakeBaseArgs()),
              CartesianFactory(kStep, k8Bit, true));
  check_mode1(Cart16ParamDefinition(MakeBaseArgs()),
              CartesianFactory(kStep, k16Bit, false));
  check_mode1(DualCart16ParamDefinition(MakeBaseArgs()),
              CartesianFactory(kStep, k16Bit, true));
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
  const auto polar_step = PolarFactory(kStep, false);

  EXPECT_THAT(polar->AddBlock({nullptr, 0, 100}),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*polar, PolarParamDefinition(MakeBaseArgs(2)),
                           &*schedule, 0, 100, polar_step),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*polar, DualPolarParamDefinition(MakeBaseArgs()),
                           &*schedule, 0, 100, PolarFactory(kStep, true)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*polar, MixGainParamDefinition(MakeBaseArgs()),
                           &*schedule, 0, 100, polar_step),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(
      AddBlockWith(*cart8, Cart16ParamDefinition(MakeBaseArgs()), &*schedule, 0,
                   100, CartesianFactory(kStep, k16Bit, false)),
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

TEST(PositionStateTrackerAddBlock, RejectsMalformedAndUnsupportedSubblocks) {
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
                           PolarFactory(kStep, true)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*dual_polar, dual_polar_def, &*schedule, 0, 100,
                           PolarFactory(kStep, false)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*polar, polar_def, &*schedule, 0, 100,
                           PolarFactory(kInterLinear, false)),
              StatusIs(absl::StatusCode::kUnimplemented));
  EXPECT_THAT(AddBlockWith(*cart8, cart8_def, &*schedule, 0, 100,
                           CartesianFactory(kStep, k16Bit, false)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*cart16, cart16_def, &*schedule, 0, 100,
                           CartesianFactory(kStep, k8Bit, false)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*cart8, cart8_def, &*schedule, 0, 100,
                           CartesianFactory(kStep, k8Bit, true)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*dual_cart8, dual_cart8_def, &*schedule, 0, 100,
                           CartesianFactory(kStep, k8Bit, false)),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlockWith(*cart8, cart8_def, &*schedule, 0, 100,
                           CartesianFactory(kInterLinear, k8Bit, false)),
              StatusIs(absl::StatusCode::kUnimplemented));
  EXPECT_THAT(AddBlockWith(*cart8, cart8_def, &*schedule, 0, 100,
                           CartesianFactory(kInterBezier, k8Bit, false)),
              StatusIs(absl::StatusCode::kUnimplemented));
}

TEST(PositionStateTrackerAddBlock, RejectsOrderAndMidBlockFailuresAtomically) {
  absl::StatusOr<SubblockSchedule> schedule =
      SubblockSchedule::CreateWithVariableSubblockDuration({50, 50});
  ASSERT_THAT(schedule, IsOk());
  const PolarParamDefinition def(MakeBaseArgs());
  absl::StatusOr<PositionStateTracker> tracker =
      PositionStateTracker::Create(def);
  ASSERT_THAT(tracker, IsOk());
  const auto step = PolarFactory(kStep, false);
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
  EXPECT_THAT(AddBlockWith(*tracker, def, &*schedule, 300, 400,
                           [i = 0, step]() mutable -> SubblockOr {
                             return i++ == 0
                                        ? step()
                                        : PolarFactory(kInterLinear, false)();
                           }),
              StatusIs(absl::StatusCode::kUnimplemented));
  EXPECT_THAT(AddBlockWith(*tracker, def, &*schedule, 300, 400, step), IsOk());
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

TEST(PositionStateTrackerStubs, AdvanceToIsNoOp) {
  absl::StatusOr<PositionStateTracker> tracker =
      PositionStateTracker::Create(PolarParamDefinition(MakeBaseArgs()));
  ASSERT_THAT(tracker, IsOk());

  tracker->AdvanceTo(100);
}

}  // namespace
}  // namespace iamf_tools
