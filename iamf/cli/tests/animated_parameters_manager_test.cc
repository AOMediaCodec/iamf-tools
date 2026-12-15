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

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "iamf/cli/mix_gain_state_tracker.h"
#include "iamf/cli/position_state_tracker.h"
#include "iamf/cli/resolved_position_data.h"
#include "iamf/common/q_format_or_floating_point.h"
#include "iamf/obu/animated_parameter_data.h"
#include "iamf/obu/demixing_info_parameter_data.h"
#include "iamf/obu/mix_gain_parameter_data.h"
#include "iamf/obu/obu_header.h"
#include "iamf/obu/param_definitions/cart16_param_definition.h"
#include "iamf/obu/param_definitions/cart8_param_definition.h"
#include "iamf/obu/param_definitions/demixing_param_definition.h"
#include "iamf/obu/param_definitions/dual_cart16_param_definition.h"
#include "iamf/obu/param_definitions/dual_cart8_param_definition.h"
#include "iamf/obu/param_definitions/dual_polar_param_definition.h"
#include "iamf/obu/param_definitions/extended_param_definition.h"
#include "iamf/obu/param_definitions/mix_gain_param_definition.h"
#include "iamf/obu/param_definitions/momentary_loudness_param_definition.h"
#include "iamf/obu/param_definitions/param_definition_base.h"
#include "iamf/obu/param_definitions/polar_param_definition.h"
#include "iamf/obu/param_definitions/recon_gain_param_definition.h"
#include "iamf/obu/param_definitions/subblock_schedule.h"
#include "iamf/obu/parameter_block.h"
#include "iamf/obu/polar_position_data.h"
#include "iamf/obu/types.h"

