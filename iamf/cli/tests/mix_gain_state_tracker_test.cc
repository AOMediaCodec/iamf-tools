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
#include <vector>

#include "absl/status/status.h"
#include "absl/status/status_macros.h"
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
using ::absl_testing::IsOkAndHolds;
using ::absl_testing::StatusIs;
using ::testing::AllOf;
using ::testing::ElementsAre;
using ::testing::Field;
using ::testing::IsEmpty;
using ::testing::NotNull;
using MixGainSegment = MixGainStateTracker::MixGainSegment;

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

auto SegmentIs(uint32_t duration, const MixGainParameterData& expected_data) {
  return AllOf(
      Field("duration", &MixGainSegment::duration, duration),
      Field("mix_gain_parameter_data", &MixGainSegment::mix_gain_parameter_data,
            Field("param_data", &MixGainParameterData::param_data,
                  expected_data.param_data)));
}

absl::StatusOr<std::vector<MixGainSegment>> QuerySegmentsStartingIn(
    const MixGainStateTracker& tracker, InternalTimestamp start_timestamp,
    InternalTimestamp end_timestamp) {
  std::vector<MixGainSegment> segments;
  ABSL_RETURN_IF_ERROR(
      tracker.GetSegmentsStartingIn(start_timestamp, end_timestamp, segments));
  return segments;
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

TEST(AddBlock, RejectsMidBlockFailureAtomicallyWithoutMutatingQueue) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  ParameterBlockWithData null_second_subblock =
      MakeMode1MixGainBlock(param_definition, 0, 960, {480, 480},
                            {MakeStepData(256), MakeStepData(512)});
  null_second_subblock.obu->subblocks_[1] = nullptr;
  const ParameterBlockWithData valid_replacement_block = MakeMode1MixGainBlock(
      param_definition, 0, 960, {960}, {MakeStepData(256)});

  const absl::Status null_status = tracker.AddBlock(null_second_subblock);
  const absl::Status replacement_status =
      tracker.AddBlock(valid_replacement_block);

  EXPECT_THAT(null_status, StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(replacement_status, IsOk());
}

TEST(GetSegmentsStartingIn, RejectsEmptyAndInvertedIntervals) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  const MixGainStateTracker tracker =
      MixGainStateTracker::Make(param_definition);

  const auto empty_result = QuerySegmentsStartingIn(tracker, 960, 960);
  const auto inverted_result = QuerySegmentsStartingIn(tracker, 960, 480);

  EXPECT_THAT(empty_result, StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(inverted_result, StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(GetSegmentsStartingIn, RejectsQueryStartingStrictlyInsideQueuedSubblock) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 960, {960}, {MakeStepData(256)})),
              IsOk());
  ASSERT_THAT(
      tracker.AddBlock(MakeMode1MixGainBlock(param_definition, 1000, 3400,
                                             {2400}, {MakeLinearData(0, 512)})),
      IsOk());

  const auto inside_single_frame_result =
      QuerySegmentsStartingIn(tracker, 480, 960);
  const auto inside_multi_frame_result =
      QuerySegmentsStartingIn(tracker, 1960, 2920);

  EXPECT_THAT(inside_single_frame_result,
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(inside_multi_frame_result,
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(GetSegmentsStartingIn, RejectsDurationExceedingUint32Max) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  const MixGainStateTracker empty_tracker =
      MixGainStateTracker::Make(param_definition);
  constexpr InternalTimestamp kMaxUint32 = std::numeric_limits<uint32_t>::max();
  constexpr InternalTimestamp kExceedsUint32 = kMaxUint32 + 1;
  MixGainStateTracker leading_gap_tracker =
      MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(leading_gap_tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, kExceedsUint32, kExceedsUint32 + 960, {960},
                  {MakeStepData(256)})),
              IsOk());
  MixGainStateTracker trailing_gap_tracker =
      MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(trailing_gap_tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 960, {960}, {MakeStepData(256)})),
              IsOk());

  const auto int64_range_result = QuerySegmentsStartingIn(
      empty_tracker, std::numeric_limits<InternalTimestamp>::min(),
      std::numeric_limits<InternalTimestamp>::max());
  const auto empty_overflow_result =
      QuerySegmentsStartingIn(empty_tracker, 0, kExceedsUint32);
  const auto leading_gap_overflow_result =
      QuerySegmentsStartingIn(leading_gap_tracker, 0, kExceedsUint32 + 960);
  const auto trailing_gap_overflow_result =
      QuerySegmentsStartingIn(trailing_gap_tracker, 0, 960 + kExceedsUint32);

  EXPECT_THAT(int64_range_result, StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(empty_overflow_result,
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(leading_gap_overflow_result,
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(trailing_gap_overflow_result,
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(GetSegmentsStartingIn, ReturnsDefaultMixGainSegmentWhenQueueIsEmpty) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  const MixGainStateTracker tracker =
      MixGainStateTracker::Make(param_definition);
  constexpr uint32_t kMaxUint32 = std::numeric_limits<uint32_t>::max();

  const auto standard_result = QuerySegmentsStartingIn(tracker, 0, 960);
  const auto max_duration_result =
      QuerySegmentsStartingIn(tracker, 0, kMaxUint32);
  const auto signed_span_result = QuerySegmentsStartingIn(tracker, -480, 480);

  EXPECT_THAT(standard_result, IsOkAndHolds(ElementsAre(SegmentIs(
                                   960, MakeStepData(kDefaultMixGainQ7_8)))));
  EXPECT_THAT(max_duration_result,
              IsOkAndHolds(ElementsAre(
                  SegmentIs(kMaxUint32, MakeStepData(kDefaultMixGainQ7_8)))));
  EXPECT_THAT(signed_span_result,
              IsOkAndHolds(ElementsAre(
                  SegmentIs(960, MakeStepData(kDefaultMixGainQ7_8)))));
}

TEST(GetSegmentsStartingIn,
     FillsLeadingMidFrameAndTrailingGapsWithDefaultMixGain) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 100, 300, {200}, {MakeStepData(256)})),
              IsOk());
  ASSERT_THAT(
      tracker.AddBlock(MakeMode1MixGainBlock(param_definition, 500, 700, {200},
                                             {MakeLinearData(256, 512)})),
      IsOk());

  const auto result = QuerySegmentsStartingIn(tracker, 0, 960);

  EXPECT_THAT(result, IsOkAndHolds(ElementsAre(
                          SegmentIs(100, MakeStepData(kDefaultMixGainQ7_8)),
                          SegmentIs(200, MakeStepData(256)),
                          SegmentIs(200, MakeStepData(kDefaultMixGainQ7_8)),
                          SegmentIs(200, MakeLinearData(256, 512)),
                          SegmentIs(260, MakeStepData(kDefaultMixGainQ7_8)))));
}

