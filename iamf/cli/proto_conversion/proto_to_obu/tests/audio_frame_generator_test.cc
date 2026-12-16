/*
 * Copyright (c) 2023, Alliance for Open Media. All rights reserved
 *
 * This source code is subject to the terms of the BSD 3-Clause Clear License
 * and the Alliance for Open Media Patent License 1.0. If the BSD 3-Clause Clear
 * License was not distributed with this source code in the LICENSE file, you
 * can obtain it at www.aomedia.org/license/software-license/bsd-3-c-c. If the
 * Alliance for Open Media Patent License 1.0 was not distributed with this
 * source code in the PATENTS file, you can obtain it at
 * www.aomedia.org/license/patent.
 */
#include "iamf/cli/audio_frame_generator.h"

#include <array>
#include <cstdint>
#include <list>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/types/span.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "iamf/cli/audio_frame_with_data.h"
#include "iamf/cli/channel_label.h"
#include "iamf/cli/codec/encoder_base.h"
#include "iamf/cli/codec/lpcm_encoder.h"
#include "iamf/cli/descriptor_obus.h"
#include "iamf/cli/downmixer.h"
#include "iamf/cli/downmixer_manager.h"
#include "iamf/cli/global_timing_module.h"
#include "iamf/cli/parameters_manager.h"
#include "iamf/cli/proto/audio_element.pb.h"
#include "iamf/cli/proto/codec_config.pb.h"
#include "iamf/cli/proto/test_vector_metadata.pb.h"
#include "iamf/cli/proto/user_metadata.pb.h"
#include "iamf/cli/proto_conversion/downmixing_reconstruction_util.h"
#include "iamf/cli/proto_conversion/proto_to_obu/audio_element_generator.h"
#include "iamf/cli/proto_conversion/proto_to_obu/audio_frame_generator_factory.h"
#include "iamf/cli/proto_conversion/proto_to_obu/codec_config_generator.h"
#include "iamf/cli/tests/cli_test_utils.h"
#include "iamf/cli/user_metadata_builder/audio_element_metadata_builder.h"
#include "iamf/cli/user_metadata_builder/codec_config_obu_metadata_builder.h"
#include "iamf/cli/user_metadata_builder/iamf_input_layout.h"
#include "iamf/common/utils/numeric_utils.h"
#include "iamf/obu/audio_frame.h"
#include "iamf/obu/codec_config.h"
#include "iamf/obu/decoder_config/aac_decoder_config.h"
#include "iamf/obu/decoder_config/opus_decoder_config.h"
#include "iamf/obu/obu_header.h"
#include "iamf/obu/param_definitions/param_definition_variant.h"
#include "iamf/obu/substream_channel_count.h"
#include "iamf/obu/types.h"
#include "src/google/protobuf/text_format.h"

namespace iamf_tools {
namespace {

using ::absl_testing::IsOk;
using ::absl_testing::IsOkAndHolds;
using ::absl_testing::StatusIs;
using ::testing::AllOf;
using ::testing::DoubleEq;
using ::testing::Each;
using ::testing::ElementsAre;
using ::testing::ElementsAreArray;
using ::testing::Not;
using ::testing::NotNull;
using ::testing::Pointwise;
using ::testing::SizeIs;
using CodecConfigsById = DescriptorObus::CodecConfigsById;
using AudioElementsById = DescriptorObus::AudioElementsById;

using absl::MakeConstSpan;

constexpr DecodedUleb128 kCodecConfigId = 99;
constexpr uint32_t kSampleRate = 48000;

constexpr uint32_t kAacNumSamplesPerFrame = 1024;
constexpr uint32_t kAacNumSamplesToTrimAtStart = 2048;

constexpr bool kSamplesToTrimAtStartIncludesCodecDelay = true;
constexpr bool kSamplesToTrimAtStartExcludesCodecDelay = false;

constexpr std::array<int32_t, 8> kFrame0L2EightSamplesInt{
    1 << 16, 2 << 16, 3 << 16, 4 << 16, 5 << 16, 6 << 16, 7 << 16, 8 << 16};
constexpr auto kFrame0L2EightSamples = []() -> auto {
  std::array<InternalSampleType, 8> result;
  Int32ToInternalSampleType(absl::MakeConstSpan(kFrame0L2EightSamplesInt),
                            absl::MakeSpan(result));
  return result;
}();

constexpr std::array<int32_t, 8> kFrame0R2EightSamplesInt{
    65535 << 16, 65534 << 16, 65533 << 16, 65532 << 16,
    65531 << 16, 65530 << 16, 65529 << 16, 65528 << 16};

constexpr auto kFrame0R2EightSamples = []() -> auto {
  std::array<InternalSampleType, 8> result;
  Int32ToInternalSampleType(absl::MakeConstSpan(kFrame0R2EightSamplesInt),
                            absl::MakeSpan(result));
  return result;
}();

MATCHER_P(NumSamplesToTrimAtStartIs, expected_samples_to_trim_at_start, "") {
  return arg.obu.header_.num_samples_to_trim_at_start ==
         expected_samples_to_trim_at_start;
}

MATCHER_P(NumSamplesToTrimAtEndIs, expected_samples_to_trim_at_end, "") {
  return arg.obu.header_.num_samples_to_trim_at_end ==
         expected_samples_to_trim_at_end;
}

constexpr std::array<InternalSampleType, 0> kEmptyFrame = {};

// TODO(b/301490667): Add more tests. Include tests with multiple substreams.
//                    Include tests to ensure the `*EncoderMetadata` are
//                    configured in the encoder. Test encoders work as expected
//                    with multiple Codec Config OBUs.

TEST(GetNumberOfSamplesToDelayAtStart, ReturnsZeroForLpcm) {
  iamf_tools_cli_proto::CodecConfig kUnusedCodecConfigMetadata = {};
  CodecConfigsById codec_config_obus;
  AddLpcmCodecConfigWithIdAndSampleRate(kCodecConfigId, kSampleRate,
                                        codec_config_obus);

  EXPECT_THAT(
      GetNumberOfSamplesToDelayAtStart(kUnusedCodecConfigMetadata,
                                       codec_config_obus.at(kCodecConfigId)),
      IsOkAndHolds(0));
}

constexpr uint16_t kApplicationAudioPreSkip = 312;
constexpr uint16_t kLowdelayPreskip = 120;
void AddOpusCodecConfigWithIdAndPreSkip(uint32_t codec_config_id,
                                        uint16_t pre_skip,
                                        CodecConfigsById& codec_config_obus) {
  // Initialize the Codec Config OBU.
  ASSERT_EQ(codec_config_obus.find(codec_config_id), codec_config_obus.end());

  auto codec_config = CodecConfigObu::Create(
      ObuHeader(), codec_config_id,
      {.num_samples_per_frame = 960,
       .decoder_config = OpusDecoderConfig{.version_ = 1,
                                           .pre_skip_ = pre_skip,
                                           .input_sample_rate_ = kSampleRate}});
  ASSERT_THAT(codec_config, IsOk());

  codec_config_obus.emplace(codec_config_id, *std::move(codec_config));
}

TEST(GetNumberOfSamplesToDelayAtStart,
     SucceedsWhenInputPreSkipIsIsConfiguredIncorrectly) {
  const uint16_t kInvalidPreSkip = 1000;
  iamf_tools_cli_proto::CodecConfig codec_config_metadata;
  ASSERT_TRUE(google::protobuf::TextFormat::ParseFromString(
      R"pb(
        decoder_config_opus {
          opus_encoder_metadata {
            target_bitrate_per_channel: 48000
            application: APPLICATION_AUDIO
          }
        }
      )pb",
      &codec_config_metadata));
  CodecConfigsById codec_config_obus;
  AddOpusCodecConfigWithIdAndPreSkip(kCodecConfigId, kInvalidPreSkip,
                                     codec_config_obus);

  const auto result = GetNumberOfSamplesToDelayAtStart(
      codec_config_metadata, codec_config_obus.at(kCodecConfigId));
  EXPECT_THAT(result, IsOk());
  EXPECT_NE(*result, kInvalidPreSkip);
}

TEST(GetNumberOfSamplesToDelayAtStart, ReturnsNonZeroForOpus) {
  iamf_tools_cli_proto::CodecConfig codec_config_metadata;
  ASSERT_TRUE(google::protobuf::TextFormat::ParseFromString(
      R"pb(
        decoder_config_opus {
          opus_encoder_metadata {
            target_bitrate_per_channel: 48000
            application: APPLICATION_AUDIO
          }
        }
      )pb",
      &codec_config_metadata));
  CodecConfigsById codec_config_obus;
  AddOpusCodecConfigWithIdAndPreSkip(kCodecConfigId, kApplicationAudioPreSkip,
                                     codec_config_obus);

  const auto result = GetNumberOfSamplesToDelayAtStart(
      codec_config_metadata, codec_config_obus.at(kCodecConfigId));

  ASSERT_THAT(result, IsOk());
  EXPECT_NE(*result, 0);
}

TEST(GetNumberOfSamplesToDelayAtStart, ResultMayVaryWithEncoderMetadata) {
  const DecodedUleb128 kApplicationAudioCodecConfigId = 1;
  const DecodedUleb128 kApplicationRestrictedLowdelayCodecConfigId = 2;
  iamf_tools_cli_proto::CodecConfig application_audio_metadata;
  ASSERT_TRUE(google::protobuf::TextFormat::ParseFromString(
      R"pb(
        decoder_config_opus {
          opus_encoder_metadata {
            target_bitrate_per_channel: 48000
            application: APPLICATION_AUDIO
          }
        }
      )pb",
      &application_audio_metadata));
  iamf_tools_cli_proto::CodecConfig application_restricted_lowdelay_metadata;
  ASSERT_TRUE(google::protobuf::TextFormat::ParseFromString(
      R"pb(
        decoder_config_opus {
          opus_encoder_metadata {
            target_bitrate_per_channel: 48000
            application: APPLICATION_RESTRICTED_LOWDELAY
          }
        }
      )pb",
      &application_restricted_lowdelay_metadata));
  CodecConfigsById codec_config_obus;
  AddOpusCodecConfigWithIdAndPreSkip(kApplicationAudioCodecConfigId,
                                     kApplicationAudioPreSkip,
                                     codec_config_obus);
  AddOpusCodecConfigWithIdAndPreSkip(
      kApplicationRestrictedLowdelayCodecConfigId, kLowdelayPreskip,
      codec_config_obus);

  const auto application_audio_result = GetNumberOfSamplesToDelayAtStart(
      application_audio_metadata,
      codec_config_obus.at(kApplicationAudioCodecConfigId));
  const auto low_delay_result = GetNumberOfSamplesToDelayAtStart(
      application_restricted_lowdelay_metadata,
      codec_config_obus.at(kApplicationRestrictedLowdelayCodecConfigId));

  ASSERT_THAT(application_audio_result, IsOk());
  ASSERT_THAT(low_delay_result, IsOk());
  EXPECT_NE(*application_audio_result, *low_delay_result);
}

TEST(GetNumberOfSamplesToDelayAtStart, ReturnsNonZeroForAac) {
  iamf_tools_cli_proto::CodecConfig codec_config_metadata;
  ASSERT_TRUE(google::protobuf::TextFormat::ParseFromString(
      R"pb(
        decoder_config_aac: {
          aac_encoder_metadata {
            bitrate_mode: 0  #  Constant bit rate mode.
            enable_afterburner: true
            signaling_mode: 2  # Explicit hierarchical signaling.
          }
        }
      )pb",
      &codec_config_metadata));
  CodecConfigsById codec_config_obus;
  AddAacCodecConfig(kCodecConfigId, kAacNumSamplesPerFrame,
                    AudioSpecificConfig::SampleFrequencyIndex::k48000,
                    codec_config_obus);

  const auto result = GetNumberOfSamplesToDelayAtStart(
      codec_config_metadata, codec_config_obus.at(kCodecConfigId));

  ASSERT_THAT(result, IsOk());
  EXPECT_NE(*result, 0);
}

