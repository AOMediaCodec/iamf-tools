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

#include "iamf/cli/renderer/default_layout_renderer.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/types/span.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "iamf/cli/animated_parameters_manager.h"
#include "iamf/cli/audio_element_with_data.h"
#include "iamf/cli/channel_label.h"
#include "iamf/cli/demixing_manager.h"
#include "iamf/cli/descriptor_obus.h"
#include "iamf/cli/labeled_frame.h"
#include "iamf/cli/parameter_block_with_data.h"
#include "iamf/cli/renderer/audio_element_renderer_base.h"
#include "iamf/cli/renderer_factory.h"
#include "iamf/cli/tests/cli_test_utils.h"
#include "iamf/cli/user_metadata_builder/iamf_input_layout.h"
#include "iamf/common/q_format_or_floating_point.h"
#include "iamf/obu/animated_parameter_data.h"
#include "iamf/obu/audio_element.h"
#include "iamf/obu/element_gain_offset_config.h"
#include "iamf/obu/mix_gain_parameter_data.h"
#include "iamf/obu/mix_presentation.h"
#include "iamf/obu/obu_header.h"
#include "iamf/obu/param_definitions/mix_gain_param_definition.h"
#include "iamf/obu/parameter_block.h"
#include "iamf/obu/rendering_config.h"
#include "iamf/obu/tests/obu_test_utils.h"
#include "iamf/obu/types.h"

namespace iamf_tools {
namespace {

using ::absl_testing::IsOk;
using ::absl_testing::StatusIs;
using enum ChannelLabel::Label;
using ::testing::_;
using ::testing::AllOf;
using ::testing::DoubleNear;
using ::testing::Each;
using ::testing::IsNull;
using ::testing::Not;
using ::testing::NotNull;
using ::testing::Return;
using ::testing::SizeIs;

constexpr uint32_t kCodecConfigId = 42;
constexpr uint32_t kAudioElementId = 67;
constexpr uint32_t kParameterId = 13;
constexpr uint32_t kSampleRate = 48000;
constexpr int32_t kNumChannelsForStereo = 2;
constexpr uint32_t kNumSamplesPerFrame = 8;
constexpr int16_t kMinus6DbQ7_8 = -1536;
constexpr int16_t kMinus12DbQ7_8 = -3072;
constexpr int16_t kPlus6DbQ7_8 = 1536;
constexpr double kLinearMinus6Db = 0.501187;
constexpr double kLinearMinus12Db = 0.251189;
constexpr double kGainTolerance = 1e-4;

auto AllSamplesNear(double expected) {
  return Each(AllOf(SizeIs(kNumSamplesPerFrame),
                    Each(DoubleNear(expected, kGainTolerance))));
}

MixGainParamDefinition GetDefaultMixGainParamDefinition() {
  return MixGainParamDefinition({
      .parameter_id = kParameterId,
      .parameter_rate = kSampleRate,
  });
}

void AddMixGainBlock(
    AnimatedParametersManager& manager, DecodedUleb128 parameter_id,
    InternalTimestamp start_timestamp,
    absl::Span<const DecodedUleb128> subblock_durations,
    absl::Span<const AnimatedParameterData<int16_t>> subblocks) {
  ASSERT_EQ(subblock_durations.size(), subblocks.size());
  const MixGainParamDefinition param_def(
      MakeVariableSubblocksParamDefinitionBaseArgs(parameter_id, kSampleRate,
                                                   subblock_durations));
  auto obu = ParameterBlockObu::CreateMode0(ObuHeader(), param_def);
  ASSERT_THAT(obu, NotNull());
  const InternalTimestamp end_timestamp =
      start_timestamp + static_cast<InternalTimestamp>(obu->GetDuration());
  for (size_t i = 0; i < subblocks.size(); ++i) {
    obu->subblocks_[i] = std::make_unique<MixGainParameterData>(
        MixGainParameterData::Make(subblocks[i]));
  }
  ASSERT_THAT(manager.AddParameterBlock(
                  {std::move(obu), start_timestamp, end_timestamp}),
              IsOk());
}

class MockRenderer : public AudioElementRendererBase {
 public:
  MockRenderer(absl::Span<const ChannelLabel::Label> ordered_labels,
               size_t num_output_channels)
      : AudioElementRendererBase(ordered_labels, kNumSamplesPerFrame,
                                 num_output_channels, TrimmingSettings{}),
        kAllZeroRenderedSamples(
            num_output_channels,
            std::vector<InternalSampleType>(kNumSamplesPerFrame, 0.0)) {
    ON_CALL(*this, RenderSamples(_))
        .WillByDefault(::testing::InvokeWithoutArgs(
            this, &MockRenderer::ResetRenderedSamples));
  }