TEST(GetSegmentsStartingIn, UsesDefaultMixGainAfterBlocksWithoutLastValueHold) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker step_tracker =
      MixGainStateTracker::Make(param_definition);
  MixGainStateTracker linear_tracker =
      MixGainStateTracker::Make(param_definition);
  MixGainStateTracker bezier_tracker =
      MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(step_tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 960, {960}, {MakeStepData(256)})),
              IsOk());
  ASSERT_THAT(linear_tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 960, {960}, {MakeLinearData(256, 512)})),
              IsOk());
  ASSERT_THAT(bezier_tracker.AddBlock(
                  MakeMode1MixGainBlock(param_definition, 0, 960, {960},
                                        {MakeBezierData(512, 768, 640, 128)})),
              IsOk());

  const auto after_step_result =
      QuerySegmentsStartingIn(step_tracker, 960, 1920);
  const auto after_linear_result =
      QuerySegmentsStartingIn(linear_tracker, 960, 1920);
  const auto after_bezier_result =
      QuerySegmentsStartingIn(bezier_tracker, 960, 1920);

  EXPECT_THAT(after_step_result, IsOkAndHolds(ElementsAre(SegmentIs(
                                     960, MakeStepData(kDefaultMixGainQ7_8)))));
  EXPECT_THAT(after_linear_result,
              IsOkAndHolds(ElementsAre(
                  SegmentIs(960, MakeStepData(kDefaultMixGainQ7_8)))));
  EXPECT_THAT(after_bezier_result,
              IsOkAndHolds(ElementsAre(
                  SegmentIs(960, MakeStepData(kDefaultMixGainQ7_8)))));
}

TEST(GetSegmentsStartingIn, ReturnsFrameAlignedStepLinearAndBezierSubblocks) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 960, {960}, {MakeStepData(256)})),
              IsOk());
  ASSERT_THAT(
      tracker.AddBlock(MakeMode1MixGainBlock(param_definition, 960, 1920, {960},
                                             {MakeLinearData(256, 512)})),
      IsOk());
  ASSERT_THAT(tracker.AddBlock(
                  MakeMode1MixGainBlock(param_definition, 1920, 2880, {960},
                                        {MakeBezierData(512, 768, 640, 128)})),
              IsOk());

  const auto step_result = QuerySegmentsStartingIn(tracker, 0, 960);
  const auto linear_result = QuerySegmentsStartingIn(tracker, 960, 1920);
  const auto bezier_result = QuerySegmentsStartingIn(tracker, 1920, 2880);

  EXPECT_THAT(step_result,
              IsOkAndHolds(ElementsAre(SegmentIs(960, MakeStepData(256)))));
  EXPECT_THAT(
      linear_result,
      IsOkAndHolds(ElementsAre(SegmentIs(960, MakeLinearData(256, 512)))));
  EXPECT_THAT(bezier_result, IsOkAndHolds(ElementsAre(SegmentIs(
                                 960, MakeBezierData(512, 768, 640, 128)))));
}

