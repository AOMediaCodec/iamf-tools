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
#include "iamf/cli/proto_conversion/proto_utils.h"

#include <cstdint>
#include <memory>
#include <vector>

#include "absl/status/status_matchers.h"
#include "absl/strings/string_view.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "iamf/cli/ambisonics_mixer.h"
#include "iamf/cli/proto/audio_element.pb.h"
#include "iamf/cli/proto/obu_header.pb.h"
#include "iamf/cli/proto/param_definitions.pb.h"
#include "iamf/cli/proto/parameter_block.pb.h"
#include "iamf/cli/proto/parameter_data.pb.h"
#include "iamf/common/leb_generator.h"
#include "iamf/common/q_format_or_floating_point.h"
#include "iamf/obu/demixing_info_parameter_data.h"
#include "iamf/obu/obu_header.h"
#include "iamf/obu/param_definitions/subblock_schedule.h"
#include "src/google/protobuf/text_format.h"

namespace iamf_tools {
namespace {

using ::absl_testing::IsOk;
using ::absl_testing::IsOkAndHolds;
using ::testing::FloatNear;
using ::testing::Not;

constexpr absl::string_view kDebuggingMessage = "test_field";

TEST(ProtoToAmbisonicsPreset, ConvertsAllPresets) {
  using enum iamf_tools_cli_proto::AmbisonicsPreset;
  using enum AmbisonicsMixer::Preset;

  EXPECT_THAT(
      ProtoToAmbisonicsPreset(AMBISONICS_PRESET_BEST_PRACTICE_FOR_ORDER0),
      IsOkAndHolds(kBestPracticeForOrder0));
  EXPECT_THAT(
      ProtoToAmbisonicsPreset(AMBISONICS_PRESET_BEST_PRACTICE_FOR_ORDER1),
      IsOkAndHolds(kBestPracticeForOrder1));
  EXPECT_THAT(
      ProtoToAmbisonicsPreset(AMBISONICS_PRESET_BEST_PRACTICE_FOR_ORDER2),
      IsOkAndHolds(kBestPracticeForOrder2));
  EXPECT_THAT(
      ProtoToAmbisonicsPreset(AMBISONICS_PRESET_BEST_PRACTICE_FOR_ORDER3),
      IsOkAndHolds(kBestPracticeForOrder3));
  EXPECT_THAT(
      ProtoToAmbisonicsPreset(AMBISONICS_PRESET_BEST_PRACTICE_FOR_ORDER4),
      IsOkAndHolds(kBestPracticeForOrder4));
  EXPECT_THAT(ProtoToAmbisonicsPreset(
                  AMBISONICS_PRESET_BEST_PRACTICE_FOR_HORIZONTAL_ORDER1),
              IsOkAndHolds(kBestPracticeForHorizontalOrder1));
  EXPECT_THAT(ProtoToAmbisonicsPreset(
                  AMBISONICS_PRESET_BEST_PRACTICE_FOR_HORIZONTAL_ORDER2),
              IsOkAndHolds(kBestPracticeForHorizontalOrder2));
  EXPECT_THAT(ProtoToAmbisonicsPreset(
                  AMBISONICS_PRESET_BEST_PRACTICE_FOR_HORIZONTAL_ORDER3),
              IsOkAndHolds(kBestPracticeForHorizontalOrder3));
  EXPECT_THAT(ProtoToAmbisonicsPreset(
                  AMBISONICS_PRESET_BEST_PRACTICE_FOR_HORIZONTAL_ORDER4),
              IsOkAndHolds(kBestPracticeForHorizontalOrder4));
}

TEST(ProtoToAmbisonicsPreset, UnspecifiedOrInvalidReturnsError) {
  using enum iamf_tools_cli_proto::AmbisonicsPreset;

  EXPECT_THAT(ProtoToAmbisonicsPreset(AMBISONICS_PRESET_UNSPECIFIED),
              Not(IsOk()));
}

TEST(GetQ7_8FromProto, Q7_8) {
  iamf_tools_cli_proto::QFormatOrFloatingPoint q_format_or_floating_point;
  q_format_or_floating_point.set_q7_dot8(256);
  auto converted = ProtoToQFormatOrFloatingPoint(q_format_or_floating_point);

  ASSERT_THAT(converted, IsOk());
  EXPECT_EQ(converted->GetQ7_8(), 256);
}

TEST(GetQ7_8FromProto, Float) {
  iamf_tools_cli_proto::QFormatOrFloatingPoint q_format_or_floating_point;
  q_format_or_floating_point.set_floating_point(1.5);
  auto converted = ProtoToQFormatOrFloatingPoint(q_format_or_floating_point);

  ASSERT_THAT(converted, IsOk());
  EXPECT_THAT(converted->GetFloatingPoint(), FloatNear(1.5, 1e-6));
}

TEST(GetQ7_8FromProto, NeitherSetDefaultsToZero) {
  iamf_tools_cli_proto::QFormatOrFloatingPoint q_format_or_floating_point;

  auto converted = ProtoToQFormatOrFloatingPoint(q_format_or_floating_point);

  ASSERT_THAT(converted, IsOk());
  EXPECT_EQ(converted->GetQ7_8(), 0);
}

TEST(GetQ7_8FromProto, Q7_8OutOfRangeReturnsError) {
  iamf_tools_cli_proto::QFormatOrFloatingPoint q_format_or_floating_point;
  q_format_or_floating_point.set_q7_dot8(65536);

  EXPECT_THAT(ProtoToQFormatOrFloatingPoint(q_format_or_floating_point),
              Not(IsOk()));
}

TEST(GetQ7_8FromProto, FloatOutOfRangeReturnsError) {
  iamf_tools_cli_proto::QFormatOrFloatingPoint q_format_or_floating_point;
  q_format_or_floating_point.set_floating_point(1000.0);

  EXPECT_THAT(ProtoToQFormatOrFloatingPoint(q_format_or_floating_point),
              Not(IsOk()));
}

TEST(ProtoToQFormatOrFloatingPointWithDeprecatedField,
     UsesDeprecatedFieldWhenNonZero) {
  iamf_tools_cli_proto::QFormatOrFloatingPoint empty_proto;
  auto converted =
      ProtoToQFormatOrFloatingPoint(-768, empty_proto, kDebuggingMessage);

  EXPECT_THAT(converted,
              IsOkAndHolds(QFormatOrFloatingPoint::MakeFromQ7_8(-768)));
}

TEST(ProtoToQFormatOrFloatingPointWithDeprecatedField,
     UsesQFormatOrFloatingPointWhenSet) {
  iamf_tools_cli_proto::QFormatOrFloatingPoint proto_field;
  proto_field.set_floating_point(-3.0f);

  auto converted =
      ProtoToQFormatOrFloatingPoint(0, proto_field, kDebuggingMessage);

  EXPECT_THAT(converted,
              IsOkAndHolds(QFormatOrFloatingPoint::MakeFromQ7_8(-768)));
}

TEST(ProtoToQFormatOrFloatingPointWithDeprecatedField,
     DefaultsToZeroWhenNeitherSet) {
  iamf_tools_cli_proto::QFormatOrFloatingPoint empty_proto;
  auto converted =
      ProtoToQFormatOrFloatingPoint(0, empty_proto, kDebuggingMessage);

  EXPECT_THAT(converted, IsOkAndHolds(QFormatOrFloatingPoint::MakeFromQ7_8(0)));
}

TEST(ProtoToQFormatOrFloatingPointWithDeprecatedField,
     ReturnsErrorWhenBothSet) {
  iamf_tools_cli_proto::QFormatOrFloatingPoint proto_field;
  proto_field.set_floating_point(-3.0f);

  EXPECT_THAT(
      ProtoToQFormatOrFloatingPoint(-768, proto_field, kDebuggingMessage),
      Not(IsOk()));
}

TEST(CopyDemixingInfoParameterData, Basic) {
  iamf_tools_cli_proto::DemixingInfoParameterData
      demixing_info_parameter_data_metadata;
  ASSERT_TRUE(google::protobuf::TextFormat::ParseFromString(
      R"pb(
        dmixp_mode: DMIXP_MODE_3 reserved: 0
      )pb",
      &demixing_info_parameter_data_metadata));
  DemixingInfoParameterData demixing_info_parameter_data;
  EXPECT_THAT(
      CopyDemixingInfoParameterData(demixing_info_parameter_data_metadata,
                                    demixing_info_parameter_data),
      IsOk());

