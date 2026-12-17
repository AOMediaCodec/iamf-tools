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

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/log/absl_check.h"
#include "absl/log/absl_log.h"
#include "absl/memory/memory.h"
#include "absl/status/status.h"
#include "absl/status/status_macros.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "absl/types/span.h"
#include "iamf/cli/animated_parameters_manager.h"
#include "iamf/cli/audio_element_with_data.h"
#include "iamf/cli/demixing_manager.h"
#include "iamf/cli/labeled_frame.h"
#include "iamf/cli/mix_gain_state_tracker.h"
#include "iamf/cli/parameter_block_with_data.h"
#include "iamf/cli/renderer/audio_element_renderer_base.h"
#include "iamf/cli/renderer/layout_renderer_base.h"
#include "iamf/cli/renderer_factory.h"
#include "iamf/common/utils/macros.h"
#include "iamf/common/utils/validation_utils.h"
#include "iamf/obu/mix_presentation.h"
#include "iamf/obu/param_definitions/mix_gain_param_definition.h"
#include "iamf/obu/parameter_block.h"
#include "iamf/obu/types.h"

namespace iamf_tools {

namespace {

absl::Status FlushUntilNonEmptyOrTimeout(
    AudioElementRendererBase& audio_element_renderer,
    std::vector<std::vector<InternalSampleType>>& rendered_samples) {
  static const int kMaxNumTries = 500;
  for (int i = 0; i < kMaxNumTries; i++) {
    audio_element_renderer.Flush(rendered_samples);
    if (std::none_of(rendered_samples.begin(), rendered_samples.end(),
                     [](const auto& channel) { return channel.empty(); })) {
      // Usually samples will be ready right away. So avoid sleeping.
      return absl::OkStatus();
    }
    absl::SleepFor(absl::Milliseconds(10));
  }
  return absl::DeadlineExceededError("Timed out waiting for samples.");
}

absl::Status RenderLabeledFrameToLayout(
    const LabeledFrame& labeled_frame, const uint32_t num_samples_per_frame,
    AudioElementRendererBase& renderer,
    std::vector<std::vector<InternalSampleType>>& rendered_samples) {
  const auto num_time_ticks = renderer.RenderLabeledFrame(labeled_frame);

  for (auto& rendered_samples_for_channel : rendered_samples) {
    rendered_samples_for_channel.clear();
  }
  if (!num_time_ticks.ok()) {
    return num_time_ticks.status();
  } else if (*num_time_ticks > num_samples_per_frame) {
    return absl::InvalidArgumentError("Too many samples in this frame");
  } else if (*num_time_ticks == 0) {
    // This was an empty frame. Flush to get the number of channels right even
    // when there is no actual sample.
    renderer.Flush(rendered_samples);
    return absl::OkStatus();
  }

  return FlushUntilNonEmptyOrTimeout(renderer, rendered_samples);
}

absl::Status MixAudioElements(
    std::vector<std::vector<std::vector<InternalSampleType>>>&
        rendered_audio_elements,
    std::vector<std::vector<InternalSampleType>>& rendered_samples) {
  const auto num_audio_elements = rendered_audio_elements.size();
  const auto num_channels = rendered_audio_elements.empty()
                                ? 0
                                : rendered_audio_elements.front().size();
  const auto num_ticks =
      num_channels == 0 ? 0 : rendered_audio_elements.front().front().size();
  ABSL_CHECK_EQ(rendered_samples.size(), num_channels);
  for (auto& rendered_samples_for_channel : rendered_samples) {
    // To avoid re-allocations, `rendered_samples_for_channel` should already
    // be allocated with the maximum number of samples that it will hold, which
    // is the number of samples per frame. Rendering a partial (therefore
    // smaller) frame is allowed.
    ABSL_CHECK_GE(rendered_samples_for_channel.capacity(), num_ticks);
    rendered_samples_for_channel.assign(num_ticks, 0.0);
  }

  // Expect all frames have the same number of channels and all channels
  // have the same number of ticks.
  for (const auto& rendered_audio_element : rendered_audio_elements) {
    RETURN_IF_NOT_OK(ValidateContainerSizeEqual(
        "rendered_audio_element", rendered_audio_element, num_channels));
    for (const auto& samples_for_channel : rendered_audio_element) {
      RETURN_IF_NOT_OK(ValidateContainerSizeEqual(
          "samples_for_channel", samples_for_channel, num_ticks));
    }
  }

  for (size_t a = 0; a < num_audio_elements; a++) {
    const auto& rendered_samples_for_audio_element = rendered_audio_elements[a];
    for (size_t c = 0; c < num_channels; c++) {
      auto& rendered_samples_for_channel = rendered_samples[c];
      const auto& rendered_samples_for_audio_element_for_channel =
          rendered_samples_for_audio_element[c];
      for (size_t t = 0; t < num_ticks; t++) {
        // Sum all audio elements for this (channel, tick).
        rendered_samples_for_channel[t] +=
            rendered_samples_for_audio_element_for_channel[t];
      }
    }
  }

  return absl::OkStatus();
}

}  // namespace

std::unique_ptr<DefaultLayoutRenderer> DefaultLayoutRenderer::Create(
    const std::vector<const AudioElementWithData*>& audio_elements_in_sub_mix,
    const std::vector<SubMixAudioElement>& sub_mix_audio_elements,
    const MixGainParamDefinition& output_mix_gain, const Layout& layout,
    int32_t num_channels, uint32_t common_sample_rate,
    uint32_t common_num_samples_per_frame,
    const RendererFactoryBase& renderer_factory) {
  const size_t num_audio_elements = audio_elements_in_sub_mix.size();
  if (num_audio_elements == 0) {
    ABSL_LOG(ERROR) << "Rendering without an audio element is not supported.";
    return nullptr;
  }
  ABSL_CHECK_OK(ValidateContainerSizeEqual(
      "sub_mix_audio_elements", sub_mix_audio_elements, num_audio_elements));

  std::vector<std::unique_ptr<AudioElementRendererBase>> renderers(
      num_audio_elements);
  for (size_t i = 0; i < num_audio_elements; i++) {
    const auto& audio_element = *audio_elements_in_sub_mix[i];
    renderers[i] = renderer_factory.CreateRendererForLayout(
        audio_element.obu.audio_substream_ids_,
        audio_element.substream_id_to_labels,
        audio_element.obu.GetAudioElementType(), audio_element.obu.config_,
        sub_mix_audio_elements[i].rendering_config, layout,
        static_cast<size_t>(common_num_samples_per_frame),
        static_cast<size_t>(common_sample_rate));
    if (renderers[i] == nullptr) {
      return nullptr;
    }
  }

  std::vector<DecodedUleb128> audio_element_ids;
  std::vector<MixGainParamDefinition> element_mix_gains;
  std::vector<float> element_linear_gain_offsets;
  CollectAudioElementMetadata(sub_mix_audio_elements, audio_element_ids,
                              element_mix_gains, element_linear_gain_offsets);
  return absl::WrapUnique(new DefaultLayoutRenderer(
      audio_element_ids, element_mix_gains, element_linear_gain_offsets,
      output_mix_gain, std::move(renderers), num_channels, common_sample_rate,
      common_num_samples_per_frame));
}

absl::Status DefaultLayoutRenderer::PrepareOperation(
    const IdLabeledFrameMap& id_to_labeled_frame,
    const absl::flat_hash_map<DecodedUleb128, const ParameterBlockWithData*>&
        id_to_parameter_block) {
  // Nothing to do here.
  return absl::OkStatus();
}

absl::Status DefaultLayoutRenderer::PerElementOperation(
    size_t index, DecodedUleb128 audio_element_id,
    const LabeledFrame& labeled_frame,
    const MixGainParamDefinition& element_mix_gain,
    const absl::flat_hash_map<DecodedUleb128, const ParameterBlockWithData*>&
    /*id_to_parameter_block*/,
    const AnimatedParametersManager& animated_parameters_manager,
    InternalTimestamp start_timestamp, InternalTimestamp end_timestamp) {
  ABSL_RETURN_IF_ERROR(RenderLabeledFrameToLayout(
      labeled_frame, common_num_samples_per_frame_, *renderers_[index],
      rendered_audio_elements_[index]));
  return GetAndApplyMixGain(animated_parameters_manager, element_mix_gain,
                            element_linear_gain_offsets_[index],
                            start_timestamp, end_timestamp,
                            rendered_audio_elements_[index]);
}

absl::Status DefaultLayoutRenderer::FinalizeOperation(
    const AnimatedParametersManager& animated_parameters_manager,
    InternalTimestamp start_timestamp, InternalTimestamp end_timestamp,
    std::vector<std::vector<InternalSampleType>>& rendered_samples,
    std::vector<absl::Span<const InternalSampleType>>& valid_rendered_samples) {
  // Mix the audio elements.
  ABSL_RETURN_IF_ERROR(
      MixAudioElements(rendered_audio_elements_, rendered_samples));

  ABSL_LOG_FIRST_N(INFO, 1) << "    Applying output_mix_gain.default_mix_gain= "
                            << output_mix_gain_.default_mix_gain_;

  ABSL_RETURN_IF_ERROR(
      GetAndApplyMixGain(animated_parameters_manager, output_mix_gain_,
                         /*linear_gain_offset=*/1.0f, start_timestamp,
                         end_timestamp, rendered_samples));

  // TODO(b/542068876): Clip audio sample values to [-1, 1] here.

  valid_rendered_samples.resize(rendered_samples.size());
  for (size_t c = 0; c < rendered_samples.size(); ++c) {
    valid_rendered_samples[c] = absl::MakeConstSpan(rendered_samples[c]);
  }

  return absl::OkStatus();
}

absl::Status DefaultLayoutRenderer::PopulateLinearMixGainsPerTick(
    const AnimatedParametersManager& animated_parameters_manager,
    const MixGainParamDefinition& mix_gain, InternalTimestamp start_timestamp,
    InternalTimestamp end_timestamp) {
  if (mix_gain.GetParameterRate() != common_sample_rate_) {
    // TODO(b/283281856): Support resampling parameter blocks.
    return absl::UnimplementedError(absl::StrCat(
        "Parameter blocks that require resampling are not supported yet: (",
        mix_gain.GetParameterRate(), " != ", common_sample_rate_, ")"));
  }

  ABSL_RETURN_IF_ERROR(
      animated_parameters_manager.FindMixGainSegmentsStartingIn(
          mix_gain.GetParameterId(), start_timestamp, end_timestamp,
          mix_gain_segments_));

  const uint64_t frame_duration = static_cast<uint64_t>(end_timestamp) -
                                  static_cast<uint64_t>(start_timestamp);
  uint64_t total_duration = 0;
  for (const auto& segment : mix_gain_segments_) {
    total_duration += segment.duration;
  }
  // Assumes sequential frame rendering where callers do not call `AdvanceTo`
  // past a failed frame: any multi-frame or straddling subblock is caught on
  // its starting frame (`total_duration > frame_duration`), and straddling
  // continuations are caught when `total_duration < frame_duration`.
  if (total_duration != frame_duration) {
    return absl::UnimplementedError(
        "Multi-frame or straddling mix gain segments are not supported by "
        "DefaultLayoutRenderer.");
  }

  const size_t num_ticks = linear_mix_gain_per_tick_.size();
  uint64_t segment_start = 0;
  for (const auto& segment : mix_gain_segments_) {
    if (segment_start >= num_ticks) {
      break;
    }
    const uint64_t segment_end = segment_start + segment.duration;
    const uint64_t tick_end =
        std::min(segment_end, static_cast<uint64_t>(num_ticks));
    for (uint64_t offset = segment_start; offset < tick_end; ++offset) {
      float mix_gain_db = 0.0f;
      ABSL_RETURN_IF_ERROR(ParameterBlockObu::InterpolateMixGainParameterData(
          &segment.mix_gain_parameter_data,
          static_cast<InternalTimestamp>(segment_start),
          static_cast<InternalTimestamp>(segment_end),
          static_cast<InternalTimestamp>(offset), mix_gain_db));
      linear_mix_gain_per_tick_[static_cast<size_t>(offset)] =
          std::pow(10.0f, mix_gain_db / 20.0f);
    }
    segment_start = segment_end;
  }
  if (segment_start < num_ticks) {
    std::fill(
        linear_mix_gain_per_tick_.begin() +
            static_cast<std::ptrdiff_t>(segment_start),
        linear_mix_gain_per_tick_.end(),
        std::pow(10.0f, mix_gain.default_mix_gain_.GetFloatingPoint() / 20.0f));
  }
  return absl::OkStatus();
}

absl::Status DefaultLayoutRenderer::GetAndApplyMixGain(
    const AnimatedParametersManager& animated_parameters_manager,
    const MixGainParamDefinition& mix_gain, float linear_gain_offset,
    InternalTimestamp start_timestamp, InternalTimestamp end_timestamp,
    std::vector<std::vector<InternalSampleType>>& rendered_samples) {
  ABSL_RETURN_IF_ERROR(ValidateContainerSizeEqual(
      "rendered_samples", rendered_samples, num_channels_));

  const auto num_ticks =
      rendered_samples.empty() ? 0 : rendered_samples[0].size();

  // Get the mix gain on a per tick basis from the animated parameters manager.
  linear_mix_gain_per_tick_.resize(num_ticks);
  ABSL_RETURN_IF_ERROR(PopulateLinearMixGainsPerTick(
      animated_parameters_manager, mix_gain, start_timestamp, end_timestamp));

  if (linear_gain_offset != 1.0f) {
    for (float& gain : linear_mix_gain_per_tick_) {
      gain *= linear_gain_offset;
    }
  }

  if (!linear_mix_gain_per_tick_.empty()) {
    ABSL_LOG_FIRST_N(INFO, 6) << "First tick in this frame has gain: "
                              << linear_mix_gain_per_tick_.front();
  }

  for (auto& rendered_samples_for_channel : rendered_samples) {
    for (size_t tick = 0; tick < num_ticks; tick++) {
      // Apply the mix gain per tick to all channels.
      rendered_samples_for_channel[tick] *= linear_mix_gain_per_tick_[tick];
    }
  }

  return absl::OkStatus();
}

DefaultLayoutRenderer::DefaultLayoutRenderer(
    const std::vector<DecodedUleb128>& audio_element_ids,
    const std::vector<MixGainParamDefinition>& element_mix_gains,
    const std::vector<float>& element_linear_gain_offsets,
    const MixGainParamDefinition& output_mix_gain,
    std::vector<std::unique_ptr<AudioElementRendererBase>> renderers,
    int32_t num_channels, uint32_t common_sample_rate,
    uint32_t common_num_samples_per_frame)
    : LayoutRendererBase(audio_element_ids, element_mix_gains,
                         element_linear_gain_offsets, output_mix_gain,
                         num_channels, common_sample_rate,
                         common_num_samples_per_frame),
      renderers_(std::move(renderers)),
      rendered_audio_elements_(audio_element_ids.size()) {}

}  // namespace iamf_tools