TEST(GetSegmentsStartingIn, ReturnsUncutMultiFrameStepLinearAndBezierSegments) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker step_tracker =
      MixGainStateTracker::Make(param_definition);
  MixGainStateTracker linear_tracker =
      MixGainStateTracker::Make(param_definition);
  MixGainStateTracker bezier_tracker =
      MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(step_tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 2400, {2400}, {MakeStepData(256)})),
              IsOk());
  ASSERT_THAT(
      linear_tracker.AddBlock(MakeMode1MixGainBlock(
          param_definition, 0, 2400, {2400}, {MakeLinearData(256, 512)})),
      IsOk());
  ASSERT_THAT(bezier_tracker.AddBlock(
                  MakeMode1MixGainBlock(param_definition, 0, 2400, {2400},
                                        {MakeBezierData(512, 768, 640, 128)})),
              IsOk());

  const auto step_result = QuerySegmentsStartingIn(step_tracker, 0, 960);
  const auto linear_result = QuerySegmentsStartingIn(linear_tracker, 0, 960);
  const auto bezier_result = QuerySegmentsStartingIn(bezier_tracker, 0, 960);

  EXPECT_THAT(step_result,
              IsOkAndHolds(ElementsAre(SegmentIs(2400, MakeStepData(256)))));
  EXPECT_THAT(
      linear_result,
      IsOkAndHolds(ElementsAre(SegmentIs(2400, MakeLinearData(256, 512)))));
  EXPECT_THAT(bezier_result, IsOkAndHolds(ElementsAre(SegmentIs(
                                 2400, MakeBezierData(512, 768, 640, 128)))));
}

TEST(GetSegmentsStartingIn,
     ReturnsUncutStraddlingSubblockAndExcludesLaterSubblocks) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 2000, {400, 1000, 600},
                  {MakeStepData(256), MakeLinearData(256, 512),
                   MakeBezierData(512, 768, 640, 128)})),
              IsOk());

  const auto result = QuerySegmentsStartingIn(tracker, 0, 960);

  EXPECT_THAT(result, IsOkAndHolds(ElementsAre(
                          SegmentIs(400, MakeStepData(256)),
                          SegmentIs(1000, MakeLinearData(256, 512)))));
}

TEST(GetSegmentsStartingIn, SupportsMultiFrameProgressionAcrossUncutBlocks) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker trailing_gap_tracker =
      MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(
      trailing_gap_tracker.AddBlock(MakeMode1MixGainBlock(
          param_definition, 0, 2400, {2400}, {MakeLinearData(0, 1024)})),
      IsOk());
  MixGainStateTracker contiguous_block_tracker =
      MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(
      contiguous_block_tracker.AddBlock(MakeMode1MixGainBlock(
          param_definition, 0, 2400, {2400}, {MakeLinearData(0, 1024)})),
      IsOk());
  ASSERT_THAT(contiguous_block_tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 2400, 3360, {960}, {MakeStepData(1024)})),
              IsOk());

  const auto trailing_frame_0 =
      QuerySegmentsStartingIn(trailing_gap_tracker, 0, 960);
  const auto trailing_next =
      QuerySegmentsStartingIn(trailing_gap_tracker, 2400, 2880);
  const auto contiguous_frame_0 =
      QuerySegmentsStartingIn(contiguous_block_tracker, 0, 960);
  const auto contiguous_next =
      QuerySegmentsStartingIn(contiguous_block_tracker, 2400, 2880);

  EXPECT_THAT(
      trailing_frame_0,
      IsOkAndHolds(ElementsAre(SegmentIs(2400, MakeLinearData(0, 1024)))));
  EXPECT_THAT(trailing_next, IsOkAndHolds(ElementsAre(SegmentIs(
                                 480, MakeStepData(kDefaultMixGainQ7_8)))));
  EXPECT_THAT(
      contiguous_frame_0,
      IsOkAndHolds(ElementsAre(SegmentIs(2400, MakeLinearData(0, 1024)))));
  EXPECT_THAT(contiguous_next,
              IsOkAndHolds(ElementsAre(SegmentIs(960, MakeStepData(1024)))));
}

TEST(GetSegmentsStartingIn, ConstRepeatedQueriesReturnIdenticalSegments) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(
      tracker.AddBlock(MakeMode1MixGainBlock(param_definition, 200, 1400,
                                             {1200}, {MakeLinearData(0, 512)})),
      IsOk());
  const MixGainStateTracker& const_tracker = tracker;

  const auto first_result = QuerySegmentsStartingIn(const_tracker, 0, 960);
  const auto second_result = QuerySegmentsStartingIn(const_tracker, 0, 960);

  EXPECT_THAT(first_result,
              IsOkAndHolds(
                  ElementsAre(SegmentIs(200, MakeStepData(kDefaultMixGainQ7_8)),
                              SegmentIs(1200, MakeLinearData(0, 512)))));
  EXPECT_THAT(second_result,
              IsOkAndHolds(
                  ElementsAre(SegmentIs(200, MakeStepData(kDefaultMixGainQ7_8)),
                              SegmentIs(1200, MakeLinearData(0, 512)))));
}

