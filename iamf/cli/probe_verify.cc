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

#include "iamf/cli/probe_verify.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "iamf/cli/descriptor_obus.h"
#include "iamf/cli/probe.h"
#include "iamf/cli/proto/parameter_block.pb.h"
#include "iamf/cli/proto/parameter_data.pb.h"
#include "iamf/cli/proto/user_metadata.pb.h"
#include "iamf/cli/proto_conversion/proto_to_obu/audio_element_generator.h"
#include "iamf/cli/proto_conversion/proto_to_obu/codec_config_generator.h"
#include "iamf/cli/proto_conversion/proto_to_obu/ia_sequence_header_generator.h"
#include "iamf/cli/proto_conversion/proto_to_obu/mix_presentation_generator.h"
#include "iamf/cli/proto_conversion/proto_utils.h"
#include "iamf/common/utils/macros.h"
#include "iamf/common/write_bit_buffer.h"
#include "iamf/obu/animated_parameter_data.h"
#include "iamf/obu/demixing_info_parameter_data.h"
#include "iamf/obu/ia_sequence_header.h"
#include "iamf/obu/obu_header.h"
#include "iamf/obu/temporal_delimiter.h"

namespace iamf_tools {

namespace {

constexpr std::string_view kEncoderTagName = "iamf_encoder";

template <typename T>
std::string ToString(const T& value) {
  if constexpr (std::is_same_v<T, bool>) {
    return value ? "true" : "false";
  } else if constexpr (std::is_integral_v<T> && std::is_signed_v<T>) {
    return absl::StrCat(static_cast<int64_t>(value));
  } else if constexpr (std::is_integral_v<T>) {
    return absl::StrCat(static_cast<uint64_t>(value));
  } else {
    return absl::StrCat(value);
  }
}

template <typename T>
std::string ToString(const std::optional<T>& value) {
  return value.has_value() ? ToString(*value) : "<absent>";
}

template <typename T>
std::string ToString(const std::vector<T>& values) {
  std::vector<std::string> strings;
  strings.reserve(values.size());
  for (const auto& value : values) {
    strings.push_back(ToString(value));
  }
  return absl::StrCat("[", absl::StrJoin(strings, ", "), "]");
}

// Collects mismatches. Each `Compare` overload takes the path of the value it
// compares.
class Comparer {
 public:
  std::vector<ProbeMismatch> TakeMismatches() { return std::move(mismatches_); }

  void Add(std::string_view path, std::string expected, std::string actual) {
    mismatches_.push_back(
        {std::string(path), std::move(expected), std::move(actual)});
  }

  template <typename T>
  void Value(std::string_view path, const T& expected, const T& actual) {
    if (!(expected == actual)) {
      Add(path, ToString(expected), ToString(actual));
    }
  }

  // Compares two optional structs with `compare` when both are present.
  template <typename T, typename CompareFn>
  void Optional(std::string_view path, const std::optional<T>& expected,
                const std::optional<T>& actual, CompareFn compare) {
    if (expected.has_value() != actual.has_value()) {
      Add(path, expected.has_value() ? "<present>" : "<absent>",
          actual.has_value() ? "<present>" : "<absent>");
    } else if (expected.has_value()) {
      compare(absl::StrCat(path, "."), *expected, *actual);
    }
  }

  // Compares two lists of structs element by element with `compare`.
  template <typename T, typename CompareFn>
  void List(std::string_view path, const std::vector<T>& expected,
            const std::vector<T>& actual, CompareFn compare) {
    if (expected.size() != actual.size()) {
      Add(absl::StrCat(path, ".size"), ToString(expected.size()),
          ToString(actual.size()));
      return;
    }
    for (size_t i = 0; i < expected.size(); ++i) {
      compare(absl::StrCat(path, "[", i, "]."), expected[i], actual[i]);
    }
  }

