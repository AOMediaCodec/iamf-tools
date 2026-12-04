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

#include "iamf/cli/ambisonics_mixer.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <variant>
#include <vector>

#include "absl/algorithm/container.h"
#include "absl/log/absl_check.h"
#include "absl/status/status.h"
#include "absl/types/span.h"
#include "iamf/cli/channel_label.h"
#include "iamf/cli/sample_processor_base.h"
#include "iamf/obu/ambisonics_config.h"
#include "iamf/obu/codec_config.h"
#include "iamf/obu/types.h"

namespace iamf_tools {

namespace {

using absl::MakeConstSpan;

constexpr std::array<int16_t, 256> kThirdOrderDemixingMatrixFromLibopus = {
    7921,   250,    13870,  79,     55,     305,    17870,  96,     -79,
    -1066,  -2145,  -125,   21953,  -39,    3075,   -1383,  7921,   250,
    -6179,  12417,  297,    -88,    -3614,  -12425, 12325,  -1582,  -1720,
    541,    6901,   584,    -15916, 13858,  7921,   13629,  -1356,  -2204,
    -4607,  -2835,  -8740,  521,    -14612, -16537, -2451,  -11245, 3890,
    1960,   3349,   7935,   7921,   7310,   -6179,  -10040, -11670, -7182,
    -3614,  10139,  3975,   13805,  15531,  778,    6901,   -170,   -3879,
    1989,   7921,   -10469, -985,   9047,   -15265, 1780,   -8720,  -1647,
    -2127,  -8722,  3287,   9619,   3630,   -11187, 3144,   -13094, 8956,
    7186,   7913,   -10663, -11406, 8464,   -1724,  -12559, 4619,   9446,
    -13537, 1416,   -8327,  -3638,  4761,   1426,   7921,   -6757,  8521,
    -8612,  9297,   -9407,  1384,   -11735, 2216,   -5763,  16009,  -3560,
    -8020,  -10250, 3129,   4208,   8956,   -14164, -2740,  -4453,  9388,
    5778,   -8827,  1816,   -13455, 9057,   -3357,  9159,   5937,   2879,
    4812,   11742,  7921,   -10469, 8521,   3197,   -5289,  -14429, 1384,
    4241,   -7960,  5534,   -8462,  -8785,  -8020,  6369,   -13945, -4505,
    7921,   -3409,  -11528, -6922,  3735,   6253,   9435,   12950,  3111,
    -5068,  -8520,  -5460,  -3480,  -17764, -6385,  1586,   8956,   -208,
    7913,   12857,  -398,   -245,   -1724,  15143,  12299,  -1020,  204,
    -920,   -8327,  3793,   14348,  9498,   7921,   -6757,  -11528, 3726,
    -4209,  12538,  9435,   -7043,  -2432,  2821,   8934,   -14642, -3480,
    11445,  5793,   -4499,  8956,   7186,   -13085, 2259,   2416,   -13996,
    12275,  -4400,  -3463,  -1776,  -4287,  15904,  -6263,  5000,   6144,
    -2303,  7921,   -3409,  -985,   -13410, 7265,   517,    -8720,  2370,
    13592,  -10449, -4085,  1487,   3630,   14679,  -2000,  -11761, 7921,
    9916,   -1356,  9606,   15304,  -2027,  -8740,  -2050,  -720,   11875,
    -2298,  -8101,  3890,   -8041,  3456,   -13979, 7921,   9916,   9186,
    3117,   5086,   14576,  2640,   4582,   -7290,  -2606,  9637,   10594,
    -8593,  3331,   -13813, -3379,
};

constexpr std::array<int16_t, 256> kThirdOrderMixingMatrixFromLibopus = {
    7921,   7921,   7921,   7921,   7921,   8956,   7921,   8956,   7921,
    7921,   8956,   7921,   8956,   7921,   7921,   7921,   250,    250,
    13629,  7310,   -10469, 7186,   -6757,  -14164, -10469, -3409,  -208,
    -6757,  7186,   -3409,  9916,   9916,   13870,  -6179,  -1356,  -6179,
    -985,   7913,   8521,   -2740,  8521,   -11528, 7913,   -11528, -13085,
    -985,   -1356,  9186,   79,     12417,  -2204,  -10040, 9047,   -10663,
    -8612,  -4453,  3197,   -6922,  12857,  3726,   2259,   -13410, 9606,
    3117,   55,     297,    -4607,  -11670, -15265, -11406, 9297,   9388,
    -5289,  3735,   -398,   -4209,  2416,   7265,   15304,  5086,   305,
    -88,    -2835,  -7182,  1780,   8464,   -9407,  5778,   -14429, 6253,
    -245,   12538,  -13996, 517,    -2027,  14576,  17870,  -3614,  -8740,
    -3614,  -8720,  -1724,  1384,   -8827,  1384,   9435,   -1724,  9435,
    12275,  -8720,  -8740,  2640,   96,     -12425, 521,    10139,  -1647,
    -12559, -11735, 1816,   4241,   12950,  15143,  -7043,  -4400,  2370,
    -2050,  4582,   -79,    12325,  -14612, 3975,   -2127,  4619,   2216,
    -13455, -7960,  3111,   12299,  -2432,  -3463,  13592,  -720,   -7290,
    -1066,  -1582,  -16537, 13805,  -8722,  9446,   -5763,  9057,   5534,
    -5068,  -1020,  2821,   -1776,  -10449, 11875,  -2606,  -2145,  -1720,
    -2451,  15531,  3287,   -13537, 16009,  -3357,  -8462,  -8520,  204,
    8934,   -4287,  -4085,  -2298,  9637,   -125,   541,    -11245, 778,
    9619,   1416,   -3560,  9159,   -8785,  -5460,  -920,   -14642, 15904,
    1487,   -8101,  10594,  21953,  6901,   3890,   6901,   3630,   -8327,
    -8020,  5937,   -8020,  -3480,  -8327,  -3480,  -6263,  3630,   3890,
    -8593,  -39,    584,    1960,   -170,   -11187, -3638,  -10250, 2879,
    6369,   -17764, 3793,   11445,  5000,   14679,  -8041,  3331,   3075,
    -15916, 3349,   -3879,  3144,   4761,   3129,   4812,   -13945, -6385,
    14348,  5793,   6144,   -2000,  3456,   -13813, -1383,  13858,  7935,
    1989,   -13094, 1426,   4208,   11742,  -4505,  1586,   9498,   -4499,
    -2303,  -11761, -13979, -3379,
};

AmbisonicsConfig CreateMonoConfig(AmbisonicsMixer::Preset preset) {
  constexpr std::array<uint8_t, 25> kMonoAmbisonicsChannelMapping = {
      0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12,
      13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24};
  constexpr uint8_t kNone =
      AmbisonicsMonoConfig::kInactiveAmbisonicsChannelNumber;
  // Horizontal-only Ambisonics includes only the first and last ACN introduced
  // in each order.
  // clang-format off
  constexpr std::array<uint8_t, 25> kHorizontalMonoAmbisonicsChannelMapping = {
                                  0,                              // Order 0.
                           1, kNone,     2,                       // Order 1.
                    3, kNone, kNone, kNone,     4,                // Order 2.
             5, kNone, kNone, kNone, kNone, kNone,     6,         // Order 3.
      7, kNone, kNone, kNone, kNone, kNone, kNone, kNone,     8,  // Order 4.
  };
  // clang-format on

  absl::Span<const uint8_t> channel_mapping;
  switch (preset) {
    using enum AmbisonicsMixer::Preset;
    case kBestPracticeForOrder0:
      channel_mapping = MakeConstSpan(kMonoAmbisonicsChannelMapping).first(1);
      break;
    case kBestPracticeForOrder1:
      channel_mapping = MakeConstSpan(kMonoAmbisonicsChannelMapping).first(4);
      break;
    case kBestPracticeForOrder2:
      channel_mapping = MakeConstSpan(kMonoAmbisonicsChannelMapping).first(9);
      break;
    case kBestPracticeForOrder3:
      channel_mapping = MakeConstSpan(kMonoAmbisonicsChannelMapping).first(16);
      break;
    case kBestPracticeForOrder4:
      channel_mapping = MakeConstSpan(kMonoAmbisonicsChannelMapping).first(25);
      break;
    case kBestPracticeForHorizontalOrder1:
      channel_mapping =
          MakeConstSpan(kHorizontalMonoAmbisonicsChannelMapping).first(4);
      break;
    case kBestPracticeForHorizontalOrder2:
      channel_mapping =
          MakeConstSpan(kHorizontalMonoAmbisonicsChannelMapping).first(9);
      break;
    case kBestPracticeForHorizontalOrder3:
      channel_mapping =
          MakeConstSpan(kHorizontalMonoAmbisonicsChannelMapping).first(16);
      break;
    case kBestPracticeForHorizontalOrder4:
      channel_mapping =
          MakeConstSpan(kHorizontalMonoAmbisonicsChannelMapping).first(25);
      break;
  }

  // Substreams only include active channels.
  const uint8_t substream_count =
      channel_mapping.size() - absl::c_count(channel_mapping, kNone);
  auto mono_config =
      AmbisonicsMonoConfig::Create(substream_count, channel_mapping);
  // All options are hard-coded to be valid.
  ABSL_CHECK(mono_config.ok());
  return AmbisonicsConfig{.ambisonics_config = *mono_config};
}

AmbisonicsConfig CreateProjectConfigForThirdOrder() {
  auto projection_config = AmbisonicsProjectionConfig::Create(
      /*output_channel_count=*/16, /*substream_count=*/8,
      /*coupled_substream_count=*/8,
      MakeConstSpan(kThirdOrderDemixingMatrixFromLibopus));
  ABSL_CHECK_OK(projection_config);

  return AmbisonicsConfig{.ambisonics_config = *projection_config};
}

struct AmbisonicsConfigAndMixingMatrix {
  AmbisonicsConfig config;
  std::optional<absl::Span<const int16_t>> mixing_matrix;
};

AmbisonicsConfigAndMixingMatrix MakeAmbisonicsConfig(
    CodecConfig::CodecId codec_id, AmbisonicsMixer::Preset preset) {
  if (codec_id == CodecConfig::CodecId::kCodecIdOpus &&
      preset == AmbisonicsMixer::Preset::kBestPracticeForOrder3) {
    return {.config = CreateProjectConfigForThirdOrder(),
            .mixing_matrix = kThirdOrderMixingMatrixFromLibopus};
  }

  return {.config = CreateMonoConfig(preset), .mixing_matrix = std::nullopt};
}

double Q15ToSignedDouble(const int16_t input) {
  return static_cast<double>(input) / 32768.0;
}

// This function assumes it is called from
// `SampleProcessorBase::PushFrameDerived()`, which validates that the input
// spans are well-formed and consistent.
void ApplyMixingMatrix(
    absl::Span<const double> mixing_matrix,
    absl::Span<const absl::Span<const InternalSampleType>> channel_time_samples,
    std::vector<std::vector<InternalSampleType>>& output_channel_time_samples) {
  const size_t num_channels = channel_time_samples.size();
  // All mixing matrices are statically configured to agree with the number of
  // channels.
  ABSL_CHECK_EQ(mixing_matrix.size(), num_channels * num_channels);

  const auto num_ticks = channel_time_samples[0].size();
  // Initialize output samples to 0.
  for (auto& output_channel : output_channel_time_samples) {
    output_channel.assign(num_ticks, 0.0);
  }

  // Apply mixing matrix (column-major)
  for (size_t out_channel = 0; out_channel < num_channels; ++out_channel) {
    for (size_t in_channel = 0; in_channel < num_channels; ++in_channel) {
      const double mixing_value =
          mixing_matrix[in_channel * num_channels + out_channel];
      for (size_t t = 0; t < num_ticks; ++t) {
        output_channel_time_samples[out_channel][t] +=
            mixing_value * channel_time_samples[in_channel][t];
      }
    }
  }
}

std::vector<ChannelLabel::Label> GetInputLabelsFromConfig(
    const AmbisonicsConfig& config) {
  const auto* mono_config =
      std::get_if<AmbisonicsMonoConfig>(&config.ambisonics_config);
  std::vector<ChannelLabel::Label> ordered_labels;
  for (size_t i = 0; i < config.GetOutputChannelCount(); ++i) {
    if (mono_config != nullptr &&
        mono_config->GetChannelMappingView()[i] ==
            AmbisonicsMonoConfig::kInactiveAmbisonicsChannelNumber) {
      continue;
    }
    const auto label = ChannelLabel::AmbisonicsChannelNumberToLabel(i);
    ABSL_CHECK_OK(label);
    ordered_labels.push_back(*label);
  }
  return ordered_labels;
}

}  // namespace

AmbisonicsMixer AmbisonicsMixer::MakeFromPreset(
    CodecConfig::CodecId codec_id, Preset preset,
    size_t max_input_samples_per_frame) {
  auto config = MakeAmbisonicsConfig(codec_id, preset);
  return AmbisonicsMixer(config.config, config.mixing_matrix,
                         max_input_samples_per_frame);
}

AmbisonicsMixer AmbisonicsMixer::MakeFromAmbisonicsConfig(
    const AmbisonicsConfig& config, size_t max_input_samples_per_frame) {
  return AmbisonicsMixer(config, std::nullopt, max_input_samples_per_frame);
}

AmbisonicsConfig AmbisonicsMixer::GetAmbisonicsConfig() const {
  return ambisonics_config_;
}

std::vector<ChannelLabel::Label> AmbisonicsMixer::GetInputLabels() const {
  return GetInputLabelsFromConfig(ambisonics_config_);
}

absl::Status AmbisonicsMixer::PushFrameDerived(
    absl::Span<const absl::Span<const InternalSampleType>>
        channel_time_samples) {
  if (mixing_matrix_.empty()) {
    // For mono mixing and user-supplied configurations, we just copy the input
    // samples to the output.
    for (size_t c = 0; c < num_channels_; ++c) {
      output_channel_time_samples_[c].assign(channel_time_samples[c].begin(),
                                             channel_time_samples[c].end());
    }
  } else {
    // For some special cases (e.g. 3OA Opus), we apply a mixing matrix.
    ApplyMixingMatrix(mixing_matrix_, channel_time_samples,
                      output_channel_time_samples_);
  }
  return absl::OkStatus();
}

AmbisonicsMixer::AmbisonicsMixer(
    AmbisonicsConfig config,
    std::optional<absl::Span<const int16_t>> mixing_matrix,
    size_t max_input_samples_per_frame)
    : SampleProcessorBase(max_input_samples_per_frame,
                          GetInputLabelsFromConfig(config).size(),
                          max_input_samples_per_frame),
      ambisonics_config_(config) {
  if (mixing_matrix.has_value()) {
    // Pre-compute the mixing matrix in floating point, for simpler calculations
    // when it is used.
    mixing_matrix_.reserve(mixing_matrix->size());
    for (int16_t val : *mixing_matrix) {
      mixing_matrix_.push_back(Q15ToSignedDouble(val));
    }
  }
}

}  // namespace iamf_tools
