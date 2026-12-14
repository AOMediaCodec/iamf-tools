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
#include <vector>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "iamf/cli/parameter_block_with_data.h"
#include "iamf/cli/resolved_position_data.h"
#include "iamf/obu/param_definitions/cart16_param_definition.h"
#include "iamf/obu/param_definitions/cart8_param_definition.h"
#include "iamf/obu/param_definitions/dual_cart16_param_definition.h"
#include "iamf/obu/param_definitions/dual_cart8_param_definition.h"
#include "iamf/obu/param_definitions/dual_polar_param_definition.h"
#include "iamf/obu/param_definitions/param_definition_base.h"
#include "iamf/obu/param_definitions/polar_param_definition.h"
#include "iamf/obu/polar_position_data.h"
#include "iamf/obu/types.h"

namespace iamf_tools {
namespace {

using ::absl_testing::IsOk;
using ::absl_testing::StatusIs;
using ::testing::IsEmpty;

ParamDefinition::BaseArgs MakeBaseArgs(DecodedUleb128 parameter_id = 1) {
  return {.parameter_id = parameter_id, .parameter_rate = 48000};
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

TEST(PositionStateTrackerStubs, UnimplementedMethodsClearOutputAndReturnError) {
  absl::StatusOr<PositionStateTracker> tracker =
      PositionStateTracker::Create(PolarParamDefinition(MakeBaseArgs()));
  absl::StatusOr<ResolvedPolarPositions> pos =
      ResolvedPolarPositions::Create(PolarPosition{});
  ASSERT_THAT(tracker, IsOk());
  ASSERT_THAT(pos, IsOk());
  std::vector<PositionStateTracker::PositionSegment> segments = {{10, *pos}};

  EXPECT_THAT(tracker->AddBlock(ParameterBlockWithData{}),
              StatusIs(absl::StatusCode::kUnimplemented));
  EXPECT_THAT(tracker->FindSegmentsStartingIn(0, 100, segments),
              StatusIs(absl::StatusCode::kUnimplemented));
  EXPECT_THAT(segments, IsEmpty());
  tracker->AdvanceTo(100);
}

}  // namespace
}  // namespace iamf_tools