void ValidateAudioFrames(
    const std::list<AudioFrameWithData>& output_audio_frames,
    const std::list<AudioFrameWithData>& expected_audio_frames) {
  // Validate several fields in the audio frames match the expected results.
  auto output_iter = output_audio_frames.begin();
  auto expected_iter = expected_audio_frames.begin();
  EXPECT_EQ(output_audio_frames.size(), expected_audio_frames.size());
  while (expected_iter != expected_audio_frames.end()) {
    // Validate the OBU.
    EXPECT_EQ(output_iter->obu, expected_iter->obu);

    // Validate some fields directly in `AudioFrameWithData`.
    EXPECT_EQ(output_iter->start_timestamp, expected_iter->start_timestamp);
    EXPECT_EQ(output_iter->end_timestamp, expected_iter->end_timestamp);
    EXPECT_EQ(output_iter->down_mixing_params.in_bitstream,
              expected_iter->down_mixing_params.in_bitstream);
    if (expected_iter->down_mixing_params.in_bitstream) {
      EXPECT_EQ(output_iter->down_mixing_params.alpha,
                expected_iter->down_mixing_params.alpha);
      EXPECT_EQ(output_iter->down_mixing_params.beta,
                expected_iter->down_mixing_params.beta);
      EXPECT_EQ(output_iter->down_mixing_params.gamma,
                expected_iter->down_mixing_params.gamma);
      EXPECT_EQ(output_iter->down_mixing_params.delta,
                expected_iter->down_mixing_params.delta);
      EXPECT_EQ(output_iter->down_mixing_params.w_idx_offset,
                expected_iter->down_mixing_params.w_idx_offset);
      EXPECT_EQ(output_iter->down_mixing_params.w,
                expected_iter->down_mixing_params.w);
    }

    output_iter++;
    expected_iter++;
  }
}

void InitializeAudioFrameGenerator(
    const iamf_tools_cli_proto::UserMetadata& user_metadata,
    const absl::flat_hash_map<uint32_t, ParamDefinitionVariant>&
        param_definitions,
    CodecConfigsById& codec_config_obus, AudioElementsById& audio_elements,
    std::unique_ptr<GlobalTimingModule>& global_timing_module,
    std::unique_ptr<ParametersManager>& parameters_manager,
    std::unique_ptr<AudioFrameGenerator>& audio_frame_generator,
    bool expected_initialize_is_ok = true) {
  // Initialize pre-requisite OBUs and the global timing module. This is all
  // derived from the `user_metadata`.
  CodecConfigGenerator codec_config_generator(
      user_metadata.codec_config_metadata());
  ASSERT_THAT(codec_config_generator.Generate(codec_config_obus), IsOk());

  AudioElementGenerator audio_element_generator(
      user_metadata.audio_element_metadata());
  ASSERT_THAT(
      audio_element_generator.Generate(codec_config_obus, audio_elements),
      IsOk());

  auto downmixing_config =
      CreateAudioElementIdToDownmixingConfig(user_metadata, audio_elements);
  ASSERT_THAT(downmixing_config, IsOk());
  auto downmixer_manager =
      DownmixerManager::Make(*std::move(downmixing_config));
  ASSERT_THAT(downmixer_manager, NotNull());
  global_timing_module =
      GlobalTimingModule::Create(audio_elements, param_definitions);
  ASSERT_THAT(global_timing_module, NotNull());

  auto temp_parameters_manager = ParametersManager::Create(audio_elements);
  ASSERT_THAT(temp_parameters_manager, IsOkAndHolds(NotNull()));
  parameters_manager = *std::move(temp_parameters_manager);

  // Generate the audio frames.
  auto temp_audio_frame_generator = CreateAudioFrameGeneratorFromMetadata(
      user_metadata.audio_frame_metadata(),
      user_metadata.codec_config_metadata(), audio_elements,
      std::move(downmixer_manager), *parameters_manager, *global_timing_module);

  // Initialize.
  if (expected_initialize_is_ok) {
    ASSERT_THAT(temp_audio_frame_generator, IsOk());
    audio_frame_generator = std::move(*temp_audio_frame_generator);
  } else {
    EXPECT_THAT(temp_audio_frame_generator, Not(IsOk()));
  }
}

void ExpectAudioFrameGeneratorInitializeIsNotOk(
    const iamf_tools_cli_proto::UserMetadata& user_metadata) {
  CodecConfigsById codec_config_obus = {};
  AudioElementsById audio_elements = {};
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant>
      param_definitions = {};
  std::unique_ptr<GlobalTimingModule> global_timing_module;
  std::unique_ptr<ParametersManager> parameters_manager;
  std::unique_ptr<AudioFrameGenerator> audio_frame_generator;

  InitializeAudioFrameGenerator(
      user_metadata, param_definitions, codec_config_obus, audio_elements,
      global_timing_module, parameters_manager, audio_frame_generator,
      /*expected_initialize_is_ok=*/false);
}

void ExpectAudioFrameGeneratorInitializeIsOk(
    const iamf_tools_cli_proto::UserMetadata& user_metadata) {
  CodecConfigsById codec_config_obus = {};
  AudioElementsById audio_elements = {};
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant>
      param_definitions = {};
  std::unique_ptr<GlobalTimingModule> global_timing_module;
  std::unique_ptr<ParametersManager> parameters_manager;
  std::unique_ptr<AudioFrameGenerator> audio_frame_generator;

  InitializeAudioFrameGenerator(
      user_metadata, param_definitions, codec_config_obus, audio_elements,
      global_timing_module, parameters_manager, audio_frame_generator,
      /*expected_initialize_is_ok=*/true);
}

// Safe to run simultaneously with `FlushAudioFrameGenerator`.
void AddAllSamplesAndFinalizesExpectOk(
    DecodedUleb128 audio_element_id,
    const absl::flat_hash_map<
        ChannelLabel::Label, std::vector<absl::Span<const InternalSampleType>>>&
        label_to_frames,
    AudioFrameGenerator& audio_frame_generator) {
  // Avoid overflow below.
  const int common_num_frames = label_to_frames.begin()->second.size();
  for (const auto& [label, frames] : label_to_frames) {
    ASSERT_EQ(common_num_frames, frames.size());
  }

  // Push in the user data.
  for (int i = 0; i < common_num_frames; ++i) {
    // Before `Finalize()` is called, the generator is expected to be taking
    // samples.
    EXPECT_TRUE(audio_frame_generator.TakingSamples());
    for (const auto& [label, frames] : label_to_frames) {
      EXPECT_THAT(
          audio_frame_generator.AddSamples(audio_element_id, label, frames[i]),
          IsOk());
    }
  }

  // Call `Finalize()` after the last frame.
  EXPECT_THAT(audio_frame_generator.Finalize(), IsOk());

  // Now expect that the generator to NOT be taking samples.
  EXPECT_FALSE(audio_frame_generator.TakingSamples());
}

// Safe to run simultaneously with `AddAllSamplesAndFinalizesExpectOk`.
void FlushAudioFrameGeneratorExpectOk(
    AudioFrameGenerator& audio_frame_generator,
    std::list<AudioFrameWithData>& output_audio_frames) {
  while (audio_frame_generator.GeneratingFrames()) {
    std::list<AudioFrameWithData> temp_audio_frames;
    auto status = audio_frame_generator.OutputFrames(temp_audio_frames);
    EXPECT_THAT(status, IsOk());

    // Avoid infinite loops when outputting frames failed.
    if (!status.ok()) {
      break;
    }
    output_audio_frames.splice(output_audio_frames.end(), temp_audio_frames);
  }
}

void GenerateAudioFrameWithEightSamplesExpectOk(
    const iamf_tools_cli_proto::UserMetadata& user_metadata,
    std::list<AudioFrameWithData>& output_audio_frames) {
  CodecConfigsById codec_config_obus = {};
  AudioElementsById audio_elements = {};
  // For simplicity this function does not use parameters. Pass in empty
  // containers.
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant>
      param_definitions = {};
  std::unique_ptr<GlobalTimingModule> global_timing_module;
  // For delayed initialization.
  std::unique_ptr<ParametersManager> parameters_manager;
  std::unique_ptr<AudioFrameGenerator> audio_frame_generator;
  // Initialize, add samples, generate frames, and finalize.
  InitializeAudioFrameGenerator(
      user_metadata, param_definitions, codec_config_obus, audio_elements,
      global_timing_module, parameters_manager, audio_frame_generator);
  // Add one "real" frame.
  const absl::flat_hash_map<ChannelLabel::Label,
                            std::vector<absl::Span<const InternalSampleType>>>
      label_to_frames = {{ChannelLabel::kL2, {kFrame0L2EightSamples}},
                         {ChannelLabel::kR2, {kFrame0R2EightSamples}}};
  ASSERT_FALSE(audio_elements.empty());
  const DecodedUleb128 audio_element_id = audio_elements.begin()->first;

  AddAllSamplesAndFinalizesExpectOk(audio_element_id, label_to_frames,
                                    *audio_frame_generator);
  FlushAudioFrameGeneratorExpectOk(*audio_frame_generator, output_audio_frames);
}

void AddStereoAudioElementAndAudioFrameMetadata(
    iamf_tools_cli_proto::UserMetadata& user_metadata,
    uint32_t audio_element_id, uint32_t audio_substream_id) {
  auto* audio_frame_metadata = user_metadata.add_audio_frame_metadata();
  ASSERT_TRUE(google::protobuf::TextFormat::ParseFromString(
      R"pb(
        wav_filename: ""
        samples_to_trim_at_end: 0
        samples_to_trim_at_start: 0
        channel_metadatas:
        [ { channel_id: 0 channel_label: CHANNEL_LABEL_L_2 }
          , { channel_id: 1 channel_label: CHANNEL_LABEL_R_2 }]
      )pb",
      audio_frame_metadata));
  audio_frame_metadata->set_audio_element_id(audio_element_id);

  AudioElementMetadataBuilder builder;
  auto& audio_element_metadata = *user_metadata.add_audio_element_metadata();
  ASSERT_THAT(builder.PopulateAudioElementMetadata(
                  audio_element_id, kCodecConfigId, IamfInputLayout::kStereo,
                  audio_element_metadata),
              IsOk());
  // Override with the custom substream ID.
  audio_element_metadata.mutable_audio_substream_ids()->Set(0,
                                                            audio_substream_id);
}

void ConfigureAacCodecConfigMetadata(
    iamf_tools_cli_proto::CodecConfigObuMetadata& codec_config_metadata) {
  ASSERT_TRUE(google::protobuf::TextFormat::ParseFromString(
      R"pb(
        codec_config_id: 99
        codec_config {
          codec_id: CODEC_ID_AAC_LC
          decoder_config_aac: {
            decoder_specific_info {
              sample_frequency_index: AAC_SAMPLE_FREQUENCY_INDEX_48000
            }
            aac_encoder_metadata {
              bitrate_mode: 0  #  Constant bit rate mode.
              enable_afterburner: true
              signaling_mode: 2  # Explicit hierarchical signaling.
            }
          }
        }
      )pb",
      &codec_config_metadata));
  codec_config_metadata.mutable_codec_config()->set_num_samples_per_frame(
      kAacNumSamplesPerFrame);
}