TEST(GetSegmentsStartingIn, ReusesAndClearsOutputVectorOnSuccessAndError) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  constexpr InternalTimestamp kMaxUint32 = std::numeric_limits<uint32_t>::max();
  constexpr InternalTimestamp kExceedsUint32 = kMaxUint32 + 1;
  ASSERT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 960, {960}, {MakeStepData(256)})),
              IsOk());
  ASSERT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 960 + kExceedsUint32,
                  960 + kExceedsUint32 + 960, {960}, {MakeStepData(512)})),
              IsOk());
  std::vector<MixGainSegment> output_segments = {
      MixGainSegment{.duration = 123,
                     .mix_gain_parameter_data = MakeStepData(999)},
  };

  const absl::Status ok_status =
      tracker.GetSegmentsStartingIn(0, 960, output_segments);
  const std::vector<MixGainSegment> segments_after_ok = output_segments;
  const absl::Status invalid_window_status =
      tracker.GetSegmentsStartingIn(960, 960, output_segments);
  const bool empty_after_invalid_window = output_segments.empty();
  const absl::Status mid_gap_error_status = tracker.GetSegmentsStartingIn(
      0, 960 + kExceedsUint32 + 960, output_segments);
  const bool empty_after_mid_gap_error = output_segments.empty();
  const absl::Status trailing_gap_error_status =
      tracker.GetSegmentsStartingIn(0, 960 + kExceedsUint32, output_segments);
  const bool empty_after_trailing_gap_error = output_segments.empty();

  EXPECT_THAT(ok_status, IsOk());
  EXPECT_THAT(segments_after_ok,
              ElementsAre(SegmentIs(960, MakeStepData(256))));
  EXPECT_THAT(invalid_window_status,
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_TRUE(empty_after_invalid_window);
  EXPECT_THAT(mid_gap_error_status,
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_TRUE(empty_after_mid_gap_error);
  EXPECT_THAT(trailing_gap_error_status,
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_TRUE(empty_after_trailing_gap_error);
}

TEST(AddBlock, LeavesStateUnchangedWhenLaterSubblockFailsValidation) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 960, {960}, {MakeStepData(256)})),
              IsOk());
  ParameterBlockWithData null_second_subblock =
      MakeMode1MixGainBlock(param_definition, 960, 1920, {480, 480},
                            {MakeStepData(768), MakeStepData(1024)});
  null_second_subblock.obu->subblocks_[1] = nullptr;
  const ParameterBlockWithData mismatched_sum_block =
      MakeMode1MixGainBlock(param_definition, 960, 1920, {480, 520},
                            {MakeStepData(768), MakeStepData(1024)});
  constexpr InternalTimestamp kMaxTimestamp =
      std::numeric_limits<InternalTimestamp>::max();
  const ParameterBlockWithData overflow_second_subblock = MakeMode1MixGainBlock(
      param_definition, kMaxTimestamp - 500, kMaxTimestamp, {480, 100},
      {MakeStepData(768), MakeStepData(1024)});
  const ParameterBlockWithData follow_up_block = MakeMode1MixGainBlock(
      param_definition, 960, 1920, {960}, {MakeLinearData(256, 512)});

  const absl::Status null_status = tracker.AddBlock(null_second_subblock);
  const absl::Status mismatched_sum_status =
      tracker.AddBlock(mismatched_sum_block);
  const absl::Status overflow_status =
      tracker.AddBlock(overflow_second_subblock);
  const auto gap_before_followup = QuerySegmentsStartingIn(tracker, 960, 1920);
  const auto tail_gap_before_followup =
      QuerySegmentsStartingIn(tracker, kMaxTimestamp - 500, kMaxTimestamp);
  const absl::Status follow_up_status = tracker.AddBlock(follow_up_block);
  const auto follow_up_segments = QuerySegmentsStartingIn(tracker, 960, 1920);

  EXPECT_THAT(null_status, StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(mismatched_sum_status,
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(overflow_status, StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(gap_before_followup,
              IsOkAndHolds(ElementsAre(
                  SegmentIs(960, MakeStepData(kDefaultMixGainQ7_8)))));
  EXPECT_THAT(tail_gap_before_followup,
              IsOkAndHolds(ElementsAre(
                  SegmentIs(500, MakeStepData(kDefaultMixGainQ7_8)))));
  EXPECT_THAT(follow_up_status, IsOk());
  EXPECT_THAT(
      follow_up_segments,
      IsOkAndHolds(ElementsAre(SegmentIs(960, MakeLinearData(256, 512)))));
}

TEST(GetSegmentsStartingIn,
     ReturnsUncutSegmentsForMode0AndConstantSubblockRemainder) {
  const absl::StatusOr<SubblockSchedule> schedule =
      SubblockSchedule::CreateWithConstantSubblockDuration(960, 400);
  ASSERT_THAT(schedule, IsOk());
  MixGainParamDefinition param_definition(ParamDefinition::BaseArgs{
      .parameter_id = kParameterId,
      .parameter_rate = kParameterRate,
      .reserved = 0,
      .schedule = *schedule,
  });
  param_definition.default_mix_gain_ =
      QFormatOrFloatingPoint::MakeFromQ7_8(kDefaultMixGainQ7_8);
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  std::unique_ptr<ParameterBlockObu> obu =
      ParameterBlockObu::CreateMode0(ObuHeader(), param_definition);
  ASSERT_THAT(obu, NotNull());
  ASSERT_EQ(obu->subblocks_.size(), 3);
  obu->subblocks_[0] =
      std::make_unique<MixGainParameterData>(MakeStepData(256));
  obu->subblocks_[1] =
      std::make_unique<MixGainParameterData>(MakeLinearData(256, 512));
  obu->subblocks_[2] = std::make_unique<MixGainParameterData>(
      MakeBezierData(512, 768, 640, 128));
  const ParameterBlockWithData block{
      .obu = std::move(obu),
      .start_timestamp = 0,
      .end_timestamp = 960,
  };

  const absl::Status add_status = tracker.AddBlock(block);
  const auto result = QuerySegmentsStartingIn(tracker, 0, 960);

  EXPECT_THAT(add_status, IsOk());
  EXPECT_THAT(result, IsOkAndHolds(ElementsAre(
                          SegmentIs(400, MakeStepData(256)),
                          SegmentIs(400, MakeLinearData(256, 512)),
                          SegmentIs(160, MakeBezierData(512, 768, 640, 128)))));
}

TEST(GetSegmentsStartingIn, HandlesNegativeAndZeroCrossingTimestamps) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, -960, 0, {960}, {MakeStepData(256)})),
              IsOk());
  ASSERT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 960, {960}, {MakeLinearData(256, 512)})),
              IsOk());

  const auto result = QuerySegmentsStartingIn(tracker, -960, 960);

  EXPECT_THAT(result, IsOkAndHolds(ElementsAre(
                          SegmentIs(960, MakeStepData(256)),
                          SegmentIs(960, MakeLinearData(256, 512)))));
}