  MOCK_METHOD(absl::Status, RenderSamples,
              (absl::Span<const absl::Span<const InternalSampleType>>
                   samples_to_render),
              (override));

 private:
  absl::Status ResetRenderedSamples() ABSL_EXCLUSIVE_LOCKS_REQUIRED(mutex_) {
    rendered_samples_ = kAllZeroRenderedSamples;
    return absl::OkStatus();
  }

  const std::vector<std::vector<InternalSampleType>> kAllZeroRenderedSamples;
};

class MockRendererFactory : public RendererFactoryBase {
 public:
  MOCK_METHOD(std::unique_ptr<AudioElementRendererBase>,
              CreateRendererForLayout,
              (const std::vector<DecodedUleb128>&, const SubstreamIdLabelsMap&,
               AudioElementObu::AudioElementType,
               const AudioElementObu::AudioElementConfig&,
               const RenderingConfig&, const Layout&, size_t, size_t),
              (const, override));
};

class DefaultLayoutRendererTest : public ::testing::Test {
 public:
  DefaultLayoutRendererTest()
      : output_mix_gain_(GetDefaultMixGainParamDefinition()),
        layout_({.layout_type = Layout::kLayoutTypeLoudspeakersSsConvention,
                 .specific_layout = LoudspeakersSsConventionLayout{
                     .sound_system =
                         LoudspeakersSsConventionLayout::kSoundSystemA_0_2_0}}),
        rendered_samples_(
            kNumChannelsForStereo,
            std::vector<InternalSampleType>(kNumSamplesPerFrame)) {
    AddLpcmCodecConfigWithIdAndSampleRate(kCodecConfigId, kSampleRate,
                                          codec_configs_);
    AddScalableAudioElementWithSubstreamIds(
        IamfInputLayout::kStereo, kAudioElementId, kCodecConfigId, {0},
        codec_configs_, audio_elements_);

    audio_elements_in_sub_mix_.push_back(&audio_elements_.at(kAudioElementId));
    SubMixAudioElement sub_mix_audio_element = {
        .audio_element_id = kAudioElementId,
        .element_mix_gain = GetDefaultMixGainParamDefinition(),
    };
    sub_mix_audio_elements_.push_back(sub_mix_audio_element);
  }

  void SetUp() override { ASSERT_THAT(animated_parameters_manager_, IsOk()); }

  std::unique_ptr<DefaultLayoutRenderer> CreateRealRenderer() const {
    RendererFactory renderer_factory;
    return DefaultLayoutRenderer::Create(
        audio_elements_in_sub_mix_, sub_mix_audio_elements_, output_mix_gain_,
        layout_, kNumChannelsForStereo, kSampleRate, kNumSamplesPerFrame,
        renderer_factory);
  }

  IdLabeledFrameMap CreateUnityStereoLabeledFrame() const {
    return {
        {kAudioElementId,
         {.samples_to_trim_at_end = 0,
          .samples_to_trim_at_start = 0,
          .label_to_samples = {
              {kL2, std::vector<InternalSampleType>(kNumSamplesPerFrame, 1.0)},
              {kR2, std::vector<InternalSampleType>(kNumSamplesPerFrame, 1.0)},
          }}}};
  }

  absl::Status RenderUnityFrame(DefaultLayoutRenderer& renderer,
                                const AnimatedParametersManager& manager,
                                InternalTimestamp start_timestamp,
                                InternalTimestamp end_timestamp) {
    return renderer.Render(CreateUnityStereoLabeledFrame(),
                           id_to_parameter_block_, manager, start_timestamp,
                           end_timestamp, rendered_samples_,
                           valid_rendered_samples_);
  }