const uint32_t kFirstAudioElementId = 300;
const uint32_t kSecondAudioElementId = 301;
const uint32_t kFirstSubstreamId = 0;
const uint32_t kSecondSubstreamId = 1;
void ConfigureOneStereoSubstreamLittleEndian(
    iamf_tools_cli_proto::UserMetadata& user_metadata) {
  ASSERT_TRUE(google::protobuf::TextFormat::ParseFromString(
      R"pb(
        codec_config_id: 99
        codec_config {
          codec_id: CODEC_ID_LPCM
          num_samples_per_frame: 8
          audio_roll_distance: 0
          decoder_config_lpcm {
            sample_format_flags: LPCM_LITTLE_ENDIAN
            sample_size: 16
            sample_rate: 48000
          }
        }
      )pb",
      user_metadata.add_codec_config_metadata()));

  AddStereoAudioElementAndAudioFrameMetadata(
      user_metadata, kFirstAudioElementId, kFirstSubstreamId);
}

TEST(AudioFrameGenerator, OneStereoSubstreamOneFrame) {
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);

  // Test with a single frame.
  std::list<AudioFrameWithData> expected_audio_frames = {};
  expected_audio_frames.push_back(
      {.obu = AudioFrameObu(
           ObuHeader(), 0,
           {1, 0, 255, 255, 2, 0, 254, 255, 3, 0, 253, 255, 4, 0, 252, 255,
            5, 0, 251, 255, 6, 0, 250, 255, 7, 0, 249, 255, 8, 0, 248, 255}),
       .start_timestamp = 0,
       .end_timestamp = 8,
       .down_mixing_params = {.in_bitstream = false}});

  std::list<AudioFrameWithData> audio_frames;
  GenerateAudioFrameWithEightSamplesExpectOk(user_metadata, audio_frames);
  ValidateAudioFrames(audio_frames, expected_audio_frames);
}

TEST(AudioFrameGenerator, AddSamplesAfterFinalizeHasNoEffect) {
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);

  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant>
      param_definitions = {};
  CodecConfigsById codec_config_obus = {};
  AudioElementsById audio_elements = {};
  std::unique_ptr<GlobalTimingModule> global_timing_module;
  // For delayed initialization.
  std::unique_ptr<ParametersManager> parameters_manager;
  std::unique_ptr<AudioFrameGenerator> audio_frame_generator;
  InitializeAudioFrameGenerator(
      user_metadata, param_definitions, codec_config_obus, audio_elements,
      global_timing_module, parameters_manager, audio_frame_generator);

  // First add one frame of samples and call finalize.
  const absl::flat_hash_map<ChannelLabel::Label,
                            std::vector<absl::Span<const InternalSampleType>>>
      label_to_frames = {{ChannelLabel::kL2, {kFrame0L2EightSamples}},
                         {ChannelLabel::kR2, {kFrame0R2EightSamples}}};
  ASSERT_FALSE(audio_elements.empty());
  const DecodedUleb128 audio_element_id = audio_elements.begin()->first;
  AddAllSamplesAndFinalizesExpectOk(audio_element_id, label_to_frames,
                                    *audio_frame_generator);

  // Expect that one frame is generated.
  std::list<AudioFrameWithData> first_round_audio_frames;
  FlushAudioFrameGeneratorExpectOk(*audio_frame_generator,
                                   first_round_audio_frames);
  EXPECT_EQ(first_round_audio_frames.size(), 1);

  // Add another frame, but since `Finalize()` has been called in the last
  // round, this has no effect. Therefore we expect that no frame is generated.
  std::list<AudioFrameWithData> second_round_audio_frames;
  while (audio_frame_generator->TakingSamples()) {
    for (const auto& [label, frames] : label_to_frames) {
      EXPECT_THAT(audio_frame_generator->AddSamples(audio_element_id, label,
                                                    frames.front()),
                  IsOk());
    }
  }
  FlushAudioFrameGeneratorExpectOk(*audio_frame_generator,
                                   second_round_audio_frames);
  EXPECT_TRUE(second_round_audio_frames.empty());
}

TEST(AudioFrameGenerator, AddZeroSamplesBeforeFinalizeFails) {
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);
  CodecConfigsById codec_config_obus = {};
  AudioElementsById audio_elements = {};
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant>
      param_definitions = {};
  std::unique_ptr<GlobalTimingModule> global_timing_module;
  std::unique_ptr<ParametersManager> parameters_manager;
  std::unique_ptr<AudioFrameGenerator> audio_frame_generator;
  InitializeAudioFrameGenerator(
      user_metadata, param_definitions, codec_config_obus, audio_elements,
      global_timing_module, parameters_manager, audio_frame_generator);

  // Before `Finalize()` is called, adding zero samples is disallowed.
  EXPECT_THAT(audio_frame_generator->AddSamples(kFirstAudioElementId,
                                                ChannelLabel::kL2, kEmptyFrame),
              Not(IsOk()));
  EXPECT_THAT(audio_frame_generator->AddSamples(kFirstAudioElementId,
                                                ChannelLabel::kR2, kEmptyFrame),
              Not(IsOk()));

  // Now call `Finalize()`, after which calling `AddSamples()` with an empty
  // frame is allowed.
  EXPECT_THAT(audio_frame_generator->Finalize(), IsOk());
  EXPECT_THAT(audio_frame_generator->AddSamples(kFirstAudioElementId,
                                                ChannelLabel::kL2, kEmptyFrame),
              IsOk());
  EXPECT_THAT(audio_frame_generator->AddSamples(kFirstAudioElementId,
                                                ChannelLabel::kR2, kEmptyFrame),
              IsOk());
}

TEST(AudioFrameGenerator, AllowsOutputToHaveHigherBitDepthThanInput) {
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);
  user_metadata.mutable_codec_config_metadata(0)
      ->mutable_codec_config()
      ->mutable_decoder_config_lpcm()
      ->set_sample_size(32);

  // It is OK to encode to a higher-bit depth than the input wav file. The extra
  // bits of precision are set to '0's.
  std::list<AudioFrameWithData> expected_audio_frames = {};
  expected_audio_frames.push_back(
      {.obu = AudioFrameObu(
           ObuHeader(), 0,
           {0, 0, 1, 0, 0, 0, 255, 255, 0, 0, 2, 0, 0, 0, 254, 255,
            0, 0, 3, 0, 0, 0, 253, 255, 0, 0, 4, 0, 0, 0, 252, 255,
            0, 0, 5, 0, 0, 0, 251, 255, 0, 0, 6, 0, 0, 0, 250, 255,
            0, 0, 7, 0, 0, 0, 249, 255, 0, 0, 8, 0, 0, 0, 248, 255}),
       .start_timestamp = 0,
       .end_timestamp = 8,
       .down_mixing_params = {.in_bitstream = false}});

  std::list<AudioFrameWithData> audio_frames;
  GenerateAudioFrameWithEightSamplesExpectOk(user_metadata, audio_frames);
  ValidateAudioFrames(audio_frames, expected_audio_frames);
}

TEST(AudioFrameGenerator, OneStereoSubstreamTwoFrames) {
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);

  // Reconfigure `num_samples_per_frame` to result in two frames.
  user_metadata.mutable_codec_config_metadata(0)
      ->mutable_codec_config()
      ->set_num_samples_per_frame(4);

  std::list<AudioFrameWithData> expected_audio_frames = {};
  expected_audio_frames.push_back(
      {.obu = AudioFrameObu(
           ObuHeader(), 0,
           {1, 0, 255, 255, 2, 0, 254, 255, 3, 0, 253, 255, 4, 0, 252, 255}),
       .start_timestamp = 0,
       .end_timestamp = 4,
       .down_mixing_params = {.in_bitstream = false}});
  expected_audio_frames.push_back(
      {.obu = AudioFrameObu(
           ObuHeader(), 0,
           {5, 0, 251, 255, 6, 0, 250, 255, 7, 0, 249, 255, 8, 0, 248, 255}),
       .start_timestamp = 4,
       .end_timestamp = 8,
       .down_mixing_params = {.in_bitstream = false}});

  std::list<AudioFrameWithData> audio_frames;
  GenerateAudioFrameWithEightSamplesExpectOk(user_metadata, audio_frames);
  ValidateAudioFrames(audio_frames, expected_audio_frames);
}

TEST(AudioFrameGenerator, AllAudioElementsHaveMatchingTrimmingInformation) {
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);
  AddStereoAudioElementAndAudioFrameMetadata(
      user_metadata, kSecondAudioElementId, kSecondSubstreamId);
  // Configure them with the same trimming information.
  const uint32_t kCommonNumSamplesToTrimAtStart = 2;
  const uint32_t kCommonNumSamplesToTrimAtEnd = 1;
  const bool kCommonSamplesToTrimAtEndIncludesPadding = true;
  const bool kCommonSamplesToTrimAtStartIncludesCodecDelay = true;
  user_metadata.mutable_audio_frame_metadata(0)->set_samples_to_trim_at_start(
      kCommonNumSamplesToTrimAtStart);
  user_metadata.mutable_audio_frame_metadata(1)->set_samples_to_trim_at_start(
      kCommonNumSamplesToTrimAtStart);
  user_metadata.mutable_audio_frame_metadata(0)->set_samples_to_trim_at_end(
      kCommonNumSamplesToTrimAtEnd);
  user_metadata.mutable_audio_frame_metadata(1)->set_samples_to_trim_at_end(
      kCommonNumSamplesToTrimAtEnd);
  user_metadata.mutable_audio_frame_metadata(0)
      ->set_samples_to_trim_at_end_includes_padding(
          kCommonSamplesToTrimAtEndIncludesPadding);
  user_metadata.mutable_audio_frame_metadata(1)
      ->set_samples_to_trim_at_end_includes_padding(
          kCommonSamplesToTrimAtEndIncludesPadding);
  user_metadata.mutable_audio_frame_metadata(0)
      ->set_samples_to_trim_at_start_includes_codec_delay(
          kCommonSamplesToTrimAtStartIncludesCodecDelay);
  user_metadata.mutable_audio_frame_metadata(1)
      ->set_samples_to_trim_at_end_includes_padding(
          kCommonSamplesToTrimAtStartIncludesCodecDelay);

  std::list<AudioFrameWithData> audio_frames;
  GenerateAudioFrameWithEightSamplesExpectOk(user_metadata, audio_frames);
  EXPECT_FALSE(audio_frames.empty());
  for (const auto& audio_frame : audio_frames) {
    EXPECT_EQ(audio_frame.obu.header_.num_samples_to_trim_at_start,
              kCommonNumSamplesToTrimAtStart);
    EXPECT_EQ(audio_frame.obu.header_.num_samples_to_trim_at_end,
              kCommonNumSamplesToTrimAtEnd);
  }
}

