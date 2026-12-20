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

#include <algorithm>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/status_matchers.h"
#include "absl/strings/str_cat.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "iamf/cli/encoder_main_lib.h"
#include "iamf/cli/probe.h"
#include "iamf/cli/probe_verify.h"
#include "iamf/cli/proto/encoder_control_metadata.pb.h"
#include "iamf/cli/proto/output_audio_format.pb.h"
#include "iamf/cli/proto/test_vector_metadata.pb.h"
#include "iamf/cli/proto/user_metadata.pb.h"
#include "iamf/cli/tests/cli_test_utils.h"
#include "iamf/cli/tests/portable/get_test_path.h"

// Encodes each test vector that is valid to encode and to decode, probes the
// IAMF file, and verifies the report against the metadata of the test vector.

namespace iamf_tools {
namespace {

using ::absl_testing::IsOk;
using ::testing::IsEmpty;
using ::testing::SizeIs;

constexpr std::string_view kTestdataPath = "iamf/cli/testdata/";

std::vector<std::string> ListTestVectors() {
  std::vector<std::string> filenames;
  for (const auto& entry :
       std::filesystem::directory_iterator(GetRunfilesPath(kTestdataPath))) {
    const std::string filename = entry.path().filename().string();
    if (filename.starts_with("test_") && filename.ends_with(".textproto")) {
      filenames.push_back(filename);
    }
  }
  std::sort(filenames.begin(), filenames.end());
  return filenames;
}

class ProbeRoundTrip : public ::testing::TestWithParam<std::string> {};

TEST_P(ProbeRoundTrip, ReportOfTheEncodedFileMatchesTheMetadata) {
  iamf_tools_cli_proto::UserMetadata user_metadata;
  ParseUserMetadataAssertSuccess(GetRunfilesFile(kTestdataPath, GetParam()),
                                 user_metadata);
  const auto& test_vector_metadata = user_metadata.test_vector_metadata();
  if (!test_vector_metadata.is_valid() ||
      !test_vector_metadata.is_valid_to_decode()) {
    GTEST_SKIP() << GetParam() << " is not valid to encode and decode.";
  }
  user_metadata.mutable_test_vector_metadata()->set_validate_user_loudness(
      false);
  user_metadata.mutable_encoder_control_metadata()
      ->set_output_rendered_file_format(
          iamf_tools_cli_proto::OUTPUT_FORMAT_NONE);
  const std::string output_directory =
      GetAndCreateOutputDirectory(absl::StrCat("_", GetParam()));
  ASSERT_THAT(
      TestMain(user_metadata, GetRunfilesPath(kTestdataPath), output_directory),
      IsOk());
  const std::string iamf_filename =
      (std::filesystem::path(output_directory) /
       absl::StrCat(test_vector_metadata.file_name_prefix(), ".iamf"))
          .string();

  const auto report =
      ProbeFile(iamf_filename, {.scan_mode = ScanMode::kScanFull});
  ASSERT_THAT(report, IsOk());
  // `VerifyProbeReport` probes both sides. Compare the counts to the metadata
  // directly, so that an OBU that `Probe` leaves out is found.
  EXPECT_THAT(report->codec_configs,
              SizeIs(user_metadata.codec_config_metadata_size()));
  EXPECT_THAT(report->audio_elements,
              SizeIs(user_metadata.audio_element_metadata_size()));
  EXPECT_THAT(report->mix_presentations,
              SizeIs(user_metadata.mix_presentation_metadata_size()));
  ASSERT_TRUE(report->temporal_unit_scan.has_value());
  EXPECT_EQ(report->temporal_unit_scan->audio_frame_parse_errors, 0);
  if (user_metadata.arbitrary_obu_metadata().empty()) {
    // Arbitrary OBUs can hold a parameter block whose ID is not declared.
    EXPECT_EQ(report->temporal_unit_scan->parameter_block_parse_errors, 0);
  }
  EXPECT_EQ(report->temporal_unit_scan->stopped_reason, "eof");
  const auto mismatches = VerifyProbeReport(user_metadata, *report);

  ASSERT_THAT(mismatches, IsOk());
  EXPECT_THAT(*mismatches, IsEmpty());
}

INSTANTIATE_TEST_SUITE_P(TestVectors, ProbeRoundTrip,
                         ::testing::ValuesIn(ListTestVectors()));

}  // namespace
}  // namespace iamf_tools