  DescriptorObus::CodecConfigsById codec_configs_;
  DescriptorObus::AudioElementsById audio_elements_;
  std::vector<const AudioElementWithData*> audio_elements_in_sub_mix_;
  std::vector<SubMixAudioElement> sub_mix_audio_elements_;
  MixGainParamDefinition output_mix_gain_;
  Layout layout_;
  MockRendererFactory mock_factory_;

  // Auxiliary data and buffers for rendering.
  absl::flat_hash_map<DecodedUleb128, const ParameterBlockWithData*>
      id_to_parameter_block_;
  absl::StatusOr<AnimatedParametersManager> animated_parameters_manager_ =
      AnimatedParametersManager::Create(
          {{kParameterId, GetDefaultMixGainParamDefinition()}});
  std::vector<std::vector<InternalSampleType>> rendered_samples_;
  std::vector<absl::Span<const InternalSampleType>> valid_rendered_samples_;
};

TEST_F(DefaultLayoutRendererTest, CreateSuccess) {
  EXPECT_CALL(mock_factory_, CreateRendererForLayout(_, _, _, _, _, _, _, _))
      .WillOnce([]() {
        std::vector<ChannelLabel::Label> labels = {kL2, kR2};
        return std::make_unique<MockRenderer>(labels, kNumChannelsForStereo);
      });

  auto renderer = DefaultLayoutRenderer::Create(
      audio_elements_in_sub_mix_, sub_mix_audio_elements_, output_mix_gain_,
      layout_, kNumChannelsForStereo, kSampleRate, kNumSamplesPerFrame,
      mock_factory_);

  EXPECT_THAT(renderer, NotNull());
}

TEST_F(DefaultLayoutRendererTest, CreateFailsWhenFactoryReturnsNull) {
  EXPECT_CALL(mock_factory_, CreateRendererForLayout(_, _, _, _, _, _, _, _))
      .WillOnce(Return(nullptr));

  auto renderer = DefaultLayoutRenderer::Create(
      audio_elements_in_sub_mix_, sub_mix_audio_elements_, output_mix_gain_,
      layout_, kNumChannelsForStereo, kSampleRate, kNumSamplesPerFrame,
      mock_factory_);

  EXPECT_THAT(renderer, IsNull());
}

TEST_F(DefaultLayoutRendererTest, CreateFailsWithNoAudioElement) {
  auto renderer = DefaultLayoutRenderer::Create(
      /*audio_elements_in_sub_mix=*/{}, /*sub_mix_audio_elements=*/{},
      output_mix_gain_, layout_, kNumChannelsForStereo, kSampleRate,
      kNumSamplesPerFrame, mock_factory_);
  EXPECT_THAT(renderer, IsNull());
}

using DefaultLayoutRendererDeathTest = DefaultLayoutRendererTest;

TEST_F(DefaultLayoutRendererDeathTest,
       CreateDiesWhenSubMixAudioElementsSizeMismatch) {
  // Make the sizes of `audio_elements_in_sub_mix_` and
  // `sub_mix_audio_elements_` unequal by adding an extra element to
  // `sub_mix_audio_elements_`.
  sub_mix_audio_elements_.push_back({.audio_element_id = kAudioElementId + 1});

  // Expect a death due to the size mismatch.
  EXPECT_DEATH(
      {
        DefaultLayoutRenderer::Create(
            audio_elements_in_sub_mix_, sub_mix_audio_elements_,
            output_mix_gain_, layout_, kNumChannelsForStereo, kSampleRate,
            kNumSamplesPerFrame, mock_factory_);
      },
      "ValidateContainerSizeEqual.*sub_mix_audio_elements");
}

// =========== Tests that work is delegated to the renderer factory. ===========
TEST_F(DefaultLayoutRendererTest, ForwardsAudioElementToRendererFactory) {
  // We expect audio-element related arguments to be forwarded from the OBUs to
  // the renderer factory.
  const auto& forwarded_audio_element = audio_elements_.at(kAudioElementId);
  EXPECT_CALL(
      mock_factory_,
      CreateRendererForLayout(forwarded_audio_element.obu.audio_substream_ids_,
                              forwarded_audio_element.substream_id_to_labels,
                              forwarded_audio_element.obu.GetAudioElementType(),
                              forwarded_audio_element.obu.config_, _, _,
                              kNumSamplesPerFrame, kSampleRate));
  auto renderer = DefaultLayoutRenderer::Create(
      audio_elements_in_sub_mix_, sub_mix_audio_elements_, output_mix_gain_,
      layout_, kNumChannelsForStereo, kSampleRate, kNumSamplesPerFrame,
      mock_factory_);

  EXPECT_THAT(renderer, IsNull());
}

TEST_F(DefaultLayoutRendererTest, ForwardsRenderingConfigToRendererFactory) {
  // We expect arguments to be forwarded from the OBUs to the renderer factory.
  auto& forwarded_rendering_config =
      sub_mix_audio_elements_[0].rendering_config;
  forwarded_rendering_config.rendering_config_extension_bytes = {
      't', 'e', 's', 't', 'b', 'y', 't', 'e'};
  EXPECT_CALL(
      mock_factory_,
      CreateRendererForLayout(_, _, _, _, forwarded_rendering_config, _, _, _));

  auto renderer = DefaultLayoutRenderer::Create(
      audio_elements_in_sub_mix_, sub_mix_audio_elements_, output_mix_gain_,
      layout_, kNumChannelsForStereo, kSampleRate, kNumSamplesPerFrame,
      mock_factory_);

  EXPECT_THAT(renderer, IsNull());
}

TEST_F(DefaultLayoutRendererTest, RenderSuccess) {
  EXPECT_CALL(mock_factory_, CreateRendererForLayout(_, _, _, _, _, _, _, _))
      .WillOnce([]() {
        std::vector<ChannelLabel::Label> labels = {kL2, kR2};
        return std::make_unique<MockRenderer>(labels, kNumChannelsForStereo);
      });

  auto renderer = DefaultLayoutRenderer::Create(
      audio_elements_in_sub_mix_, sub_mix_audio_elements_, output_mix_gain_,
      layout_, kNumChannelsForStereo, kSampleRate, kNumSamplesPerFrame,
      mock_factory_);

  ASSERT_THAT(renderer, NotNull());

  IdLabeledFrameMap id_to_labeled_frame;
  id_to_labeled_frame[kAudioElementId] = {
      .samples_to_trim_at_end = 0,
      .samples_to_trim_at_start = 0,
      .label_to_samples = {
          {kL2, std::vector<InternalSampleType>(kNumSamplesPerFrame, 0.0)},
          {kR2, std::vector<InternalSampleType>(kNumSamplesPerFrame, 0.0)}}};
  EXPECT_THAT(renderer->Render(id_to_labeled_frame, id_to_parameter_block_,
                               *animated_parameters_manager_,
                               /*start_timestamp=*/0, kNumSamplesPerFrame,
                               rendered_samples_, valid_rendered_samples_),
              IsOk());
}

TEST_F(DefaultLayoutRendererTest, RenderFailsWhenFrameHasTooManySamples) {
  EXPECT_CALL(mock_factory_, CreateRendererForLayout(_, _, _, _, _, _, _, _))
      .WillOnce([]() {
        std::vector<ChannelLabel::Label> labels = {kL2, kR2};
        return std::make_unique<MockRenderer>(labels, kNumChannelsForStereo);
      });

  auto renderer = DefaultLayoutRenderer::Create(
      audio_elements_in_sub_mix_, sub_mix_audio_elements_, output_mix_gain_,
      layout_, kNumChannelsForStereo, kSampleRate, kNumSamplesPerFrame,
      mock_factory_);

  ASSERT_THAT(renderer, NotNull());

  IdLabeledFrameMap id_to_labeled_frame;
  id_to_labeled_frame[kAudioElementId] = {
      .samples_to_trim_at_end = 0,
      .samples_to_trim_at_start = 0,
      .label_to_samples = {{kL2, std::vector<InternalSampleType>(9, 0.0)},
                           {kR2, std::vector<InternalSampleType>(9, 0.0)}}};
  EXPECT_THAT(renderer->Render(id_to_labeled_frame, id_to_parameter_block_,
                               *animated_parameters_manager_,
                               /*start_timestamp=*/0, kNumSamplesPerFrame,
                               rendered_samples_, valid_rendered_samples_),
              Not(IsOk()));
}

TEST_F(DefaultLayoutRendererTest, RenderSucceedsWithFullyTrimmedFrame) {
  // Use a real renderer factory here instead of a mock one to get the trimming
  // behavior right.
  RendererFactory renderer_factory;
  auto renderer = DefaultLayoutRenderer::Create(
      audio_elements_in_sub_mix_, sub_mix_audio_elements_, output_mix_gain_,
      layout_, kNumChannelsForStereo, kSampleRate, kNumSamplesPerFrame,
      renderer_factory);

  ASSERT_THAT(renderer, NotNull());

  IdLabeledFrameMap id_to_labeled_frame;
  id_to_labeled_frame[kAudioElementId] = {
      .samples_to_trim_at_end = 0,
      .samples_to_trim_at_start = kNumSamplesPerFrame,
      .label_to_samples = {
          {kL2, std::vector<InternalSampleType>(kNumSamplesPerFrame, 0.0)},
          {kR2, std::vector<InternalSampleType>(kNumSamplesPerFrame, 0.0)}}};
  EXPECT_THAT(renderer->Render(id_to_labeled_frame, id_to_parameter_block_,
                               *animated_parameters_manager_,
                               /*start_timestamp=*/0, kNumSamplesPerFrame,
                               rendered_samples_, valid_rendered_samples_),
              IsOk());
  ASSERT_EQ(valid_rendered_samples_.size(), kNumChannelsForStereo);
  EXPECT_TRUE(valid_rendered_samples_[0].empty());
  EXPECT_TRUE(valid_rendered_samples_[1].empty());
}

TEST_F(DefaultLayoutRendererTest, AppliesElementGainOffsetValueTypePerElement) {
  constexpr DecodedUleb128 kSecondAudioElementId = kAudioElementId + 1;
  AddScalableAudioElementWithSubstreamIds(IamfInputLayout::kStereo,
                                          kSecondAudioElementId, kCodecConfigId,
                                          {1}, codec_configs_, audio_elements_);
  audio_elements_in_sub_mix_ = {&audio_elements_.at(kAudioElementId),
                                &audio_elements_.at(kSecondAudioElementId)};
  sub_mix_audio_elements_[0].rendering_config.element_gain_offset_config =
      ElementGainOffsetConfig::MakeValueType(
          QFormatOrFloatingPoint::MakeFromQ7_8(kMinus6DbQ7_8));
  sub_mix_audio_elements_.push_back(
      {.audio_element_id = kSecondAudioElementId,
       .element_mix_gain = GetDefaultMixGainParamDefinition()});
  auto renderer = CreateRealRenderer();
  ASSERT_THAT(renderer, NotNull());
  IdLabeledFrameMap id_to_labeled_frame = CreateUnityStereoLabeledFrame();
  const LabeledFrame unity_frame = id_to_labeled_frame.at(kAudioElementId);
  id_to_labeled_frame.emplace(kSecondAudioElementId, unity_frame);

  ASSERT_THAT(renderer->Render(id_to_labeled_frame, id_to_parameter_block_,
                               *animated_parameters_manager_,
                               /*start_timestamp=*/0, kNumSamplesPerFrame,
                               rendered_samples_, valid_rendered_samples_),
              IsOk());

  // Element 0 (-6 dB ~= 0.501187) + element 1 (0 dB = 1.0) ~= 1.501187.
  ASSERT_EQ(valid_rendered_samples_.size(), kNumChannelsForStereo);
  EXPECT_THAT(valid_rendered_samples_,
              Each(AllOf(SizeIs(kNumSamplesPerFrame),
                         Each(DoubleNear(1.501187, kGainTolerance)))));
}

TEST_F(DefaultLayoutRendererTest, AppliesElementGainOffsetRangeTypeDefault) {
  sub_mix_audio_elements_[0].rendering_config.element_gain_offset_config =
      ElementGainOffsetConfig::MakeRangeType(
          QFormatOrFloatingPoint::MakeFromQ7_8(kMinus6DbQ7_8),
          QFormatOrFloatingPoint::MakeFromQ7_8(kMinus12DbQ7_8),
          QFormatOrFloatingPoint::MakeFromQ7_8(kPlus6DbQ7_8));
  auto renderer = CreateRealRenderer();
  ASSERT_THAT(renderer, NotNull());
  const IdLabeledFrameMap id_to_labeled_frame = CreateUnityStereoLabeledFrame();

  ASSERT_THAT(renderer->Render(id_to_labeled_frame, id_to_parameter_block_,
                               *animated_parameters_manager_,
                               /*start_timestamp=*/0, kNumSamplesPerFrame,
                               rendered_samples_, valid_rendered_samples_),
              IsOk());

  ASSERT_EQ(valid_rendered_samples_.size(), kNumChannelsForStereo);
  EXPECT_THAT(valid_rendered_samples_,
              Each(AllOf(SizeIs(kNumSamplesPerFrame),
                         Each(DoubleNear(kLinearMinus6Db, kGainTolerance)))));
}

TEST_F(DefaultLayoutRendererTest, IgnoresExtensionTypeElementGainOffset) {
  constexpr uint8_t kExtensionBytes[] = {1, 2, 3};
  auto extension_config = ElementGainOffsetConfig::CreateExtensionType(
      /*element_gain_offset_config_type=*/2, kExtensionBytes);
  ASSERT_THAT(extension_config, IsOk());
  sub_mix_audio_elements_[0].rendering_config.element_gain_offset_config =
      *extension_config;
  auto renderer = CreateRealRenderer();
  ASSERT_THAT(renderer, NotNull());
  const IdLabeledFrameMap id_to_labeled_frame = CreateUnityStereoLabeledFrame();

  ASSERT_THAT(renderer->Render(id_to_labeled_frame, id_to_parameter_block_,
                               *animated_parameters_manager_,
                               /*start_timestamp=*/0, kNumSamplesPerFrame,
                               rendered_samples_, valid_rendered_samples_),
              IsOk());

  ASSERT_EQ(valid_rendered_samples_.size(), kNumChannelsForStereo);
  EXPECT_THAT(valid_rendered_samples_,
              Each(AllOf(SizeIs(kNumSamplesPerFrame),
                         Each(DoubleNear(1.0, kGainTolerance)))));
}

TEST_F(DefaultLayoutRendererTest,
       ComposesElementGainOffsetWithElementMixGainParameterBlock) {
  constexpr DecodedUleb128 kElementMixGainParameterId = kParameterId + 1;
  const MixGainParamDefinition element_mix_gain(
      MakeOneSubblockParamDefinitionBaseArgs(kElementMixGainParameterId,
                                             kSampleRate, kNumSamplesPerFrame));
  sub_mix_audio_elements_[0].element_mix_gain = element_mix_gain;
  sub_mix_audio_elements_[0].rendering_config.element_gain_offset_config =
      ElementGainOffsetConfig::MakeValueType(
          QFormatOrFloatingPoint::MakeFromQ7_8(kMinus6DbQ7_8));
  auto renderer = CreateRealRenderer();
  ASSERT_THAT(renderer, NotNull());
  auto manager = AnimatedParametersManager::Create(
      {{kParameterId, output_mix_gain_},
       {kElementMixGainParameterId, element_mix_gain}});
  ASSERT_THAT(manager, IsOk());
  AddMixGainBlock(*manager, kElementMixGainParameterId, /*start_timestamp=*/0,
                  {kNumSamplesPerFrame},
                  {AnimatedParameterData<int16_t>::MakeStep(kMinus6DbQ7_8)});

  ASSERT_THAT(RenderUnityFrame(*renderer, *manager, 0, kNumSamplesPerFrame),
              IsOk());

  ASSERT_EQ(valid_rendered_samples_.size(), kNumChannelsForStereo);
  EXPECT_THAT(valid_rendered_samples_, AllSamplesNear(kLinearMinus12Db));
}

TEST_F(DefaultLayoutRendererTest,
       RenderInterpolatesSingleFrameMultiSubblockAndGapMixGain) {
  constexpr DecodedUleb128 kElementMixGainParameterId = kParameterId + 1;
  output_mix_gain_.default_mix_gain_ =
      QFormatOrFloatingPoint::MakeFromQ7_8(kMinus6DbQ7_8);
  MixGainParamDefinition element_mix_gain(
      {.parameter_id = kElementMixGainParameterId,
       .parameter_rate = kSampleRate});
  element_mix_gain.default_mix_gain_ =
      QFormatOrFloatingPoint::MakeFromQ7_8(kMinus6DbQ7_8);
  sub_mix_audio_elements_[0].element_mix_gain = element_mix_gain;
  auto renderer = CreateRealRenderer();
  ASSERT_THAT(renderer, NotNull());
  auto manager = AnimatedParametersManager::Create(
      {{kParameterId, output_mix_gain_},
       {kElementMixGainParameterId, element_mix_gain}});
  ASSERT_THAT(manager, IsOk());
  AddMixGainBlock(
      *manager, kElementMixGainParameterId, /*start_timestamp=*/0, {2, 4},
      {AnimatedParameterData<int16_t>::MakeStep(0),
       AnimatedParameterData<int16_t>::MakeInterLinear(kMinus12DbQ7_8)});

  ASSERT_THAT(RenderUnityFrame(*renderer, *manager, 0, kNumSamplesPerFrame),
              IsOk());

  ASSERT_EQ(valid_rendered_samples_.size(), kNumChannelsForStereo);
  for (const auto& channel_samples : valid_rendered_samples_) {
    ASSERT_THAT(channel_samples, SizeIs(kNumSamplesPerFrame));
    EXPECT_THAT(channel_samples.subspan(0, 3),
                Each(DoubleNear(kLinearMinus6Db, kGainTolerance)));
    EXPECT_THAT(channel_samples[4],
                DoubleNear(kLinearMinus12Db, kGainTolerance));
    EXPECT_THAT(channel_samples[5], DoubleNear(0.177828, kGainTolerance));
    EXPECT_THAT(channel_samples.subspan(6, 2),
                Each(DoubleNear(kLinearMinus12Db, kGainTolerance)));
  }
}

TEST_F(DefaultLayoutRendererTest,
       RenderAppliesFrameAlignedMultiFrameMixGainAcrossFrames) {
  auto renderer = CreateRealRenderer();
  ASSERT_THAT(renderer, NotNull());
  AddMixGainBlock(*animated_parameters_manager_, kParameterId,
                  /*start_timestamp=*/0,
                  {kNumSamplesPerFrame, kNumSamplesPerFrame},
                  {AnimatedParameterData<int16_t>::MakeStep(kMinus6DbQ7_8),
                   AnimatedParameterData<int16_t>::MakeStep(0)});

  ASSERT_THAT(RenderUnityFrame(*renderer, *animated_parameters_manager_, 0,
                               kNumSamplesPerFrame),
              IsOk());
  EXPECT_THAT(valid_rendered_samples_, AllSamplesNear(kLinearMinus12Db));
  animated_parameters_manager_->AdvanceTo(kNumSamplesPerFrame);

  ASSERT_THAT(RenderUnityFrame(*renderer, *animated_parameters_manager_,
                               kNumSamplesPerFrame, 2 * kNumSamplesPerFrame),
              IsOk());
  EXPECT_THAT(valid_rendered_samples_, AllSamplesNear(1.0));
}

TEST_F(DefaultLayoutRendererTest,
       RenderReturnsUnimplementedForMultiFrameOrStraddlingMixGain) {
  auto renderer = CreateRealRenderer();
  ASSERT_THAT(renderer, NotNull());
  const auto step_minus_6 =
      AnimatedParameterData<int16_t>::MakeStep(kMinus6DbQ7_8);
  const auto step_zero = AnimatedParameterData<int16_t>::MakeStep(0);
  AddMixGainBlock(*animated_parameters_manager_, kParameterId,
                  /*start_timestamp=*/0, {2 * kNumSamplesPerFrame},
                  {step_minus_6});

  EXPECT_THAT(RenderUnityFrame(*renderer, *animated_parameters_manager_, 0,
                               kNumSamplesPerFrame),
              StatusIs(absl::StatusCode::kUnimplemented));
  animated_parameters_manager_->AdvanceTo(kNumSamplesPerFrame);
  EXPECT_THAT(RenderUnityFrame(*renderer, *animated_parameters_manager_,
                               kNumSamplesPerFrame, 2 * kNumSamplesPerFrame),
              StatusIs(absl::StatusCode::kUnimplemented));

  auto late_manager = AnimatedParametersManager::Create(
      {{kParameterId, GetDefaultMixGainParamDefinition()}});
  ASSERT_THAT(late_manager, IsOk());
  AddMixGainBlock(*late_manager, kParameterId, /*start_timestamp=*/0,
                  {kNumSamplesPerFrame, kNumSamplesPerFrame * 3 / 2},
                  {step_minus_6, step_zero});

  ASSERT_THAT(
      RenderUnityFrame(*renderer, *late_manager, 0, kNumSamplesPerFrame),
      IsOk());
  late_manager->AdvanceTo(kNumSamplesPerFrame);
  EXPECT_THAT(RenderUnityFrame(*renderer, *late_manager, kNumSamplesPerFrame,
                               2 * kNumSamplesPerFrame),
              StatusIs(absl::StatusCode::kUnimplemented));
}

TEST_F(DefaultLayoutRendererTest,
       RenderReturnsErrorsForRateMismatchAndUnregisteredId) {
  constexpr DecodedUleb128 kElementMixGainParameterId = kParameterId + 1;
  const MixGainParamDefinition element_mix_gain(
      {.parameter_id = kElementMixGainParameterId,
       .parameter_rate = kSampleRate});
  sub_mix_audio_elements_[0].element_mix_gain = element_mix_gain;
  auto renderer = CreateRealRenderer();
  ASSERT_THAT(renderer, NotNull());
  auto empty_manager = AnimatedParametersManager::Create({});
  ASSERT_THAT(empty_manager, IsOk());
  auto element_only_manager = AnimatedParametersManager::Create(
      {{kElementMixGainParameterId, element_mix_gain}});
  ASSERT_THAT(element_only_manager, IsOk());
  sub_mix_audio_elements_[0].element_mix_gain = MixGainParamDefinition(
      {.parameter_id = kParameterId, .parameter_rate = kSampleRate / 2});
  auto mismatched_rate_renderer = CreateRealRenderer();
  ASSERT_THAT(mismatched_rate_renderer, NotNull());

  EXPECT_THAT(
      RenderUnityFrame(*mismatched_rate_renderer, *animated_parameters_manager_,
                       0, kNumSamplesPerFrame),
      StatusIs(absl::StatusCode::kUnimplemented));
  EXPECT_THAT(
      RenderUnityFrame(*renderer, *empty_manager, 0, kNumSamplesPerFrame),
      StatusIs(absl::StatusCode::kNotFound));
  EXPECT_THAT(RenderUnityFrame(*renderer, *element_only_manager, 0,
                               kNumSamplesPerFrame),
              StatusIs(absl::StatusCode::kNotFound));
}

TEST_F(DefaultLayoutRendererTest,
       RenderFillsTrailingTicksWithDefaultGainWhenWindowShorterThanFrame) {
  output_mix_gain_.default_mix_gain_ =
      QFormatOrFloatingPoint::MakeFromQ7_8(kMinus6DbQ7_8);
  sub_mix_audio_elements_[0].element_mix_gain.default_mix_gain_ =
      QFormatOrFloatingPoint::MakeFromQ7_8(kMinus6DbQ7_8);
  auto renderer = CreateRealRenderer();
  ASSERT_THAT(renderer, NotNull());
  auto manager =
      AnimatedParametersManager::Create({{kParameterId, output_mix_gain_}});
  ASSERT_THAT(manager, IsOk());

  ASSERT_THAT(RenderUnityFrame(*renderer, *manager, 0, kNumSamplesPerFrame / 2),
              IsOk());

  ASSERT_EQ(valid_rendered_samples_.size(), kNumChannelsForStereo);
  EXPECT_THAT(valid_rendered_samples_, AllSamplesNear(kLinearMinus12Db));
}

}  // namespace
}  // namespace iamf_tools
