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
#include <limits>
#include <memory>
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
using ::absl_testing::StatusIs;
using ::testing::IsEmpty;
using enum AnimationType;
using enum CartesianBitDepth;
using SubblockOr = absl::StatusOr<std::unique_ptr<ParameterData>>;
constexpr InternalTimestamp kMaxTimestamp =
    std::numeric_limits<InternalTimestamp>::max();

ParamDefinition::BaseArgs MakeBaseArgs(DecodedUleb128 parameter_id = 1) {
  return {.parameter_id = parameter_id, .parameter_rate = 48000};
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

TEST(PositionStateTrackerStubs, UnimplementedMethodsClearOutputAndReturnError) {
  absl::StatusOr<PositionStateTracker> tracker =
      PositionStateTracker::Create(PolarParamDefinition(MakeBaseArgs()));
  absl::StatusOr<ResolvedPolarPositions> pos =
      ResolvedPolarPositions::Create(PolarPosition{});
  ASSERT_THAT(tracker, IsOk());
  ASSERT_THAT(pos, IsOk());
  std::vector<PositionStateTracker::PositionSegment> segments = {{10, *pos}};

  EXPECT_THAT(tracker->FindSegmentsStartingIn(0, 100, segments),
              StatusIs(absl::StatusCode::kUnimplemented));
  EXPECT_THAT(segments, IsEmpty());
  tracker->AdvanceTo(100);
}

}  // namespace
}  // namespace iamf_tools