  // Compares two lists of structs with an `id` field, matched by ID. Items with
  // the same ID are compared in list order.
  template <typename T, typename CompareFn>
  void ListById(std::string_view path, const std::vector<T>& expected,
                const std::vector<T>& actual, CompareFn compare) {
    std::map<uint32_t, std::pair<std::vector<const T*>, std::vector<const T*>>>
        by_id;
    for (const auto& item : expected) {
      by_id[item.id].first.push_back(&item);
    }
    for (const auto& item : actual) {
      by_id[item.id].second.push_back(&item);
    }
    for (const auto& [id, items] : by_id) {
      const auto& [expected_items, actual_items] = items;
      const std::string item_path = absl::StrCat(path, "[", id, "]");
      if (expected_items.empty() || actual_items.empty()) {
        Add(item_path, expected_items.empty() ? "<absent>" : "<present>",
            actual_items.empty() ? "<absent>" : "<present>");
        continue;
      }
      if (expected_items.size() != actual_items.size()) {
        Add(absl::StrCat(item_path, ".count"), ToString(expected_items.size()),
            ToString(actual_items.size()));
        continue;
      }
      for (size_t i = 0; i < expected_items.size(); ++i) {
        compare(absl::StrCat(item_path, "."), *expected_items[i],
                *actual_items[i]);
      }
    }
  }

