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

#include "iamf/cli/mix_gain_state_tracker.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <utility>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/types/span.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "iamf/cli/parameter_block_with_data.h"
#include "iamf/common/q_format_or_floating_point.h"
#include "iamf/obu/animated_parameter_data.h"
#include "iamf/obu/demixing_info_parameter_data.h"
#include "iamf/obu/mix_gain_parameter_data.h"
#include "iamf/obu/obu_header.h"
#include "iamf/obu/param_definitions/demixing_param_definition.h"
#include "iamf/obu/param_definitions/mix_gain_param_definition.h"
#include "iamf/obu/param_definitions/param_definition_base.h"
#include "iamf/obu/param_definitions/subblock_schedule.h"
#include "iamf/obu/parameter_block.h"
#include "iamf/obu/types.h"

namespace iamf_tools {
namespace {

using ::absl_testing::IsOk;
using ::absl_testing::StatusIs;
using ::testing::NotNull;

constexpr DecodedUleb128 kParameterId = 100;
constexpr DecodedUleb128 kSmallerParameterId = 50;
constexpr DecodedUleb128 kLargerParameterId = 200;
constexpr DecodedUleb128 kParameterRate = 48000;
constexpr int16_t kDefaultMixGainQ7_8 = -256;  // -1.0 dB.

MixGainParamDefinition MakeMode1ParamDefinition(
    DecodedUleb128 parameter_id = kParameterId,
    int16_t default_mix_gain_q7_8 = kDefaultMixGainQ7_8) {
  MixGainParamDefinition param_definition(ParamDefinition::BaseArgs{
      .parameter_id = parameter_id,
      .parameter_rate = kParameterRate,
      .reserved = 0,
      .schedule = std::nullopt,
  });
  param_definition.default_mix_gain_ =
      QFormatOrFloatingPoint::MakeFromQ7_8(default_mix_gain_q7_8);
  return param_definition;
}

MixGainParameterData MakeStepData(int16_t start_q7_8) {
  return MixGainParameterData::Make(
      AnimatedParameterData<int16_t>::MakeStep(start_q7_8));
}

MixGainParameterData MakeLinearData(int16_t start_q7_8, int16_t end_q7_8) {
  return MixGainParameterData::Make(
      AnimatedParameterData<int16_t>::MakeLinear(start_q7_8, end_q7_8));
}

MixGainParameterData MakeBezierData(int16_t start_q7_8, int16_t end_q7_8,
                                    int16_t control_q7_8,
                                    uint8_t control_rel_time) {
  return MixGainParameterData::Make(AnimatedParameterData<int16_t>::MakeBezier(
      start_q7_8, end_q7_8, control_q7_8, control_rel_time));
}

MixGainParameterData MakeInterLinearData(int16_t end_q7_8) {
  return MixGainParameterData::Make(
      AnimatedParameterData<int16_t>::MakeInterLinear(end_q7_8));
}

MixGainParameterData MakeInterBezierData(int16_t end_q7_8, int16_t control_q7_8,
                                         uint8_t control_rel_time) {
  return MixGainParameterData::Make(
      AnimatedParameterData<int16_t>::MakeInterBezier(end_q7_8, control_q7_8,
                                                      control_rel_time));
}

ParameterBlockWithData MakeMode1MixGainBlock(
    const MixGainParamDefinition& param_definition,
    InternalTimestamp start_timestamp, InternalTimestamp end_timestamp,
    absl::Span<const DecodedUleb128> subblock_durations,
    absl::Span<const MixGainParameterData> subblock_data) {
  EXPECT_EQ(subblock_durations.size(), subblock_data.size());
  if (subblock_durations.size() != subblock_data.size()) {
    return ParameterBlockWithData{};
  }
  const absl::StatusOr<SubblockSchedule> schedule =
      SubblockSchedule::CreateWithVariableSubblockDuration(subblock_durations);
  EXPECT_THAT(schedule, IsOk());
  if (!schedule.ok()) {
    return ParameterBlockWithData{};
  }
  std::unique_ptr<ParameterBlockObu> obu =
      ParameterBlockObu::CreateMode1(ObuHeader(), param_definition, *schedule);
  EXPECT_THAT(obu, NotNull());
  if (obu == nullptr) {
    return ParameterBlockWithData{};
  }
  for (size_t i = 0; i < subblock_data.size(); ++i) {
    obu->subblocks_[i] =
        std::make_unique<MixGainParameterData>(subblock_data[i]);
  }
  return ParameterBlockWithData{
      .obu = std::move(obu),
      .start_timestamp = start_timestamp,
      .end_timestamp = end_timestamp,
  };
}

// Disallow binding temporaries because `ParameterBlockObu` stores a reference
// to `param_definition`.
ParameterBlockWithData MakeMode1MixGainBlock(
    const MixGainParamDefinition&&, InternalTimestamp, InternalTimestamp,
    absl::Span<const DecodedUleb128>,
    absl::Span<const MixGainParameterData>) = delete;

TEST(AddBlock, AcceptsValidExplicitMode0AndMode1Blocks) {
  const MixGainParamDefinition mode1_param_definition =
      MakeMode1ParamDefinition();
  MixGainStateTracker mode1_tracker =
      MixGainStateTracker::Make(mode1_param_definition);
  const absl::StatusOr<SubblockSchedule> mode0_schedule =
      SubblockSchedule::CreateWithConstantSubblockDuration(960, 400);
  ASSERT_THAT(mode0_schedule, IsOk());
  MixGainParamDefinition mode0_param_definition(ParamDefinition::BaseArgs{
      .parameter_id = kParameterId,
      .parameter_rate = kParameterRate,
      .reserved = 0,
      .schedule = *mode0_schedule,
  });
  mode0_param_definition.default_mix_gain_ =
      QFormatOrFloatingPoint::MakeFromQ7_8(kDefaultMixGainQ7_8);
  MixGainStateTracker mode0_tracker =
      MixGainStateTracker::Make(mode0_param_definition);
  std::unique_ptr<ParameterBlockObu> mode0_obu =
      ParameterBlockObu::CreateMode0(ObuHeader(), mode0_param_definition);
  ASSERT_THAT(mode0_obu, NotNull());
  ASSERT_EQ(mode0_obu->subblocks_.size(), 3);
  mode0_obu->subblocks_[0] =
      std::make_unique<MixGainParameterData>(MakeStepData(256));
  mode0_obu->subblocks_[1] =
      std::make_unique<MixGainParameterData>(MakeLinearData(256, 512));
  mode0_obu->subblocks_[2] = std::make_unique<MixGainParameterData>(
      MakeBezierData(512, 768, 640, 128));
  const ParameterBlockWithData mode0_block{
      .obu = std::move(mode0_obu),
      .start_timestamp = 0,
      .end_timestamp = 960,
  };

  EXPECT_THAT(mode1_tracker.AddBlock(MakeMode1MixGainBlock(
                  mode1_param_definition, 0, 960, {960}, {MakeStepData(256)})),
              IsOk());
  EXPECT_THAT(mode1_tracker.AddBlock(
                  MakeMode1MixGainBlock(mode1_param_definition, 960, 1920,
                                        {960}, {MakeLinearData(256, 512)})),
              IsOk());
  EXPECT_THAT(mode1_tracker.AddBlock(MakeMode1MixGainBlock(
                  mode1_param_definition, 2880, 3840, {960},
                  {MakeBezierData(512, 768, 640, 128)})),
              IsOk());
  EXPECT_THAT(mode1_tracker.AddBlock(MakeMode1MixGainBlock(
                  mode1_param_definition, 3840, 5280, {480, 480, 480},
                  {MakeStepData(0), MakeLinearData(0, 256),
                   MakeBezierData(256, 512, 384, 128)})),
              IsOk());
  EXPECT_THAT(mode0_tracker.AddBlock(mode0_block), IsOk());
}

TEST(AddBlock, RejectsMalformedBlockHeaderAndType) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  const MixGainParamDefinition smaller_id_def =
      MakeMode1ParamDefinition(kSmallerParameterId);
  const MixGainParamDefinition larger_id_def =
      MakeMode1ParamDefinition(kLargerParameterId);
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  const ParameterBlockWithData null_obu_block{
      .obu = nullptr, .start_timestamp = 0, .end_timestamp = 960};
  const absl::StatusOr<SubblockSchedule> demixing_schedule =
      SubblockSchedule::CreateWithConstantSubblockDuration(960, 960);
  ASSERT_THAT(demixing_schedule, IsOk());
  const DemixingParamDefinition demixing_def(ParamDefinition::BaseArgs{
      .parameter_id = kParameterId,
      .parameter_rate = kParameterRate,
      .reserved = 0,
      .schedule = *demixing_schedule,
  });
  std::unique_ptr<ParameterBlockObu> demixing_obu =
      ParameterBlockObu::CreateMode0(ObuHeader(), demixing_def);
  ASSERT_THAT(demixing_obu, NotNull());
  demixing_obu->subblocks_[0] = std::make_unique<DemixingInfoParameterData>();
  const ParameterBlockWithData demixing_block{
      .obu = std::move(demixing_obu),
      .start_timestamp = 0,
      .end_timestamp = 960,
  };
  ParameterBlockWithData too_few_subblocks = MakeMode1MixGainBlock(
      param_definition, 0, 960, {960}, {MakeStepData(256)});
  too_few_subblocks.obu->subblocks_.clear();
  ParameterBlockWithData too_many_subblocks = MakeMode1MixGainBlock(
      param_definition, 0, 960, {960}, {MakeStepData(256)});
  too_many_subblocks.obu->subblocks_.push_back(
      std::make_unique<MixGainParameterData>(MakeStepData(256)));

