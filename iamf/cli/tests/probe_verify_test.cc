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

#include <cstdint>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/strings/str_cat.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "iamf/cli/probe.h"
#include "iamf/cli/proto/user_metadata.pb.h"
#include "iamf/cli/tests/cli_test_utils.h"
#include "iamf/cli/tests/portable/get_test_path.h"
#include "iamf/obu/animated_parameter_data.h"
#include "iamf/obu/demixing_info_parameter_data.h"
#include "src/google/protobuf/text_format.h"

namespace iamf_tools {
namespace {

using ::absl_testing::IsOk;
using ::absl_testing::IsOkAndHolds;
using ::absl_testing::StatusIs;
using ::testing::ElementsAre;
using ::testing::IsEmpty;

using iamf_tools_cli_proto::UserMetadata;

// A stereo LPCM test vector: one codec config, one audio element and one mix
// presentation with one layout.
UserMetadata StereoLpcmMetadata() {
  UserMetadata user_metadata;
  ParseUserMetadataAssertSuccess(
      GetRunfilesFile("iamf/cli/testdata/", "test_000005.textproto"),
      user_metadata);
  return user_metadata;
}

ProbeReport ReportOf(const UserMetadata& user_metadata) {
  auto report = ProbeReportFromUserMetadata(user_metadata);
  EXPECT_THAT(report, IsOk());
  return report.ok() ? *report : ProbeReport();
}

TEST(ProbeReportFromUserMetadata, ReportsTheDescriptorsOfTheMetadata) {
  const UserMetadata user_metadata = StereoLpcmMetadata();

  const auto report = ProbeReportFromUserMetadata(user_metadata);

  ASSERT_THAT(report, IsOk());
  EXPECT_EQ(report->primary_profile, "simple");
  ASSERT_EQ(report->codec_configs.size(), 1u);
  EXPECT_EQ(report->codec_configs[0].id,
            user_metadata.codec_config_metadata(0).codec_config_id());
  EXPECT_EQ(report->codec_configs[0].codec_id, "LPCM");
  ASSERT_EQ(report->audio_elements.size(), 1u);
  EXPECT_EQ(report->audio_elements[0].id,
            user_metadata.audio_element_metadata(0).audio_element_id());
  ASSERT_EQ(report->mix_presentations.size(), 1u);
  EXPECT_FALSE(report->temporal_unit_scan.has_value());
}

TEST(ProbeReportFromUserMetadata, FailsWithoutAnIaSequenceHeader) {
  UserMetadata user_metadata = StereoLpcmMetadata();
  user_metadata.clear_ia_sequence_header_metadata();

  EXPECT_THAT(ProbeReportFromUserMetadata(user_metadata),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(ProbeReportFromUserMetadata, FailsWhenACodecConfigIsInvalid) {
  UserMetadata user_metadata = StereoLpcmMetadata();
  user_metadata.mutable_codec_config_metadata(0)
      ->mutable_codec_config()
      ->mutable_decoder_config_lpcm()
      ->set_sample_size(7);

  EXPECT_THAT(ProbeReportFromUserMetadata(user_metadata),
              ::testing::Not(IsOk()));
}

TEST(VerifyProbeReport, FailsWhenTheMetadataCannotBeConverted) {
  EXPECT_THAT(VerifyProbeReport(UserMetadata(), ProbeReport()),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(VerifyProbeReport, HasNoMismatchForTheReportOfTheSameMetadata) {
  const UserMetadata user_metadata = StereoLpcmMetadata();

  EXPECT_THAT(VerifyProbeReport(user_metadata, ReportOf(user_metadata)),
              IsOkAndHolds(IsEmpty()));
}

TEST(VerifyProbeReport, ReportsAChangedMetadataField) {
  const UserMetadata user_metadata = StereoLpcmMetadata();
  const ProbeReport report = ReportOf(user_metadata);
  UserMetadata changed = user_metadata;
  changed.mutable_codec_config_metadata(0)
      ->mutable_codec_config()
      ->mutable_decoder_config_lpcm()
      ->set_sample_size(24);
  const std::string prefix =
      absl::StrCat("codec_config[", report.codec_configs[0].id, "].");

  EXPECT_THAT(VerifyProbeReport(changed, report),
              IsOkAndHolds(ElementsAre(
                  ProbeMismatch{prefix + "bit_depth", "24", "16"},
                  ProbeMismatch{prefix + "lpcm.sample_size", "24", "16"})));
}

TEST(CompareProbeReports, ReportsTheProfiles) {
  const ProbeReport expected = ReportOf(StereoLpcmMetadata());
  ProbeReport actual = expected;
  actual.primary_profile = "base";
  actual.additional_profile = "base_enhanced";

  EXPECT_THAT(CompareProbeReports(expected, actual),
              ElementsAre(ProbeMismatch{"primary_profile", "simple", "base"},
                          ProbeMismatch{"additional_profile", "simple",
                                        "base_enhanced"}));
}

TEST(CompareProbeReports, ReportsACodecThatDiffers) {
  const ProbeReport expected = ReportOf(StereoLpcmMetadata());
  ProbeReport actual = expected;
  actual.codec_configs[0].codec_id = "Opus";
  actual.codec_configs[0].lpcm.reset();
  const std::string prefix =
      absl::StrCat("codec_config[", expected.codec_configs[0].id, "].");

  EXPECT_THAT(
      CompareProbeReports(expected, actual),
      ElementsAre(ProbeMismatch{prefix + "codec_id", "LPCM", "Opus"},
                  ProbeMismatch{prefix + "lpcm", "<present>", "<absent>"}));
}

TEST(CompareProbeReports, MatchesDescriptorsById) {
  const ProbeReport expected = ReportOf(StereoLpcmMetadata());
  ProbeReport actual = expected;
  const uint32_t id = expected.audio_elements[0].id;
  actual.audio_elements[0].id = id + 1;

  EXPECT_THAT(
      CompareProbeReports(expected, actual),
      ElementsAre(ProbeMismatch{absl::StrCat("audio_element[", id, "]"),
                                "<present>", "<absent>"},
                  ProbeMismatch{absl::StrCat("audio_element[", id + 1, "]"),
                                "<absent>", "<present>"}));
}

TEST(CompareProbeReports, ReportsAudioElementFields) {
  const ProbeReport expected = ReportOf(StereoLpcmMetadata());
  ASSERT_FALSE(expected.audio_elements[0].scalable_layers.empty());
  ProbeReport actual = expected;
  actual.audio_elements[0].substream_ids = {7, 8};
  actual.audio_elements[0].scalable_layers[0].loudspeaker_layout = "5.1";
  const std::string prefix =
      absl::StrCat("audio_element[", expected.audio_elements[0].id, "].");

  EXPECT_THAT(
      CompareProbeReports(expected, actual),
      ElementsAre(
          ProbeMismatch{
              prefix + "substream_ids",
              absl::StrCat("[", expected.audio_elements[0].substream_ids[0],
                           "]"),
              "[7, 8]"},
          ProbeMismatch{prefix + "scalable_layers[0].loudspeaker_layout",
                        "Stereo", "5.1"}));
}

TEST(CompareProbeReports, ReportsMixPresentationFields) {
  const ProbeReport expected = ReportOf(StereoLpcmMetadata());
  ProbeReport actual = expected;
  auto& sub_mix = actual.mix_presentations[0].sub_mixes[0];
  sub_mix.audio_elements[0].element_mix_gain.default_mix_gain_q7_8 = 256;
  sub_mix.audio_elements[0].rendering_config.headphones_rendering_mode =
      "binaural_world_locked";
  sub_mix.output_mix_gain.param_definition.parameter_rate = 1;
  sub_mix.layouts[0].loudness_layout.sound_system = "5.1";
  const std::string prefix = absl::StrCat(
      "mix_presentation[", expected.mix_presentations[0].id, "].sub_mixes[0].");
  const auto& expected_sub_mix = expected.mix_presentations[0].sub_mixes[0];

  EXPECT_THAT(
      CompareProbeReports(expected, actual),
      ElementsAre(
          ProbeMismatch{prefix + "audio_elements[0].rendering_config."
                                 "headphones_rendering_mode",
                        expected_sub_mix.audio_elements[0]
                            .rendering_config.headphones_rendering_mode,
                        "binaural_world_locked"},
          ProbeMismatch{
              prefix +
                  "audio_elements[0].element_mix_gain.default_mix_gain_q7_8",
              absl::StrCat(expected_sub_mix.audio_elements[0]
                               .element_mix_gain.default_mix_gain_q7_8),
              "256"},
          ProbeMismatch{prefix + "output_mix_gain.parameter_rate",
                        absl::StrCat(expected_sub_mix.output_mix_gain
                                         .param_definition.parameter_rate),
                        "1"},
          ProbeMismatch{
              prefix + "layouts[0].loudness_layout.sound_system",
              *expected_sub_mix.layouts[0].loudness_layout.sound_system,
              "5.1"}));
}

TEST(CompareProbeReports, ReportsAListOfADifferentLength) {
  const ProbeReport expected = ReportOf(StereoLpcmMetadata());
  ProbeReport actual = expected;
  actual.mix_presentations[0].sub_mixes[0].layouts.clear();

  EXPECT_THAT(
      CompareProbeReports(expected, actual),
      ElementsAre(ProbeMismatch{
          absl::StrCat("mix_presentation[", expected.mix_presentations[0].id,
                       "].sub_mixes[0].layouts.size"),
          absl::StrCat(
              expected.mix_presentations[0].sub_mixes[0].layouts.size()),
          "0"}));
}

TEST(CompareProbeReports, ReportsOpusPreSkipAndFlacStreamInfo) {
  ProbeReport expected = ReportOf(StereoLpcmMetadata());
  expected.codec_configs[0].opus = OpusDecoderConfigReport{.pre_skip = 312};
  expected.codec_configs[0].flac = FlacDecoderConfigReport{
      .metadata_blocks = {FlacMetaBlockReport{.is_stream_info = true,
                                              .total_samples_in_stream = 0}}};
  ProbeReport actual = expected;
  actual.codec_configs[0].opus->pre_skip = 0;
  actual.codec_configs[0].flac->metadata_blocks[0].total_samples_in_stream =
      480000;
  const std::string prefix =
      absl::StrCat("codec_config[", expected.codec_configs[0].id, "].");

  EXPECT_THAT(
      CompareProbeReports(expected, actual),
      ElementsAre(
          ProbeMismatch{prefix + "opus.pre_skip", "312", "0"},
          ProbeMismatch{
              prefix + "flac.metadata_blocks[0].total_samples_in_stream", "0",
              "480000"}));
}

TEST(CompareProbeReports, ReportsADuplicateMixPresentation) {
  const ProbeReport expected = ReportOf(StereoLpcmMetadata());
  ProbeReport actual = expected;
  actual.mix_presentations.push_back(actual.mix_presentations[0]);

  EXPECT_THAT(CompareProbeReports(expected, actual),
              ElementsAre(ProbeMismatch{
                  absl::StrCat("mix_presentation[",
                               expected.mix_presentations[0].id, "].count"),
                  "1", "2"}));
}

TEST(CompareProbeReports, ComparesMixPresentationsWithTheSameIdInListOrder) {
  ProbeReport expected = ReportOf(StereoLpcmMetadata());
  expected.mix_presentations.push_back(expected.mix_presentations[0]);
  expected.mix_presentations[0].annotations = {{"en-us", "a"}, {"en-gb", "b"}};
  expected.mix_presentations[1].annotations = {{"en-us", "c"}};
  ProbeReport actual = expected;

  EXPECT_THAT(CompareProbeReports(expected, actual), IsEmpty());

  actual.mix_presentations[0].annotations[1].second = "d";
  EXPECT_THAT(
      CompareProbeReports(expected, actual),
      ElementsAre(ProbeMismatch{
          absl::StrCat("mix_presentation[", expected.mix_presentations[0].id,
                       "].annotations[1].second"),
          "b", "d"}));
}

TEST(CompareProbeReports, IgnoresFieldsThatAnEncoderSets) {
  ProbeReport expected = ReportOf(StereoLpcmMetadata());
  expected.mix_presentations[0].tags = {{"iamf_encoder", "version 1"}};
  ProbeReport actual = expected;
  actual.descriptor_bytes_consumed += 1;
  auto& loudness = actual.mix_presentations[0].sub_mixes[0].layouts[0].loudness;
  loudness.integrated_loudness = -23.0f;
  loudness.digital_peak = -1.0f;
  loudness.true_peak = -0.5f;
  actual.mix_presentations[0].tags[0].tag_value = "version 2";

  EXPECT_THAT(CompareProbeReports(expected, actual), IsEmpty());
}

UserMetadata MetadataWithMixGainBlock() {
  UserMetadata user_metadata;
  EXPECT_TRUE(google::protobuf::TextFormat::ParseFromString(
      R"pb(
        parameter_block_metadata {
          parameter_id: 100
          subblocks {
            mix_gain_parameter_data {
              param_data { linear { start_point_value: 0 end_point_value: 1 } }
            }
          }
        }
      )pb",
      &user_metadata));
  return user_metadata;
}

TemporalUnitScanReport ScanWithMixGainBlock(uint32_t parameter_id,
                                            AnimationType animation_type) {
  TemporalUnitScanReport scan;
  scan.parameter_block_count = 1;
  ParameterBlockReport block;
  block.parameter_id = parameter_id;
  block.subblocks.emplace_back().mix_gain = MixGainAnimationReport{
      .animation_type_raw = static_cast<uint32_t>(animation_type)};
  scan.parameter_blocks.push_back(block);
  return scan;
}

TEST(CompareParameterBlocks, ReadsTheAnimationTypeFromTheParamDataOneof) {
  EXPECT_THAT(
      CompareParameterBlocks(MetadataWithMixGainBlock(),
                             ScanWithMixGainBlock(100, AnimationType::kLinear)),
      IsEmpty());
}

TEST(CompareParameterBlocks, ReportsAnAnimationTypeThatDiffers) {
  EXPECT_THAT(
      CompareParameterBlocks(MetadataWithMixGainBlock(),
                             ScanWithMixGainBlock(100, AnimationType::kStep)),
      ElementsAre(ProbeMismatch{
          "parameter_block[100].mix_gain.animation_type_raw", "1", "0"}));
}

TEST(CompareParameterBlocks, ComparesDMixPModes) {
  UserMetadata user_metadata;
  ASSERT_TRUE(google::protobuf::TextFormat::ParseFromString(
      R"pb(
        parameter_block_metadata {
          parameter_id: 100
          subblocks {
            demixing_info_parameter_data { dmixp_mode: DMIXP_MODE_1_N }
          }
        }
      )pb",
      &user_metadata));
  TemporalUnitScanReport scan;
  scan.parameter_block_count = 1;
  ParameterBlockReport block;
  block.parameter_id = 100;
  auto& demixing = block.subblocks.emplace_back().demixing.emplace();
  demixing.dmixp_mode_raw = DemixingInfoParameterData::kDMixPMode1_n;
  scan.parameter_blocks.push_back(block);

  EXPECT_THAT(CompareParameterBlocks(user_metadata, scan), IsEmpty());

  scan.parameter_blocks[0].subblocks[0].demixing->dmixp_mode_raw =
      DemixingInfoParameterData::kDMixPMode2;
  EXPECT_THAT(CompareParameterBlocks(user_metadata, scan),
              ElementsAre(ProbeMismatch{
                  "parameter_block[100].demixing.dmixp_mode_raw", "4", "1"}));
}

TEST(CompareParameterBlocks, ReportsAParameterIdThatTheScanDoesNotHave) {
  EXPECT_THAT(
      CompareParameterBlocks(MetadataWithMixGainBlock(),
                             ScanWithMixGainBlock(101, AnimationType::kLinear)),
      ElementsAre(
          ProbeMismatch{"parameter_block[100].mix_gain.animation_type_raw", "1",
                        "<absent>"}));
}

TEST(CompareParameterBlocks, IgnoresAParameterIdThatTheMetadataDoesNotList) {
  EXPECT_THAT(
      CompareParameterBlocks(UserMetadata(),
                             ScanWithMixGainBlock(100, AnimationType::kStep)),
      IsEmpty());
}

TEST(CompareParameterBlocks, ComparesNothingAfterACountsScan) {
  TemporalUnitScanReport counts_scan;
  counts_scan.parameter_block_count = 4;

  EXPECT_THAT(CompareParameterBlocks(MetadataWithMixGainBlock(), counts_scan),
              IsEmpty());
}

}  // namespace
}  // namespace iamf_tools
