/*
 * Copyright (c) 2024, Alliance for Open Media. All rights reserved
 *
 * This source code is subject to the terms of the BSD 3-Clause Clear
 * License and the Alliance for Open Media Patent License 1.0. If the BSD
 * 3-Clause Clear License was not distributed with this source code in the
 * LICENSE file, you can obtain it at
 * www.aomedia.org/license/software-license/bsd-3-c-c. If the Alliance for
 * Open Media Patent License 1.0 was not distributed with this source code
 * in the PATENTS file, you can obtain it at www.aomedia.org/license/patent.
 */
#include "iamf/cli/rendering_mix_presentation_finalizer.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <list>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "iamf/cli/channel_label.h"
#include "iamf/cli/demixing_manager.h"
#include "iamf/cli/descriptor_obus.h"
#include "iamf/cli/labeled_frame.h"
#include "iamf/cli/loudness_calculator_base.h"
#include "iamf/cli/loudness_calculator_factory_base.h"
#include "iamf/cli/parameter_block_with_data.h"
#include "iamf/cli/proto/codec_config.pb.h"
#include "iamf/cli/proto/output_audio_format.pb.h"
#include "iamf/cli/proto_conversion/output_audio_format_utils.h"
#include "iamf/cli/tests/cli_test_utils.h"
#include "iamf/cli/user_metadata_builder/iamf_input_layout.h"
#include "iamf/cli/wav_reader.h"
#include "iamf/cli/wav_writer.h"
#include "iamf/common/q_format_or_floating_point.h"
#include "iamf/obu/animated_parameter_data.h"
#include "iamf/obu/codec_config.h"
#include "iamf/obu/loudness_info.h"
#include "iamf/obu/mix_gain_parameter_data.h"
#include "iamf/obu/mix_presentation.h"
#include "iamf/obu/obu_header.h"
#include "iamf/obu/param_definitions/mix_gain_param_definition.h"
#include "iamf/obu/param_definitions/polar_param_definition.h"
#include "iamf/obu/param_definitions/subblock_schedule.h"
#include "iamf/obu/parameter_block.h"
#include "iamf/obu/rendering_config.h"
#include "iamf/obu/types.h"
#include "src/google/protobuf/repeated_ptr_field.h"
#ifndef IAMF_TOOLS_DISABLE_ROAR
#include "iamf/obu/audio_element.h"
#include "iamf/obu/demixing_info_parameter_data.h"
#include "iamf/obu/param_definitions/demixing_param_definition.h"
#endif

namespace iamf_tools {
namespace {

using ::absl_testing::IsOk;
using ::absl_testing::IsOkAndHolds;
using ::absl_testing::StatusIs;
using ::testing::_;
using ::testing::Eq;
using ::testing::IsEmpty;
using ::testing::Not;
using ::testing::Return;
using enum ChannelLabel::Label;

using CodecConfigsById = DescriptorObus::CodecConfigsById;
using AudioElementsById = DescriptorObus::AudioElementsById;
using MixPresentationObus = DescriptorObus::MixPresentationObus;

using absl::StatusCode::kFailedPrecondition;

constexpr InternalTimestamp kStartTime = 0;
constexpr InternalTimestamp kEndTime = 10;
constexpr bool kValidateLoudness = true;
constexpr bool kDontValidateLoudness = false;
constexpr absl::string_view kSuffixAfterMixPresentationId =
    "_first_submix_first_layout.wav";

constexpr uint32_t kMixPresentationId = 13;
constexpr uint32_t kCodecConfigId = 42;
constexpr uint32_t kAudioElementId = 67;
constexpr int kNumchannelsForMono = 1;
constexpr uint32_t kBitDepth = 16;
constexpr uint32_t kSampleRate = 48000;
constexpr uint32_t kCommonParameterRate = kSampleRate;
constexpr uint32_t kNumSamplesPerFrame = 8;
constexpr uint8_t kCodecConfigBitDepth = 16;
constexpr std::array<DecodedUleb128, 1> kMonoSubstreamIds = {0};
constexpr std::array<DecodedUleb128, 1> kStereoSubstreamIds = {1};

constexpr size_t kFirstSubmixIndex = 0;
constexpr size_t kFirstLayoutIndex = 0;

typedef ::google::protobuf::RepeatedPtrField<
    iamf_tools_cli_proto::CodecConfigObuMetadata>
    CodecConfigObuMetadatas;

/*!\brief A simple factory which always returns `nullptr`. */
class AlwaysNullLoudnessCalculatorFactory
    : public LoudnessCalculatorFactoryBase {
 public:
  /*!\brief Destructor. */
  ~AlwaysNullLoudnessCalculatorFactory() override = default;

  std::unique_ptr<LoudnessCalculatorBase> CreateLoudnessCalculator(
      const MixPresentationLayout& /*layout*/,
      uint32_t /*num_samples_per_frame*/,
      int32_t /*rendered_sample_rate*/) const override {
    return nullptr;
  }
};

std::string GetFirstSubmixFirstLayoutExpectedPath() {
  return absl::StrCat(GetAndCreateOutputDirectory(""), "_id_",
                      kMixPresentationId, kSuffixAfterMixPresentationId);
}

class FinalizerTest : public ::testing::Test {
 public:
  void InitPrerequisiteObusForStereoInput(DecodedUleb128 audio_element_id) {
    AddLpcmCodecConfigWithIdAndSampleRate(kCodecConfigId, kSampleRate,
                                          codec_configs_);
    AddScalableAudioElementWithSubstreamIds(
        IamfInputLayout::kStereo, audio_element_id, kCodecConfigId,
        kStereoSubstreamIds, codec_configs_, audio_elements_);
  }

  void AddMixPresentationObuForStereoOutput(
      DecodedUleb128 mix_presentation_id) {
    AddMixPresentationObuWithAudioElementIds(
        mix_presentation_id, {kAudioElementId},
        /*common_parameter_id=*/999, kCommonParameterRate, obus_to_finalize_);
  }

  void PrepareObusForLabelToSamples(const LabelSamplesMap& label_to_samples,
                                    uint32_t samples_to_trim_at_end = 0,
                                    uint32_t samples_to_trim_at_start = 0) {
    if (label_to_samples.contains(kMono)) {
      InitPrerequisiteObusForMonoInput(kAudioElementId);
      AddMixPresentationObuForMonoOutput(kMixPresentationId);
    } else {
      InitPrerequisiteObusForStereoInput(kAudioElementId);
      AddMixPresentationObuForStereoOutput(kMixPresentationId);
    }
    AddLabeledFrame(kAudioElementId, label_to_samples, samples_to_trim_at_end,
                    samples_to_trim_at_start);
  }

  RenderingMixPresentationFinalizer CreateFinalizerExpectOk() {
    auto finalizer = RenderingMixPresentationFinalizer::Create(
        trimming_settings_, loudness_calculator_factory_.get(), audio_elements_,
        sample_processor_factory_, obus_to_finalize_);
    EXPECT_THAT(finalizer, IsOk());
    return *std::move(finalizer);
  }