TEST(GetSegmentsStartingIn, HandlesInt64MinAndMaxTimestampBoundaries) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  constexpr InternalTimestamp kMinTimestamp =
      std::numeric_limits<InternalTimestamp>::min();
  constexpr InternalTimestamp kMaxTimestamp =
      std::numeric_limits<InternalTimestamp>::max();
  const ParameterBlockWithData min_block =
      MakeMode1MixGainBlock(param_definition, kMinTimestamp,
                            kMinTimestamp + 960, {960}, {MakeStepData(256)});
  const ParameterBlockWithData max_block =
      MakeMode1MixGainBlock(param_definition, kMaxTimestamp - 960,
                            kMaxTimestamp, {960}, {MakeLinearData(256, 512)});
  const ParameterBlockWithData overlapping_max_block =
      MakeMode1MixGainBlock(param_definition, kMaxTimestamp - 480,
                            kMaxTimestamp, {480}, {MakeStepData(768)});

  const absl::Status min_add_status = tracker.AddBlock(min_block);
  const absl::Status max_add_status = tracker.AddBlock(max_block);
  const absl::Status overlap_status = tracker.AddBlock(overlapping_max_block);
  const auto min_segments =
      QuerySegmentsStartingIn(tracker, kMinTimestamp, kMinTimestamp + 960);
  const auto max_segments =
      QuerySegmentsStartingIn(tracker, kMaxTimestamp - 960, kMaxTimestamp);

  EXPECT_THAT(min_add_status, IsOk());
  EXPECT_THAT(max_add_status, IsOk());
  EXPECT_THAT(overlap_status, StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(min_segments,
              IsOkAndHolds(ElementsAre(SegmentIs(960, MakeStepData(256)))));
  EXPECT_THAT(
      max_segments,
      IsOkAndHolds(ElementsAre(SegmentIs(960, MakeLinearData(256, 512)))));
}