TEST(AudioFrameGenerator, AllAudioElementsHaveSameCodecDelay) {
  // Configure two audio elements: one with LPCM (0 delay) and one with AAC
  // (2048 delay). Typically, the frame size and sample rate still must agree.
  iamf_tools_cli_proto::UserMetadata user_metadata;
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);
  user_metadata.mutable_codec_config_metadata(0)
      ->mutable_codec_config()
      ->set_num_samples_per_frame(kAacNumSamplesPerFrame);
  user_metadata.mutable_audio_frame_metadata(0)
      ->set_samples_to_trim_at_start_includes_codec_delay(false);
  user_metadata.mutable_audio_frame_metadata(0)
      ->set_samples_to_trim_at_end_includes_padding(false);
  // Add AAC codec config and associated audio element.
  const DecodedUleb128 kSecondCodecConfigId = 100;
  auto* aac_codec_config_metadata = user_metadata.add_codec_config_metadata();
  ConfigureAacCodecConfigMetadata(*aac_codec_config_metadata);
  aac_codec_config_metadata->set_codec_config_id(kSecondCodecConfigId);
  AddStereoAudioElementAndAudioFrameMetadata(
      user_metadata, kSecondAudioElementId, kSecondSubstreamId);
  user_metadata.mutable_audio_element_metadata(1)->set_codec_config_id(
      kSecondCodecConfigId);
  user_metadata.mutable_audio_frame_metadata(1)
      ->set_samples_to_trim_at_start_includes_codec_delay(false);
  user_metadata.mutable_audio_frame_metadata(1)
      ->set_samples_to_trim_at_end_includes_padding(false);
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant> param_definitions;
  CodecConfigsById codec_config_obus;
  AudioElementsById audio_elements;
  std::unique_ptr<GlobalTimingModule> global_timing_module;
  std::unique_ptr<ParametersManager> parameters_manager;
  std::unique_ptr<AudioFrameGenerator> audio_frame_generator;
  InitializeAudioFrameGenerator(
      user_metadata, param_definitions, codec_config_obus, audio_elements,
      global_timing_module, parameters_manager, audio_frame_generator);

  // Encode the same eight samples for each channel.
  const auto kEightSamples = MakeConstSpan(kFrame0R2EightSamples);
  EXPECT_THAT(audio_frame_generator->AddSamples(
                  kFirstAudioElementId, ChannelLabel::kL2, kEightSamples),
              IsOk());
  EXPECT_THAT(audio_frame_generator->AddSamples(
                  kFirstAudioElementId, ChannelLabel::kR2, kEightSamples),
              IsOk());
  EXPECT_THAT(audio_frame_generator->AddSamples(
                  kSecondAudioElementId, ChannelLabel::kL2, kEightSamples),
              IsOk());
  EXPECT_THAT(audio_frame_generator->AddSamples(
                  kSecondAudioElementId, ChannelLabel::kR2, kEightSamples),
              IsOk());
  EXPECT_THAT(audio_frame_generator->Finalize(), IsOk());
  EXPECT_FALSE(audio_frame_generator->TakingSamples());

  // AAC has a delay of 2048 samples, with 1024 samples per frame. Only eight
  // real samples were encoded. The first two frames are fully trimmed, the
  // third frame is partially trimmed from the end.
  std::list<AudioFrameWithData> first_temporal_unit;
  EXPECT_THAT(audio_frame_generator->OutputFrames(first_temporal_unit), IsOk());
  EXPECT_THAT(first_temporal_unit, Each(AllOf(NumSamplesToTrimAtStartIs(1024),
                                              NumSamplesToTrimAtEndIs(0))));

  std::list<AudioFrameWithData> second_temporal_unit;
  EXPECT_THAT(audio_frame_generator->OutputFrames(second_temporal_unit),
              IsOk());
  EXPECT_THAT(second_temporal_unit, Each(AllOf(NumSamplesToTrimAtStartIs(1024),
                                               NumSamplesToTrimAtEndIs(0))));

  std::list<AudioFrameWithData> third_temporal_unit;
  EXPECT_THAT(audio_frame_generator->OutputFrames(third_temporal_unit), IsOk());
  EXPECT_THAT(third_temporal_unit, Each(AllOf(NumSamplesToTrimAtStartIs(0),
                                              NumSamplesToTrimAtEndIs(1016))));

  constexpr std::array<uint8_t, 8> kExpectedEncodedPcmSamples{
      // First sample, first channel.
      0xff, 0xff,
      // First sample, second channel.
      0xff, 0xff,
      // Second sample, first channel.
      0xfe, 0xff,
      // Second sample, second channel.
      0xfe, 0xff};
  // Check the encoded samples are lined up correctly in the untrimmed region.
  for (const auto& audio_frame : third_temporal_unit) {
    ASSERT_TRUE(audio_frame.encoded_samples.has_value());
    // The first eight samples of each channel are aligned with the original
    // samples.
    ASSERT_THAT(*audio_frame.encoded_samples,
                AllOf(SizeIs(2), Each(SizeIs(kAacNumSamplesPerFrame))));
    EXPECT_THAT(MakeConstSpan((*audio_frame.encoded_samples)[0])
                    .first(kFrame0R2EightSamples.size()),
                Pointwise(DoubleEq(), kFrame0R2EightSamples));
    EXPECT_THAT(MakeConstSpan((*audio_frame.encoded_samples)[1])
                    .first(kFrame0R2EightSamples.size()),
                Pointwise(DoubleEq(), kFrame0R2EightSamples));
    if (audio_frame.obu.GetSubstreamId() == kFirstSubstreamId) {
      // Check the first few samples, in the encoded PCM, to make sure they are
      // aligned.
      EXPECT_THAT(MakeConstSpan(audio_frame.obu.audio_frame_).first(8),
                  ElementsAreArray(kExpectedEncodedPcmSamples));
    }
  }
  EXPECT_FALSE(audio_frame_generator->GeneratingFrames());
}

TEST(AudioFrameGenerator, OutputFramesWaitsForAllEncoders) {
  iamf_tools_cli_proto::UserMetadata user_metadata;
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);
  // Add a second audio element.
  AddStereoAudioElementAndAudioFrameMetadata(
      user_metadata, kSecondAudioElementId, kSecondSubstreamId);
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant> param_definitions;
  CodecConfigsById codec_config_obus;
  AudioElementsById audio_elements;
  std::unique_ptr<GlobalTimingModule> global_timing_module;
  std::unique_ptr<ParametersManager> parameters_manager;
  std::unique_ptr<AudioFrameGenerator> audio_frame_generator;
  InitializeAudioFrameGenerator(
      user_metadata, param_definitions, codec_config_obus, audio_elements,
      global_timing_module, parameters_manager, audio_frame_generator);
  // Add samples for the first audio element.
  const auto kEightSamples = MakeConstSpan(kFrame0R2EightSamples);
  EXPECT_THAT(audio_frame_generator->AddSamples(
                  kFirstAudioElementId, ChannelLabel::kL2, kEightSamples),
              IsOk());
  EXPECT_THAT(audio_frame_generator->AddSamples(
                  kFirstAudioElementId, ChannelLabel::kR2, kEightSamples),
              IsOk());
  // The second audio element has no samples, its encoder should not have
  // any frames available. `OutputFrames` should not output anything.
  std::list<AudioFrameWithData> audio_frames;
  EXPECT_THAT(audio_frame_generator->OutputFrames(audio_frames), IsOk());
  EXPECT_TRUE(audio_frames.empty());
  // Add samples to the second audio element.
  EXPECT_THAT(audio_frame_generator->AddSamples(
                  kSecondAudioElementId, ChannelLabel::kL2, kEightSamples),
              IsOk());
  EXPECT_THAT(audio_frame_generator->AddSamples(
                  kSecondAudioElementId, ChannelLabel::kR2, kEightSamples),
              IsOk());

  // Now both encoders should have frames available, `OutputFrames` should
  // return two frames.
  EXPECT_THAT(audio_frame_generator->OutputFrames(audio_frames), IsOk());

  EXPECT_EQ(audio_frames.size(), 2);
}

TEST(AudioFrameGenerator,
     ErrorAudioElementsMustHaveSameTrimmingInformationAtEnd) {
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);
  AddStereoAudioElementAndAudioFrameMetadata(
      user_metadata, kSecondAudioElementId, kSecondSubstreamId);
  // IAMF requires that all audio elements have the same number of samples
  // trimmed at the end.
  user_metadata.mutable_audio_frame_metadata(0)->set_samples_to_trim_at_end(1);
  user_metadata.mutable_audio_frame_metadata(1)->set_samples_to_trim_at_end(2);

  ExpectAudioFrameGeneratorInitializeIsNotOk(user_metadata);
}

TEST(AudioFrameGenerator,
     ErrorAudioElementsMustHaveSameTrimmingInformationAtStart) {
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);
  AddStereoAudioElementAndAudioFrameMetadata(
      user_metadata, kSecondAudioElementId, kSecondSubstreamId);
  // IAMF requires that all audio elements have the same number of samples
  // trimmed at the start.
  user_metadata.mutable_audio_frame_metadata(0)->set_samples_to_trim_at_start(
      1);
  user_metadata.mutable_audio_frame_metadata(1)->set_samples_to_trim_at_start(
      2);

  ExpectAudioFrameGeneratorInitializeIsNotOk(user_metadata);
}

TEST(AudioFrameGenerator,
     ErrorAudioElementsMustHaveSameSamplesToTrimAtEndIncludesPadding) {
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);
  AddStereoAudioElementAndAudioFrameMetadata(
      user_metadata, kSecondAudioElementId, kSecondSubstreamId);
  // IAMF requires that all audio elements have the same number of samples
  // trimmed at the start.
  user_metadata.mutable_audio_frame_metadata(0)
      ->set_samples_to_trim_at_end_includes_padding(false);
  user_metadata.mutable_audio_frame_metadata(1)
      ->set_samples_to_trim_at_end_includes_padding(true);

  ExpectAudioFrameGeneratorInitializeIsNotOk(user_metadata);
}

TEST(AudioFrameGenerator,
     ErrorAudioElementsMustHaveSameSamplesToTrimAtStartIncludesCodecDelay) {
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);
  AddStereoAudioElementAndAudioFrameMetadata(
      user_metadata, kSecondAudioElementId, kSecondSubstreamId);
  // IAMF requires that all audio elements have the same number of samples
  // trimmed at the start.
  user_metadata.mutable_audio_frame_metadata(0)
      ->set_samples_to_trim_at_start_includes_codec_delay(false);
  user_metadata.mutable_audio_frame_metadata(1)
      ->set_samples_to_trim_at_start_includes_codec_delay(true);

  ExpectAudioFrameGeneratorInitializeIsNotOk(user_metadata);
}

TEST(AudioFrameGenerator, NumSamplesToTrimAtEndWithPaddedFrames) {
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);

  // Reconfigure `user_metadata` to result in two padded samples.
  user_metadata.mutable_codec_config_metadata(0)
      ->mutable_codec_config()
      ->set_num_samples_per_frame(10);
  user_metadata.mutable_audio_frame_metadata(0)->set_samples_to_trim_at_end(2);

  std::list<AudioFrameWithData> expected_audio_frames = {};
  expected_audio_frames.push_back(
      {.obu = AudioFrameObu(
           {.type_specific_flag = true, .num_samples_to_trim_at_end = 2}, 0,
           {1, 0, 255, 255, 2, 0, 254, 255, 3, 0, 253, 255, 4, 0, 252, 255, 5,
            0, 251, 255, 6, 0, 250, 255, 7, 0, 249, 255, 8, 0, 248, 255,
            // First tick (per channel) of padded samples.
            0, 0, 0, 0,
            // Second tick (per channel) of padded samples.
            0, 0, 0, 0}),
       .start_timestamp = 0,
       .end_timestamp = 10,
       .down_mixing_params = {.in_bitstream = false}});

  std::list<AudioFrameWithData> audio_frames;
  GenerateAudioFrameWithEightSamplesExpectOk(user_metadata, audio_frames);
  // Validate the generated audio frames.
  ValidateAudioFrames(audio_frames, expected_audio_frames);
}

TEST(AudioFrameGenerator,
     CopiesNumSamplesPerFrameWhenSamplesToTrimAtEndIncludesPaddingIsTrue) {
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);
  // Reconfigure `user_metadata` to result in two padded samples.
  user_metadata.mutable_codec_config_metadata(0)
      ->mutable_codec_config()
      ->set_num_samples_per_frame(10);
  user_metadata.mutable_audio_frame_metadata(0)->set_samples_to_trim_at_end(3);
  user_metadata.mutable_audio_frame_metadata(0)
      ->set_samples_to_trim_at_end_includes_padding(true);
  // Oney the user's request for three samples trimmed from the input data. Two
  // of these samples represent padding.
  constexpr uint32_t kExpectedNumSamplesToTrimAtEnd = 3;

  std::list<AudioFrameWithData> audio_frames;
  GenerateAudioFrameWithEightSamplesExpectOk(user_metadata, audio_frames);

  ASSERT_FALSE(audio_frames.empty());
  const auto& audio_frame = audio_frames.front();
  EXPECT_EQ(audio_frame.obu.header_.num_samples_to_trim_at_end,
            kExpectedNumSamplesToTrimAtEnd);
}