  void ConfigureWavWriterFactoryToProduceFirstSubMixFirstLayout() {
    sample_processor_factory_ =
        [output_directory = output_directory_](
            DecodedUleb128 mix_presentation_id, int sub_mix_index,
            int layout_index, const Layout&, int num_channels, int sample_rate,
            int bit_depth,
            size_t num_samples_per_frame) -> std::unique_ptr<WavWriter> {
      if (sub_mix_index != 0 || layout_index != 0) {
        return nullptr;
      }
      const auto wav_path =
          absl::StrCat(output_directory.string(), "_id_", mix_presentation_id,
                       kSuffixAfterMixPresentationId);
      return WavWriter::Create(wav_path, num_channels, sample_rate, bit_depth,
                               num_samples_per_frame);
    };
    ApplyOutputAudioFormatToSampleProcessorFactory(output_audio_format_,
                                                   sample_processor_factory_);
  }

  void IterativeRenderingExpectOk(
      RenderingMixPresentationFinalizer& finalizer,
      const std::list<ParameterBlockWithData>& parameter_blocks) {
    const InternalTimestamp frame_duration = kEndTime - kStartTime;
    InternalTimestamp start_timestamp = kStartTime;
    for (const auto& id_to_labeled_frame : ordered_labeled_frames_) {
      ASSERT_TRUE(id_to_labeled_frame.contains(kAudioElementId));
      EXPECT_THAT(finalizer.PushTemporalUnit(
                      id_to_labeled_frame, start_timestamp,
                      start_timestamp + frame_duration, parameter_blocks),
                  IsOk());
      start_timestamp += frame_duration;
    }

    EXPECT_THAT(finalizer.FinalizePushingTemporalUnits(), IsOk());
    auto finalized_obus =
        finalizer.GetFinalizedMixPresentationObus(validate_loudness_);
    ASSERT_THAT(finalized_obus, IsOk());
    finalized_obus_ = *std::move(finalized_obus);
  }

 protected:
  // Prerequisite OBUs.
  CodecConfigsById codec_configs_;
  AudioElementsById audio_elements_;
  MixPresentationObus obus_to_finalize_;
  std::list<ParameterBlockWithData> parameter_blocks_;

  // Finalizer create settings. Default to simplistic inputs that disable
  // most features.
  std::filesystem::path output_directory_ = GetAndCreateOutputDirectory("");
  iamf_tools_cli_proto::OutputAudioFormat output_audio_format_ =
      iamf_tools_cli_proto::OUTPUT_FORMAT_WAV_BIT_DEPTH_AUTOMATIC;
  bool validate_loudness_ = kDontValidateLoudness;
  std::optional<TrimmingSettings> trimming_settings_ = TrimmingSettings{};
  std::unique_ptr<LoudnessCalculatorFactoryBase> loudness_calculator_factory_;
  // Custom `Finalize` arguments.
  RenderingMixPresentationFinalizer::SampleProcessorFactory
      sample_processor_factory_ =
          RenderingMixPresentationFinalizer::ProduceNoSampleProcessors;

  std::vector<IdLabeledFrameMap> ordered_labeled_frames_;

  MixPresentationObus finalized_obus_;

 private:
  void InitPrerequisiteObusForMonoInput(DecodedUleb128 audio_element_id) {
    AddLpcmCodecConfigWithIdAndSampleRate(kCodecConfigId, kSampleRate,
                                          codec_configs_);
    AddScalableAudioElementWithSubstreamIds(
        IamfInputLayout::kMono, audio_element_id, kCodecConfigId,
        kMonoSubstreamIds, codec_configs_, audio_elements_);
  }

  void AddMixPresentationObuForMonoOutput(DecodedUleb128 mix_presentation_id) {
    AddMixPresentationObuWithAudioElementIds(
        mix_presentation_id, {kAudioElementId},
        /*common_parameter_id=*/999, kCommonParameterRate, obus_to_finalize_);
    obus_to_finalize_.back().sub_mixes_[0].layouts[0].loudness_layout = {
        .layout_type = Layout::kLayoutTypeLoudspeakersSsConvention,
        .specific_layout = LoudspeakersSsConventionLayout{
            .sound_system =
                LoudspeakersSsConventionLayout::kSoundSystem12_0_1_0}};
  }