TEST(AdvanceTo, EvictsEntriesEndingAtOrBeforeCutoffAndRejectsPastQueries) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 960, {960}, {MakeStepData(256)})),
              IsOk());
  ASSERT_THAT(
      tracker.AddBlock(MakeMode1MixGainBlock(param_definition, 960, 1920, {960},
                                             {MakeLinearData(256, 512)})),
      IsOk());

  tracker.AdvanceTo(959);
  const auto past_before_cutoff = QuerySegmentsStartingIn(tracker, 0, 960);
  const auto straddling_tail_at_cutoff =
      QuerySegmentsStartingIn(tracker, 959, 960);
  const auto second_before_cutoff = QuerySegmentsStartingIn(tracker, 960, 1920);
  tracker.AdvanceTo(960);
  const auto past_after_cutoff = QuerySegmentsStartingIn(tracker, 0, 960);
  const auto second_after_cutoff = QuerySegmentsStartingIn(tracker, 960, 1920);

  EXPECT_THAT(past_before_cutoff, StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(straddling_tail_at_cutoff, IsOkAndHolds(IsEmpty()));
  EXPECT_THAT(
      second_before_cutoff,
      IsOkAndHolds(ElementsAre(SegmentIs(960, MakeLinearData(256, 512)))));
  EXPECT_THAT(past_after_cutoff, StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(
      second_after_cutoff,
      IsOkAndHolds(ElementsAre(SegmentIs(960, MakeLinearData(256, 512)))));
}

TEST(AdvanceTo, RejectsAddBlockPrecedingCutoffAndAcceptsAtCutoff) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker gap_tracker = MixGainStateTracker::Make(param_definition);
  MixGainStateTracker evicted_tracker =
      MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(evicted_tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 960, {960}, {MakeStepData(256)})),
              IsOk());
  const ParameterBlockWithData one_tick_before_cutoff = MakeMode1MixGainBlock(
      param_definition, 959, 1919, {960}, {MakeStepData(512)});
  const ParameterBlockWithData overlapping_evicted = MakeMode1MixGainBlock(
      param_definition, 480, 1440, {960}, {MakeStepData(512)});
  const ParameterBlockWithData at_cutoff_for_gap = MakeMode1MixGainBlock(
      param_definition, 960, 1920, {960}, {MakeStepData(512)});
  const ParameterBlockWithData at_cutoff_for_evicted = MakeMode1MixGainBlock(
      param_definition, 960, 1920, {960}, {MakeStepData(512)});

  gap_tracker.AdvanceTo(960);
  evicted_tracker.AdvanceTo(960);
  const absl::Status gap_before_status =
      gap_tracker.AddBlock(one_tick_before_cutoff);
  const absl::Status gap_at_cutoff_status =
      gap_tracker.AddBlock(at_cutoff_for_gap);
  const absl::Status evicted_overlap_status =
      evicted_tracker.AddBlock(overlapping_evicted);
  const absl::Status evicted_at_cutoff_status =
      evicted_tracker.AddBlock(at_cutoff_for_evicted);

  EXPECT_THAT(gap_before_status, StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(gap_at_cutoff_status, IsOk());
  EXPECT_THAT(evicted_overlap_status,
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(evicted_at_cutoff_status, IsOk());
}

TEST(AdvanceTo, IsSafeNoOpOnEmptyTrackerAndEarlierCutoff) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker empty_tracker =
      MixGainStateTracker::Make(param_definition);
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 960, {960}, {MakeStepData(256)})),
              IsOk());
  ASSERT_THAT(
      tracker.AddBlock(MakeMode1MixGainBlock(param_definition, 960, 1920, {960},
                                             {MakeLinearData(256, 512)})),
      IsOk());

  empty_tracker.AdvanceTo(0);
  empty_tracker.AdvanceTo(960);
  const auto empty_past_result = QuerySegmentsStartingIn(empty_tracker, 0, 960);
  const auto empty_future_result =
      QuerySegmentsStartingIn(empty_tracker, 960, 1920);
  tracker.AdvanceTo(960);
  tracker.AdvanceTo(480);
  const auto evicted_range_result = QuerySegmentsStartingIn(tracker, 480, 960);
  const auto active_range_result = QuerySegmentsStartingIn(tracker, 960, 1920);

  EXPECT_THAT(empty_past_result, StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(empty_future_result,
              IsOkAndHolds(ElementsAre(
                  SegmentIs(960, MakeStepData(kDefaultMixGainQ7_8)))));
  EXPECT_THAT(evicted_range_result,
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(
      active_range_result,
      IsOkAndHolds(ElementsAre(SegmentIs(960, MakeLinearData(256, 512)))));
}

TEST(GetSegmentsStartingIn,
     SkipsStraddlingSubblockAfterAdvanceToAndEmitsRemainder) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 1920, {500, 900, 520},
                  {MakeStepData(256), MakeLinearData(256, 512),
                   MakeBezierData(512, 768, 640, 128)})),
              IsOk());
  const MixGainStateTracker& const_tracker = tracker;

  const auto frame_0 = QuerySegmentsStartingIn(const_tracker, 0, 960);
  tracker.AdvanceTo(960);
  const auto frame_1_layout_a =
      QuerySegmentsStartingIn(const_tracker, 960, 1920);
  const auto frame_1_layout_b =
      QuerySegmentsStartingIn(const_tracker, 960, 1920);
  tracker.AdvanceTo(1920);
  const auto frame_2_gap = QuerySegmentsStartingIn(const_tracker, 1920, 2880);

  EXPECT_THAT(frame_0, IsOkAndHolds(ElementsAre(
                           SegmentIs(500, MakeStepData(256)),
                           SegmentIs(900, MakeLinearData(256, 512)))));
  EXPECT_THAT(frame_1_layout_a, IsOkAndHolds(ElementsAre(SegmentIs(
                                    520, MakeBezierData(512, 768, 640, 128)))));
  EXPECT_THAT(frame_1_layout_b, IsOkAndHolds(ElementsAre(SegmentIs(
                                    520, MakeBezierData(512, 768, 640, 128)))));
  EXPECT_THAT(frame_2_gap, IsOkAndHolds(ElementsAre(SegmentIs(
                               960, MakeStepData(kDefaultMixGainQ7_8)))));
}