  EXPECT_EQ(demixing_info_parameter_data.dmixp_mode,
            DemixingInfoParameterData::kDMixPMode3);
  EXPECT_EQ(demixing_info_parameter_data.reserved, 0);
}

TEST(CopyDMixPMode, CopiesValue) {
  constexpr auto kTestValue = DemixingInfoParameterData::kDMixPMode3;
  constexpr auto kExpectedProtoValue = iamf_tools_cli_proto::DMIXP_MODE_3;

  iamf_tools_cli_proto::DMixPMode output_dmixp_mode;
  EXPECT_THAT(CopyDMixPMode(kTestValue, output_dmixp_mode), IsOk());

  EXPECT_EQ(output_dmixp_mode, kExpectedProtoValue);
}

TEST(GetHeaderFromMetadata, Default) {
  iamf_tools_cli_proto::ObuHeaderMetadata obu_header_metadata;
  ObuHeader header_ = GetHeaderFromMetadata(obu_header_metadata);
  // `ObuHeader` is initialized with reasonable default values for typical use
  // cases.
  EXPECT_EQ(header_.obu_redundant_copy, false);
  EXPECT_EQ(header_.type_specific_flag, false);
  EXPECT_EQ(header_.GetExtensionHeaderFlag(), false);
}

TEST(GetHeaderFromMetadata, MostValuesModified) {
  iamf_tools_cli_proto::ObuHeaderMetadata obu_header_metadata;
  ASSERT_TRUE(google::protobuf::TextFormat::ParseFromString(
      R"pb(
        obu_redundant_copy: true
        obu_trimming_status_flag: true
        obu_extension_flag: true
        num_samples_to_trim_at_end: 1
        num_samples_to_trim_at_start: 2
        extension_header_bytes: "extra"
      )pb",
      &obu_header_metadata));
  ObuHeader header_ = GetHeaderFromMetadata(obu_header_metadata);

