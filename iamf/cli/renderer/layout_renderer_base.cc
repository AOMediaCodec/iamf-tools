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

#include "iamf/cli/renderer/layout_renderer_base.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/status/status_macros.h"
#include "absl/types/span.h"
#include "iamf/cli/animated_parameters_manager.h"
#include "iamf/cli/demixing_manager.h"
#include "iamf/cli/parameter_block_with_data.h"
#include "iamf/common/q_format_or_floating_point.h"
#include "iamf/common/utils/macros.h"
#include "iamf/common/utils/map_utils.h"
#include "iamf/obu/element_gain_offset_config.h"
#include "iamf/obu/mix_presentation.h"
#include "iamf/obu/param_definitions/mix_gain_param_definition.h"
#include "iamf/obu/rendering_config.h"
#include "iamf/obu/types.h"

namespace iamf_tools {

namespace {

float ComputeElementLinearGainOffset(
    const std::optional<ElementGainOffsetConfig>& element_gain_offset_config) {
  if (!element_gain_offset_config.has_value()) {
    return 1.0f;
  }
  const std::optional<QFormatOrFloatingPoint> default_gain_offset =
      element_gain_offset_config->GetDefaultElementGainOffset();
  if (!default_gain_offset.has_value() || default_gain_offset->GetQ7_8() == 0) {
    return 1.0f;
  }
  // Convert dB gain offset to linear amplitude multiplier (10^(dB / 20)).
  return static_cast<float>(std::pow(
      10.0,
      static_cast<double>(default_gain_offset->GetFloatingPoint()) / 20.0));
}

}  // namespace

LayoutRendererBase::LayoutRendererBase(
    const std::vector<DecodedUleb128>& audio_element_ids,
    const std::vector<MixGainParamDefinition>& element_mix_gains,
    const std::vector<float>& element_linear_gain_offsets,
    const MixGainParamDefinition& output_mix_gain, int32_t num_channels,
    uint32_t common_sample_rate, uint32_t common_num_samples_per_frame)
    : audio_element_ids_(audio_element_ids),
      element_mix_gains_(element_mix_gains),
      element_linear_gain_offsets_(element_linear_gain_offsets),
      output_mix_gain_(output_mix_gain),
      num_channels_(num_channels),
      common_sample_rate_(common_sample_rate),
      common_num_samples_per_frame_(common_num_samples_per_frame) {}

absl::Status LayoutRendererBase::Render(
    const IdLabeledFrameMap& id_to_labeled_frame,
    const absl::flat_hash_map<DecodedUleb128, const ParameterBlockWithData*>&
        id_to_parameter_block,
    const AnimatedParametersManager& animated_parameters_manager,
    InternalTimestamp start_timestamp, InternalTimestamp end_timestamp,
    std::vector<std::vector<InternalSampleType>>& rendered_samples,
    std::vector<absl::Span<const InternalSampleType>>& valid_rendered_samples) {
  RETURN_IF_NOT_OK(
      PrepareOperation(id_to_labeled_frame, id_to_parameter_block));

  for (size_t i = 0; i < audio_element_ids_.size(); ++i) {
    const auto audio_element_id = audio_element_ids_[i];
    const auto& element_mix_gain = element_mix_gains_[i];
    const auto& labeled_frame =
        LookupInMap(id_to_labeled_frame, audio_element_id,
                    "Labeled frame for audio element ID");
    if (!labeled_frame.ok()) {
      return labeled_frame.status();
    }
    ABSL_RETURN_IF_ERROR(PerElementOperation(
        i, audio_element_id, *labeled_frame, element_mix_gain,
        id_to_parameter_block, animated_parameters_manager, start_timestamp,
        end_timestamp));
  }

  return FinalizeOperation(id_to_parameter_block, animated_parameters_manager,
                           start_timestamp, end_timestamp, rendered_samples,
                           valid_rendered_samples);
}

void LayoutRendererBase::CollectAudioElementMetadata(
    const std::vector<SubMixAudioElement>& sub_mix_audio_elements,
    std::vector<DecodedUleb128>& audio_element_ids,
    std::vector<MixGainParamDefinition>& element_mix_gains,
    std::vector<float>& element_linear_gain_offsets) {
  audio_element_ids.reserve(sub_mix_audio_elements.size());
  element_mix_gains.reserve(sub_mix_audio_elements.size());
  element_linear_gain_offsets.reserve(sub_mix_audio_elements.size());
  for (const auto& sub_mix_audio_element : sub_mix_audio_elements) {
    audio_element_ids.emplace_back(sub_mix_audio_element.audio_element_id);
    element_mix_gains.emplace_back(sub_mix_audio_element.element_mix_gain);
    element_linear_gain_offsets.push_back(ComputeElementLinearGainOffset(
        sub_mix_audio_element.rendering_config.element_gain_offset_config));
  }
}

}  // namespace iamf_tools