TEST(GetSegmentsStartingIn,
     ReturnsEmptyWhenStraddlingSubblockCoversEntireFrame) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(
      tracker.AddBlock(MakeMode1MixGainBlock(param_definition, 0, 2880, {2880},
                                             {MakeLinearData(0, 1024)})),
      IsOk());

  const auto frame_0 = QuerySegmentsStartingIn(tracker, 0, 960);
  tracker.AdvanceTo(960);
  const auto frame_1 = QuerySegmentsStartingIn(tracker, 960, 1920);
  tracker.AdvanceTo(1920);
  const auto frame_2 = QuerySegmentsStartingIn(tracker, 1920, 2880);
  tracker.AdvanceTo(2880);
  const auto frame_3_gap = QuerySegmentsStartingIn(tracker, 2880, 3840);

  EXPECT_THAT(
      frame_0,
      IsOkAndHolds(ElementsAre(SegmentIs(2880, MakeLinearData(0, 1024)))));
  EXPECT_THAT(frame_1, IsOkAndHolds(IsEmpty()));
  EXPECT_THAT(frame_2, IsOkAndHolds(IsEmpty()));
  EXPECT_THAT(frame_3_gap, IsOkAndHolds(ElementsAre(SegmentIs(
                               960, MakeStepData(kDefaultMixGainQ7_8)))));
}

TEST(GetSegmentsStartingIn,
     EmitsDefaultGapAfterStraddlingSubblockEndsMidFrame) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker trailing_gap_tracker =
      MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(trailing_gap_tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 1400, {1400}, {MakeStepData(256)})),
              IsOk());
  MixGainStateTracker interior_gap_tracker =
      MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(interior_gap_tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 1200, {1200}, {MakeStepData(256)})),
              IsOk());
  ASSERT_THAT(interior_gap_tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 1500, 1920, {420}, {MakeStepData(512)})),
              IsOk());

  trailing_gap_tracker.AdvanceTo(960);
  const auto trailing_gap_frame_1 =
      QuerySegmentsStartingIn(trailing_gap_tracker, 960, 1920);
  interior_gap_tracker.AdvanceTo(960);
  const auto interior_gap_frame_1 =
      QuerySegmentsStartingIn(interior_gap_tracker, 960, 1920);

  EXPECT_THAT(trailing_gap_frame_1,
              IsOkAndHolds(ElementsAre(
                  SegmentIs(520, MakeStepData(kDefaultMixGainQ7_8)))));
  EXPECT_THAT(interior_gap_frame_1,
              IsOkAndHolds(
                  ElementsAre(SegmentIs(300, MakeStepData(kDefaultMixGainQ7_8)),
                              SegmentIs(420, MakeStepData(512)))));
}

TEST(GetSegmentsStartingIn,
     RejectsStraddlingSubblockWhenAdvanceToNotAtStartTimestamp) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(
      tracker.AddBlock(MakeMode1MixGainBlock(param_definition, 0, 2880, {2880},
                                             {MakeLinearData(0, 1024)})),
      IsOk());

  tracker.AdvanceTo(960);
  const auto skipped_frame_1 = QuerySegmentsStartingIn(tracker, 1920, 2880);

  EXPECT_THAT(skipped_frame_1, StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(GetSegmentsStartingIn,
     ResolvesInterLinearAndInterBezierAtStreamStartFromDefaultGain) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker linear_tracker =
      MixGainStateTracker::Make(param_definition);
  MixGainStateTracker bezier_tracker =
      MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(linear_tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 960, {960}, {MakeInterLinearData(512)})),
              IsOk());
  ASSERT_THAT(bezier_tracker.AddBlock(
                  MakeMode1MixGainBlock(param_definition, 0, 960, {960},
                                        {MakeInterBezierData(512, 128, 64)})),
              IsOk());

  const auto linear_result = QuerySegmentsStartingIn(linear_tracker, 0, 960);
  const auto bezier_result = QuerySegmentsStartingIn(bezier_tracker, 0, 960);

  EXPECT_THAT(linear_result,
              IsOkAndHolds(ElementsAre(
                  SegmentIs(960, MakeLinearData(kDefaultMixGainQ7_8, 512)))));
  EXPECT_THAT(bezier_result,
              IsOkAndHolds(ElementsAre(SegmentIs(
                  960, MakeBezierData(kDefaultMixGainQ7_8, 512, 128, 64)))));
}