  EXPECT_EQ(header_.obu_redundant_copy, true);
  EXPECT_EQ(header_.type_specific_flag, true);
  EXPECT_EQ(header_.GetExtensionHeaderFlag(), true);
  EXPECT_EQ(header_.num_samples_to_trim_at_end, 1);
  EXPECT_EQ(header_.num_samples_to_trim_at_start, 2);
  EXPECT_EQ(header_.GetExtensionHeaderSize(), 5);
  EXPECT_EQ(header_.extension_header_bytes,
            (std::vector<uint8_t>{'e', 'x', 't', 'r', 'a'}));
}

TEST(CreateLebGenerator, EquivalentGenerateLebMinimumFactories) {
  // Create user config to set GenerationMode to kMinimum.
  iamf_tools_cli_proto::Leb128Generator proto_user_config;
  ASSERT_EQ(google::protobuf::TextFormat::ParseFromString(
                R"pb(
                  mode: GENERATE_LEB_MINIMUM
                )pb",
                &proto_user_config),
            true);
  // Create three generators, all should have generation mode kMinimum.
  auto user_metadata_generator = CreateLebGenerator(proto_user_config);
  auto default_argument_generator = LebGenerator::Create();
  auto argument_generator =
      LebGenerator::Create(LebGenerator::GenerationMode::kMinimum);

  ASSERT_NE(default_argument_generator, nullptr);
  ASSERT_NE(argument_generator, nullptr);
  ASSERT_NE(user_metadata_generator, nullptr);

  EXPECT_EQ(*argument_generator, *user_metadata_generator);
  EXPECT_EQ(*argument_generator, *default_argument_generator);
}

TEST(CreateLebGenerator, ConfigProtoDefaultsToGenerateLebMinimum) {
  auto user_metadata_generator =
      CreateLebGenerator(/*leb_generator_metadata=*/{});
  auto minimum_size_generator =
      LebGenerator::Create(LebGenerator::GenerationMode::kMinimum);

  ASSERT_NE(user_metadata_generator, nullptr);
  EXPECT_EQ(*user_metadata_generator, *minimum_size_generator);
}

TEST(CreateLebGenerator, EquivalentGenerateLebFixedSizeFactories) {
  // Create a user config to set GenerationMode to kFixedSize, size of 5.
  iamf_tools_cli_proto::Leb128Generator proto_user_config;
  ASSERT_EQ(google::protobuf::TextFormat::ParseFromString(
                R"pb(
                  mode: GENERATE_LEB_FIXED_SIZE fixed_size: 5
                )pb",
                &proto_user_config),
            true);
  // Create one with the user config, one with the explicit arguments.
  auto user_metadata_generator = CreateLebGenerator(proto_user_config);
  auto argument_generator =
      LebGenerator::Create(LebGenerator::GenerationMode::kFixedSize, 5);

  ASSERT_NE(user_metadata_generator, nullptr);
  ASSERT_NE(argument_generator, nullptr);
  EXPECT_EQ(*user_metadata_generator, *user_metadata_generator);
}

TEST(CreateLebGenerator, ValidatesUserMetadataWhenFixedSizeIsTooSmall) {
  iamf_tools_cli_proto::Leb128Generator proto_user_config;

  ASSERT_EQ(google::protobuf::TextFormat::ParseFromString(
                R"pb(
                  mode: GENERATE_LEB_FIXED_SIZE fixed_size: 0
                )pb",
                &proto_user_config),
            true);

  EXPECT_EQ(CreateLebGenerator(proto_user_config), nullptr);
}

TEST(CreateLebGenerator, ValidatesUserMetadataWhenFixedSizeIsTooLarge) {
  iamf_tools_cli_proto::Leb128Generator proto_user_config;
  // 9 is larger than the max allowed size of 8 (kMaxLeb128Size).
  ASSERT_EQ(google::protobuf::TextFormat::ParseFromString(
                R"pb(
                  mode: GENERATE_LEB_FIXED_SIZE fixed_size: 9
                )pb",
                &proto_user_config),
            true);

  EXPECT_EQ(CreateLebGenerator(proto_user_config), nullptr);
}

