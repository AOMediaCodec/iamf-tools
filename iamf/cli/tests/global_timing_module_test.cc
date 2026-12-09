/*
 * Copyright (c) 2023, Alliance for Open Media. All rights reserved
 *
 * This source code is subject to the terms of the BSD 3-Clause Clear
 * License and the Alliance for Open Media Patent License 1.0. If the BSD
 * 3-Clause Clear License was not distributed with this source code in the
 * LICENSE file, you can obtain it at
 * www.aomedia.org/license/software-license/bsd-3-c-c. If the Alliance for
 * Open Media Patent License 1.0 was not distributed with this source code
 * in the PATENTS file, you can obtain it at www.aomedia.org/license/patent.
 */
#include "iamf/cli/global_timing_module.h"

#include <cstdint>
#include <limits>
#include <memory>
#include <optional>

#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/types/span.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "iamf/cli/descriptor_obus.h"
#include "iamf/cli/proto/parameter_block.pb.h"
#include "iamf/cli/proto/user_metadata.pb.h"
#include "iamf/cli/tests/cli_test_utils.h"
#include "iamf/obu/param_definitions/mix_gain_param_definition.h"
#include "iamf/obu/param_definitions/param_definition_variant.h"
#include "iamf/obu/types.h"

namespace iamf_tools {
namespace {

using ::absl_testing::IsOk;
using ::absl_testing::StatusIs;
using ::testing::IsNull;
using ::testing::Not;
using ::testing::NotNull;
using CodecConfigsById = DescriptorObus::CodecConfigsById;
using AudioElementsById = DescriptorObus::AudioElementsById;

constexpr DecodedUleb128 kSampleRate = 48000;
constexpr DecodedUleb128 kFirstAudioFrameId = 1000;
constexpr DecodedUleb128 kFirstParameterId = 0;

// Normally the `ParamDefinitions` are stored in the descriptor OBUs. Tests can
// hold the raw definitions, for simplicity tests can hold the raw
// definitions and use this function to adapt to a map of pointers for the API.
absl::flat_hash_map<DecodedUleb128, ParamDefinitionVariant>
GetParamDefinitionVariantMap(
    const absl::flat_hash_map<DecodedUleb128, MixGainParamDefinition>&
        param_definitions) {
  absl::flat_hash_map<DecodedUleb128, ParamDefinitionVariant>
      param_definition_variants;
  for (const auto& [parameter_id, param_definition] : param_definitions) {
    param_definition_variants.insert({parameter_id, param_definition});
  }
  return param_definition_variants;
}

DescriptorObus MakeObusForSubstreamIds(
    absl::Span<const DecodedUleb128> substream_ids) {
  DescriptorObus descriptor_obus;
  constexpr DecodedUleb128 kCodecConfigId = 0;
  constexpr DecodedUleb128 kFirstAudioElementId = 0;
  AddLpcmCodecConfigWithIdAndSampleRate(kCodecConfigId, kSampleRate,
                                        descriptor_obus.codec_config_obus);
  AddAmbisonicsMonoAudioElementWithSubstreamIds(
      kFirstAudioElementId, kCodecConfigId, substream_ids,
      descriptor_obus.codec_config_obus, descriptor_obus.audio_elements);
  return descriptor_obus;
}

TEST(Create, SucceedsForEmptyAudioElementsAndParamDefinitions) {
  const AudioElementsById kEmptyAudioElements;
  const absl::flat_hash_map<DecodedUleb128, ParamDefinitionVariant>
      kEmptyParamDefinitionVariants;

  // OK. To support "trivial IA Sequences" it is convenient to be able to
  // support a null case.
  EXPECT_THAT(GlobalTimingModule::Create(kEmptyAudioElements,
                                         kEmptyParamDefinitionVariants),
              NotNull());
}

TEST(Create, FailsForDuplicateSubstreamIdsAcrossAudioElements) {
  CodecConfigsById codec_config_obus;
  AudioElementsById audio_elements;
  constexpr DecodedUleb128 kFirstSubstreamId = 1000;  // Arbitrary.
  constexpr DecodedUleb128 kReusedSubstreamId = kFirstSubstreamId;
  constexpr DecodedUleb128 kCodecConfigId = 0;
  constexpr DecodedUleb128 kFirstAudioElementId = 0;
  constexpr DecodedUleb128 kSecondAudioElementId = 1;
  AddLpcmCodecConfigWithIdAndSampleRate(kCodecConfigId, kSampleRate,
                                        codec_config_obus);
  // Among the two audio elements, the substream ID is duplicated.
  AddAmbisonicsMonoAudioElementWithSubstreamIds(
      kFirstAudioElementId, kCodecConfigId, {kFirstSubstreamId},
      codec_config_obus, audio_elements);
  AddAmbisonicsMonoAudioElementWithSubstreamIds(
      kSecondAudioElementId, kCodecConfigId, {kReusedSubstreamId},
      codec_config_obus, audio_elements);

  const absl::flat_hash_map<DecodedUleb128, ParamDefinitionVariant>
      kEmptyParamDefinitionVariants;

  EXPECT_THAT(
      GlobalTimingModule::Create(audio_elements, kEmptyParamDefinitionVariants),
      IsNull());
}

TEST(Create, FailsForParameterIdWithZeroRate) {
  constexpr DecodedUleb128 kInvalidParameterRate = 0;
  const AudioElementsById kEmptyAudioElements;
  absl::flat_hash_map<DecodedUleb128, MixGainParamDefinition> param_definitions;
  // The timing model does not care about the specific type of parameter. Use a
  // generic one.
  AddParamDefinitionWithMode0AndOneSubblock(
      kFirstParameterId, kInvalidParameterRate, 64, param_definitions);

  EXPECT_THAT(
      GlobalTimingModule::Create(
          kEmptyAudioElements, GetParamDefinitionVariantMap(param_definitions)),
      IsNull());
}

TEST(GetNextAudioFrameTimestamp, AdvancesTimestampsForSingleSubstream) {
  const DescriptorObus descriptor_obus =
      MakeObusForSubstreamIds({kFirstAudioFrameId});
  const absl::flat_hash_map<DecodedUleb128, ParamDefinitionVariant>
      kEmptyParamDefinitionVariants;
  auto global_timing_module = GlobalTimingModule::Create(
      descriptor_obus.audio_elements, kEmptyParamDefinitionVariants);
  ASSERT_THAT(global_timing_module, NotNull());

  constexpr uint32_t kDuration = 128;
  InternalTimestamp start_timestamp;
  InternalTimestamp end_timestamp;
  EXPECT_THAT(
      global_timing_module->GetNextAudioFrameTimestamps(
          kFirstAudioFrameId, kDuration, start_timestamp, end_timestamp),
      IsOk());

  EXPECT_EQ(start_timestamp, 0);
  EXPECT_EQ(end_timestamp, kDuration);
}

TEST(GetNextAudioFrameTimestamp, AdvancesTimestampsEachSubsteamIndependently) {
  constexpr DecodedUleb128 kFirstSubstreamId = kFirstAudioFrameId;
  constexpr DecodedUleb128 kSecondSubstreamId = 2000;
  const DescriptorObus descriptor_obus =
      MakeObusForSubstreamIds({kFirstSubstreamId, kSecondSubstreamId});
  const absl::flat_hash_map<DecodedUleb128, ParamDefinitionVariant>
      kEmptyParamDefinitionVariants;
  auto global_timing_module = GlobalTimingModule::Create(
      descriptor_obus.audio_elements, kEmptyParamDefinitionVariants);
  ASSERT_THAT(global_timing_module, NotNull());

  constexpr uint32_t kDuration = 128;
  InternalTimestamp start_timestamp;
  InternalTimestamp end_timestamp;
  EXPECT_THAT(
      global_timing_module->GetNextAudioFrameTimestamps(
          kFirstAudioFrameId, kDuration, start_timestamp, end_timestamp),
      IsOk());
  EXPECT_EQ(start_timestamp, 0);
  EXPECT_EQ(end_timestamp, kDuration);

  // It's OK for another substream to tick at a different rate. It will advance
  // independently.
  constexpr uint32_t kLongerDuration = 256;
  EXPECT_THAT(
      global_timing_module->GetNextAudioFrameTimestamps(
          kSecondSubstreamId, kLongerDuration, start_timestamp, end_timestamp),
      IsOk());
  EXPECT_EQ(start_timestamp, 0);
  EXPECT_EQ(end_timestamp, kLongerDuration);
}

TEST(GetNextAudioFrameTimestamp, FailsForUnknownSubstreamId) {
  constexpr DecodedUleb128 kUnknownSubstreamId = 1000;
  const AudioElementsById kEmptyAudioElements;
  const absl::flat_hash_map<DecodedUleb128, ParamDefinitionVariant>
      kEmptyParamDefinitionVariants;
  auto global_timing_module = GlobalTimingModule::Create(
      kEmptyAudioElements, kEmptyParamDefinitionVariants);
  ASSERT_THAT(global_timing_module, NotNull());

  constexpr uint32_t kDuration = 960;
  InternalTimestamp start_timestamp;
  InternalTimestamp end_timestamp;
  EXPECT_THAT(
      global_timing_module->GetNextAudioFrameTimestamps(
          kUnknownSubstreamId, kDuration, start_timestamp, end_timestamp),
      Not(IsOk()));

  // Despite the error, the timestamps should be set to the duration, which
  // facilitates generating negative test vectors.
  EXPECT_EQ(start_timestamp, 0);
  EXPECT_EQ(end_timestamp, kDuration);
}

std::unique_ptr<GlobalTimingModule> CreateTimingModuleWithSingleParameter() {
  const AudioElementsById kEmptyAudioElements;
  absl::flat_hash_map<DecodedUleb128, MixGainParamDefinition> param_definitions;
  // The timing model does not care about the specific type of parameter. Use a
  // generic one.
  AddParamDefinitionWithMode0AndOneSubblock(kFirstParameterId,
                                            /*parameter_rate=*/kSampleRate, 64,
                                            param_definitions);
  return GlobalTimingModule::Create(
      kEmptyAudioElements, GetParamDefinitionVariantMap(param_definitions));
}

TEST(GetNextParameterBlockTimestamps, AdvancesTimestamps) {
  std::unique_ptr<GlobalTimingModule> global_timing_module =
      CreateTimingModuleWithSingleParameter();
  ASSERT_THAT(global_timing_module, NotNull());

  constexpr uint32_t kDuration = 64;
  InternalTimestamp start_timestamp;
  InternalTimestamp end_timestamp;
  EXPECT_THAT(
      global_timing_module->GetNextParameterBlockTimestamps(
          kFirstParameterId, 0, kDuration, start_timestamp, end_timestamp),
      IsOk());
  EXPECT_EQ(start_timestamp, 0);
  EXPECT_EQ(end_timestamp, 64);

  EXPECT_THAT(global_timing_module->GetNextParameterBlockTimestamps(
                  kFirstParameterId, end_timestamp, kDuration, start_timestamp,
                  end_timestamp),
              IsOk());
  EXPECT_EQ(start_timestamp, 64);
  EXPECT_EQ(end_timestamp, 128);
}

TEST(GetNextParameterBlockTimestamps, AcceptsLeadingGap) {
  std::unique_ptr<GlobalTimingModule> global_timing_module =
      CreateTimingModuleWithSingleParameter();
  ASSERT_THAT(global_timing_module, NotNull());

  constexpr InternalTimestamp kLeadingGapStart = 128;
  constexpr uint32_t kDuration = 64;
  InternalTimestamp start_timestamp;
  InternalTimestamp end_timestamp;
  EXPECT_THAT(global_timing_module->GetNextParameterBlockTimestamps(
                  kFirstParameterId, kLeadingGapStart, kDuration,
                  start_timestamp, end_timestamp),
              IsOk());
  EXPECT_EQ(start_timestamp, 128);
  EXPECT_EQ(end_timestamp, 192);

  EXPECT_THAT(
      global_timing_module->GetNextParameterBlockTimestamps(
          kFirstParameterId, 192, kDuration, start_timestamp, end_timestamp),
      IsOk());
  EXPECT_EQ(start_timestamp, 192);
  EXPECT_EQ(end_timestamp, 256);
}

TEST(GetNextParameterBlockTimestamps, AcceptsInteriorGapBetweenBlocks) {
  std::unique_ptr<GlobalTimingModule> global_timing_module =
      CreateTimingModuleWithSingleParameter();
  ASSERT_THAT(global_timing_module, NotNull());
  constexpr uint32_t kDuration = 64;
  InternalTimestamp start_timestamp;
  InternalTimestamp end_timestamp;
  ASSERT_THAT(
      global_timing_module->GetNextParameterBlockTimestamps(
          kFirstParameterId, 0, kDuration, start_timestamp, end_timestamp),
      IsOk());

  EXPECT_THAT(
      global_timing_module->GetNextParameterBlockTimestamps(
          kFirstParameterId, 192, kDuration, start_timestamp, end_timestamp),
      IsOk());

  EXPECT_EQ(start_timestamp, 192);
  EXPECT_EQ(end_timestamp, 256);
}

TEST(GetNextParameterBlockTimestamps,
     RejectsNegativeInputTimestampWithoutMutatingState) {
  std::unique_ptr<GlobalTimingModule> global_timing_module =
      CreateTimingModuleWithSingleParameter();
  ASSERT_THAT(global_timing_module, NotNull());

  constexpr uint32_t kDuration = 64;
  constexpr InternalTimestamp kNegativeStartTimestamp = -10;
  InternalTimestamp start_timestamp;
  InternalTimestamp end_timestamp;
  EXPECT_THAT(global_timing_module->GetNextParameterBlockTimestamps(
                  kFirstParameterId, kNegativeStartTimestamp, kDuration,
                  start_timestamp, end_timestamp),
              StatusIs(absl::StatusCode::kInvalidArgument));

  // Despite the error, timestamps are populated to facilitate generating
  // negative test vectors.
  EXPECT_EQ(start_timestamp, -10);
  EXPECT_EQ(end_timestamp, 54);

  // Extreme minimum signed timestamp with maximum uint32 duration must also be
  // rejected without signed overflow/underflow.
  constexpr InternalTimestamp kMinTimestamp =
      std::numeric_limits<InternalTimestamp>::min();
  constexpr uint32_t kMaxDuration = std::numeric_limits<uint32_t>::max();
  EXPECT_THAT(global_timing_module->GetNextParameterBlockTimestamps(
                  kFirstParameterId, kMinTimestamp, kMaxDuration,
                  start_timestamp, end_timestamp),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_EQ(start_timestamp, kMinTimestamp);
  EXPECT_EQ(end_timestamp,
            kMinTimestamp + static_cast<InternalTimestamp>(kMaxDuration));

  // Tracked state was not mutated, so timestamp 0 is still accepted.
  EXPECT_THAT(
      global_timing_module->GetNextParameterBlockTimestamps(
          kFirstParameterId, 0, kDuration, start_timestamp, end_timestamp),
      IsOk());
  EXPECT_EQ(start_timestamp, 0);
  EXPECT_EQ(end_timestamp, 64);
}

TEST(GetNextParameterBlockTimestamps, RejectsZeroDurationWithoutMutatingState) {
  std::unique_ptr<GlobalTimingModule> global_timing_module =
      CreateTimingModuleWithSingleParameter();
  ASSERT_THAT(global_timing_module, NotNull());

  InternalTimestamp start_timestamp;
  InternalTimestamp end_timestamp;
  EXPECT_THAT(global_timing_module->GetNextParameterBlockTimestamps(
                  kFirstParameterId, 128, /*duration=*/0, start_timestamp,
                  end_timestamp),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_EQ(start_timestamp, 128);
  EXPECT_EQ(end_timestamp, 128);

  // Tracked state was not mutated forward to 128, so timestamp 0 still works.
  EXPECT_THAT(global_timing_module->GetNextParameterBlockTimestamps(
                  kFirstParameterId, 0, 64, start_timestamp, end_timestamp),
              IsOk());
  EXPECT_EQ(start_timestamp, 0);
  EXPECT_EQ(end_timestamp, 64);
}

TEST(GetNextParameterBlockTimestamps,
     RejectsOverlappingTimestampWithoutMutatingState) {
  std::unique_ptr<GlobalTimingModule> global_timing_module =
      CreateTimingModuleWithSingleParameter();
  ASSERT_THAT(global_timing_module, NotNull());
  constexpr uint32_t kDuration = 64;
  InternalTimestamp start_timestamp;
  InternalTimestamp end_timestamp;
  ASSERT_THAT(
      global_timing_module->GetNextParameterBlockTimestamps(
          kFirstParameterId, 0, kDuration, start_timestamp, end_timestamp),
      IsOk());

  constexpr InternalTimestamp kOverlappingStartTimestamp = 32;
  EXPECT_THAT(global_timing_module->GetNextParameterBlockTimestamps(
                  kFirstParameterId, kOverlappingStartTimestamp, kDuration,
                  start_timestamp, end_timestamp),
              StatusIs(absl::StatusCode::kInvalidArgument));

  // Despite the error, timestamps are populated to facilitate generating
  // negative test vectors.
  EXPECT_EQ(start_timestamp, 32);
  EXPECT_EQ(end_timestamp, 96);

  // Tracked state was not mutated, so the expected timestamp still works.
  EXPECT_THAT(
      global_timing_module->GetNextParameterBlockTimestamps(
          kFirstParameterId, 64, kDuration, start_timestamp, end_timestamp),
      IsOk());
  EXPECT_EQ(start_timestamp, 64);
  EXPECT_EQ(end_timestamp, 128);
}

TEST(GetNextParameterBlockTimestamps,
     RejectsOverlappingTimestampAfterMultiFrameBlockWithoutMutatingState) {
  std::unique_ptr<GlobalTimingModule> global_timing_module =
      CreateTimingModuleWithSingleParameter();
  ASSERT_THAT(global_timing_module, NotNull());
  constexpr uint32_t kMultiFrameDuration = 192;
  constexpr uint32_t kSingleFrameDuration = 64;
  InternalTimestamp start_timestamp;
  InternalTimestamp end_timestamp;
  ASSERT_THAT(global_timing_module->GetNextParameterBlockTimestamps(
                  kFirstParameterId, 0, kMultiFrameDuration, start_timestamp,
                  end_timestamp),
              IsOk());

  EXPECT_THAT(global_timing_module->GetNextParameterBlockTimestamps(
                  kFirstParameterId, 64, kSingleFrameDuration, start_timestamp,
                  end_timestamp),
              StatusIs(absl::StatusCode::kInvalidArgument));

  EXPECT_EQ(start_timestamp, 64);
  EXPECT_EQ(end_timestamp, 128);

  EXPECT_THAT(global_timing_module->GetNextParameterBlockTimestamps(
                  kFirstParameterId, 192, kSingleFrameDuration, start_timestamp,
                  end_timestamp),
              IsOk());
  EXPECT_EQ(start_timestamp, 192);
  EXPECT_EQ(end_timestamp, 256);
}

TEST(GetNextParameterBlockTimestamps,
     RejectsBackwardsTimestampIntoLeadingGapWithoutMutatingState) {
  std::unique_ptr<GlobalTimingModule> global_timing_module =
      CreateTimingModuleWithSingleParameter();
  ASSERT_THAT(global_timing_module, NotNull());
  constexpr uint32_t kDuration = 64;
  InternalTimestamp start_timestamp;
  InternalTimestamp end_timestamp;
  ASSERT_THAT(
      global_timing_module->GetNextParameterBlockTimestamps(
          kFirstParameterId, 128, kDuration, start_timestamp, end_timestamp),
      IsOk());

  EXPECT_THAT(
      global_timing_module->GetNextParameterBlockTimestamps(
          kFirstParameterId, 64, kDuration, start_timestamp, end_timestamp),
      StatusIs(absl::StatusCode::kInvalidArgument));

  EXPECT_EQ(start_timestamp, 64);
  EXPECT_EQ(end_timestamp, 128);

  EXPECT_THAT(
      global_timing_module->GetNextParameterBlockTimestamps(
          kFirstParameterId, 192, kDuration, start_timestamp, end_timestamp),
      IsOk());
  EXPECT_EQ(start_timestamp, 192);
  EXPECT_EQ(end_timestamp, 256);
}

TEST(GetNextParameterBlockTimestamps,
     RejectsTimestampOverflowWithoutMutatingState) {
  std::unique_ptr<GlobalTimingModule> global_timing_module =
      CreateTimingModuleWithSingleParameter();
  ASSERT_THAT(global_timing_module, NotNull());
  constexpr uint32_t kDuration = 64;
  constexpr InternalTimestamp kMaxTimestamp =
      std::numeric_limits<InternalTimestamp>::max();
  constexpr uint32_t kMaxDuration = std::numeric_limits<uint32_t>::max();
  InternalTimestamp start_timestamp;
  InternalTimestamp end_timestamp;
  ASSERT_THAT(
      global_timing_module->GetNextParameterBlockTimestamps(
          kFirstParameterId, 0, kDuration, start_timestamp, end_timestamp),
      IsOk());

  // Exact +1 overflow boundary for small duration.
  EXPECT_THAT(global_timing_module->GetNextParameterBlockTimestamps(
                  kFirstParameterId, kMaxTimestamp - kDuration + 1, kDuration,
                  start_timestamp, end_timestamp),
              StatusIs(absl::StatusCode::kInvalidArgument));

  // Exact +1 overflow boundary for maximum uint32 duration.
  EXPECT_THAT(
      global_timing_module->GetNextParameterBlockTimestamps(
          kFirstParameterId,
          kMaxTimestamp - static_cast<InternalTimestamp>(kMaxDuration) + 1,
          kMaxDuration, start_timestamp, end_timestamp),
      StatusIs(absl::StatusCode::kInvalidArgument));

  EXPECT_THAT(
      global_timing_module->GetNextParameterBlockTimestamps(
          kFirstParameterId, 64, kDuration, start_timestamp, end_timestamp),
      IsOk());
  EXPECT_EQ(start_timestamp, 64);
  EXPECT_EQ(end_timestamp, 128);
}

TEST(GetNextParameterBlockTimestamps,
     AcceptsEndTimestampAtMaxAndRejectsSubsequentOverflow) {
  std::unique_ptr<GlobalTimingModule> global_timing_module =
      CreateTimingModuleWithSingleParameter();
  ASSERT_THAT(global_timing_module, NotNull());
  constexpr uint32_t kMaxDuration = std::numeric_limits<uint32_t>::max();
  constexpr InternalTimestamp kMaxTimestamp =
      std::numeric_limits<InternalTimestamp>::max();
  constexpr InternalTimestamp kMaxValidStart =
      kMaxTimestamp - static_cast<InternalTimestamp>(kMaxDuration);
  InternalTimestamp start_timestamp;
  InternalTimestamp end_timestamp;

  EXPECT_THAT(global_timing_module->GetNextParameterBlockTimestamps(
                  kFirstParameterId, kMaxValidStart, kMaxDuration,
                  start_timestamp, end_timestamp),
              IsOk());

  EXPECT_EQ(start_timestamp, kMaxValidStart);
  EXPECT_EQ(end_timestamp, kMaxTimestamp);

  // Overlapping and overflowing timestamp must also be rejected without
  // signed integer overflow.
  EXPECT_THAT(global_timing_module->GetNextParameterBlockTimestamps(
                  kFirstParameterId, kMaxTimestamp - 10, 64, start_timestamp,
                  end_timestamp),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(GetNextParameterBlockTimestamps,
     AdvancesMultipleParametersIndependentlyWithGaps) {
  constexpr DecodedUleb128 kSecondParameterId = kFirstParameterId + 1;
  const AudioElementsById kEmptyAudioElements;
  absl::flat_hash_map<DecodedUleb128, MixGainParamDefinition> param_definitions;
  AddParamDefinitionWithMode0AndOneSubblock(kFirstParameterId,
                                            /*parameter_rate=*/kSampleRate, 64,
                                            param_definitions);
  AddParamDefinitionWithMode0AndOneSubblock(kSecondParameterId,
                                            /*parameter_rate=*/kSampleRate, 64,
                                            param_definitions);
  std::unique_ptr<GlobalTimingModule> global_timing_module =
      GlobalTimingModule::Create(
          kEmptyAudioElements, GetParamDefinitionVariantMap(param_definitions));
  ASSERT_THAT(global_timing_module, NotNull());

  InternalTimestamp start_timestamp;
  InternalTimestamp end_timestamp;
  EXPECT_THAT(global_timing_module->GetNextParameterBlockTimestamps(
                  kFirstParameterId, 128, 64, start_timestamp, end_timestamp),
              IsOk());
  EXPECT_EQ(start_timestamp, 128);
  EXPECT_EQ(end_timestamp, 192);

  EXPECT_THAT(global_timing_module->GetNextParameterBlockTimestamps(
                  kSecondParameterId, 0, 64, start_timestamp, end_timestamp),
              IsOk());
  EXPECT_EQ(start_timestamp, 0);
  EXPECT_EQ(end_timestamp, 64);
}

TEST(GetNextParameterBlockTimestamps, FailsForUnknownParameterId) {
  constexpr DecodedUleb128 kStrayParameterBlockId = kFirstParameterId + 1;
  std::unique_ptr<GlobalTimingModule> global_timing_module =
      CreateTimingModuleWithSingleParameter();
  ASSERT_THAT(global_timing_module, NotNull());

  InternalTimestamp start_timestamp;
  InternalTimestamp end_timestamp;
  EXPECT_THAT(
      global_timing_module->GetNextParameterBlockTimestamps(
          kStrayParameterBlockId, 0, 64, start_timestamp, end_timestamp),
      StatusIs(absl::StatusCode::kInvalidArgument));

  // Despite the error, timestamps are populated to facilitate generating
  // negative test vectors.
  EXPECT_EQ(start_timestamp, 0);
  EXPECT_EQ(end_timestamp, 64);
}

TEST(GetGlobalAudioFrameTimestamp, ReturnsErrorWhenNoAudioFrames) {
  const AudioElementsById kEmptyAudioElements;
  const absl::flat_hash_map<DecodedUleb128, ParamDefinitionVariant>
      kEmptyParamDefinitionVariants;
  auto global_timing_module = GlobalTimingModule::Create(
      kEmptyAudioElements, kEmptyParamDefinitionVariants);
  ASSERT_THAT(global_timing_module, NotNull());

  std::optional<InternalTimestamp> global_timestamp;
  EXPECT_THAT(
      global_timing_module->GetGlobalAudioFrameTimestamp(global_timestamp),
      Not(IsOk()));

  EXPECT_EQ(global_timestamp, std::nullopt);
}

TEST(GetGlobalAudioFrameTimestamp,
     ReturnsCommonTimestampWhenAudioFramesAreInSync) {
  constexpr DecodedUleb128 kFirstSubstreamId = kFirstAudioFrameId;
  constexpr DecodedUleb128 kSecondSubstreamId = 2000;
  const DescriptorObus descriptor_obus =
      MakeObusForSubstreamIds({kFirstSubstreamId, kSecondSubstreamId});
  const absl::flat_hash_map<DecodedUleb128, ParamDefinitionVariant>
      kEmptyParamDefinitionVariants;
  auto global_timing_module = GlobalTimingModule::Create(
      descriptor_obus.audio_elements, kEmptyParamDefinitionVariants);
  ASSERT_THAT(global_timing_module, NotNull());

  // Simulate a full temporal unit; two substreams are in sync.
  constexpr uint32_t kDuration = 128;
  InternalTimestamp ignored_start_timestamp;
  InternalTimestamp ignored_end_timestamp;
  EXPECT_THAT(global_timing_module->GetNextAudioFrameTimestamps(
                  kFirstSubstreamId, kDuration, ignored_start_timestamp,
                  ignored_end_timestamp),
              IsOk());
  EXPECT_THAT(global_timing_module->GetNextAudioFrameTimestamps(
                  kSecondSubstreamId, kDuration, ignored_start_timestamp,
                  ignored_end_timestamp),
              IsOk());

  std::optional<InternalTimestamp> global_timestamp;
  EXPECT_THAT(
      global_timing_module->GetGlobalAudioFrameTimestamp(global_timestamp),
      IsOk());

  EXPECT_EQ(global_timestamp, kDuration);
}

TEST(GetGlobalAudioFrameTimestamp,
     ReturnsOkButSetsNulloptWhenAudioFramesAreOutOfSync) {
  constexpr DecodedUleb128 kFirstSubstreamId = kFirstAudioFrameId;
  constexpr DecodedUleb128 kSecondSubstreamId = 2000;
  const DescriptorObus descriptor_obus =
      MakeObusForSubstreamIds({kFirstSubstreamId, kSecondSubstreamId});
  const absl::flat_hash_map<DecodedUleb128, ParamDefinitionVariant>
      kEmptyParamDefinitionVariants;
  auto global_timing_module = GlobalTimingModule::Create(
      descriptor_obus.audio_elements, kEmptyParamDefinitionVariants);
  ASSERT_THAT(global_timing_module, NotNull());
  // Simulate substreams which are desynchronized.
  constexpr uint32_t kDuration = 128;
  constexpr uint32_t kLongerDuration = 129;
  InternalTimestamp ignored_start_timestamp;
  InternalTimestamp ignored_end_timestamp;
  EXPECT_THAT(global_timing_module->GetNextAudioFrameTimestamps(
                  kFirstSubstreamId, kDuration, ignored_start_timestamp,
                  ignored_end_timestamp),
              IsOk());
  EXPECT_THAT(global_timing_module->GetNextAudioFrameTimestamps(
                  kSecondSubstreamId, kLongerDuration, ignored_start_timestamp,
                  ignored_end_timestamp),
              IsOk());

  // It is OK for them to be out of sync; it's possible that the caller is
  // partially through a temporal unit. But that implies there is not currently
  // a "global timestamp".
  std::optional<InternalTimestamp> global_timestamp;
  EXPECT_THAT(
      global_timing_module->GetGlobalAudioFrameTimestamp(global_timestamp),
      IsOk());

  EXPECT_EQ(global_timestamp, std::nullopt);
}

}  // namespace
}  // namespace iamf_tools