 private:
  std::vector<ProbeMismatch> mismatches_;
};

// Compares `expected.field` to `actual.field` under the path `p`.
#define COMPARE_FIELD(field) \
  c.Value(absl::StrCat(p, #field), expected.field, actual.field)

void CompareCodecConfig(Comparer& c, std::string_view p,
                        const CodecConfigReport& expected,
                        const CodecConfigReport& actual) {
  COMPARE_FIELD(codec_id);
  COMPARE_FIELD(num_samples_per_frame);
  COMPARE_FIELD(audio_roll_distance);
  COMPARE_FIELD(output_sample_rate);
  COMPARE_FIELD(input_sample_rate);
  COMPARE_FIELD(bit_depth);
  c.Optional(absl::StrCat(p, "opus"), expected.opus, actual.opus,
             [&c](std::string_view p, const OpusDecoderConfigReport& expected,
                  const OpusDecoderConfigReport& actual) {
               COMPARE_FIELD(version);
               COMPARE_FIELD(output_channel_count);
               COMPARE_FIELD(pre_skip);
               COMPARE_FIELD(input_sample_rate);
               COMPARE_FIELD(output_gain_q7_8);
               COMPARE_FIELD(mapping_family);
             });
  c.Optional(absl::StrCat(p, "lpcm"), expected.lpcm, actual.lpcm,
             [&c](std::string_view p, const LpcmDecoderConfigReport& expected,
                  const LpcmDecoderConfigReport& actual) {
               COMPARE_FIELD(sample_format);
               COMPARE_FIELD(sample_size);
               COMPARE_FIELD(sample_rate);
             });
  c.Optional(absl::StrCat(p, "aac"), expected.aac, actual.aac,
             [&c](std::string_view p, const AacDecoderConfigReport& expected,
                  const AacDecoderConfigReport& actual) {
               COMPARE_FIELD(object_type_indication);
               COMPARE_FIELD(stream_type);
               COMPARE_FIELD(upstream);
               COMPARE_FIELD(reserved);
               COMPARE_FIELD(buffer_size_db);
               COMPARE_FIELD(max_bitrate);
               COMPARE_FIELD(average_bit_rate);
               COMPARE_FIELD(audio_object_type);
               COMPARE_FIELD(sample_frequency_index);
               COMPARE_FIELD(channel_configuration);
             });
  c.Optional(absl::StrCat(p, "flac"), expected.flac, actual.flac,
             [&c](std::string_view p, const FlacDecoderConfigReport& expected,
                  const FlacDecoderConfigReport& actual) {
               c.List(
                   absl::StrCat(p, "metadata_blocks"), expected.metadata_blocks,
                   actual.metadata_blocks,
                   [&c](std::string_view p, const FlacMetaBlockReport& expected,
                        const FlacMetaBlockReport& actual) {
                     COMPARE_FIELD(block_type);
                     COMPARE_FIELD(is_stream_info);
                     COMPARE_FIELD(minimum_block_size);
                     COMPARE_FIELD(maximum_block_size);
                     COMPARE_FIELD(minimum_frame_size);
                     COMPARE_FIELD(maximum_frame_size);
                     COMPARE_FIELD(sample_rate);
                     COMPARE_FIELD(number_of_channels);
                     COMPARE_FIELD(bits_per_sample);
                     COMPARE_FIELD(total_samples_in_stream);
                   });
             });
}

void CompareAudioElement(Comparer& c, std::string_view p,
                         const AudioElementReport& expected,
                         const AudioElementReport& actual) {
  COMPARE_FIELD(type);
  COMPARE_FIELD(reserved);
  COMPARE_FIELD(codec_config_id);
  COMPARE_FIELD(num_substreams);
  COMPARE_FIELD(substream_ids);
  c.List(absl::StrCat(p, "params"), expected.params, actual.params,
         [&c](std::string_view p, const AudioElementParamReport& expected,
              const AudioElementParamReport& actual) {
           COMPARE_FIELD(param_type);
           COMPARE_FIELD(parameter_id);
           COMPARE_FIELD(parameter_rate);
           COMPARE_FIELD(param_definition_mode);
           COMPARE_FIELD(duration);
           COMPARE_FIELD(constant_subblock_duration);
         });
  c.List(absl::StrCat(p, "scalable_layers"), expected.scalable_layers,
         actual.scalable_layers,
         [&c](std::string_view p, const ChannelAudioLayerReport& expected,
              const ChannelAudioLayerReport& actual) {
           COMPARE_FIELD(loudspeaker_layout);
           COMPARE_FIELD(expanded_loudspeaker_layout);
           COMPARE_FIELD(output_gain_is_present_flag);
           COMPARE_FIELD(recon_gain_is_present_flag);
           COMPARE_FIELD(substream_count);
           COMPARE_FIELD(coupled_substream_count);
           COMPARE_FIELD(output_gain_flag);
           COMPARE_FIELD(output_gain_q7_8);
         });
  c.Optional(absl::StrCat(p, "ambisonics"), expected.ambisonics,
             actual.ambisonics,
             [&c](std::string_view p, const AmbisonicsReport& expected,
                  const AmbisonicsReport& actual) {
               COMPARE_FIELD(mode);
               c.Optional(absl::StrCat(p, "mono"), expected.mono, actual.mono,
                          [&c](std::string_view p,
                               const AmbisonicsMonoReport& expected,
                               const AmbisonicsMonoReport& actual) {
                            COMPARE_FIELD(output_channel_count);
                            COMPARE_FIELD(substream_count);
                            COMPARE_FIELD(channel_mapping);
                          });
               c.Optional(absl::StrCat(p, "projection"), expected.projection,
                          actual.projection,
                          [&c](std::string_view p,
                               const AmbisonicsProjectionReport& expected,
                               const AmbisonicsProjectionReport& actual) {
                            COMPARE_FIELD(output_channel_count);
                            COMPARE_FIELD(substream_count);
                            COMPARE_FIELD(coupled_substream_count);
                            COMPARE_FIELD(demixing_matrix);
                          });
             });
}

void CompareParamDefinition(Comparer& c, std::string_view p,
                            const ParamDefinitionReport& expected,
                            const ParamDefinitionReport& actual) {
  COMPARE_FIELD(parameter_id);
  COMPARE_FIELD(parameter_rate);
  COMPARE_FIELD(param_definition_mode);
  COMPARE_FIELD(duration);
  COMPARE_FIELD(constant_subblock_duration);
}

void CompareMixGain(Comparer& c, std::string_view p,
                    const MixGainParamDefinitionReport& expected,
                    const MixGainParamDefinitionReport& actual) {
  CompareParamDefinition(c, p, expected.param_definition,
                         actual.param_definition);
  COMPARE_FIELD(default_mix_gain_q7_8);
}

void ComparePolarPosition(Comparer& c, std::string_view p,
                          const PolarPositionReport& expected,
                          const PolarPositionReport& actual) {
  COMPARE_FIELD(default_azimuth);
  COMPARE_FIELD(default_elevation);
  COMPARE_FIELD(default_distance);
}

void CompareSubMixAudioElement(Comparer& c, std::string_view p,
                               const SubMixAudioElementReport& expected,
                               const SubMixAudioElementReport& actual) {
  COMPARE_FIELD(audio_element_id);
  COMPARE_FIELD(localized_element_annotations);
  COMPARE_FIELD(rendering_config.headphones_rendering_mode);
  COMPARE_FIELD(rendering_config.binaural_filter_profile);
  c.List(absl::StrCat(p, "rendering_config.param_definitions"),
         expected.rendering_config.param_definitions,
         actual.rendering_config.param_definitions,
         [&c](std::string_view p,
              const RenderingConfigParamDefinitionReport& expected,
              const RenderingConfigParamDefinitionReport& actual) {
           COMPARE_FIELD(param_definition_type);
           CompareParamDefinition(c, p, expected.param_definition,
                                  actual.param_definition);
           c.Optional(
               absl::StrCat(p, "polar"), expected.polar, actual.polar,
               [&c](std::string_view p, const PolarPositionReport& expected,
                    const PolarPositionReport& actual) {
                 ComparePolarPosition(c, p, expected, actual);
               });
           c.Optional(
               absl::StrCat(p, "dual_polar"), expected.dual_polar,
               actual.dual_polar,
               [&c](std::string_view p, const DualPolarPositionReport& expected,
                    const DualPolarPositionReport& actual) {
                 ComparePolarPosition(c, absl::StrCat(p, "first."),
                                      expected.first, actual.first);
                 ComparePolarPosition(c, absl::StrCat(p, "second."),
                                      expected.second, actual.second);
               });
         });
  CompareMixGain(c, absl::StrCat(p, "element_mix_gain."),
                 expected.element_mix_gain, actual.element_mix_gain);
}

void CompareLayout(Comparer& c, std::string_view p,
                   const MixPresentationLayoutReport& expected,
                   const MixPresentationLayoutReport& actual) {
  COMPARE_FIELD(loudness_layout.layout_type);
  COMPARE_FIELD(loudness_layout.sound_system);
  COMPARE_FIELD(loudness.info_type);
  // The encoder measures the integrated loudness, the digital peak and the true
  // peak, and overwrites the values of the metadata. `info_type` tells whether
  // there is a true peak.
  c.List(absl::StrCat(p, "loudness.anchored_loudness_elements"),
         expected.loudness.anchored_loudness_elements,
         actual.loudness.anchored_loudness_elements,
         [&c](std::string_view p, const AnchoredLoudnessElementReport& expected,
              const AnchoredLoudnessElementReport& actual) {
           COMPARE_FIELD(anchor_element);
           COMPARE_FIELD(anchored_loudness_q7_8);
         });
}

void CompareMixPresentation(Comparer& c, std::string_view p,
                            const MixPresentationReport& expected,
                            const MixPresentationReport& actual) {
  COMPARE_FIELD(count_label);
  using Annotation = std::pair<std::string, std::string>;
  c.List(absl::StrCat(p, "annotations"), expected.annotations,
         actual.annotations,
         [&c](std::string_view p, const Annotation& expected,
              const Annotation& actual) {
           COMPARE_FIELD(first);
           COMPARE_FIELD(second);
         });
  c.List(absl::StrCat(p, "sub_mixes"), expected.sub_mixes, actual.sub_mixes,
         [&c](std::string_view p, const SubMixReport& expected,
              const SubMixReport& actual) {
           c.List(absl::StrCat(p, "audio_elements"), expected.audio_elements,
                  actual.audio_elements,
                  [&c](std::string_view p,
                       const SubMixAudioElementReport& expected,
                       const SubMixAudioElementReport& actual) {
                    CompareSubMixAudioElement(c, p, expected, actual);
                  });
           CompareMixGain(c, absl::StrCat(p, "output_mix_gain."),
                          expected.output_mix_gain, actual.output_mix_gain);
           c.List(absl::StrCat(p, "layouts"), expected.layouts, actual.layouts,
                  [&c](std::string_view p,
                       const MixPresentationLayoutReport& expected,
                       const MixPresentationLayoutReport& actual) {
                    CompareLayout(c, p, expected, actual);
                  });
         });
  c.List(absl::StrCat(p, "tags"), expected.tags, actual.tags,
         [&c](std::string_view p, const MixPresentationTagReport& expected,
              const MixPresentationTagReport& actual) {
           COMPARE_FIELD(tag_name);
           if (expected.tag_name != kEncoderTagName) {
             COMPARE_FIELD(tag_value);
           }
         });
}

#undef COMPARE_FIELD

// The values that `Probe` reports in `MixGainAnimationReport` and in the
// demixing report as `animation_type_raw` and `dmixp_mode_raw`.
std::string RawAnimationType(
    const iamf_tools_cli_proto::MixGainParameterData& mix_gain) {
  const auto raw = [](AnimationType type) {
    return absl::StrCat(static_cast<uint32_t>(type));
  };
  using enum iamf_tools_cli_proto::AnimatedParameterDataInt16::
      ParameterDataCase;
  switch (mix_gain.param_data().parameter_data_case()) {
    case kStep:
      return raw(AnimationType::kStep);
    case kLinear:
      return raw(AnimationType::kLinear);
    case kBezier:
      return raw(AnimationType::kBezier);
    case PARAMETER_DATA_NOT_SET:
      break;
  }
  return "<not set>";
}

std::string RawDMixPMode(
    const iamf_tools_cli_proto::DemixingInfoParameterData& demixing_info) {
  DemixingInfoParameterData obu_demixing_info;
  if (!CopyDemixingInfoParameterData(demixing_info, obu_demixing_info).ok()) {
    return "<invalid>";
  }
  return absl::StrCat(static_cast<uint32_t>(obu_demixing_info.dmixp_mode));
}

}  // namespace

absl::StatusOr<ProbeReport> ProbeReportFromUserMetadata(
    const iamf_tools_cli_proto::UserMetadata& user_metadata) {
  if (user_metadata.ia_sequence_header_metadata_size() != 1) {
    return absl::InvalidArgumentError(
        "The reference metadata must have one IA Sequence Header.");
  }
  std::optional<IASequenceHeaderObu> ia_sequence_header;
  RETURN_IF_NOT_OK(
      IaSequenceHeaderGenerator(user_metadata.ia_sequence_header_metadata(0))
          .Generate(ia_sequence_header));
  if (!ia_sequence_header.has_value()) {
    return absl::InvalidArgumentError(
        "The reference metadata gave no IA Sequence Header.");
  }
  DescriptorObus::CodecConfigsById codec_configs;
  RETURN_IF_NOT_OK(CodecConfigGenerator(user_metadata.codec_config_metadata())
                       .Generate(codec_configs));
  DescriptorObus::AudioElementsById audio_elements;
  RETURN_IF_NOT_OK(AudioElementGenerator(user_metadata.audio_element_metadata())
                       .Generate(codec_configs, audio_elements));
  DescriptorObus::MixPresentationObus mix_presentations;
  RETURN_IF_NOT_OK(
      MixPresentationGenerator(user_metadata.mix_presentation_metadata())
          .Generate(user_metadata.encoder_control_metadata()
                        .add_build_information_tag(),
                    mix_presentations));

  WriteBitBuffer wb(1024);
  RETURN_IF_NOT_OK(ia_sequence_header->ValidateAndWriteObu(wb));
  for (const auto& [unused_id, codec_config] : codec_configs) {
    RETURN_IF_NOT_OK(codec_config.ValidateAndWriteObu(wb));
  }
  for (const auto& [unused_id, audio_element] : audio_elements) {
    RETURN_IF_NOT_OK(audio_element.obu.ValidateAndWriteObu(wb));
  }
  for (const auto& mix_presentation : mix_presentations) {
    RETURN_IF_NOT_OK(mix_presentation.ValidateAndWriteObu(wb));
  }
  // The descriptor parser needs one OBU after the descriptors to know that
  // they are complete.
  RETURN_IF_NOT_OK(TemporalDelimiterObu(ObuHeader()).ValidateAndWriteObu(wb));
  return Probe(wb.bit_buffer());
}

std::vector<ProbeMismatch> CompareProbeReports(const ProbeReport& expected,
                                               const ProbeReport& actual) {
  Comparer c;
  c.Value("primary_profile", expected.primary_profile, actual.primary_profile);
  c.Value("additional_profile", expected.additional_profile,
          actual.additional_profile);
  c.ListById(
      "codec_config", expected.codec_configs, actual.codec_configs,
      [&c](std::string_view p, const CodecConfigReport& e,
           const CodecConfigReport& a) { CompareCodecConfig(c, p, e, a); });
  c.ListById(
      "audio_element", expected.audio_elements, actual.audio_elements,
      [&c](std::string_view p, const AudioElementReport& e,
           const AudioElementReport& a) { CompareAudioElement(c, p, e, a); });
  c.ListById("mix_presentation", expected.mix_presentations,
             actual.mix_presentations,
             [&c](std::string_view p, const MixPresentationReport& e,
                  const MixPresentationReport& a) {
               CompareMixPresentation(c, p, e, a);
             });
  return c.TakeMismatches();
}

std::vector<ProbeMismatch> CompareParameterBlocks(
    const iamf_tools_cli_proto::UserMetadata& user_metadata,
    const TemporalUnitScanReport& scan) {
  if (scan.parameter_blocks.empty() && scan.parameter_block_count > 0) {
    // A counts scan: the blocks were counted and their contents not kept.
    return {};
  }
  // Signatures by kind and `parameter_id`.
  using Signatures =
      std::map<std::pair<std::string, uint32_t>, std::set<std::string>>;
  Signatures expected;
  for (const auto& block : user_metadata.parameter_block_metadata()) {
    for (const auto& subblock : block.subblocks()) {
      if (subblock.has_mix_gain_parameter_data()) {
        expected[{"mix_gain.animation_type_raw", block.parameter_id()}].insert(
            RawAnimationType(subblock.mix_gain_parameter_data()));
      } else if (subblock.has_demixing_info_parameter_data()) {
        expected[{"demixing.dmixp_mode_raw", block.parameter_id()}].insert(
            RawDMixPMode(subblock.demixing_info_parameter_data()));
      } else if (subblock.has_recon_gain_info_parameter_data()) {
        // `Probe` reports the layers that hold recon gains.
        int num_layers = 0;
        for (const auto& layer : subblock.recon_gain_info_parameter_data()
                                     .recon_gains_for_layer()) {
          if (!layer.recon_gain().empty()) {
            ++num_layers;
          }
        }
        expected[{"recon_gain.layer_counts", block.parameter_id()}].insert(
            absl::StrCat(num_layers));
      }
    }
  }
  Signatures actual;
  for (const auto& block : scan.parameter_blocks) {
    for (const auto& subblock : block.subblocks) {
      if (subblock.mix_gain.has_value()) {
        actual[{"mix_gain.animation_type_raw", block.parameter_id}].insert(
            absl::StrCat(subblock.mix_gain->animation_type_raw));
      }
      if (subblock.demixing.has_value()) {
        actual[{"demixing.dmixp_mode_raw", block.parameter_id}].insert(
            absl::StrCat(subblock.demixing->dmixp_mode_raw));
      }
      if (subblock.recon_gain.has_value()) {
        actual[{"recon_gain.layer_counts", block.parameter_id}].insert(
            absl::StrCat(subblock.recon_gain->layers.size()));
      }
    }
  }

  std::vector<ProbeMismatch> mismatches;
  const auto path = [](const std::pair<std::string, uint32_t>& key) {
    return absl::StrCat("parameter_block[", key.second, "].", key.first);
  };
  for (const auto& [key, values] : expected) {
    const auto it = actual.find(key);
    const std::string actual_values =
        it == actual.end() ? "<absent>" : absl::StrJoin(it->second, ",");
    const std::string expected_values = absl::StrJoin(values, ",");
    if (expected_values != actual_values) {
      mismatches.push_back({path(key), expected_values, actual_values});
    }
  }
  return mismatches;
}

absl::StatusOr<std::vector<ProbeMismatch>> VerifyProbeReport(
    const iamf_tools_cli_proto::UserMetadata& user_metadata,
    const ProbeReport& report) {
  const auto expected = ProbeReportFromUserMetadata(user_metadata);
  if (!expected.ok()) {
    return expected.status();
  }
  auto mismatches = CompareProbeReports(*expected, report);
  if (report.temporal_unit_scan.has_value()) {
    auto block_mismatches =
        CompareParameterBlocks(user_metadata, *report.temporal_unit_scan);
    mismatches.insert(mismatches.end(), block_mismatches.begin(),
                      block_mismatches.end());
  }
  return mismatches;
}

}  // namespace iamf_tools