TEST(AudioFrameGenerator,
     IncrementsNumSamplesPerFrameWhenSamplesToTrimAtEndIncludesPaddingIsFalse) {
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);
  // Reconfigure `user_metadata` to result in two padded samples.
  user_metadata.mutable_codec_config_metadata(0)
      ->mutable_codec_config()
      ->set_num_samples_per_frame(10);
  user_metadata.mutable_audio_frame_metadata(0)->set_samples_to_trim_at_end(3);
  user_metadata.mutable_audio_frame_metadata(0)
      ->set_samples_to_trim_at_end_includes_padding(false);
  // The user requested three samples trimmed from the input data. Plus an
  // additional two samples are required to ensure the frame has ten samples.
  constexpr uint32_t kExpectedNumSamplesToTrimAtEnd = 5;

  std::list<AudioFrameWithData> audio_frames;
  GenerateAudioFrameWithEightSamplesExpectOk(user_metadata, audio_frames);

  ASSERT_FALSE(audio_frames.empty());
  const auto& audio_frame = audio_frames.front();
  EXPECT_EQ(audio_frame.obu.header_.num_samples_to_trim_at_end,
            kExpectedNumSamplesToTrimAtEnd);
}

TEST(AudioFrameGenerator, InvalidIfTooFewSamplesToTrimAtEnd) {
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);
  user_metadata.mutable_codec_config_metadata(0)
      ->mutable_codec_config()
      ->set_num_samples_per_frame(10);
  // Normally two samples would be required.
  user_metadata.mutable_audio_frame_metadata(0)->set_samples_to_trim_at_end(1);
  CodecConfigsById codec_config_obus = {};
  AudioElementsById audio_elements = {};
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant>
      param_definitions = {};
  std::unique_ptr<GlobalTimingModule> global_timing_module;
  std::unique_ptr<ParametersManager> parameters_manager;
  std::unique_ptr<AudioFrameGenerator> audio_frame_generator;
  InitializeAudioFrameGenerator(
      user_metadata, param_definitions, codec_config_obus, audio_elements,
      global_timing_module, parameters_manager, audio_frame_generator);
  EXPECT_THAT(
      audio_frame_generator->AddSamples(kFirstAudioElementId, ChannelLabel::kL2,
                                        kFrame0L2EightSamples),
      IsOk());

  // Once all channels are added, frame creation will trigger. The user's
  // request for one sample trimmed at the end will be rejected because two
  // samples were required.
  EXPECT_THAT(
      audio_frame_generator->AddSamples(kFirstAudioElementId, ChannelLabel::kR2,
                                        kFrame0L2EightSamples),
      Not(IsOk()));
}

TEST(AudioFrameGenerator, UserMayRequestAdditionalSamplesToTrimAtEnd) {
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);
  const uint32_t kRequestedNumSamplesToTrimAtEnd = 1;
  user_metadata.mutable_audio_frame_metadata(0)->set_samples_to_trim_at_end(
      kRequestedNumSamplesToTrimAtEnd);

  std::list<AudioFrameWithData> audio_frames;
  GenerateAudioFrameWithEightSamplesExpectOk(user_metadata, audio_frames);
  ASSERT_FALSE(audio_frames.empty());

  EXPECT_EQ(audio_frames.front().obu.header_.num_samples_to_trim_at_end,
            kRequestedNumSamplesToTrimAtEnd);
}

TEST(AudioFrameGenerator, ValidWhenAFullFrameAtEndIsRequestedToBeTrimmed) {
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);
  // Reconfigure `num_samples_per_frame` to result in two frames.
  user_metadata.mutable_codec_config_metadata(0)
      ->mutable_codec_config()
      ->set_num_samples_per_frame(4);
  user_metadata.mutable_audio_frame_metadata(0)->set_samples_to_trim_at_end(4);
  CodecConfigsById codec_config_obus = {};
  AudioElementsById audio_elements = {};
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant>
      param_definitions = {};
  std::unique_ptr<GlobalTimingModule> global_timing_module;
  std::unique_ptr<ParametersManager> parameters_manager;
  std::unique_ptr<AudioFrameGenerator> audio_frame_generator;
  InitializeAudioFrameGenerator(
      user_metadata, param_definitions, codec_config_obus, audio_elements,
      global_timing_module, parameters_manager, audio_frame_generator);
  const absl::flat_hash_map<ChannelLabel::Label,
                            std::vector<absl::Span<const InternalSampleType>>>
      label_to_frames = {{ChannelLabel::kL2, {kFrame0L2EightSamples}},
                         {ChannelLabel::kR2, {kFrame0R2EightSamples}}};
  AddAllSamplesAndFinalizesExpectOk(kFirstAudioElementId, label_to_frames,
                                    *audio_frame_generator);
  std::list<AudioFrameWithData> unused_audio_frames;
  EXPECT_THAT(audio_frame_generator->OutputFrames(unused_audio_frames), IsOk());
  EXPECT_THAT(audio_frame_generator->OutputFrames(unused_audio_frames), IsOk());
}

TEST(AudioFrameGenerator,
     InitializationFailsWhenMoreThanOneFrameAtEndIsRequestedToBeTrimmed) {
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);
  const uint32_t kTooManySamplesToTrimAtEnd = 9;
  user_metadata.mutable_audio_frame_metadata(0)->set_samples_to_trim_at_end(
      kTooManySamplesToTrimAtEnd);

  ExpectAudioFrameGeneratorInitializeIsNotOk(user_metadata);
}

TEST(AudioFrameGenerator,
     EncodingFailsWhenMoreThanOneFrameAtEndIsRequestedToBeTrimmed) {
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);
  // Reconfigure `num_samples_per_frame` to result in two frames. The last frame
  // would automatically get two samples of padding at the end.
  user_metadata.mutable_codec_config_metadata(0)
      ->mutable_codec_config()
      ->set_num_samples_per_frame(5);
  user_metadata.mutable_audio_frame_metadata(0)
      ->set_samples_to_trim_at_end_includes_padding(false);
  // Request four additional samples to be trimmed from the end. When accounting
  // for the automatic padding, this would result in trimming two frames from
  // the end.
  user_metadata.mutable_audio_frame_metadata(0)->set_samples_to_trim_at_end(4);
  CodecConfigsById codec_config_obus = {};
  AudioElementsById audio_elements = {};
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant>
      param_definitions = {};
  std::unique_ptr<GlobalTimingModule> global_timing_module;
  std::unique_ptr<ParametersManager> parameters_manager;
  std::unique_ptr<AudioFrameGenerator> audio_frame_generator;
  InitializeAudioFrameGenerator(
      user_metadata, param_definitions, codec_config_obus, audio_elements,
      global_timing_module, parameters_manager, audio_frame_generator);
  const absl::flat_hash_map<ChannelLabel::Label,
                            std::vector<absl::Span<const InternalSampleType>>>
      label_to_frames = {{ChannelLabel::kL2, {kFrame0L2EightSamples}},
                         {ChannelLabel::kR2, {kFrame0R2EightSamples}}};
  AddAllSamplesAndFinalizesExpectOk(kFirstAudioElementId, label_to_frames,
                                    *audio_frame_generator);
  std::list<AudioFrameWithData> unused_audio_frames;
  EXPECT_THAT(audio_frame_generator->OutputFrames(unused_audio_frames), IsOk());

  // Preparing the final frame reveals the automatic padding and plus the user's
  // request would result in more than one frame being trimmed from the end.
  EXPECT_THAT(audio_frame_generator->OutputFrames(unused_audio_frames),
              Not(IsOk()));
}

TEST(AudioFrameGenerator, ValidWhenAFullFrameAtStartIsRequestedToBeTrimmed) {
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);

  // Reconfigure `num_samples_per_frame` to result in two frames.
  user_metadata.mutable_codec_config_metadata(0)
      ->mutable_codec_config()
      ->set_num_samples_per_frame(4);

  user_metadata.mutable_audio_frame_metadata(0)->set_samples_to_trim_at_start(
      4);

  std::list<AudioFrameWithData> audio_frames;
  GenerateAudioFrameWithEightSamplesExpectOk(user_metadata, audio_frames);
  ASSERT_FALSE(audio_frames.empty());

  EXPECT_EQ(audio_frames.front().obu.header_.num_samples_to_trim_at_start, 4);
  EXPECT_TRUE(audio_frames.front().obu.header_.type_specific_flag);
}

TEST(AudioFrameGenerator, EncodingSucceedsWithFullFramesTrimmedAtStart) {
  // The test is written under the assumption AAC has at least one full frame
  // trimmed from the start.
  ASSERT_GE(kAacNumSamplesToTrimAtStart, kAacNumSamplesPerFrame);
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureAacCodecConfigMetadata(
      *user_metadata.mutable_codec_config_metadata()->Add());
  AddStereoAudioElementAndAudioFrameMetadata(
      user_metadata, kFirstAudioElementId, kFirstSubstreamId);
  user_metadata.mutable_audio_frame_metadata(0)
      ->set_samples_to_trim_at_start_includes_codec_delay(
          kSamplesToTrimAtStartIncludesCodecDelay);
  user_metadata.mutable_audio_frame_metadata(0)->set_samples_to_trim_at_start(
      kAacNumSamplesToTrimAtStart);
  user_metadata.mutable_audio_frame_metadata(0)
      ->set_samples_to_trim_at_end_includes_padding(false);

  std::list<AudioFrameWithData> audio_frames;
  GenerateAudioFrameWithEightSamplesExpectOk(user_metadata, audio_frames);
  ASSERT_FALSE(audio_frames.empty());

  // AAC frames are 1024 samples long, but (when encoding using `fdk_aac`) it
  // has a delay of 2048 samples. This means the first two frames are trimmed,
  // and the third frame contains the first "real" sample.
  constexpr uint32_t kFullAacFrameTrimmed = 1024;
  EXPECT_THAT(audio_frames,
              ElementsAre(NumSamplesToTrimAtStartIs(kFullAacFrameTrimmed),
                          NumSamplesToTrimAtStartIs(kFullAacFrameTrimmed),
                          NumSamplesToTrimAtStartIs(0)));
}

TEST(AudioFrameGenerator, TrimsAdditionalSamplesAtStart) {
  // Request more samples to be trimmed from the start than required by the
  // codec delay. The output audio will have one fewer sample than the input
  // audio.
  constexpr uint32_t kAdditionalSampleTrimmed = 1;
  constexpr uint32_t kNumSamplesToTrimAtStart =
      kAacNumSamplesToTrimAtStart + kAdditionalSampleTrimmed;
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureAacCodecConfigMetadata(
      *user_metadata.mutable_codec_config_metadata()->Add());
  AddStereoAudioElementAndAudioFrameMetadata(
      user_metadata, kFirstAudioElementId, kFirstSubstreamId);
  user_metadata.mutable_audio_frame_metadata(0)
      ->set_samples_to_trim_at_start_includes_codec_delay(
          kSamplesToTrimAtStartIncludesCodecDelay);
  user_metadata.mutable_audio_frame_metadata(0)->set_samples_to_trim_at_start(
      kNumSamplesToTrimAtStart);
  user_metadata.mutable_audio_frame_metadata(0)
      ->set_samples_to_trim_at_end_includes_padding(false);

  std::list<AudioFrameWithData> audio_frames;
  GenerateAudioFrameWithEightSamplesExpectOk(user_metadata, audio_frames);

  // In total the user requested 2049 samples to be trimmed. Of those 2048
  // include the codec delay, plus one additional user-requested sample to be
  // trimmed.
  constexpr uint32_t kFullAacFrameTrimmed = 1024;
  EXPECT_THAT(audio_frames,
              ElementsAre(NumSamplesToTrimAtStartIs(kFullAacFrameTrimmed),
                          NumSamplesToTrimAtStartIs(kFullAacFrameTrimmed),
                          NumSamplesToTrimAtStartIs(kAdditionalSampleTrimmed)));
}