  EXPECT_THAT(tracker.AddBlock(null_obu_block),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  smaller_id_def, 0, 960, {960}, {MakeStepData(256)})),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  larger_id_def, 0, 960, {960}, {MakeStepData(256)})),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(tracker.AddBlock(demixing_block),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(tracker.AddBlock(too_few_subblocks),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(tracker.AddBlock(too_many_subblocks),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(AddBlock, RejectsInvalidTimestampsAndDurations) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  constexpr InternalTimestamp kMaxTimestamp =
      std::numeric_limits<InternalTimestamp>::max();

  EXPECT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(param_definition, 960, 960,
                                                     {960}, {MakeStepData(0)})),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(param_definition, 960, 480,
                                                     {480}, {MakeStepData(0)})),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 960, {480}, {MakeStepData(256)})),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 480, {960}, {MakeStepData(256)})),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, kMaxTimestamp - 99, kMaxTimestamp, {100},
                  {MakeStepData(256)})),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, kMaxTimestamp - 100, kMaxTimestamp, {100},
                  {MakeStepData(256)})),
              IsOk());
}

TEST(AddBlock, RejectsOverlappingAndOutOfOrderBlocks) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 960, 1920, {480, 480},
                  {MakeStepData(256), MakeStepData(512)})),
              IsOk());

  // Overlap by a single tick at the exact end boundary, plus an earlier block.
  EXPECT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 1919, 2879, {960}, {MakeStepData(512)})),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 960, {960}, {MakeStepData(128)})),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(AddBlock, RejectsInterLinearAndInterBezierAnimationTypes) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);

  EXPECT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 960, {960}, {MakeInterLinearData(256)})),
              StatusIs(absl::StatusCode::kUnimplemented));
  EXPECT_THAT(tracker.AddBlock(
                  MakeMode1MixGainBlock(param_definition, 0, 960, {960},
                                        {MakeInterBezierData(256, 128, 128)})),
              StatusIs(absl::StatusCode::kUnimplemented));
}

TEST(AddBlock, RejectsMidBlockFailureAtomicallyWithoutMutatingQueue) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  ParameterBlockWithData null_second_subblock =
      MakeMode1MixGainBlock(param_definition, 0, 960, {480, 480},
                            {MakeStepData(256), MakeStepData(512)});
  null_second_subblock.obu->subblocks_[1] = nullptr;
  const ParameterBlockWithData unsupported_second_subblock =
      MakeMode1MixGainBlock(param_definition, 0, 960, {480, 480},
                            {MakeStepData(256), MakeInterLinearData(512)});
  const ParameterBlockWithData valid_replacement_block = MakeMode1MixGainBlock(
      param_definition, 0, 960, {960}, {MakeStepData(256)});

  const absl::Status null_status = tracker.AddBlock(null_second_subblock);
  const absl::Status unsupported_status =
      tracker.AddBlock(unsupported_second_subblock);
  const absl::Status replacement_status =
      tracker.AddBlock(valid_replacement_block);

  EXPECT_THAT(null_status, StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(unsupported_status, StatusIs(absl::StatusCode::kUnimplemented));
  EXPECT_THAT(replacement_status, IsOk());
}

}  // namespace
}  // namespace iamf_tools