TEST(CreateLebGenerator, ValidatesUserMetadataWhenModeIsInvalid) {
  iamf_tools_cli_proto::Leb128Generator proto_user_config;

  ASSERT_EQ(google::protobuf::TextFormat::ParseFromString(
                R"pb(
                  mode: GENERATE_LEB_INVALID
                )pb",
                &proto_user_config),
            true);
  EXPECT_EQ(CreateLebGenerator(proto_user_config), nullptr);
}

TEST(CreateSubblockScheduleFromMetadata, ConstantSubblockDurationSuccess) {
  iamf_tools_cli_proto::ParameterBlockObuMetadata metadata;
  ASSERT_TRUE(google::protobuf::TextFormat::ParseFromString(
      R"pb(
        duration: 32
        constant_subblock_duration: 16
        subblocks:
        [ {}
          , {}]
      )pb",
      &metadata));

  auto schedule = CreateSubblockScheduleFromMetadata(metadata);
  ASSERT_THAT(schedule, IsOk());
  EXPECT_EQ(schedule->GetDuration(), 32);
  EXPECT_EQ(schedule->GetConstantSubblockDuration(), 16);
  EXPECT_EQ(schedule->GetNumSubblocks(), 2);
  EXPECT_THAT(schedule->GetSubblockDuration(0), IsOkAndHolds(16));
  EXPECT_THAT(schedule->GetSubblockDuration(1), IsOkAndHolds(16));
}

TEST(CreateSubblockScheduleFromMetadata,
     ConstantSubblockDurationMismatchedSubblocksSize) {
  iamf_tools_cli_proto::ParameterBlockObuMetadata metadata;
  // duration 32 / constant_subblock_duration 16 = 2 subblocks expected.
  // We provide 3 subblocks here.
  ASSERT_TRUE(google::protobuf::TextFormat::ParseFromString(
      R"pb(
        duration: 32
        constant_subblock_duration: 16
        subblocks:
        [ {}
          , {}
          , {}]
      )pb",
      &metadata));

  EXPECT_THAT(CreateSubblockScheduleFromMetadata(metadata), Not(IsOk()));
}

TEST(CreateSubblockScheduleFromMetadata, SuccessWithVariableSubblockDuration) {
  iamf_tools_cli_proto::ParameterBlockObuMetadata metadata;
  ASSERT_TRUE(google::protobuf::TextFormat::ParseFromString(
      R"pb(
        duration: 32
        constant_subblock_duration: 0
        subblocks:
        [ { subblock_duration: 10 }
          , { subblock_duration: 22 }]
      )pb",
      &metadata));

  auto schedule = CreateSubblockScheduleFromMetadata(metadata);
  ASSERT_THAT(schedule, IsOk());
  EXPECT_EQ(schedule->GetDuration(), 32);
  EXPECT_EQ(schedule->GetConstantSubblockDuration(), 0);
  EXPECT_EQ(schedule->GetNumSubblocks(), 2);
  EXPECT_THAT(schedule->GetSubblockDuration(0), IsOkAndHolds(10));
  EXPECT_THAT(schedule->GetSubblockDuration(1), IsOkAndHolds(22));
}

TEST(CreateSubblockScheduleFromMetadata, InvalidWithZeroSubblockDuration) {
  iamf_tools_cli_proto::ParameterBlockObuMetadata metadata;
  ASSERT_TRUE(google::protobuf::TextFormat::ParseFromString(
      R"pb(
        duration: 32
        constant_subblock_duration: 0
        subblocks:
        [ { subblock_duration: 10 }
          , { subblock_duration: 0 }
          , { subblock_duration: 22 }]
      )pb",
      &metadata));

  EXPECT_THAT(CreateSubblockScheduleFromMetadata(metadata), Not(IsOk()));
}

TEST(CreateSubblockScheduleFromMetadata,
     VariableSubblockDurationMismatchedTotalDuration) {
  iamf_tools_cli_proto::ParameterBlockObuMetadata metadata;
  // Sum of subblock durations is 10 + 20 = 30, which does not match
  // duration 32.
  ASSERT_TRUE(google::protobuf::TextFormat::ParseFromString(
      R"pb(
        duration: 32
        constant_subblock_duration: 0
        subblocks:
        [ { subblock_duration: 10 }
          , { subblock_duration: 20 }]
      )pb",
      &metadata));

  EXPECT_THAT(CreateSubblockScheduleFromMetadata(metadata), Not(IsOk()));
}

}  // namespace
}  // namespace iamf_tools