  void AddLabeledFrame(DecodedUleb128 audio_element_id,
                       const LabelSamplesMap& label_to_samples,
                       uint32_t samples_to_trim_at_end = 0,
                       uint32_t samples_to_trim_at_start = 0) {
    IdLabeledFrameMap id_to_labeled_frame;
    id_to_labeled_frame[audio_element_id] = {
        .samples_to_trim_at_end = samples_to_trim_at_end,
        .samples_to_trim_at_start = samples_to_trim_at_start,
        .label_to_samples = label_to_samples};
    ordered_labeled_frames_.push_back(id_to_labeled_frame);
  }
};

// =Tests that the create function does not crash with various modes disabled.=
TEST_F(FinalizerTest, CreateDoesNotCrashWhenRenderingDisabled) {
  trimming_settings_ = std::nullopt;

  CreateFinalizerExpectOk();
}

TEST_F(FinalizerTest,
       CreateDoesNotCrashWhenLoudnessCalculatorFactoryIsNullptr) {
  loudness_calculator_factory_ = nullptr;

  CreateFinalizerExpectOk();
}

TEST_F(FinalizerTest, CreateFailsWitMismatchingNumSamplesPerFrame) {
  // The first audio element references an LPCM codec config with number
  // of samples per frame = 960.
  AddLpcmCodecConfig(kCodecConfigId, 960, kBitDepth, kSampleRate,
                     codec_configs_);
  AddScalableAudioElementWithSubstreamIds(
      IamfInputLayout::kMono, kAudioElementId, kCodecConfigId,
      kMonoSubstreamIds, codec_configs_, audio_elements_);

  // The second audio element references a codec Config with a different
  // number of samples per frame (1920).
  constexpr DecodedUleb128 kStereoAudioElementId = kAudioElementId + 1;
  constexpr uint32_t kSecondCodecConfigId = kCodecConfigId + 1;
  AddLpcmCodecConfig(kSecondCodecConfigId, 1920, kBitDepth, kSampleRate,
                     codec_configs_);

  AddScalableAudioElementWithSubstreamIds(
      IamfInputLayout::kStereo, kStereoAudioElementId, kSecondCodecConfigId,
      kStereoSubstreamIds, codec_configs_, audio_elements_);
  // Mixing these is invalid because there must be only one codec config in IAMF
  // v1.1.0.
  AddMixPresentationObuWithAudioElementIds(
      kMixPresentationId, {kAudioElementId, kStereoAudioElementId},
      /*common_parameter_id=*/999, kCommonParameterRate, obus_to_finalize_);

  EXPECT_THAT(
      RenderingMixPresentationFinalizer::Create(
          trimming_settings_, loudness_calculator_factory_.get(),
          audio_elements_, sample_processor_factory_, obus_to_finalize_),
      Not(IsOk()));
}

TEST_F(FinalizerTest, CreateFailsWithInvalidPositionParamDefinition) {
  PrepareObusForLabelToSamples({{kL2, {0}}, {kR2, {2}}});
  PolarParamDefinition invalid_polar(
      {.parameter_id = 1000, .parameter_rate = kCommonParameterRate});
  invalid_polar.default_azimuth_ = 181;
  obus_to_finalize_.back()
      .sub_mixes_[0]
      .audio_elements[0]
      .rendering_config.rendering_config_param_definitions.push_back(
          RenderingConfigParamDefinition::Create(invalid_polar, {}));

  EXPECT_THAT(
      RenderingMixPresentationFinalizer::Create(
          trimming_settings_, loudness_calculator_factory_.get(),
          audio_elements_, sample_processor_factory_, obus_to_finalize_),
      StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST_F(FinalizerTest, CreatesWavFileWhenRenderingIsSupported) {
  PrepareObusForLabelToSamples({{kL2, {0}}, {kR2, {2}}});
  ConfigureWavWriterFactoryToProduceFirstSubMixFirstLayout();

  auto finalizer = CreateFinalizerExpectOk();
  IterativeRenderingExpectOk(finalizer, parameter_blocks_);

  EXPECT_TRUE(std::filesystem::exists(GetFirstSubmixFirstLayoutExpectedPath()));
}

TEST_F(FinalizerTest, DoesNotCreateFilesWhenRenderingDisabled) {
  PrepareObusForLabelToSamples({{kL2, {0}}, {kR2, {2}}});
  const std::filesystem::path output_directory =
      GetAndCreateOutputDirectory("");
  trimming_settings_ = std::nullopt;

  auto finalizer = CreateFinalizerExpectOk();
  IterativeRenderingExpectOk(finalizer, parameter_blocks_);

  EXPECT_TRUE(std::filesystem::is_empty(output_directory));
}

// =========== Tests on output rendered wav file properties ===========

TEST_F(FinalizerTest, UsesCodecConfigBitDepthWhenOverrideIsNotSet) {
  PrepareObusForLabelToSamples({{kMono, {0, 1}}});
  ConfigureWavWriterFactoryToProduceFirstSubMixFirstLayout();
  auto finalizer = CreateFinalizerExpectOk();

  IterativeRenderingExpectOk(finalizer, parameter_blocks_);

  const auto wav_reader =
      CreateWavReaderExpectOk(GetFirstSubmixFirstLayoutExpectedPath());
  EXPECT_EQ(wav_reader.bit_depth(), kCodecConfigBitDepth);
}

TEST_F(FinalizerTest, OverridesBitDepthWhenRequested) {
  PrepareObusForLabelToSamples({{kMono, {0, 1}}});
  output_audio_format_ =
      iamf_tools_cli_proto::OUTPUT_FORMAT_WAV_BIT_DEPTH_THIRTY_TWO;
  ConfigureWavWriterFactoryToProduceFirstSubMixFirstLayout();
  auto finalizer = CreateFinalizerExpectOk();

  IterativeRenderingExpectOk(finalizer, parameter_blocks_);

  const auto wav_reader =
      CreateWavReaderExpectOk(GetFirstSubmixFirstLayoutExpectedPath());

  EXPECT_EQ(wav_reader.bit_depth(), 32);
}

TEST_F(FinalizerTest, InvalidWhenFrameIsLargerThanNumSamplesPerFrame) {
  PrepareObusForLabelToSamples(
      {{kMono, std::vector<InternalSampleType>(kNumSamplesPerFrame + 1, 0)}});
  std::list<ParameterBlockWithData> parameter_blocks;
  auto finalizer = CreateFinalizerExpectOk();

  EXPECT_THAT(finalizer.PushTemporalUnit(ordered_labeled_frames_[0], kStartTime,
                                         kEndTime, parameter_blocks),
              Not(IsOk()));
}

TEST_F(FinalizerTest, WavFileHasExpectedProperties) {
  const std::vector<InternalSampleType> kFourSamples = {1, 2, 3, 4};
  PrepareObusForLabelToSamples({{kMono, kFourSamples}});
  ConfigureWavWriterFactoryToProduceFirstSubMixFirstLayout();
  auto finalizer = CreateFinalizerExpectOk();

  IterativeRenderingExpectOk(finalizer, parameter_blocks_);

  const auto wav_reader =
      CreateWavReaderExpectOk(GetFirstSubmixFirstLayoutExpectedPath());
  EXPECT_EQ(wav_reader.remaining_samples(), kFourSamples.size());
  EXPECT_EQ(wav_reader.sample_rate_hz(), kSampleRate);
  EXPECT_EQ(wav_reader.num_channels(), 1);
  EXPECT_EQ(wav_reader.bit_depth(), kBitDepth);
}

TEST_F(FinalizerTest, SamplesAreTrimmedFromWavFile) {
  constexpr int kNumSamplesToTrimFromStart = 2;
  constexpr int kNumSamplesToTrimFromEnd = 1;
  constexpr int kExpectedNumSamples = 1;
  const std::vector<InternalSampleType> kFourSamples = {1, 2, 3, 4};
  PrepareObusForLabelToSamples({{kMono, kFourSamples}},
                               kNumSamplesToTrimFromStart,
                               kNumSamplesToTrimFromEnd);
  ConfigureWavWriterFactoryToProduceFirstSubMixFirstLayout();
  auto finalizer = CreateFinalizerExpectOk();

  IterativeRenderingExpectOk(finalizer, parameter_blocks_);

  const auto wav_reader =
      CreateWavReaderExpectOk(GetFirstSubmixFirstLayoutExpectedPath());
  EXPECT_EQ(wav_reader.remaining_samples(), kExpectedNumSamples);
}

// =========== Tests for finalized OBUs ===========

const LoudnessInfo kExpectedMinimumLoudnessInfo = {
    .integrated_loudness = QFormatOrFloatingPoint::MakeFromQ7_8(
        std::numeric_limits<int16_t>::min()),
    .digital_peak = QFormatOrFloatingPoint::MakeFromQ7_8(
        std::numeric_limits<int16_t>::min()),
};

const LoudnessInfo kArbitraryLoudnessInfo = {
    .integrated_loudness = QFormatOrFloatingPoint::MakeFromQ7_8(123),
    .digital_peak = QFormatOrFloatingPoint::MakeFromQ7_8(456),
    .true_peak = QFormatOrFloatingPoint::MakeFromQ7_8(789),
};

TEST_F(FinalizerTest, CreatesWavFilesBasedOnFactoryFunction) {
  PrepareObusForLabelToSamples({{kMono, {0}}});

  // A factory can be used to omit generating wav files.
  sample_processor_factory_ =
      RenderingMixPresentationFinalizer::ProduceNoSampleProcessors;
  auto finalizer_without_post_processors = CreateFinalizerExpectOk();
  EXPECT_THAT(finalizer_without_post_processors.FinalizePushingTemporalUnits(),
              IsOk());
  EXPECT_FALSE(
      std::filesystem::exists(GetFirstSubmixFirstLayoutExpectedPath()));

  // Or a factory can be used to create wav files.
  ConfigureWavWriterFactoryToProduceFirstSubMixFirstLayout();
  auto finalizer_with_wav_writers = CreateFinalizerExpectOk();
  EXPECT_THAT(finalizer_with_wav_writers.FinalizePushingTemporalUnits(),
              IsOk());
  EXPECT_TRUE(std::filesystem::exists(GetFirstSubmixFirstLayoutExpectedPath()));
}

TEST_F(FinalizerTest, ForwardsArgumentsToSampleProcessorFactory) {
  PrepareObusForLabelToSamples({{kMono, {0}}});
  // Rendering needs to be initialized to create wav files.
  // We expect arguments to be forwarded from the OBUs to the wav writer
  // factory.
  const auto& forwarded_layout =
      obus_to_finalize_.front().sub_mixes_[0].layouts[0].loudness_layout;
  const int32_t forwarded_sample_rate = static_cast<int32_t>(
      codec_configs_.at(kCodecConfigId).GetOutputSampleRate());
  const int32_t forwarded_bit_depth = static_cast<int32_t>(
      codec_configs_.at(kCodecConfigId).GetBitDepthToMeasureLoudness());
  const uint32_t forwarded_num_samples_per_frame =
      codec_configs_.at(kCodecConfigId).GetNumSamplesPerFrame();

  MockSampleProcessorFactory mock_sample_processor_factory;
  EXPECT_CALL(mock_sample_processor_factory,
              Call(kMixPresentationId, kFirstSubmixIndex, kFirstLayoutIndex,
                   forwarded_layout, kNumchannelsForMono, forwarded_sample_rate,
                   forwarded_bit_depth, forwarded_num_samples_per_frame));
  sample_processor_factory_ = mock_sample_processor_factory.AsStdFunction();

  auto finalizer = CreateFinalizerExpectOk();
}

TEST_F(FinalizerTest, PushTemporalUnitDelegatesToSampleProcessor) {
  const std::vector<std::vector<InternalSampleType>>
      kExpectedPassthroughSamples = {{0.0, 1.0}};
  PrepareObusForLabelToSamples({{kMono, {0.0, 1.0}}});
  constexpr auto kNoOutputSamples = 0;
  auto mock_sample_processor = std::make_unique<MockSampleProcessor>(
      codec_configs_.at(kCodecConfigId).GetNumSamplesPerFrame(),
      kNumchannelsForMono, kNoOutputSamples);
  // We expect the post-processor to be called with the rendered samples.
  EXPECT_CALL(
      *mock_sample_processor,
      PushFrameDerived(MakeSpanOfConstSpans(kExpectedPassthroughSamples)));
  MockSampleProcessorFactory mock_sample_processor_factory;
  EXPECT_CALL(mock_sample_processor_factory, Call(_, _, _, _, _, _, _, _))
      .WillOnce(Return(std::move(mock_sample_processor)));
  sample_processor_factory_ = mock_sample_processor_factory.AsStdFunction();

  auto finalizer = CreateFinalizerExpectOk();

  EXPECT_THAT(finalizer.PushTemporalUnit(ordered_labeled_frames_[0], kStartTime,
                                         kEndTime, parameter_blocks_),
              IsOk());
}

TEST_F(FinalizerTest,
       FinalizePushingTemporalUnitsDelegatesToSampleProcessorFlush) {
  PrepareObusForLabelToSamples({{kMono, {0.0, 1.0}}});
  constexpr auto kNoOutputSamples = 0;
  auto mock_sample_processor = std::make_unique<MockSampleProcessor>(
      codec_configs_.at(kCodecConfigId).GetNumSamplesPerFrame(),
      kNumchannelsForMono, kNoOutputSamples);
  // We expect sample processors to be flushed when FinalizePushingTemporalUnits
  // is called.
  MockSampleProcessorFactory mock_sample_processor_factory;
  EXPECT_CALL(*mock_sample_processor, FlushDerived());
  EXPECT_CALL(mock_sample_processor_factory, Call(_, _, _, _, _, _, _, _))
      .WillOnce(Return(std::move(mock_sample_processor)));
  sample_processor_factory_ = mock_sample_processor_factory.AsStdFunction();

  auto finalizer = CreateFinalizerExpectOk();

  EXPECT_THAT(finalizer.FinalizePushingTemporalUnits(), IsOk());
}

TEST_F(FinalizerTest, ForwardsArgumentsToLoudnessCalculatorFactory) {
  PrepareObusForLabelToSamples({{kMono, {0}}});
  // We expect arguments to be forwarded from the OBUs to the loudness
  // calculator factory.
  auto mock_loudness_calculator_factory =
      std::make_unique<MockLoudnessCalculatorFactory>();
  const auto& forwarded_layout =
      obus_to_finalize_.front().sub_mixes_[0].layouts[0];
  const uint32_t forwarded_num_samples_per_frame =
      codec_configs_.at(kCodecConfigId).GetNumSamplesPerFrame();
  const int32_t forwarded_sample_rate = static_cast<int32_t>(
      codec_configs_.at(kCodecConfigId).GetOutputSampleRate());
  EXPECT_CALL(*mock_loudness_calculator_factory,
              CreateLoudnessCalculator(forwarded_layout,
                                       forwarded_num_samples_per_frame,
                                       forwarded_sample_rate));
  loudness_calculator_factory_ = std::move(mock_loudness_calculator_factory);

  auto finalizer = CreateFinalizerExpectOk();
}

TEST_F(FinalizerTest, DelegatestoLoudnessCalculator) {
  const LoudnessInfo kMismatchingUserLoudness = kExpectedMinimumLoudnessInfo;
  const std::vector<std::vector<InternalSampleType>>
      kExpectedPassthroughSamples = {{0.0, 1.0}};
  PrepareObusForLabelToSamples({{kMono, {0.0, 1.0}}});

  // We expect arguments to be forwarded from the OBUs to the loudness
  // calculator factory.
  auto mock_loudness_calculator_factory =
      std::make_unique<MockLoudnessCalculatorFactory>();
  auto mock_loudness_calculator = std::make_unique<MockLoudnessCalculator>();

  // We expect the loudness calculator to be called with the rendered samples.
  EXPECT_CALL(*mock_loudness_calculator,
              AccumulateLoudnessForSamples(
                  MakeSpanOfConstSpans(kExpectedPassthroughSamples)))
      .WillOnce(Return(absl::OkStatus()));
  ON_CALL(*mock_loudness_calculator, QueryLoudness())
      .WillByDefault(Return(kArbitraryLoudnessInfo));
  EXPECT_CALL(*mock_loudness_calculator_factory,
              CreateLoudnessCalculator(_, _, _))
      .WillOnce(Return(std::move(mock_loudness_calculator)));
  loudness_calculator_factory_ = std::move(mock_loudness_calculator_factory);
  auto finalizer = CreateFinalizerExpectOk();

  obus_to_finalize_.front().sub_mixes_[0].layouts[0].loudness =
      kMismatchingUserLoudness;
  IterativeRenderingExpectOk(finalizer, parameter_blocks_);

  // Data was copied based on `QueryLoudness()`.
  EXPECT_EQ(finalized_obus_.front().sub_mixes_[0].layouts[0].loudness,
            kArbitraryLoudnessInfo);
}

TEST_F(FinalizerTest, ValidatesUserLoudnessWhenRequested) {
  const LoudnessInfo kMockCalculatedLoudness = kArbitraryLoudnessInfo;
  const LoudnessInfo kMismatchingUserLoudness = kExpectedMinimumLoudnessInfo;
  PrepareObusForLabelToSamples({{kMono, {0}}});

  auto mock_loudness_calculator_factory =
      std::make_unique<MockLoudnessCalculatorFactory>();
  auto mock_loudness_calculator = std::make_unique<MockLoudnessCalculator>();
  EXPECT_CALL(*mock_loudness_calculator, AccumulateLoudnessForSamples(_))
      .WillOnce(Return(absl::OkStatus()));
  ON_CALL(*mock_loudness_calculator, QueryLoudness())
      .WillByDefault(Return(kMockCalculatedLoudness));
  EXPECT_CALL(*mock_loudness_calculator_factory,
              CreateLoudnessCalculator(_, _, _))
      .WillOnce(Return(std::move(mock_loudness_calculator)));

  // The user provided loudness does not match what the mock "measured".
  obus_to_finalize_.front().sub_mixes_[0].layouts[0].loudness =
      kMismatchingUserLoudness;
  validate_loudness_ = kValidateLoudness;
  loudness_calculator_factory_ = std::move(mock_loudness_calculator_factory);
  std::list<ParameterBlockWithData> parameter_blocks;
  auto finalizer = CreateFinalizerExpectOk();

  EXPECT_THAT(finalizer.PushTemporalUnit(ordered_labeled_frames_[0], kStartTime,
                                         kEndTime, parameter_blocks),
              IsOk());

  EXPECT_THAT(finalizer.FinalizePushingTemporalUnits(), IsOk());
  EXPECT_THAT(finalizer.GetFinalizedMixPresentationObus(validate_loudness_),
              Not(IsOk()));
}

//============== Various modes fallback to preserving loudness. ==============
TEST_F(FinalizerTest, PreservesUserLoudnessWhenRenderingDisabled) {
  PrepareObusForLabelToSamples({{kMono, {0}}});
  obus_to_finalize_.front().sub_mixes_[0].layouts[0].loudness =
      kArbitraryLoudnessInfo;
  trimming_settings_ = std::nullopt;
  auto finalizer = CreateFinalizerExpectOk();

  validate_loudness_ = kDontValidateLoudness;
  IterativeRenderingExpectOk(finalizer, parameter_blocks_);
  ASSERT_FALSE(finalized_obus_.empty());
  EXPECT_EQ(finalized_obus_.front().sub_mixes_[0].layouts[0].loudness,
            kArbitraryLoudnessInfo);
}

TEST_F(FinalizerTest, PreservesUserLoudnessWhenLoudnessFactoryIsNullPtr) {
  PrepareObusForLabelToSamples({{kMono, {0}}});
  obus_to_finalize_.front().sub_mixes_[0].layouts[0].loudness =
      kArbitraryLoudnessInfo;
  loudness_calculator_factory_ = nullptr;
  auto finalizer = CreateFinalizerExpectOk();

  validate_loudness_ = kDontValidateLoudness;
  IterativeRenderingExpectOk(finalizer, parameter_blocks_);
  ASSERT_FALSE(finalized_obus_.empty());
  EXPECT_EQ(finalized_obus_.front().sub_mixes_[0].layouts[0].loudness,
            kArbitraryLoudnessInfo);
}

TEST_F(FinalizerTest, PreservesUserLoudnessWhenLoudnessFactoryReturnsNullPtr) {
  PrepareObusForLabelToSamples({{kMono, {0}}});
  obus_to_finalize_.front().sub_mixes_[0].layouts[0].loudness =
      kArbitraryLoudnessInfo;
  loudness_calculator_factory_ =
      std::make_unique<AlwaysNullLoudnessCalculatorFactory>();
  auto finalizer = CreateFinalizerExpectOk();

  validate_loudness_ = kDontValidateLoudness;
  IterativeRenderingExpectOk(finalizer, parameter_blocks_);
  ASSERT_FALSE(finalized_obus_.empty());
  EXPECT_EQ(finalized_obus_.front().sub_mixes_[0].layouts[0].loudness,
            kArbitraryLoudnessInfo);
}

TEST_F(FinalizerTest, CreateSucceedsWithValidInput) {
  PrepareObusForLabelToSamples({{kL2, {0.0, 1.0}}, {kR2, {2.0, 3.0}}});
  ConfigureWavWriterFactoryToProduceFirstSubMixFirstLayout();

  auto finalizer = CreateFinalizerExpectOk();
}

TEST_F(FinalizerTest,
       FinalizePushingTemporalUnitsReturnsFailedPreconditionAfterFirstCall) {
  auto finalizer = CreateFinalizerExpectOk();
  EXPECT_THAT(finalizer.FinalizePushingTemporalUnits(), IsOk());

  EXPECT_THAT(finalizer.FinalizePushingTemporalUnits(),
              StatusIs(kFailedPrecondition));
}

TEST_F(FinalizerTest,
       GetFinalizedMixPresentationObusFailsBeforeFinalizePushingTemporalUnits) {
  auto finalizer = CreateFinalizerExpectOk();

  EXPECT_THAT(finalizer.GetFinalizedMixPresentationObus(kDontValidateLoudness),
              Not(IsOk()));
}

TEST_F(FinalizerTest,
       PushingIsNotAllowedAnyTimeAfterFinalizePushingTemporalUnits) {
  PrepareObusForLabelToSamples(
      {{kMono, Int32ToInternalSampleType({100, 900})}});
  auto finalizer = CreateFinalizerExpectOk();
  EXPECT_THAT(finalizer.PushTemporalUnit(ordered_labeled_frames_[0], kStartTime,
                                         kEndTime, parameter_blocks_),
              IsOk());
  EXPECT_THAT(finalizer.FinalizePushingTemporalUnits(), IsOk());

  // Any time after `FinalizePushingTemporalUnits()` has been called pushing is
  // not allowed. Even if later functions such as
  // `GetFinalizedMixPresentationObus` are called.
  EXPECT_THAT(finalizer.PushTemporalUnit(ordered_labeled_frames_[0], kStartTime,
                                         kEndTime, parameter_blocks_),
              Not(IsOk()));
  EXPECT_THAT(finalizer.GetFinalizedMixPresentationObus(kDontValidateLoudness),
              IsOk());
  EXPECT_THAT(finalizer.PushTemporalUnit(ordered_labeled_frames_[0], kStartTime,
                                         kEndTime, parameter_blocks_),
              Not(IsOk()));
}

TEST_F(
    FinalizerTest,
    GetPostProcessedSamplesAsSpanCanBeUsedBeforeOrAfterGetFinalizedMixPresentationObus) {
  PrepareObusForLabelToSamples({{kL2, {0.0, 1.0}}, {kR2, {2.0, 3.0}}});
  auto finalizer = CreateFinalizerExpectOk();
  EXPECT_THAT(finalizer.FinalizePushingTemporalUnits(), IsOk());

  // It's acceptable to retrieve the post-processed samples either before or
  // after retrieving the finalized mix presentation OBUs.
  EXPECT_THAT(finalizer.GetPostProcessedSamplesAsSpan(
                  kMixPresentationId, kFirstLayoutIndex, kFirstSubmixIndex),
              IsOk());
  EXPECT_THAT(finalizer.GetFinalizedMixPresentationObus(kDontValidateLoudness),
              IsOk());
  EXPECT_THAT(finalizer.GetPostProcessedSamplesAsSpan(
                  kMixPresentationId, kFirstLayoutIndex, kFirstSubmixIndex),
              IsOk());
}

TEST_F(FinalizerTest, GetFinalizedMixPresentationObusMayNotBeCalledTwice) {
  PrepareObusForLabelToSamples({{kL2, {0.0, 1.0}}, {kR2, {2.0, 3.0}}});
  auto finalizer = CreateFinalizerExpectOk();
  EXPECT_THAT(finalizer.FinalizePushingTemporalUnits(), IsOk());

  EXPECT_THAT(finalizer.GetFinalizedMixPresentationObus(kDontValidateLoudness),
              IsOk());

  // The finalized OBUs have already been flushed out and cannot be retrieved
  // again.
  EXPECT_THAT(finalizer.GetFinalizedMixPresentationObus(kDontValidateLoudness),
              Not(IsOk()));
}

TEST_F(FinalizerTest, GetFinalizedMixPresentationObusReturnsObusInSameOrder) {
  InitPrerequisiteObusForStereoInput(kAudioElementId);
  constexpr DecodedUleb128 kFirstMixPresentationId = 100;
  constexpr DecodedUleb128 kSecondMixPresentationId = 99;
  constexpr DecodedUleb128 kThirdMixPresentationId = 101;
  AddMixPresentationObuForStereoOutput(kFirstMixPresentationId);
  AddMixPresentationObuForStereoOutput(kSecondMixPresentationId);
  AddMixPresentationObuForStereoOutput(kThirdMixPresentationId);
  auto finalizer = CreateFinalizerExpectOk();
  EXPECT_THAT(finalizer.FinalizePushingTemporalUnits(), IsOk());

  // We expect the entire list to come back in the same order. List order
  // may affect the priority downstream when selecting the default mix to
  // playback.
  ASSERT_THAT(finalizer.GetFinalizedMixPresentationObus(kDontValidateLoudness),
              IsOkAndHolds(Eq(obus_to_finalize_)));
}

// =========== Tests for PushTemporalUnit ===========
// TODO(b/380110994): Add more tests for PushTemporalUnit. Check that rendered
// output is written to wav file appropriately.
TEST_F(FinalizerTest, PushTemporalUnitSucceedsWithValidInput) {
  PrepareObusForLabelToSamples({{kL2, {0}}, {kR2, {2}}});

  ASSERT_EQ(ordered_labeled_frames_.size(), 1);
  ConfigureWavWriterFactoryToProduceFirstSubMixFirstLayout();
  auto finalizer = CreateFinalizerExpectOk();
  EXPECT_THAT(finalizer.PushTemporalUnit(ordered_labeled_frames_[0], kStartTime,
                                         kEndTime,
                                         /*parameter_blocks=*/{}),
              IsOk());
}

TEST_F(FinalizerTest,
       PushTemporalUnitReturnsInvalidArgumentWhenStartNotBeforeEnd) {
  PrepareObusForLabelToSamples({{kL2, {0}}, {kR2, {2}}});
  RenderingMixPresentationFinalizer finalizer = CreateFinalizerExpectOk();

  EXPECT_THAT(finalizer.PushTemporalUnit(ordered_labeled_frames_[0],
                                         /*start_timestamp=*/10,
                                         /*end_timestamp=*/10, {}),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(finalizer.PushTemporalUnit(ordered_labeled_frames_[0],
                                         /*start_timestamp=*/11,
                                         /*end_timestamp=*/10, {}),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST_F(FinalizerTest, PushTemporalUnitRoutesAnimatedBlocksAndAdvancesCutoff) {
  PrepareObusForLabelToSamples({{kL2, {0}}, {kR2, {2}}});
  RenderingMixPresentationFinalizer finalizer = CreateFinalizerExpectOk();
  const absl::StatusOr<SubblockSchedule> schedule =
      SubblockSchedule::CreateWithConstantSubblockDuration(kNumSamplesPerFrame,
                                                           kNumSamplesPerFrame);
  ASSERT_THAT(schedule, IsOk());
  const MixGainParamDefinition& mix_gain_def =
      obus_to_finalize_.front().sub_mixes_[0].output_mix_gain;
  auto push_block = [&](std::unique_ptr<ParameterBlockObu> obu,
                        InternalTimestamp start) {
    std::list<ParameterBlockWithData> blocks;
    blocks.push_back({std::move(obu), start, start + kNumSamplesPerFrame});
    return finalizer.PushTemporalUnit(ordered_labeled_frames_[0], start,
                                      start + kNumSamplesPerFrame, blocks);
  };
  auto make_mix_gain_obu = [&]() {
    std::unique_ptr<ParameterBlockObu> obu =
        ParameterBlockObu::CreateMode1(ObuHeader{}, mix_gain_def, *schedule);
    if (obu != nullptr) {
      obu->subblocks_[0] = std::make_unique<MixGainParameterData>();
    }
    return obu;
  };

  EXPECT_THAT(push_block(nullptr, 0),
              StatusIs(absl::StatusCode::kInvalidArgument));
  ASSERT_THAT(finalizer.PushTemporalUnit(ordered_labeled_frames_[0], 0,
                                         kNumSamplesPerFrame, {}),
              IsOk());

  std::unique_ptr<ParameterBlockObu> stale_obu = make_mix_gain_obu();
  ASSERT_NE(stale_obu, nullptr);
  EXPECT_THAT(push_block(std::move(stale_obu), 0),
              StatusIs(absl::StatusCode::kInvalidArgument));

  std::unique_ptr<ParameterBlockObu> valid_obu = make_mix_gain_obu();
  ASSERT_NE(valid_obu, nullptr);
  EXPECT_THAT(push_block(std::move(valid_obu), kNumSamplesPerFrame), IsOk());
}

TEST_F(FinalizerTest, PushTemporalUnitHandlesMultiFrameAnimatedMixGainBlock) {
  constexpr int16_t kMinus6DbQ7_8 = -1536;
  constexpr uint32_t kTwoFrameDuration = 2 * kNumSamplesPerFrame;
  PrepareObusForLabelToSamples(
      {{kL2, std::vector<InternalSampleType>(kNumSamplesPerFrame, 1.0)},
       {kR2, std::vector<InternalSampleType>(kNumSamplesPerFrame, 1.0)}});
  RenderingMixPresentationFinalizer finalizer = CreateFinalizerExpectOk();
  const absl::StatusOr<SubblockSchedule> schedule =
      SubblockSchedule::CreateWithConstantSubblockDuration(kTwoFrameDuration,
                                                           kTwoFrameDuration);
  ASSERT_THAT(schedule, IsOk());
  const MixGainParamDefinition& mix_gain_def =
      obus_to_finalize_.front().sub_mixes_[0].output_mix_gain;
  std::unique_ptr<ParameterBlockObu> obu =
      ParameterBlockObu::CreateMode1(ObuHeader{}, mix_gain_def, *schedule);
  ASSERT_NE(obu, nullptr);
  obu->subblocks_[0] =
      std::make_unique<MixGainParameterData>(MixGainParameterData::Make(
          AnimatedParameterData<int16_t>::MakeStep(kMinus6DbQ7_8)));
  std::list<ParameterBlockWithData> blocks;
  blocks.push_back({std::move(obu), /*start_timestamp=*/0, kTwoFrameDuration});

#ifndef IAMF_TOOLS_DISABLE_ROAR
  // The test fixture shares one mix gain parameter ID for both element and
  // output mix gain (-6 dB + -6 dB = -12 dB).
  constexpr double kLinearMinus12Db = 0.251189;
  auto push_and_expect_gain =
      [&](InternalTimestamp start, InternalTimestamp end,
          const std::list<ParameterBlockWithData>& frame_blocks,
          double expected) {
        ASSERT_THAT(finalizer.PushTemporalUnit(ordered_labeled_frames_[0],
                                               start, end, frame_blocks),
                    IsOk());
        EXPECT_THAT(
            finalizer.GetPostProcessedSamplesAsSpan(
                kMixPresentationId, kFirstSubmixIndex, kFirstLayoutIndex),
            IsOkAndHolds(::testing::AllOf(
                ::testing::SizeIs(2),
                ::testing::Each(::testing::AllOf(
                    ::testing::SizeIs(kNumSamplesPerFrame),
                    ::testing::Each(::testing::DoubleNear(expected, 1e-4)))))));
      };

  push_and_expect_gain(0, kNumSamplesPerFrame, blocks, kLinearMinus12Db);
  push_and_expect_gain(kNumSamplesPerFrame, kTwoFrameDuration, {},
                       kLinearMinus12Db);
  push_and_expect_gain(kTwoFrameDuration, 3 * kNumSamplesPerFrame, {}, 1.0);
#else
  EXPECT_THAT(finalizer.PushTemporalUnit(ordered_labeled_frames_[0], 0,
                                         kNumSamplesPerFrame, blocks),
              StatusIs(absl::StatusCode::kUnimplemented));
#endif
}

TEST_F(FinalizerTest,
       PushTemporalUnitRejectsParameterBlockWithInvalidEndTimestamp) {
  PrepareObusForLabelToSamples({{kL2, {0.0}}, {kR2, {0.0}}});
  RenderingMixPresentationFinalizer finalizer = CreateFinalizerExpectOk();
  const absl::StatusOr<SubblockSchedule> schedule =
      SubblockSchedule::CreateWithConstantSubblockDuration(kNumSamplesPerFrame,
                                                           kNumSamplesPerFrame);
  ASSERT_THAT(schedule, IsOk());
  const MixGainParamDefinition unregistered_mix_gain_def(
      {.parameter_id = 777, .parameter_rate = kSampleRate});
  std::unique_ptr<ParameterBlockObu> obu = ParameterBlockObu::CreateMode1(
      ObuHeader{}, unregistered_mix_gain_def, *schedule);
  ASSERT_NE(obu, nullptr);
  std::list<ParameterBlockWithData> blocks;
  blocks.push_back({std::move(obu), /*start_timestamp=*/0,
                    /*end_timestamp=*/0});

  EXPECT_THAT(finalizer.PushTemporalUnit(ordered_labeled_frames_[0], 0,
                                         kNumSamplesPerFrame, blocks),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

#ifndef IAMF_TOOLS_DISABLE_ROAR
TEST_F(FinalizerTest, PushTemporalUnitForwardsDemixingBlockToRenderer) {
  PrepareObusForLabelToSamples({{kL2, {0.0}}, {kR2, {0.0}}});
  const auto schedule = SubblockSchedule::CreateWithConstantSubblockDuration(
      kNumSamplesPerFrame, kNumSamplesPerFrame);
  ASSERT_THAT(schedule, IsOk());
  const DemixingParamDefinition demixing_def(
      {.parameter_id = 1234,
       .parameter_rate = kCommonParameterRate,
       .schedule = *schedule});
  audio_elements_.at(kAudioElementId)
      .obu.audio_element_params_.push_back(AudioElementParam{demixing_def});
  auto push_demixing = [&](InternalTimestamp end_timestamp) {
    auto obu = ParameterBlockObu::CreateMode0(ObuHeader{}, demixing_def);
    EXPECT_NE(obu, nullptr);
    if (obu != nullptr) {
      obu->subblocks_[0] = std::make_unique<DemixingInfoParameterData>();
    }
    std::list<ParameterBlockWithData> blocks;
    blocks.push_back({std::move(obu), /*start_timestamp=*/0, end_timestamp});
    return CreateFinalizerExpectOk().PushTemporalUnit(
        ordered_labeled_frames_[0], 0, kNumSamplesPerFrame, blocks);
  };

  EXPECT_THAT(push_demixing(kNumSamplesPerFrame), IsOk());
  EXPECT_THAT(push_demixing(2 * kNumSamplesPerFrame),
              StatusIs(absl::StatusCode::kInvalidArgument));
}
#endif

TEST_F(FinalizerTest, FullIterativeRenderingSucceedsWithValidInput) {
  PrepareObusForLabelToSamples({{kL2, {0}}, {kR2, {2}}});

  ConfigureWavWriterFactoryToProduceFirstSubMixFirstLayout();

  // Prepare a mock loudness calculator that will return arbitrary loudness
  // information.
  auto mock_loudness_calculator_factory =
      std::make_unique<MockLoudnessCalculatorFactory>();
  auto mock_loudness_calculator = std::make_unique<MockLoudnessCalculator>();
  ON_CALL(*mock_loudness_calculator, QueryLoudness())
      .WillByDefault(Return(kArbitraryLoudnessInfo));
  EXPECT_CALL(*mock_loudness_calculator_factory,
              CreateLoudnessCalculator(_, _, _))
      .WillOnce(Return(std::move(mock_loudness_calculator)));
  loudness_calculator_factory_ = std::move(mock_loudness_calculator_factory);
  validate_loudness_ = false;
  auto finalizer = CreateFinalizerExpectOk();

  IterativeRenderingExpectOk(finalizer, parameter_blocks_);

  // Then we expect the loudness to be populated with the computed loudness.
  EXPECT_EQ(finalized_obus_.front().sub_mixes_[0].layouts[0].loudness,
            kArbitraryLoudnessInfo);
}

TEST_F(FinalizerTest, InvalidComputedLoudnessFails) {
  PrepareObusForLabelToSamples({{kL2, {0}}, {kR2, {2}}});

  ConfigureWavWriterFactoryToProduceFirstSubMixFirstLayout();

  // Prepare a mock loudness calculator that will return arbitrary loudness
  // information.
  auto mock_loudness_calculator_factory =
      std::make_unique<MockLoudnessCalculatorFactory>();
  auto mock_loudness_calculator = std::make_unique<MockLoudnessCalculator>();
  ON_CALL(*mock_loudness_calculator, QueryLoudness())
      .WillByDefault(Return(kArbitraryLoudnessInfo));
  EXPECT_CALL(*mock_loudness_calculator_factory,
              CreateLoudnessCalculator(_, _, _))
      .WillOnce(Return(std::move(mock_loudness_calculator)));
  loudness_calculator_factory_ = std::move(mock_loudness_calculator_factory);

  auto finalizer = CreateFinalizerExpectOk();
  EXPECT_THAT(finalizer.PushTemporalUnit(ordered_labeled_frames_[0], kStartTime,
                                         kEndTime,
                                         /*parameter_blocks=*/{}),
              IsOk());
  EXPECT_THAT(finalizer.FinalizePushingTemporalUnits(), IsOk());
  // Do validate that computed loudness matches the user provided loudness -
  // since kArbitraryLoudnessInfo is the `computed` loudness, it won't.
  validate_loudness_ = true;
  EXPECT_THAT(finalizer.GetFinalizedMixPresentationObus(validate_loudness_),
              Not(IsOk()));
}

// =========== Tests for GetPostProcessedSamplesAsSpan ===========

TEST_F(FinalizerTest,
       GetPostProcessedSamplesAsSpanReturnsEmptySpanAfterCreate) {
  PrepareObusForLabelToSamples({{kL2, {0.0, 1.0}}, {kR2, {2.0, 3.0}}});
  auto finalizer = CreateFinalizerExpectOk();

  EXPECT_THAT(finalizer.GetPostProcessedSamplesAsSpan(
                  kMixPresentationId, kFirstLayoutIndex, kFirstSubmixIndex),
              IsOkAndHolds(IsEmpty()));
}

TEST_F(FinalizerTest,
       GetPostProcessedSamplesAsSpanReturnsErrorWithRenderingDisabled) {
  PrepareObusForLabelToSamples({{kL2, {0.0, 1.0}}, {kR2, {2.0, 3.0}}});
  // Disable rendering.
  trimming_settings_ = std::nullopt;

  auto finalizer = CreateFinalizerExpectOk();

  // Post-processed samples are only available if rendering was enabled.
  EXPECT_THAT(finalizer.GetPostProcessedSamplesAsSpan(
                  kMixPresentationId, kFirstLayoutIndex, kFirstSubmixIndex),
              Not(IsOk()));
}

TEST_F(FinalizerTest,
       GetPostProcessedSamplesAsSpanReturnsErrorWithUnknownMixPresentationId) {
  PrepareObusForLabelToSamples({{kL2, {0.0, 1.0}}, {kR2, {2.0, 3.0}}});
  const DecodedUleb128 kUnknownMixPresentationId = kMixPresentationId + 1;

  auto finalizer = CreateFinalizerExpectOk();

  EXPECT_THAT(
      finalizer.GetPostProcessedSamplesAsSpan(
          kUnknownMixPresentationId, kFirstLayoutIndex, kFirstSubmixIndex),
      Not(IsOk()));
}

TEST_F(FinalizerTest,
       GetPostProcessedSamplesAsSpanReturnsErrorWithUnknownLayoutIndex) {
  PrepareObusForLabelToSamples({{kL2, {0.0, 1.0}}, {kR2, {2.0, 3.0}}});
  const int kUnknownLayoutIndex = kFirstLayoutIndex + 1;

  auto finalizer = CreateFinalizerExpectOk();

  EXPECT_THAT(finalizer.GetPostProcessedSamplesAsSpan(
                  kMixPresentationId, kUnknownLayoutIndex, kFirstSubmixIndex),
              Not(IsOk()));
}

TEST_F(FinalizerTest,
       GetPostProcessedSamplesAsSpanReturnsErrorWithUnknownSubmixIndex) {
  PrepareObusForLabelToSamples({{kL2, {0.0, 1.0}}, {kR2, {2.0, 3.0}}});
  const int kUnknownSubmixIndex = kFirstSubmixIndex + 1;

  auto finalizer = CreateFinalizerExpectOk();

  EXPECT_THAT(finalizer.GetPostProcessedSamplesAsSpan(
                  kMixPresentationId, kFirstLayoutIndex, kUnknownSubmixIndex),
              Not(IsOk()));
}

TEST_F(
    FinalizerTest,
    GetPostProcessedSamplesAsSpanReturnsEmptySpanWhenFinalizedWithNoPostProcessor) {
  PrepareObusForLabelToSamples({{kL2, {0.0, 1.0}}, {kR2, {2.0, 3.0}}});
  sample_processor_factory_ =
      RenderingMixPresentationFinalizer::ProduceNoSampleProcessors;

  auto finalizer = CreateFinalizerExpectOk();
  EXPECT_THAT(finalizer.FinalizePushingTemporalUnits(), IsOk());

  EXPECT_THAT(finalizer.GetPostProcessedSamplesAsSpan(
                  kMixPresentationId, kFirstLayoutIndex, kFirstSubmixIndex),
              IsOkAndHolds(IsEmpty()));
}

TEST_F(FinalizerTest,
       GetPostProcessedSamplesAsSpanPrioritizesPostProcessedSamples) {
  PrepareObusForLabelToSamples({{kL2, {0.0, 1.0}}, {kR2, {2.0, 3.0}}});
  const std::vector<std::vector<InternalSampleType>> kExpectedSamples = {{1.0},
                                                                         {3.0}};
  // We expect the post-processor to be called with the rendered samples.
  sample_processor_factory_ =
      [](DecodedUleb128 /*mix_presentation_id*/, int /*sub_mix_index*/,
         int /*layout_index*/, const Layout& /*layout*/, int num_channels,
         int /*sample_rate*/, int /*bit_depth*/, size_t num_samples_per_frame) {
        return std::make_unique<EverySecondTickResampler>(num_samples_per_frame,
                                                          num_channels);
      };
  auto finalizer = CreateFinalizerExpectOk();

  // Push a temporal unit.
  EXPECT_THAT(finalizer.PushTemporalUnit(ordered_labeled_frames_[0], kStartTime,
                                         kEndTime, parameter_blocks_),
              IsOk());

  // We expect the post-processed samples, i.e. every other tick.
  EXPECT_THAT(finalizer.GetPostProcessedSamplesAsSpan(
                  kMixPresentationId, kFirstLayoutIndex, kFirstSubmixIndex),
              IsOkAndHolds(MakeSpanOfConstSpans(kExpectedSamples)));
}

TEST_F(FinalizerTest,
       GetPostProcessedSamplesAsSpanReturnsFallsBackToRenderedSamples) {
  const std::vector<std::vector<InternalSampleType>> kExpectedSamples = {
      {0.0, 1.0}, {2.0, 3.0}};
  PrepareObusForLabelToSamples({{kL2, {0.0, 1.0}}, {kR2, {2.0, 3.0}}});
  sample_processor_factory_ =
      RenderingMixPresentationFinalizer::ProduceNoSampleProcessors;
  auto finalizer = CreateFinalizerExpectOk();

  // Push a temporal unit.
  EXPECT_THAT(finalizer.PushTemporalUnit(ordered_labeled_frames_[0], kStartTime,
                                         kEndTime, parameter_blocks_),
              IsOk());

  // There is no post-processor, but it safely falls back to the pass-through
  // rendered samples.
  EXPECT_THAT(finalizer.GetPostProcessedSamplesAsSpan(
                  kMixPresentationId, kFirstLayoutIndex, kFirstSubmixIndex),
              IsOkAndHolds(MakeSpanOfConstSpans(kExpectedSamples)));
}

TEST_F(FinalizerTest,
       DelayedSamplesAreAvailableAfterFinalizePushingTemporalUnits) {
  sample_processor_factory_ =
      [](DecodedUleb128 /*mix_presentation_id*/, int /*sub_mix_index*/,
         int /*layout_index*/, const Layout& /*layout*/, int num_channels,
         int /*sample_rate*/, int /*bit_depth*/, size_t num_samples_per_frame) {
        return std::make_unique<OneFrameDelayer>(num_samples_per_frame,
                                                 num_channels);
      };
  const std::vector<std::vector<InternalSampleType>> kExpectedSamples = {
      {1.0, 9.0}};
  const std::vector<std::vector<InternalSampleType>> kEmptySamples = {{}};
  PrepareObusForLabelToSamples({{kMono, {1.0, 9.0}}});
  auto finalizer = CreateFinalizerExpectOk();

  // The post-processor has delay. So samples are not available immediately.
  EXPECT_THAT(finalizer.PushTemporalUnit(ordered_labeled_frames_[0], kStartTime,
                                         kEndTime, parameter_blocks_),
              IsOk());
  EXPECT_THAT(finalizer.GetPostProcessedSamplesAsSpan(
                  kMixPresentationId, kFirstSubmixIndex, kFirstLayoutIndex),
              IsOkAndHolds(MakeSpanOfConstSpans(kEmptySamples)));

  // But finally after flushing, samples are available.
  EXPECT_THAT(finalizer.FinalizePushingTemporalUnits(), IsOk());
  EXPECT_THAT(finalizer.GetPostProcessedSamplesAsSpan(
                  kMixPresentationId, kFirstSubmixIndex, kFirstLayoutIndex),
              IsOkAndHolds(MakeSpanOfConstSpans(kExpectedSamples)));
}

}  // namespace
}  // namespace iamf_tools