TEST(AudioFrameGenerator, AddsCodecDelayToSamplesToTrimAtStartWhenRequested) {
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureAacCodecConfigMetadata(
      *user_metadata.mutable_codec_config_metadata()->Add());
  AddStereoAudioElementAndAudioFrameMetadata(
      user_metadata, kFirstAudioElementId, kFirstSubstreamId);
  // Request one sample to be trimmed. In addition to the codec delay, plus the
  // codec delay.
  constexpr uint32_t kAdditionalSampleTrimmed = 1;
  user_metadata.mutable_audio_frame_metadata(0)
      ->set_samples_to_trim_at_start_includes_codec_delay(
          kSamplesToTrimAtStartExcludesCodecDelay);
  user_metadata.mutable_audio_frame_metadata(0)->set_samples_to_trim_at_start(
      kAdditionalSampleTrimmed);
  user_metadata.mutable_audio_frame_metadata(0)
      ->set_samples_to_trim_at_end_includes_padding(false);

  std::list<AudioFrameWithData> audio_frames;
  GenerateAudioFrameWithEightSamplesExpectOk(user_metadata, audio_frames);

  // In total we expect the first two frames to be full trimmed, to account for
  // AAC pre-skip. Plus the additional user-requested sample to be trimmed.
  constexpr uint32_t kFullAacFrameTrimmed = 1024;
  EXPECT_THAT(audio_frames,
              ElementsAre(NumSamplesToTrimAtStartIs(kFullAacFrameTrimmed),
                          NumSamplesToTrimAtStartIs(kFullAacFrameTrimmed),
                          NumSamplesToTrimAtStartIs(kAdditionalSampleTrimmed)));
}

TEST(AudioFrameGenerator, InitFailsWithTooFewSamplesToTrimAtStart) {
  const uint32_t kInvalidNumSamplesToTrimAtStart =
      kAacNumSamplesToTrimAtStart - 1;
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureAacCodecConfigMetadata(
      *user_metadata.mutable_codec_config_metadata()->Add());
  AddStereoAudioElementAndAudioFrameMetadata(
      user_metadata, kFirstAudioElementId, kFirstSubstreamId);

  user_metadata.mutable_audio_frame_metadata(0)->set_samples_to_trim_at_start(
      kInvalidNumSamplesToTrimAtStart);

  ExpectAudioFrameGeneratorInitializeIsNotOk(user_metadata);
}

TEST(AudioFrameGenerator, NoAudioFrames) {
  const iamf_tools_cli_proto::UserMetadata& user_metadata = {};
  CodecConfigsById codec_config_obus = {};
  AudioElementsById audio_elements = {};
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant>
      param_definitions = {};
  std::unique_ptr<GlobalTimingModule> global_timing_module;
  std::unique_ptr<ParametersManager> parameters_manager;
  std::unique_ptr<AudioFrameGenerator> audio_frame_generator;
  InitializeAudioFrameGenerator(
      user_metadata, param_definitions, codec_config_obus, audio_elements,
      global_timing_module, parameters_manager, audio_frame_generator);
  EXPECT_THAT(audio_frame_generator->Finalize(), IsOk());
  // Omit adding any samples to the generator.
  //  AddSamplesToAudioFrameGeneratorExpectOk(kFirstAudioElementId,
  //  label_to_frames, *audio_frame_generator);

  std::list<AudioFrameWithData> audio_frames;
  FlushAudioFrameGeneratorExpectOk(*audio_frame_generator, audio_frames);
  EXPECT_TRUE(audio_frames.empty());
}

TEST(GetEncoderDelay, ReturnsZeroForLpcm) {
  iamf_tools_cli_proto::UserMetadata user_metadata;
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);
  CodecConfigsById codec_config_obus;
  AudioElementsById audio_elements;
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant>
      kNoParamDefinitions;
  std::unique_ptr<GlobalTimingModule> global_timing_module;
  std::unique_ptr<ParametersManager> parameters_manager;
  std::unique_ptr<AudioFrameGenerator> audio_frame_generator;
  InitializeAudioFrameGenerator(
      user_metadata, kNoParamDefinitions, codec_config_obus, audio_elements,
      global_timing_module, parameters_manager, audio_frame_generator);

  EXPECT_EQ(audio_frame_generator->GetEncoderDelay(), 0);
}

TEST(GetEncoderDelay, ReturnsNonZeroDelayForOpus) {
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  *user_metadata.add_codec_config_metadata() =
      CodecConfigObuMetadataBuilder::GetOpusCodecConfigObuMetadata(
          kCodecConfigId, /*num_samples_per_frame=*/960);
  AddStereoAudioElementAndAudioFrameMetadata(
      user_metadata, kFirstAudioElementId, kFirstSubstreamId);
  user_metadata.mutable_audio_frame_metadata(0)
      ->set_samples_to_trim_at_start_includes_codec_delay(false);

  CodecConfigsById codec_config_obus;
  AudioElementsById audio_elements;
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant>
      kNoParamDefinitions;
  std::unique_ptr<GlobalTimingModule> global_timing_module;
  std::unique_ptr<ParametersManager> parameters_manager;
  std::unique_ptr<AudioFrameGenerator> audio_frame_generator;
  InitializeAudioFrameGenerator(
      user_metadata, kNoParamDefinitions, codec_config_obus, audio_elements,
      global_timing_module, parameters_manager, audio_frame_generator);

  EXPECT_NE(audio_frame_generator->GetEncoderDelay(), 0);
}

TEST(GetEncoderDelay, ReturnsMaxDelayAmongMultipleAudioElements) {
  iamf_tools_cli_proto::UserMetadata user_metadata;
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);
  user_metadata.mutable_audio_frame_metadata(0)
      ->set_samples_to_trim_at_start_includes_codec_delay(false);
  constexpr uint32_t kSecondCodecConfigId = 100;
  *user_metadata.add_codec_config_metadata() =
      CodecConfigObuMetadataBuilder::GetOpusCodecConfigObuMetadata(
          kSecondCodecConfigId, /*num_samples_per_frame=*/960);
  AddStereoAudioElementAndAudioFrameMetadata(
      user_metadata, kSecondAudioElementId, kSecondSubstreamId);
  user_metadata.mutable_audio_element_metadata(1)->set_codec_config_id(
      kSecondCodecConfigId);
  user_metadata.mutable_audio_frame_metadata(1)
      ->set_samples_to_trim_at_start_includes_codec_delay(false);

  CodecConfigsById codec_config_obus;
  AudioElementsById audio_elements;
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant>
      kNoParamDefinitions;
  std::unique_ptr<GlobalTimingModule> global_timing_module;
  std::unique_ptr<ParametersManager> parameters_manager;
  std::unique_ptr<AudioFrameGenerator> audio_frame_generator;
  InitializeAudioFrameGenerator(
      user_metadata, kNoParamDefinitions, codec_config_obus, audio_elements,
      global_timing_module, parameters_manager, audio_frame_generator);

  EXPECT_NE(audio_frame_generator->GetEncoderDelay(), 0);
}

TEST(GetEncoderDelay, UsesOpusCodecConfigPreSkipWhenLargerThanLookahead) {
  CodecConfigsById codec_config_obus;
  AddOpusCodecConfigWithIdAndPreSkip(kCodecConfigId, kApplicationAudioPreSkip,
                                     codec_config_obus);
  AudioElementsById audio_elements;
  AddScalableAudioElementWithSubstreamIds(
      IamfInputLayout::kStereo, kFirstAudioElementId, kCodecConfigId,
      {kFirstSubstreamId}, codec_config_obus, audio_elements);
  auto downmixer_manager = DownmixerManager::MakeForPassthrough(audio_elements);
  ASSERT_THAT(downmixer_manager, NotNull());
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant> param_definitions;
  auto global_timing_module =
      GlobalTimingModule::Create(audio_elements, param_definitions);
  ASSERT_THAT(global_timing_module, NotNull());
  auto parameters_manager = ParametersManager::Create(audio_elements);
  ASSERT_THAT(parameters_manager, IsOkAndHolds(NotNull()));
  iamf_tools_cli_proto::UserMetadata user_metadata;
  *user_metadata.add_codec_config_metadata() =
      CodecConfigObuMetadataBuilder::GetOpusCodecConfigObuMetadata(
          kCodecConfigId, /*num_samples_per_frame=*/960);
  user_metadata.mutable_codec_config_metadata(0)
      ->mutable_codec_config()
      ->mutable_decoder_config_opus()
      ->mutable_opus_encoder_metadata()
      ->set_application(iamf_tools_cli_proto::APPLICATION_RESTRICTED_LOWDELAY);
  AddStereoAudioElementAndAudioFrameMetadata(
      user_metadata, kFirstAudioElementId, kFirstSubstreamId);
  user_metadata.mutable_audio_frame_metadata(0)
      ->set_samples_to_trim_at_start_includes_codec_delay(false);

  auto audio_frame_generator = CreateAudioFrameGeneratorFromMetadata(
      user_metadata.audio_frame_metadata(),
      user_metadata.codec_config_metadata(), audio_elements,
      std::move(downmixer_manager), **parameters_manager,
      *global_timing_module);

  ASSERT_THAT(audio_frame_generator, IsOkAndHolds(NotNull()));
  EXPECT_EQ((*audio_frame_generator)->GetEncoderDelay(),
            kApplicationAudioPreSkip);
}

TEST(AudioFrameGenerator, MultipleCallsToAddSamplesSucceed) {
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);
  CodecConfigsById codec_config_obus = {};
  AudioElementsById audio_elements = {};
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant>
      param_definitions = {};
  std::unique_ptr<GlobalTimingModule> global_timing_module;
  std::unique_ptr<ParametersManager> parameters_manager;
  std::unique_ptr<AudioFrameGenerator> audio_frame_generator;
  InitializeAudioFrameGenerator(
      user_metadata, param_definitions, codec_config_obus, audio_elements,
      global_timing_module, parameters_manager, audio_frame_generator);
  constexpr int kNumFrames = 3;
  const std::vector<absl::Span<const InternalSampleType>> kThreeFrames(
      kNumFrames, kFrame0L2EightSamples);
  const absl::flat_hash_map<ChannelLabel::Label,
                            std::vector<absl::Span<const InternalSampleType>>>
      label_to_frames = {{ChannelLabel::kL2, kThreeFrames},
                         {ChannelLabel::kR2, kThreeFrames}};
  AddAllSamplesAndFinalizesExpectOk(kFirstAudioElementId, label_to_frames,
                                    *audio_frame_generator);

  std::list<AudioFrameWithData> audio_frames;
  FlushAudioFrameGeneratorExpectOk(*audio_frame_generator, audio_frames);
  EXPECT_EQ(audio_frames.size(), kNumFrames);
}