namespace iamf_tools {
namespace {
using ::absl_testing::IsOk;
using ::absl_testing::StatusIs;
using ::testing::AllOf;
using ::testing::Field;
using MixGainSegment = MixGainStateTracker::MixGainSegment;
using PositionSegment = PositionStateTracker::PositionSegment;

ParamDefinition::BaseArgs Args(DecodedUleb128 id) {
  return {.parameter_id = id, .parameter_rate = 48000};
}

MixGainParamDefinition MixGainDef(DecodedUleb128 id, int16_t gain_q7_8 = 0) {
  MixGainParamDefinition def(Args(id));
  def.default_mix_gain_ = QFormatOrFloatingPoint::MakeFromQ7_8(gain_q7_8);
  return def;
}

PolarParamDefinition PolarDef(DecodedUleb128 id, int16_t azimuth = 0) {
  PolarParamDefinition def(Args(id));
  def.default_azimuth_ = azimuth;
  return def;
}

template <typename DataT>
absl::Status AddBlock(AnimatedParametersManager& manager,
                      const ParamDefinition& def, InternalTimestamp start,
                      DataT data) {
  const absl::StatusOr<SubblockSchedule> schedule =
      SubblockSchedule::CreateWithConstantSubblockDuration(1024, 1024);
  if (!schedule.ok()) {
    return absl::InternalError(schedule.status().message());
  }
  std::unique_ptr<ParameterBlockObu> obu =
      ParameterBlockObu::CreateMode1(ObuHeader{}, def, *schedule);
  if (obu == nullptr) {
    return absl::InternalError("CreateMode1 failed.");
  }
  obu->subblocks_[0] = std::make_unique<DataT>(std::move(data));
  return manager.AddParameterBlock({std::move(obu), start, start + 1024});
}

auto Step(int16_t value) {
  return AnimatedParameterData<int16_t>::MakeStep(value);
}

auto MixGainStepSegmentIs(uint32_t duration, int16_t gain) {
  return AllOf(Field(&MixGainSegment::duration, duration),
               Field(&MixGainSegment::mix_gain_parameter_data,
                     Field(&MixGainParameterData::param_data, Step(gain))));
}

auto PolarStepSegmentIs(uint32_t duration, int16_t azimuth) {
  return AllOf(
      Field(&PositionSegment::duration, duration),
      Field(&PositionSegment::position_data,
            testing::VariantWith<ResolvedPolarPositions>(
                testing::Property(&ResolvedPolarPositions::first_position,
                                  PolarPosition{.azimuth = Step(azimuth)}))));
}

TEST(Create, RegistersAnimatedTypesAndIgnoresNonAnimatedTypes) {
  const absl::StatusOr<AnimatedParametersManager> manager =
      AnimatedParametersManager::Create(
          {{1, MixGainDef(1)},
           {2, PolarDef(2)},
           {3, DualPolarParamDefinition(Args(3))},
           {4, Cart8ParamDefinition(Args(4))},
           {5, DualCart8ParamDefinition(Args(5))},
           {6, Cart16ParamDefinition(Args(6))},
           {7, DualCart16ParamDefinition(Args(7))},
           {8, DemixingParamDefinition(Args(8))},
           {9, ReconGainParamDefinition(Args(9), /*audio_element_id=*/100)},
           {10, MomentaryLoudnessParamDefinition(Args(10))},
           {11, ExtendedParamDefinition(
                    ParamDefinition::kParameterDefinitionReservedStart,
                    Args(11))}});

  EXPECT_THAT(AnimatedParametersManager::Create({}), IsOk());
  ASSERT_THAT(manager, IsOk());
  for (DecodedUleb128 id = 1; id <= 12; ++id) {
    EXPECT_EQ(manager->Contains(id), id <= 7) << "parameter_id=" << id;
  }
}

TEST(Create, RejectsMismatchedKeyAndInvalidPositionDefaults) {
  EXPECT_THAT(AnimatedParametersManager::Create({{1, MixGainDef(2)}}),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AnimatedParametersManager::Create(
                  {{1, DemixingParamDefinition(Args(2))}}),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AnimatedParametersManager::Create({{3, PolarDef(3, 181)}}),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(AddParameterBlock, RoutesMixGainAndPositionBlocksByParameterId) {
  absl::StatusOr<AnimatedParametersManager> manager =
      AnimatedParametersManager::Create({{1, MixGainDef(1, 100)},
                                         {2, MixGainDef(2, 200)},
                                         {3, PolarDef(3, 15)},
                                         {4, PolarDef(4, 30)}});
  ASSERT_THAT(manager, IsOk());
  std::vector<MixGainSegment> gains;
  std::vector<PositionSegment> positions;

  EXPECT_THAT(AddBlock(*manager, MixGainDef(1), 0,
                       MixGainParameterData::Make(Step(512))),
              IsOk());
  EXPECT_THAT(AddBlock(*manager, PolarDef(3), 0, PolarPositionData()), IsOk());
  EXPECT_THAT(manager->FindMixGainSegmentsStartingIn(1, 0, 1024, gains),
              IsOk());
  EXPECT_THAT(gains, testing::ElementsAre(MixGainStepSegmentIs(1024, 512)));
  EXPECT_THAT(manager->FindMixGainSegmentsStartingIn(2, 0, 1024, gains),
              IsOk());
  EXPECT_THAT(gains, testing::ElementsAre(MixGainStepSegmentIs(1024, 200)));
  EXPECT_THAT(manager->FindPositionSegmentsStartingIn(3, 0, 1024, positions),
              IsOk());
  EXPECT_THAT(positions, testing::ElementsAre(PolarStepSegmentIs(1024, 0)));
  EXPECT_THAT(manager->FindPositionSegmentsStartingIn(4, 0, 1024, positions),
              IsOk());
  EXPECT_THAT(positions, testing::ElementsAre(PolarStepSegmentIs(1024, 30)));
  EXPECT_THAT(AddBlock(*manager, MixGainDef(3), 1024, MixGainParameterData()),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(AddParameterBlock, RejectsNullObuUnregisteredIdAndTrackerErrors) {
  const DemixingParamDefinition demixing_2(Args(2));
  absl::StatusOr<AnimatedParametersManager> manager =
      AnimatedParametersManager::Create({{1, MixGainDef(1)}, {2, demixing_2}});
  ASSERT_THAT(manager, IsOk());

  EXPECT_THAT(manager->AddParameterBlock({nullptr, 0, 1024}),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(AddBlock(*manager, MixGainDef(3), 0, MixGainParameterData()),
              StatusIs(absl::StatusCode::kNotFound));
  EXPECT_THAT(AddBlock(*manager, demixing_2, 0, DemixingInfoParameterData()),
              StatusIs(absl::StatusCode::kNotFound));
  EXPECT_THAT(AddBlock(*manager, PolarDef(1), 0, PolarPositionData()),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(FindSegmentsStartingIn, ReturnsNotFoundAndClearsOutput) {
  absl::StatusOr<AnimatedParametersManager> manager =
      AnimatedParametersManager::Create({{1, MixGainDef(1)}, {2, PolarDef(2)}});
  ASSERT_THAT(manager, IsOk());
  absl::StatusOr<ResolvedPolarPositions> sentinel =
      ResolvedPolarPositions::Create(PolarPosition{});
  ASSERT_THAT(sentinel, IsOk());

  for (const DecodedUleb128 id : {99u, 2u}) {
    SCOPED_TRACE(id);
    std::vector<MixGainSegment> segments = {{1024, MixGainParameterData()}};
    EXPECT_THAT(manager->FindMixGainSegmentsStartingIn(id, 0, 1024, segments),
                StatusIs(absl::StatusCode::kNotFound));
    EXPECT_THAT(segments, testing::IsEmpty());
  }
  for (const DecodedUleb128 id : {99u, 1u}) {
    SCOPED_TRACE(id);
    std::vector<PositionSegment> segments = {{1024, *sentinel}};
    EXPECT_THAT(manager->FindPositionSegmentsStartingIn(id, 0, 1024, segments),
                StatusIs(absl::StatusCode::kNotFound));
    EXPECT_THAT(segments, testing::IsEmpty());
  }
}

TEST(AdvanceTo, AdvancesCutoffAcrossAllRegisteredTrackers) {
  absl::StatusOr<AnimatedParametersManager> manager =
      AnimatedParametersManager::Create({{1, MixGainDef(1)},
                                         {2, MixGainDef(2)},
                                         {3, PolarDef(3)},
                                         {4, PolarDef(4)}});
  ASSERT_THAT(manager, IsOk());
  std::vector<MixGainSegment> gains;
  std::vector<PositionSegment> positions;

  manager->AdvanceTo(480);

  for (const DecodedUleb128 id : {1u, 2u}) {
    SCOPED_TRACE(id);
    EXPECT_THAT(manager->FindMixGainSegmentsStartingIn(id, 0, 480, gains),
                StatusIs(absl::StatusCode::kInvalidArgument));
    EXPECT_THAT(gains, testing::IsEmpty());
    EXPECT_THAT(manager->FindMixGainSegmentsStartingIn(id, 480, 960, gains),
                IsOk());
  }
  for (const DecodedUleb128 id : {3u, 4u}) {
    SCOPED_TRACE(id);
    EXPECT_THAT(manager->FindPositionSegmentsStartingIn(id, 0, 480, positions),
                StatusIs(absl::StatusCode::kInvalidArgument));
    EXPECT_THAT(positions, testing::IsEmpty());
    EXPECT_THAT(
        manager->FindPositionSegmentsStartingIn(id, 480, 960, positions),
        IsOk());
  }
}
}  // namespace
}  // namespace iamf_tools