TEST(GetSegmentsStartingIn, ResolvesChainedInterAnimationsWithinBlock) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(
      tracker.AddBlock(MakeMode1MixGainBlock(
          param_definition, 0, 1920, {480, 480, 480, 480},
          {MakeStepData(256), MakeInterLinearData(512),
           MakeInterBezierData(768, 640, 128), MakeInterLinearData(-128)})),
      IsOk());

  const auto result = QuerySegmentsStartingIn(tracker, 0, 1920);

  EXPECT_THAT(result, IsOkAndHolds(ElementsAre(
                          SegmentIs(480, MakeStepData(256)),
                          SegmentIs(480, MakeLinearData(256, 512)),
                          SegmentIs(480, MakeBezierData(512, 768, 640, 128)),
                          SegmentIs(480, MakeLinearData(768, -128)))));
}

TEST(GetSegmentsStartingIn, ResolvesContiguousInterAnimationsAcrossBlocks) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, -960, 0, {960}, {MakeStepData(256)})),
              IsOk());
  ASSERT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 960, {960}, {MakeInterLinearData(512)})),
              IsOk());
  ASSERT_THAT(
      tracker.AddBlock(MakeMode1MixGainBlock(param_definition, 960, 1920, {960},
                                             {MakeLinearData(0, 1024)})),
      IsOk());
  ASSERT_THAT(tracker.AddBlock(
                  MakeMode1MixGainBlock(param_definition, 1920, 2880, {960},
                                        {MakeInterBezierData(1280, 1152, 64)})),
              IsOk());
  ASSERT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 2880, 3840, {960},
                  {MakeBezierData(1280, 1536, 1408, 128)})),
              IsOk());
  ASSERT_THAT(
      tracker.AddBlock(MakeMode1MixGainBlock(
          param_definition, 3840, 4800, {960}, {MakeInterLinearData(1792)})),
      IsOk());

  const auto result = QuerySegmentsStartingIn(tracker, -960, 4800);

  EXPECT_THAT(result, IsOkAndHolds(ElementsAre(
                          SegmentIs(960, MakeStepData(256)),
                          SegmentIs(960, MakeLinearData(256, 512)),
                          SegmentIs(960, MakeLinearData(0, 1024)),
                          SegmentIs(960, MakeBezierData(1024, 1280, 1152, 64)),
                          SegmentIs(960, MakeBezierData(1280, 1536, 1408, 128)),
                          SegmentIs(960, MakeLinearData(1536, 1792)))));
}

TEST(GetSegmentsStartingIn, ResolvesInterAnimationsAfterGapFromDefaultGain) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 960, {960}, {MakeStepData(512)})),
              IsOk());
  ASSERT_THAT(
      tracker.AddBlock(MakeMode1MixGainBlock(
          param_definition, 1920, 2880, {960}, {MakeInterLinearData(1024)})),
      IsOk());
  ASSERT_THAT(tracker.AddBlock(
                  MakeMode1MixGainBlock(param_definition, 3840, 4800, {960},
                                        {MakeInterBezierData(768, 256, 192)})),
              IsOk());

  const auto result = QuerySegmentsStartingIn(tracker, 0, 4800);

  EXPECT_THAT(
      result,
      IsOkAndHolds(ElementsAre(
          SegmentIs(960, MakeStepData(512)),
          SegmentIs(960, MakeStepData(kDefaultMixGainQ7_8)),
          SegmentIs(960, MakeLinearData(kDefaultMixGainQ7_8, 1024)),
          SegmentIs(960, MakeStepData(kDefaultMixGainQ7_8)),
          SegmentIs(960, MakeBezierData(kDefaultMixGainQ7_8, 768, 256, 192)))));
}

TEST(AdvanceTo, ResolvesContiguousAndGappedInterBlocksAcrossEviction) {
  const MixGainParamDefinition param_definition = MakeMode1ParamDefinition();
  MixGainStateTracker tracker = MixGainStateTracker::Make(param_definition);
  ASSERT_THAT(tracker.AddBlock(MakeMode1MixGainBlock(
                  param_definition, 0, 960, {960}, {MakeLinearData(0, 512)})),
              IsOk());

  tracker.AdvanceTo(960);
  ASSERT_THAT(
      tracker.AddBlock(MakeMode1MixGainBlock(param_definition, 960, 1920, {960},
                                             {MakeInterLinearData(768)})),
      IsOk());
  const auto contiguous_result = QuerySegmentsStartingIn(tracker, 960, 1920);
  tracker.AdvanceTo(1920);
  ASSERT_THAT(tracker.AddBlock(
                  MakeMode1MixGainBlock(param_definition, 2880, 3840, {960},
                                        {MakeInterBezierData(1024, 256, 192)})),
              IsOk());
  const auto gapped_result = QuerySegmentsStartingIn(tracker, 2880, 3840);

  EXPECT_THAT(
      contiguous_result,
      IsOkAndHolds(ElementsAre(SegmentIs(960, MakeLinearData(512, 768)))));
  EXPECT_THAT(gapped_result,
              IsOkAndHolds(ElementsAre(SegmentIs(
                  960, MakeBezierData(kDefaultMixGainQ7_8, 1024, 256, 192)))));
}

}  // namespace
}  // namespace iamf_tools