TEST(AudioFrameGenerator, ManyFramesThreaded) {
  // Create a large number of frames, to increase the likelihood of exposing
  // possible concurrency issues.
  constexpr int kNumFrames = 1000;
  iamf_tools_cli_proto::UserMetadata user_metadata = {};
  ConfigureOneStereoSubstreamLittleEndian(user_metadata);
  CodecConfigsById codec_config_obus = {};
  AudioElementsById audio_elements = {};
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant>
      param_definitions = {};
  std::unique_ptr<GlobalTimingModule> global_timing_module;
  std::unique_ptr<ParametersManager> parameters_manager;
  std::unique_ptr<AudioFrameGenerator> audio_frame_generator;
  InitializeAudioFrameGenerator(
      user_metadata, param_definitions, codec_config_obus, audio_elements,
      global_timing_module, parameters_manager, audio_frame_generator);
  // Vector backing the samples passed to `audio_frame_generator`.
  const int kFrameSize = 8;
  std::vector<std::vector<InternalSampleType>> all_samples(kNumFrames);
  for (int32_t i = 0; i < kNumFrames; ++i) {
    all_samples[i].resize(
        kFrameSize, Int32ToNormalizedFloatingPoint<InternalSampleType>(i));
  }

  const auto label_to_frames = [&]() -> auto {
    absl::flat_hash_map<ChannelLabel::Label,
                        std::vector<absl::Span<const InternalSampleType>>>
        result;
    result.reserve(kNumFrames);
    for (int i = 0; i < kNumFrames; ++i) {
      result[ChannelLabel::kL2].push_back(absl::MakeConstSpan(all_samples[i]));
      result[ChannelLabel::kR2].push_back(absl::MakeConstSpan(all_samples[i]));
    }
    return result;
  }();

  std::thread sample_adder([&] {
    AddAllSamplesAndFinalizesExpectOk(kFirstAudioElementId, label_to_frames,
                                      *audio_frame_generator);
  });
  std::list<AudioFrameWithData> output_audio_frames;
  std::thread sample_collector([&] {
    FlushAudioFrameGeneratorExpectOk(*audio_frame_generator,
                                     output_audio_frames);
  });

  sample_adder.join();
  sample_collector.join();
  // We expect `kNumFrames` frames. The samples should count up incrementally.
  EXPECT_EQ(output_audio_frames.size(), kNumFrames);
  int index = 0;
  for (const auto& audio_frame : output_audio_frames) {
    // Examine the first sample in each channel. We expect them to be in the
    // same order as the input frames.
    constexpr int kFirstSample = 0;
    constexpr int kLeftChannel = 0;
    constexpr int kRightChannel = 1;
    const auto expected_sample = all_samples[index][kFirstSample];
    // The timestamp should count up by the number of samples in each frame.
    EXPECT_EQ(audio_frame.start_timestamp, kFrameSize * index);
    ASSERT_TRUE(audio_frame.encoded_samples.has_value());
    EXPECT_EQ((*audio_frame.encoded_samples)[kFirstSample][kLeftChannel],
              expected_sample);
    EXPECT_EQ((*audio_frame.encoded_samples)[kFirstSample][kRightChannel],
              expected_sample);
    index++;
  }
}

TEST(AudioFrameGenerator,
     SceneBasedDownmixingDoesNotRequireDemixingParamDefinition) {
  iamf_tools_cli_proto::UserMetadata user_metadata;
  // Configure a scene-based audio element with an ambisonics preset.
  // `DemixingInfoParameterData` is neither included nor required.
  ASSERT_TRUE(google::protobuf::TextFormat::ParseFromString(
      R"pb(
        codec_config_metadata {
          codec_config_id: 99
          codec_config {
            codec_id: CODEC_ID_LPCM
            num_samples_per_frame: 8
            decoder_config_lpcm {
              sample_format_flags: LPCM_LITTLE_ENDIAN
              sample_size: 16
              sample_rate: 48000
            }
          }
        }
        audio_element_metadata {
          audio_element_id: 300
          audio_element_type: AUDIO_ELEMENT_SCENE_BASED
          codec_config_id: 99
          audio_substream_ids: [ 0, 1, 2, 3 ]
          ambisonics_config {
            ambisonics_preset_config {
              ambisonics_preset: AMBISONICS_PRESET_BEST_PRACTICE_FOR_ORDER1
            }
          }
        }
        audio_frame_metadata {
          wav_filename: ""
          audio_element_id: 300
          channel_metadatas:
          [ { channel_id: 0, channel_label: CHANNEL_LABEL_A_0 }
            , { channel_id: 1, channel_label: CHANNEL_LABEL_A_1 }
            , { channel_id: 2, channel_label: CHANNEL_LABEL_A_2 }
            , { channel_id: 3, channel_label: CHANNEL_LABEL_A_3 }]
        }
      )pb",
      &user_metadata));

  ExpectAudioFrameGeneratorInitializeIsOk(user_metadata);
}

TEST(AudioFrameGenerator,
     CreateFromPreInitializedEncodersGeneratesExpectedStereoFrame) {
  CodecConfigsById codec_config_obus;
  AddLpcmCodecConfig(kCodecConfigId, /*num_samples_per_frame=*/8,
                     /*sample_size=*/16, kSampleRate, codec_config_obus);
  AudioElementsById audio_elements;
  AddScalableAudioElementWithSubstreamIds(
      IamfInputLayout::kStereo, kFirstAudioElementId, kCodecConfigId,
      {kFirstSubstreamId}, codec_config_obus, audio_elements);
  auto encoder =
      std::make_unique<LpcmEncoder>(codec_config_obus.at(kCodecConfigId),
                                    SubstreamChannelCount::MakeCoupled());
  ASSERT_THAT(encoder->Initialize(/*validate_codec_delay=*/true), IsOk());
  absl::flat_hash_map<uint32_t, std::unique_ptr<EncoderBase>>
      substream_id_to_encoder;
  substream_id_to_encoder.emplace(kFirstSubstreamId, std::move(encoder));
  auto downmixer_manager = DownmixerManager::MakeForPassthrough(audio_elements);
  ASSERT_THAT(downmixer_manager, NotNull());
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant> param_definitions;
  auto global_timing_module =
      GlobalTimingModule::Create(audio_elements, param_definitions);
  ASSERT_THAT(global_timing_module, NotNull());
  auto parameters_manager = ParametersManager::Create(audio_elements);
  ASSERT_THAT(parameters_manager, IsOkAndHolds(NotNull()));
  const absl::flat_hash_map<ChannelLabel::Label,
                            std::vector<absl::Span<const InternalSampleType>>>
      label_to_frames = {{ChannelLabel::kL2, {kFrame0L2EightSamples}},
                         {ChannelLabel::kR2, {kFrame0R2EightSamples}}};
  const std::list<AudioFrameWithData> kExpectedAudioFrames = {
      {.obu = AudioFrameObu(
           ObuHeader(), kFirstSubstreamId,
           {1, 0, 255, 255, 2, 0, 254, 255, 3, 0, 253, 255, 4, 0, 252, 255,
            5, 0, 251, 255, 6, 0, 250, 255, 7, 0, 249, 255, 8, 0, 248, 255}),
       .start_timestamp = 0,
       .end_timestamp = 8,
       .down_mixing_params = {.in_bitstream = false}}};

  auto audio_frame_generator = AudioFrameGenerator::Create(
      audio_elements, std::move(substream_id_to_encoder),
      std::move(downmixer_manager), **parameters_manager,
      *global_timing_module);
  ASSERT_THAT(audio_frame_generator, IsOkAndHolds(NotNull()));

  AddAllSamplesAndFinalizesExpectOk(kFirstAudioElementId, label_to_frames,
                                    **audio_frame_generator);
  std::list<AudioFrameWithData> output_audio_frames;
  FlushAudioFrameGeneratorExpectOk(**audio_frame_generator,
                                   output_audio_frames);

  ValidateAudioFrames(output_audio_frames, kExpectedAudioFrames);
}

TEST(
    AudioFrameGenerator,
    CreateFromPreInitializedEncodersReturnsErrorWhenSubstreamEncoderIsMissing) {
  CodecConfigsById codec_config_obus;
  AddLpcmCodecConfig(kCodecConfigId, /*num_samples_per_frame=*/8,
                     /*sample_size=*/16, kSampleRate, codec_config_obus);
  AudioElementsById audio_elements;
  AddScalableAudioElementWithSubstreamIds(
      IamfInputLayout::kStereo, kFirstAudioElementId, kCodecConfigId,
      {kFirstSubstreamId}, codec_config_obus, audio_elements);
  absl::flat_hash_map<uint32_t, std::unique_ptr<EncoderBase>>
      empty_substream_id_to_encoder;
  auto downmixer_manager = DownmixerManager::MakeForPassthrough(audio_elements);
  ASSERT_THAT(downmixer_manager, NotNull());
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant> param_definitions;
  auto global_timing_module =
      GlobalTimingModule::Create(audio_elements, param_definitions);
  ASSERT_THAT(global_timing_module, NotNull());
  auto parameters_manager = ParametersManager::Create(audio_elements);
  ASSERT_THAT(parameters_manager, IsOkAndHolds(NotNull()));

  const auto audio_frame_generator = AudioFrameGenerator::Create(
      audio_elements, std::move(empty_substream_id_to_encoder),
      std::move(downmixer_manager), **parameters_manager,
      *global_timing_module);

  EXPECT_THAT(audio_frame_generator,
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(
    AudioFrameGenerator,
    CreateFromPreInitializedEncodersReturnsErrorWhenExtraneousEncoderProvided) {
  CodecConfigsById codec_config_obus;
  AddLpcmCodecConfig(kCodecConfigId, /*num_samples_per_frame=*/8,
                     /*sample_size=*/16, kSampleRate, codec_config_obus);
  AudioElementsById audio_elements;
  AddScalableAudioElementWithSubstreamIds(
      IamfInputLayout::kStereo, kFirstAudioElementId, kCodecConfigId,
      {kFirstSubstreamId}, codec_config_obus, audio_elements);
  auto encoder =
      std::make_unique<LpcmEncoder>(codec_config_obus.at(kCodecConfigId),
                                    SubstreamChannelCount::MakeCoupled());
  ASSERT_THAT(encoder->Initialize(/*validate_codec_delay=*/true), IsOk());
  auto extraneous_encoder =
      std::make_unique<LpcmEncoder>(codec_config_obus.at(kCodecConfigId),
                                    SubstreamChannelCount::MakeCoupled());
  ASSERT_THAT(extraneous_encoder->Initialize(/*validate_codec_delay=*/true),
              IsOk());
  absl::flat_hash_map<uint32_t, std::unique_ptr<EncoderBase>>
      substream_id_to_encoder;
  substream_id_to_encoder.emplace(kFirstSubstreamId, std::move(encoder));
  substream_id_to_encoder.emplace(kFirstSubstreamId + 1,
                                  std::move(extraneous_encoder));
  auto downmixer_manager = DownmixerManager::MakeForPassthrough(audio_elements);
  ASSERT_THAT(downmixer_manager, NotNull());
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant> param_definitions;
  auto global_timing_module =
      GlobalTimingModule::Create(audio_elements, param_definitions);
  ASSERT_THAT(global_timing_module, NotNull());
  auto parameters_manager = ParametersManager::Create(audio_elements);
  ASSERT_THAT(parameters_manager, IsOkAndHolds(NotNull()));

  const auto audio_frame_generator = AudioFrameGenerator::Create(
      audio_elements, std::move(substream_id_to_encoder),
      std::move(downmixer_manager), **parameters_manager,
      *global_timing_module);

  EXPECT_THAT(audio_frame_generator,
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(AudioFrameGenerator,
     CreateFromPreInitializedEncodersReturnsErrorWhenEncoderIsNull) {
  CodecConfigsById codec_config_obus;
  AddLpcmCodecConfig(kCodecConfigId, /*num_samples_per_frame=*/8,
                     /*sample_size=*/16, kSampleRate, codec_config_obus);
  AudioElementsById audio_elements;
  AddScalableAudioElementWithSubstreamIds(
      IamfInputLayout::kStereo, kFirstAudioElementId, kCodecConfigId,
      {kFirstSubstreamId}, codec_config_obus, audio_elements);
  absl::flat_hash_map<uint32_t, std::unique_ptr<EncoderBase>>
      substream_id_to_encoder;
  substream_id_to_encoder.emplace(kFirstSubstreamId, nullptr);
  auto downmixer_manager = DownmixerManager::MakeForPassthrough(audio_elements);
  ASSERT_THAT(downmixer_manager, NotNull());
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant> param_definitions;
  auto global_timing_module =
      GlobalTimingModule::Create(audio_elements, param_definitions);
  ASSERT_THAT(global_timing_module, NotNull());
  auto parameters_manager = ParametersManager::Create(audio_elements);
  ASSERT_THAT(parameters_manager, IsOkAndHolds(NotNull()));

  const auto audio_frame_generator = AudioFrameGenerator::Create(
      audio_elements, std::move(substream_id_to_encoder),
      std::move(downmixer_manager), **parameters_manager,
      *global_timing_module);

  EXPECT_THAT(audio_frame_generator,
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(AudioFrameGenerator,
     CreateFromPreInitializedEncodersReturnsErrorWhenCodecConfigIsNull) {
  CodecConfigsById codec_config_obus;
  AddLpcmCodecConfig(kCodecConfigId, /*num_samples_per_frame=*/8,
                     /*sample_size=*/16, kSampleRate, codec_config_obus);
  AudioElementsById audio_elements;
  AddScalableAudioElementWithSubstreamIds(
      IamfInputLayout::kStereo, kFirstAudioElementId, kCodecConfigId,
      {kFirstSubstreamId}, codec_config_obus, audio_elements);
  auto encoder =
      std::make_unique<LpcmEncoder>(codec_config_obus.at(kCodecConfigId),
                                    SubstreamChannelCount::MakeCoupled());
  ASSERT_THAT(encoder->Initialize(/*validate_codec_delay=*/true), IsOk());
  absl::flat_hash_map<uint32_t, std::unique_ptr<EncoderBase>>
      substream_id_to_encoder;
  substream_id_to_encoder.emplace(kFirstSubstreamId, std::move(encoder));
  auto downmixer_manager = DownmixerManager::MakeForPassthrough(audio_elements);
  ASSERT_THAT(downmixer_manager, NotNull());
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant> param_definitions;
  auto global_timing_module =
      GlobalTimingModule::Create(audio_elements, param_definitions);
  ASSERT_THAT(global_timing_module, NotNull());
  auto parameters_manager = ParametersManager::Create(audio_elements);
  ASSERT_THAT(parameters_manager, IsOkAndHolds(NotNull()));
  audio_elements.at(kFirstAudioElementId).codec_config = nullptr;

  const auto audio_frame_generator = AudioFrameGenerator::Create(
      audio_elements, std::move(substream_id_to_encoder),
      std::move(downmixer_manager), **parameters_manager,
      *global_timing_module);

  EXPECT_THAT(audio_frame_generator,
              StatusIs(absl::StatusCode::kInvalidArgument));
}

class DelayedLpcmEncoder : public LpcmEncoder {
 public:
  DelayedLpcmEncoder(const CodecConfigObu& codec_config,
                     SubstreamChannelCount channel_count, uint32_t codec_delay)
      : LpcmEncoder(codec_config, channel_count), codec_delay_(codec_delay) {}

 private:
  absl::Status SetNumberOfSamplesToDelayAtStart(
      bool /*validate_codec_delay*/) override {
    required_samples_to_delay_at_start_ = codec_delay_;
    return absl::OkStatus();
  }

  const uint32_t codec_delay_;
};

TEST(AudioFrameGenerator,
     CreateFromPreInitializedEncodersAppliesEncoderCodecDelayToStartTrim) {
  constexpr uint32_t kCodecDelay = 2;
  CodecConfigsById codec_config_obus;
  AddLpcmCodecConfig(kCodecConfigId, /*num_samples_per_frame=*/8,
                     /*sample_size=*/16, kSampleRate, codec_config_obus);
  AudioElementsById audio_elements;
  AddScalableAudioElementWithSubstreamIds(
      IamfInputLayout::kStereo, kFirstAudioElementId, kCodecConfigId,
      {kFirstSubstreamId}, codec_config_obus, audio_elements);
  auto encoder = std::make_unique<DelayedLpcmEncoder>(
      codec_config_obus.at(kCodecConfigId),
      SubstreamChannelCount::MakeCoupled(), kCodecDelay);
  ASSERT_THAT(encoder->Initialize(/*validate_codec_delay=*/true), IsOk());
  absl::flat_hash_map<uint32_t, std::unique_ptr<EncoderBase>>
      substream_id_to_encoder;
  substream_id_to_encoder.emplace(kFirstSubstreamId, std::move(encoder));
  auto downmixer_manager = DownmixerManager::MakeForPassthrough(audio_elements);
  ASSERT_THAT(downmixer_manager, NotNull());
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant> param_definitions;
  auto global_timing_module =
      GlobalTimingModule::Create(audio_elements, param_definitions);
  ASSERT_THAT(global_timing_module, NotNull());
  auto parameters_manager = ParametersManager::Create(audio_elements);
  ASSERT_THAT(parameters_manager, IsOkAndHolds(NotNull()));
  const absl::flat_hash_map<ChannelLabel::Label,
                            std::vector<absl::Span<const InternalSampleType>>>
      label_to_frames = {{ChannelLabel::kL2, {kFrame0L2EightSamples}},
                         {ChannelLabel::kR2, {kFrame0R2EightSamples}}};

  auto audio_frame_generator = AudioFrameGenerator::Create(
      audio_elements, std::move(substream_id_to_encoder),
      std::move(downmixer_manager), **parameters_manager,
      *global_timing_module);
  ASSERT_THAT(audio_frame_generator, IsOkAndHolds(NotNull()));
  AddAllSamplesAndFinalizesExpectOk(kFirstAudioElementId, label_to_frames,
                                    **audio_frame_generator);
  std::list<AudioFrameWithData> output_audio_frames;
  FlushAudioFrameGeneratorExpectOk(**audio_frame_generator,
                                   output_audio_frames);

  EXPECT_EQ((*audio_frame_generator)->GetEncoderDelay(), kCodecDelay);
  ASSERT_FALSE(output_audio_frames.empty());
  EXPECT_EQ(
      output_audio_frames.front().obu.header_.num_samples_to_trim_at_start,
      kCodecDelay);
}

TEST(
    AudioFrameGenerator,
    CreateFromPreInitializedEncodersReturnsErrorWhenChannelBasedDownmixingLacksDemixingParam) {
  CodecConfigsById codec_config_obus;
  AddLpcmCodecConfig(kCodecConfigId, /*num_samples_per_frame=*/8,
                     /*sample_size=*/16, kSampleRate, codec_config_obus);
  AudioElementsById audio_elements;
  AddScalableAudioElementWithSubstreamIds(
      IamfInputLayout::kStereo, kFirstAudioElementId, kCodecConfigId,
      {kFirstSubstreamId}, codec_config_obus, audio_elements);
  auto encoder =
      std::make_unique<LpcmEncoder>(codec_config_obus.at(kCodecConfigId),
                                    SubstreamChannelCount::MakeCoupled());
  ASSERT_THAT(encoder->Initialize(/*validate_codec_delay=*/true), IsOk());
  absl::flat_hash_map<uint32_t, std::unique_ptr<EncoderBase>>
      substream_id_to_encoder;
  substream_id_to_encoder.emplace(kFirstSubstreamId, std::move(encoder));
  absl::flat_hash_map<DecodedUleb128, DownmixerManager::DownmixingConfig>
      id_to_downmixing_config;
  id_to_downmixing_config[kFirstAudioElementId].down_mixers.push_back(
      DownMixer{});
  auto downmixer_manager =
      DownmixerManager::Make(std::move(id_to_downmixing_config));
  ASSERT_THAT(downmixer_manager, NotNull());
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant> param_definitions;
  auto global_timing_module =
      GlobalTimingModule::Create(audio_elements, param_definitions);
  ASSERT_THAT(global_timing_module, NotNull());
  auto parameters_manager = ParametersManager::Create(audio_elements);
  ASSERT_THAT(parameters_manager, IsOkAndHolds(NotNull()));

  const auto audio_frame_generator = AudioFrameGenerator::Create(
      audio_elements, std::move(substream_id_to_encoder),
      std::move(downmixer_manager), **parameters_manager,
      *global_timing_module);

  EXPECT_THAT(audio_frame_generator,
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(AudioFrameGenerator, SceneBasedOpusUsesCodecConfigPreSkipForStartTrim) {
  // Scene-based Opus uses `OPUS_APPLICATION_RESTRICTED_LOWDELAY` (120-sample
  // lookahead), while the Opus `CodecConfigObu` advertises `pre_skip` = 312.
  // Verify `AudioFrameGenerator` still aligns start trim to `pre_skip`.
  iamf_tools_cli_proto::UserMetadata user_metadata;
  *user_metadata.add_codec_config_metadata() =
      CodecConfigObuMetadataBuilder::GetOpusCodecConfigObuMetadata(
          kCodecConfigId, /*num_samples_per_frame=*/960);
  AudioElementMetadataBuilder builder;
  ASSERT_THAT(builder.PopulateAudioElementMetadata(
                  kFirstAudioElementId, kCodecConfigId,
                  IamfInputLayout::kAmbisonicsOrder1,
                  *user_metadata.add_audio_element_metadata()),
              IsOk());
  auto* audio_frame_metadata = user_metadata.add_audio_frame_metadata();
  ASSERT_TRUE(google::protobuf::TextFormat::ParseFromString(
      R"pb(
        wav_filename: ""
        samples_to_trim_at_start_includes_codec_delay: false
        samples_to_trim_at_end_includes_padding: false
        channel_metadatas:
        [ { channel_id: 0, channel_label: CHANNEL_LABEL_A_0 }
          , { channel_id: 1, channel_label: CHANNEL_LABEL_A_1 }
          , { channel_id: 2, channel_label: CHANNEL_LABEL_A_2 }
          , { channel_id: 3, channel_label: CHANNEL_LABEL_A_3 }]
      )pb",
      audio_frame_metadata));
  audio_frame_metadata->set_audio_element_id(kFirstAudioElementId);
  CodecConfigsById codec_config_obus;
  AudioElementsById audio_elements;
  const absl::flat_hash_map<uint32_t, ParamDefinitionVariant> param_definitions;
  std::unique_ptr<GlobalTimingModule> global_timing_module;
  std::unique_ptr<ParametersManager> parameters_manager;
  std::unique_ptr<AudioFrameGenerator> audio_frame_generator;
  InitializeAudioFrameGenerator(
      user_metadata, param_definitions, codec_config_obus, audio_elements,
      global_timing_module, parameters_manager, audio_frame_generator);
  const std::vector<InternalSampleType> frame(960, 0.0);
  const absl::flat_hash_map<ChannelLabel::Label,
                            std::vector<absl::Span<const InternalSampleType>>>
      label_to_frames = {{ChannelLabel::kA0, {frame}},
                         {ChannelLabel::kA1, {frame}},
                         {ChannelLabel::kA2, {frame}},
                         {ChannelLabel::kA3, {frame}}};

  AddAllSamplesAndFinalizesExpectOk(kFirstAudioElementId, label_to_frames,
                                    *audio_frame_generator);
  std::list<AudioFrameWithData> output_audio_frames;
  FlushAudioFrameGeneratorExpectOk(*audio_frame_generator, output_audio_frames);

  EXPECT_EQ(audio_frame_generator->GetEncoderDelay(), kApplicationAudioPreSkip);
  ASSERT_FALSE(output_audio_frames.empty());
  EXPECT_EQ(
      output_audio_frames.front().obu.header_.num_samples_to_trim_at_start,
      kApplicationAudioPreSkip);
}

}  // namespace
}  // namespace iamf_tools
