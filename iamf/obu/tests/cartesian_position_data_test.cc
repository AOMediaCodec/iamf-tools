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

#include "iamf/obu/cartesian_position_data.h"

#include <cstdint>
#include <string>
#include <vector>

#include "absl/status/status_matchers.h"
#include "absl/strings/str_cat.h"
#include "absl/types/span.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "iamf/common/read_bit_buffer.h"
#include "iamf/common/write_bit_buffer.h"
#include "iamf/obu/animated_parameter_data.h"

namespace iamf_tools {
namespace {

using absl_testing::IsOk;
using ::testing::Not;

// ============================================================================
// CreateFromBuffer - Single Point 8-Bit Tests
// ============================================================================

TEST(CreateFromBuffer, ReadsSinglePointStepAnimation8Bit) {
  std::vector<uint8_t> source = {
      // `animation_type` (0 = kStep)
      0x00,
      // `x` start_value
      0x01,
      // `y` start_value (-2)
      0xfe,
      // `z` start_value (127)
      0x7f,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  auto data = CartesianPositionData::CreateFromBuffer(
      *buffer, CartesianBitDepth::k8Bit, /*is_dual=*/false);

  ASSERT_THAT(data, IsOk());
  EXPECT_FALSE(data->is_dual());
  EXPECT_EQ(data->animation_type(), AnimationType::kStep);
  EXPECT_EQ(data->bit_depth(), CartesianBitDepth::k8Bit);
  EXPECT_EQ(*data->first_position().x.start_point_value(), 1);
  EXPECT_EQ(*data->first_position().y.start_point_value(), -2);
  EXPECT_EQ(*data->first_position().z.start_point_value(), 127);
}

TEST(CreateFromBuffer, ReadsSinglePointInterLinearAnimation8Bit) {
  std::vector<uint8_t> source = {
      // `animation_type` (3 = kInterLinear)
      0x03,
      // `x` end_value (2)
      0x02,
      // `y` end_value (-3)
      0xfd,
      // `z` end_value (0)
      0x00,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  auto data = CartesianPositionData::CreateFromBuffer(
      *buffer, CartesianBitDepth::k8Bit, /*is_dual=*/false);

  ASSERT_THAT(data, IsOk());
  EXPECT_FALSE(data->is_dual());
  EXPECT_EQ(data->animation_type(), AnimationType::kInterLinear);
  EXPECT_EQ(data->bit_depth(), CartesianBitDepth::k8Bit);
  EXPECT_FALSE(data->first_position().x.start_point_value().has_value());
  EXPECT_EQ(*data->first_position().x.end_point_value(), 2);
  EXPECT_FALSE(data->first_position().y.start_point_value().has_value());
  EXPECT_EQ(*data->first_position().y.end_point_value(), -3);
  EXPECT_FALSE(data->first_position().z.start_point_value().has_value());
  EXPECT_EQ(*data->first_position().z.end_point_value(), 0);
}

TEST(CreateFromBuffer, ReadsSinglePointInterBezierAnimation8Bit) {
  std::vector<uint8_t> source = {
      // `animation_type` (4 = kInterBezier)
      0x04,
      // `x` end (2), control (3), rel_time (5)
      0x02,
      0x03,
      0x05,
      // `y` end (-3), control (-4), rel_time (10)
      0xfd,
      0xfc,
      0x0a,
      // `z` end (0), control (50), rel_time (15)
      0x00,
      0x32,
      0x0f,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  auto data = CartesianPositionData::CreateFromBuffer(
      *buffer, CartesianBitDepth::k8Bit, /*is_dual=*/false);

  ASSERT_THAT(data, IsOk());
  EXPECT_FALSE(data->is_dual());
  EXPECT_EQ(data->animation_type(), AnimationType::kInterBezier);
  EXPECT_EQ(data->bit_depth(), CartesianBitDepth::k8Bit);
  EXPECT_FALSE(data->first_position().x.start_point_value().has_value());
  EXPECT_EQ(*data->first_position().x.end_point_value(), 2);
  EXPECT_EQ(*data->first_position().x.control_point_value(), 3);
  EXPECT_EQ(*data->first_position().x.control_point_relative_time(), 5);
  EXPECT_FALSE(data->first_position().y.start_point_value().has_value());
  EXPECT_EQ(*data->first_position().y.end_point_value(), -3);
  EXPECT_EQ(*data->first_position().y.control_point_value(), -4);
  EXPECT_EQ(*data->first_position().y.control_point_relative_time(), 10);
  EXPECT_FALSE(data->first_position().z.start_point_value().has_value());
  EXPECT_EQ(*data->first_position().z.end_point_value(), 0);
  EXPECT_EQ(*data->first_position().z.control_point_value(), 50);
  EXPECT_EQ(*data->first_position().z.control_point_relative_time(), 15);
}

TEST(CreateFromBuffer, ReturnsErrorForSinglePointLinearAnimation8Bit) {
  std::vector<uint8_t> source = {
      // `animation_type` (1 = kLinear)
      0x01,
      // `x` start_value, end_value
      0x01,
      0x02,
      // `y` start_value (-2), end_value (-3)
      0xfe,
      0xfd,
      // `z` start_value (127), end_value (0)
      0x7f,
      0x00,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  auto data = CartesianPositionData::CreateFromBuffer(
      *buffer, CartesianBitDepth::k8Bit, /*is_dual=*/false);

  EXPECT_THAT(data, Not(IsOk()));
}

TEST(CreateFromBuffer, ReturnsErrorForSinglePointBezierAnimation8Bit) {
  std::vector<uint8_t> source = {
      // `animation_type` (2 = kBezier)
      0x02,
      // `x`, `y`, `z` dummy payload
      0x01,
      0x02,
      0x03,
      0x05,
      0xfe,
      0xfd,
      0xfc,
      0x0a,
      0x7f,
      0x00,
      0x32,
      0x0f,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  auto data = CartesianPositionData::CreateFromBuffer(
      *buffer, CartesianBitDepth::k8Bit, /*is_dual=*/false);

  EXPECT_THAT(data, Not(IsOk()));
}

// ============================================================================
// CreateFromBuffer - Single Point 16-Bit Tests
// ============================================================================

TEST(CreateFromBuffer, ReadsSinglePointStepAnimation16Bit) {
  std::vector<uint8_t> source = {
      // `animation_type` (0 = kStep)
      0x00,
      // `x` start_value (1)
      0x00,
      0x01,
      // `y` start_value (-2)
      0xff,
      0xfe,
      // `z` start_value (32767)
      0x7f,
      0xff,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  auto data = CartesianPositionData::CreateFromBuffer(
      *buffer, CartesianBitDepth::k16Bit, /*is_dual=*/false);

  ASSERT_THAT(data, IsOk());
  EXPECT_FALSE(data->is_dual());
  EXPECT_EQ(data->animation_type(), AnimationType::kStep);
  EXPECT_EQ(data->bit_depth(), CartesianBitDepth::k16Bit);
  EXPECT_EQ(*data->first_position().x.start_point_value(), 1);
  EXPECT_EQ(*data->first_position().y.start_point_value(), -2);
  EXPECT_EQ(*data->first_position().z.start_point_value(), 32767);
}

TEST(CreateFromBuffer, ReadsSinglePointInterLinearAnimation16Bit) {
  std::vector<uint8_t> source = {
      // `animation_type` (3 = kInterLinear)
      0x03,
      // `x` end_value (2)
      0x00,
      0x02,
      // `y` end_value (-3)
      0xff,
      0xfd,
      // `z` end_value (32767)
      0x7f,
      0xff,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  auto data = CartesianPositionData::CreateFromBuffer(
      *buffer, CartesianBitDepth::k16Bit, /*is_dual=*/false);

  ASSERT_THAT(data, IsOk());
  EXPECT_FALSE(data->is_dual());
  EXPECT_EQ(data->animation_type(), AnimationType::kInterLinear);
  EXPECT_EQ(data->bit_depth(), CartesianBitDepth::k16Bit);
  EXPECT_EQ(*data->first_position().x.end_point_value(), 2);
  EXPECT_EQ(*data->first_position().y.end_point_value(), -3);
  EXPECT_EQ(*data->first_position().z.end_point_value(), 32767);
}

TEST(CreateFromBuffer, ReadsSinglePointInterBezierAnimation16Bit) {
  std::vector<uint8_t> source = {
      // `animation_type` (4 = kInterBezier)
      0x04,
      // `x` end (2), control (3), rel_time (5)
      0x00,
      0x02,
      0x00,
      0x03,
      0x05,
      // `y` end (-3), control (-4), rel_time (10)
      0xff,
      0xfd,
      0xff,
      0xfc,
      0x0a,
      // `z` end (0), control (50), rel_time (15)
      0x00,
      0x00,
      0x00,
      0x32,
      0x0f,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  auto data = CartesianPositionData::CreateFromBuffer(
      *buffer, CartesianBitDepth::k16Bit, /*is_dual=*/false);

  ASSERT_THAT(data, IsOk());
  EXPECT_FALSE(data->is_dual());
  EXPECT_EQ(data->animation_type(), AnimationType::kInterBezier);
  EXPECT_EQ(data->bit_depth(), CartesianBitDepth::k16Bit);
  EXPECT_EQ(*data->first_position().x.end_point_value(), 2);
  EXPECT_EQ(*data->first_position().x.control_point_value(), 3);
  EXPECT_EQ(*data->first_position().x.control_point_relative_time(), 5);
  EXPECT_EQ(*data->first_position().y.end_point_value(), -3);
  EXPECT_EQ(*data->first_position().y.control_point_value(), -4);
  EXPECT_EQ(*data->first_position().y.control_point_relative_time(), 10);
  EXPECT_EQ(*data->first_position().z.end_point_value(), 0);
  EXPECT_EQ(*data->first_position().z.control_point_value(), 50);
  EXPECT_EQ(*data->first_position().z.control_point_relative_time(), 15);
}

TEST(CreateFromBuffer, ReturnsErrorForSinglePointLinearAnimation16Bit) {
  std::vector<uint8_t> source = {
      // `animation_type` (1 = kLinear)
      0x01,
      // `x` start_value (1), end_value (2)
      0x00,
      0x01,
      0x00,
      0x02,
      // `y` start_value (-2), end_value (-3)
      0xff,
      0xfe,
      0xff,
      0xfd,
      // `z` start_value (32767), end_value (0)
      0x7f,
      0xff,
      0x00,
      0x00,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  auto data = CartesianPositionData::CreateFromBuffer(
      *buffer, CartesianBitDepth::k16Bit, /*is_dual=*/false);

  EXPECT_THAT(data, Not(IsOk()));
}

TEST(CreateFromBuffer, ReturnsErrorForSinglePointBezierAnimation16Bit) {
  std::vector<uint8_t> source = {
      // `animation_type` (2 = kBezier)
      0x02, 0x00, 0x01, 0x00, 0x02, 0x00, 0x03, 0x05,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  auto data = CartesianPositionData::CreateFromBuffer(
      *buffer, CartesianBitDepth::k16Bit, /*is_dual=*/false);

  EXPECT_THAT(data, Not(IsOk()));
}

// ============================================================================
// CreateFromBuffer - Dual Point Tests
// ============================================================================

TEST(CreateFromBuffer, ReadsDualPointStepAnimation8Bit) {
  std::vector<uint8_t> source = {
      // `animation_type` (0 = kStep)
      0x00,
      // `first_x`, `first_y`, `first_z`
      0x01,
      0x02,
      0x03,
      // `second_x`, `second_y`, `second_z`
      0x04,
      0x05,
      0x06,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  auto data = CartesianPositionData::CreateFromBuffer(
      *buffer, CartesianBitDepth::k8Bit, /*is_dual=*/true);

  ASSERT_THAT(data, IsOk());
  EXPECT_TRUE(data->is_dual());
  EXPECT_EQ(data->animation_type(), AnimationType::kStep);
  EXPECT_EQ(data->bit_depth(), CartesianBitDepth::k8Bit);
  EXPECT_EQ(*data->first_position().x.start_point_value(), 1);
  EXPECT_EQ(*data->first_position().y.start_point_value(), 2);
  EXPECT_EQ(*data->first_position().z.start_point_value(), 3);
  ASSERT_TRUE(data->second_position().has_value());
  EXPECT_EQ(*data->second_position()->x.start_point_value(), 4);
  EXPECT_EQ(*data->second_position()->y.start_point_value(), 5);
  EXPECT_EQ(*data->second_position()->z.start_point_value(), 6);
}

TEST(CreateFromBuffer, ReadsDualPointInterLinearAnimation8Bit) {
  std::vector<uint8_t> source = {
      // `animation_type` (3 = kInterLinear)
      0x03,
      // `first_x`, `first_y`, `first_z` end
      0x01,
      0x02,
      0x03,
      // `second_x`, `second_y`, `second_z` end
      0x04,
      0x05,
      0x06,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  auto data = CartesianPositionData::CreateFromBuffer(
      *buffer, CartesianBitDepth::k8Bit, /*is_dual=*/true);

  ASSERT_THAT(data, IsOk());
  EXPECT_TRUE(data->is_dual());
  EXPECT_EQ(data->animation_type(), AnimationType::kInterLinear);
  EXPECT_EQ(*data->first_position().x.end_point_value(), 1);
  EXPECT_EQ(*data->first_position().y.end_point_value(), 2);
  EXPECT_EQ(*data->first_position().z.end_point_value(), 3);
  ASSERT_TRUE(data->second_position().has_value());
  EXPECT_EQ(*data->second_position()->x.end_point_value(), 4);
  EXPECT_EQ(*data->second_position()->y.end_point_value(), 5);
  EXPECT_EQ(*data->second_position()->z.end_point_value(), 6);
}

TEST(CreateFromBuffer, ReadsDualPointInterBezierAnimation8Bit) {
  std::vector<uint8_t> source = {
      // `animation_type` (4 = kInterBezier)
      0x04,
      // first: x(1, 2, 10), y(3, 4, 20), z(5, 6, 30)
      0x01,
      0x02,
      0x0a,
      0x03,
      0x04,
      0x14,
      0x05,
      0x06,
      0x1e,
      // second: x(7, 8, 40), y(9, 10, 50), z(11, 12, 60)
      0x07,
      0x08,
      0x28,
      0x09,
      0x0a,
      0x32,
      0x0b,
      0x0c,
      0x3c,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  auto data = CartesianPositionData::CreateFromBuffer(
      *buffer, CartesianBitDepth::k8Bit, /*is_dual=*/true);

  ASSERT_THAT(data, IsOk());
  EXPECT_TRUE(data->is_dual());
  EXPECT_EQ(data->animation_type(), AnimationType::kInterBezier);
  EXPECT_EQ(*data->first_position().x.end_point_value(), 1);
  EXPECT_EQ(*data->first_position().x.control_point_value(), 2);
  EXPECT_EQ(*data->first_position().x.control_point_relative_time(), 10);
  EXPECT_EQ(*data->first_position().z.control_point_relative_time(), 30);
  ASSERT_TRUE(data->second_position().has_value());
  EXPECT_EQ(*data->second_position()->x.end_point_value(), 7);
  EXPECT_EQ(*data->second_position()->x.control_point_value(), 8);
  EXPECT_EQ(*data->second_position()->x.control_point_relative_time(), 40);
  EXPECT_EQ(*data->second_position()->z.control_point_relative_time(), 60);
}

TEST(CreateFromBuffer, ReturnsErrorForDualPointLinearAnimation8Bit) {
  std::vector<uint8_t> source = {
      // `animation_type` (1 = kLinear)
      0x01,
      // `first_x` start, end
      0x01,
      0x02,
      // `first_y` start, end
      0x03,
      0x04,
      // `first_z` start, end
      0x05,
      0x06,
      // `second_x` start, end
      0x07,
      0x08,
      // `second_y` start, end
      0x09,
      0x0a,
      // `second_z` start, end
      0x0b,
      0x0c,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  auto data = CartesianPositionData::CreateFromBuffer(
      *buffer, CartesianBitDepth::k8Bit, /*is_dual=*/true);

  EXPECT_THAT(data, Not(IsOk()));
}

TEST(CreateFromBuffer, ReturnsErrorForDualPointBezierAnimation8Bit) {
  std::vector<uint8_t> source = {
      // `animation_type` (2 = kBezier)
      0x02, 0x01, 0x02, 0x03, 0x04,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  auto data = CartesianPositionData::CreateFromBuffer(
      *buffer, CartesianBitDepth::k8Bit, /*is_dual=*/true);

  EXPECT_THAT(data, Not(IsOk()));
}

TEST(CreateFromBuffer, ReadsDualPointStepAnimation16Bit) {
  std::vector<uint8_t> source = {
      // `animation_type` (0 = kStep)
      0x00,
      // `first_x`, `first_y`, `first_z`
      0x00,
      0x01,
      0x00,
      0x02,
      0x00,
      0x03,
      // `second_x`, `second_y`, `second_z`
      0x00,
      0x04,
      0x00,
      0x05,
      0x00,
      0x06,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  auto data = CartesianPositionData::CreateFromBuffer(
      *buffer, CartesianBitDepth::k16Bit, /*is_dual=*/true);

  ASSERT_THAT(data, IsOk());
  EXPECT_TRUE(data->is_dual());
  EXPECT_EQ(data->animation_type(), AnimationType::kStep);
  EXPECT_EQ(data->bit_depth(), CartesianBitDepth::k16Bit);
  EXPECT_EQ(*data->first_position().x.start_point_value(), 1);
  EXPECT_EQ(*data->first_position().y.start_point_value(), 2);
  EXPECT_EQ(*data->first_position().z.start_point_value(), 3);
  ASSERT_TRUE(data->second_position().has_value());
  EXPECT_EQ(*data->second_position()->x.start_point_value(), 4);
  EXPECT_EQ(*data->second_position()->y.start_point_value(), 5);
  EXPECT_EQ(*data->second_position()->z.start_point_value(), 6);
}

TEST(CreateFromBuffer, ReadsDualPointInterLinearAnimation16Bit) {
  std::vector<uint8_t> source = {
      // `animation_type` (3 = kInterLinear)
      0x03,
      // `first_x` (1), `first_y` (2), `first_z` (3)
      0x00,
      0x01,
      0x00,
      0x02,
      0x00,
      0x03,
      // `second_x` (4), `second_y` (5), `second_z` (6)
      0x00,
      0x04,
      0x00,
      0x05,
      0x00,
      0x06,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  auto data = CartesianPositionData::CreateFromBuffer(
      *buffer, CartesianBitDepth::k16Bit, /*is_dual=*/true);

  ASSERT_THAT(data, IsOk());
  EXPECT_TRUE(data->is_dual());
  EXPECT_EQ(data->animation_type(), AnimationType::kInterLinear);
  EXPECT_EQ(*data->first_position().x.end_point_value(), 1);
  EXPECT_EQ(*data->first_position().y.end_point_value(), 2);
  EXPECT_EQ(*data->first_position().z.end_point_value(), 3);
  ASSERT_TRUE(data->second_position().has_value());
  EXPECT_EQ(*data->second_position()->x.end_point_value(), 4);
  EXPECT_EQ(*data->second_position()->y.end_point_value(), 5);
  EXPECT_EQ(*data->second_position()->z.end_point_value(), 6);
}

TEST(CreateFromBuffer, ReadsDualPointInterBezierAnimation16Bit) {
  std::vector<uint8_t> source = {
      // `animation_type` (4 = kInterBezier)
      0x04,
      // first: x(1, 2, 10), y(3, 4, 20), z(5, 6, 30)
      0x00,
      0x01,
      0x00,
      0x02,
      0x0a,
      0x00,
      0x03,
      0x00,
      0x04,
      0x14,
      0x00,
      0x05,
      0x00,
      0x06,
      0x1e,
      // second: x(7, 8, 40), y(9, 10, 50), z(11, 12, 60)
      0x00,
      0x07,
      0x00,
      0x08,
      0x28,
      0x00,
      0x09,
      0x00,
      0x0a,
      0x32,
      0x00,
      0x0b,
      0x00,
      0x0c,
      0x3c,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  auto data = CartesianPositionData::CreateFromBuffer(
      *buffer, CartesianBitDepth::k16Bit, /*is_dual=*/true);

  ASSERT_THAT(data, IsOk());
  EXPECT_TRUE(data->is_dual());
  EXPECT_EQ(data->animation_type(), AnimationType::kInterBezier);
  EXPECT_EQ(*data->first_position().x.end_point_value(), 1);
  EXPECT_EQ(*data->first_position().x.control_point_value(), 2);
  EXPECT_EQ(*data->first_position().x.control_point_relative_time(), 10);
  EXPECT_EQ(*data->first_position().z.control_point_relative_time(), 30);
  ASSERT_TRUE(data->second_position().has_value());
  EXPECT_EQ(*data->second_position()->x.end_point_value(), 7);
  EXPECT_EQ(*data->second_position()->x.control_point_value(), 8);
  EXPECT_EQ(*data->second_position()->x.control_point_relative_time(), 40);
  EXPECT_EQ(*data->second_position()->z.control_point_relative_time(), 60);
}

TEST(CreateFromBuffer, ReturnsErrorForDualPointLinearAnimation16Bit) {
  std::vector<uint8_t> source = {
      // `animation_type` (1 = kLinear)
      0x01, 0x00, 0x01, 0x00, 0x02,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  auto data = CartesianPositionData::CreateFromBuffer(
      *buffer, CartesianBitDepth::k16Bit, /*is_dual=*/true);

  EXPECT_THAT(data, Not(IsOk()));
}

TEST(CreateFromBuffer, ReturnsErrorForDualPointBezierAnimation16Bit) {
  std::vector<uint8_t> source = {
      // `animation_type` (2 = kBezier)
      0x02, 0x00, 0x01, 0x00, 0x02,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  auto data = CartesianPositionData::CreateFromBuffer(
      *buffer, CartesianBitDepth::k16Bit, /*is_dual=*/true);

  EXPECT_THAT(data, Not(IsOk()));
}

// ============================================================================
// CreateFromBuffer - Failure Tests
// ============================================================================

TEST(CreateFromBuffer, ReturnsErrorWhenNotEnoughBytesSingle8Bit) {
  std::vector<uint8_t> source = {
      // `animation_type`
      0x00,
      // `x` start_value
      0x01,
      // `y` start_value
      0xfe,
      // `z` missing
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  EXPECT_THAT(CartesianPositionData::CreateFromBuffer(
                  *buffer, CartesianBitDepth::k8Bit, /*is_dual=*/false),
              Not(IsOk()));
}

TEST(CreateFromBuffer, ReturnsErrorWhenNotEnoughBytesSingle16Bit) {
  std::vector<uint8_t> source = {
      // `animation_type`
      0x00,
      // `x` start_value
      0x00,
      0x01,
      // `y` start_value
      0x00,
      0x02,
      // `z` only 1 byte
      0x00,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  EXPECT_THAT(CartesianPositionData::CreateFromBuffer(
                  *buffer, CartesianBitDepth::k16Bit, /*is_dual=*/false),
              Not(IsOk()));
}

TEST(CreateFromBuffer, ReturnsErrorWhenNotEnoughBytesDual8Bit) {
  std::vector<uint8_t> source = {
      // `animation_type`
      0x00,
      // first position
      0x01,
      0x02,
      0x03,
      // second position incomplete
      0x04,
      0x05,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  EXPECT_THAT(CartesianPositionData::CreateFromBuffer(
                  *buffer, CartesianBitDepth::k8Bit, /*is_dual=*/true),
              Not(IsOk()));
}

TEST(CreateFromBuffer, ReturnsErrorForInvalidAnimationType) {
  std::vector<uint8_t> source = {
      // invalid animation type
      0x05,
      0x01,
      0x01,
      0x01,
  };
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  EXPECT_THAT(CartesianPositionData::CreateFromBuffer(
                  *buffer, CartesianBitDepth::k8Bit, /*is_dual=*/false),
              Not(IsOk()));
}

TEST(CreateFromBuffer, ReturnsErrorForInvalidBitDepth) {
  std::vector<uint8_t> source = {0x00, 0x01, 0x02, 0x03};
  auto buffer =
      MemoryBasedReadBitBuffer::CreateFromSpan(absl::MakeConstSpan(source));

  EXPECT_THAT(CartesianPositionData::CreateFromBuffer(
                  *buffer, static_cast<CartesianBitDepth>(24),
                  /*is_dual=*/false),
              Not(IsOk()));
}

// ============================================================================
// Create (Single Point) Tests
// ============================================================================

TEST(Create, CreatesSinglePointStepAnimation8Bit) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeStep(5),
      .y = AnimatedParameterData<int16_t>::MakeStep(-10),
      .z = AnimatedParameterData<int16_t>::MakeStep(100),
  };

  auto data = CartesianPositionData::Create(AnimationType::kStep,
                                            CartesianBitDepth::k8Bit, pos);

  ASSERT_THAT(data, IsOk());
  EXPECT_FALSE(data->is_dual());
  EXPECT_EQ(data->animation_type(), AnimationType::kStep);
  EXPECT_EQ(data->bit_depth(), CartesianBitDepth::k8Bit);
  EXPECT_EQ(*data->first_position().x.start_point_value(), 5);
  EXPECT_EQ(*data->first_position().y.start_point_value(), -10);
  EXPECT_EQ(*data->first_position().z.start_point_value(), 100);
}

TEST(Create, ReturnsErrorForLinearAnimation8Bit) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeLinear(1, 2),
      .y = AnimatedParameterData<int16_t>::MakeLinear(-2, -3),
      .z = AnimatedParameterData<int16_t>::MakeLinear(127, 0),
  };

  auto data = CartesianPositionData::Create(AnimationType::kLinear,
                                            CartesianBitDepth::k8Bit, pos);

  EXPECT_THAT(data, Not(IsOk()));
}

TEST(Create, ReturnsErrorForBezierAnimation8Bit) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeBezier(1, 2, 3, 5),
      .y = AnimatedParameterData<int16_t>::MakeBezier(-2, -3, -4, 10),
      .z = AnimatedParameterData<int16_t>::MakeBezier(127, 0, 50, 15),
  };

  auto data = CartesianPositionData::Create(AnimationType::kBezier,
                                            CartesianBitDepth::k8Bit, pos);

  EXPECT_THAT(data, Not(IsOk()));
}

TEST(Create, CreatesSinglePointInterLinearAnimation8Bit) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeInterLinear(2),
      .y = AnimatedParameterData<int16_t>::MakeInterLinear(-3),
      .z = AnimatedParameterData<int16_t>::MakeInterLinear(0),
  };

  auto data = CartesianPositionData::Create(AnimationType::kInterLinear,
                                            CartesianBitDepth::k8Bit, pos);

  ASSERT_THAT(data, IsOk());
  EXPECT_FALSE(data->is_dual());
  EXPECT_EQ(data->animation_type(), AnimationType::kInterLinear);
  EXPECT_EQ(data->bit_depth(), CartesianBitDepth::k8Bit);
  EXPECT_EQ(*data->first_position().x.end_point_value(), 2);
  EXPECT_EQ(*data->first_position().y.end_point_value(), -3);
  EXPECT_EQ(*data->first_position().z.end_point_value(), 0);
}

TEST(Create, CreatesSinglePointInterBezierAnimation8Bit) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeInterBezier(2, 3, 5),
      .y = AnimatedParameterData<int16_t>::MakeInterBezier(-3, -4, 10),
      .z = AnimatedParameterData<int16_t>::MakeInterBezier(0, 50, 15),
  };

  auto data = CartesianPositionData::Create(AnimationType::kInterBezier,
                                            CartesianBitDepth::k8Bit, pos);

  ASSERT_THAT(data, IsOk());
  EXPECT_FALSE(data->is_dual());
  EXPECT_EQ(data->animation_type(), AnimationType::kInterBezier);
  EXPECT_EQ(data->bit_depth(), CartesianBitDepth::k8Bit);
  EXPECT_EQ(*data->first_position().x.end_point_value(), 2);
  EXPECT_EQ(*data->first_position().x.control_point_value(), 3);
  EXPECT_EQ(*data->first_position().x.control_point_relative_time(), 5);
  EXPECT_EQ(*data->first_position().y.control_point_relative_time(), 10);
  EXPECT_EQ(*data->first_position().z.control_point_relative_time(), 15);
}

TEST(Create, CreatesSinglePointInterLinearAnimation16Bit) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeInterLinear(32767),
      .y = AnimatedParameterData<int16_t>::MakeInterLinear(-32768),
      .z = AnimatedParameterData<int16_t>::MakeInterLinear(0),
  };

  auto data = CartesianPositionData::Create(AnimationType::kInterLinear,
                                            CartesianBitDepth::k16Bit, pos);

  ASSERT_THAT(data, IsOk());
  EXPECT_EQ(data->animation_type(), AnimationType::kInterLinear);
  EXPECT_EQ(data->bit_depth(), CartesianBitDepth::k16Bit);
  EXPECT_EQ(*data->first_position().x.end_point_value(), 32767);
  EXPECT_EQ(*data->first_position().y.end_point_value(), -32768);
}

TEST(Create, CreatesSinglePointInterBezierAnimation16Bit) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeInterBezier(32767, 1000, 64),
      .y = AnimatedParameterData<int16_t>::MakeInterBezier(-32768, -2000, 128),
      .z = AnimatedParameterData<int16_t>::MakeInterBezier(0, 500, 192),
  };

  auto data = CartesianPositionData::Create(AnimationType::kInterBezier,
                                            CartesianBitDepth::k16Bit, pos);

  ASSERT_THAT(data, IsOk());
  EXPECT_EQ(data->animation_type(), AnimationType::kInterBezier);
  EXPECT_EQ(data->bit_depth(), CartesianBitDepth::k16Bit);
  EXPECT_EQ(*data->first_position().x.control_point_value(), 1000);
  EXPECT_EQ(*data->first_position().y.control_point_relative_time(), 128);
  EXPECT_EQ(*data->first_position().z.control_point_relative_time(), 192);
}

TEST(Create, CreatesSinglePointStepAnimation16Bit) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeStep(32767),
      .y = AnimatedParameterData<int16_t>::MakeStep(-32768),
      .z = AnimatedParameterData<int16_t>::MakeStep(0),
  };

  auto data = CartesianPositionData::Create(AnimationType::kStep,
                                            CartesianBitDepth::k16Bit, pos);

  ASSERT_THAT(data, IsOk());
  EXPECT_EQ(data->bit_depth(), CartesianBitDepth::k16Bit);
  EXPECT_EQ(*data->first_position().x.start_point_value(), 32767);
  EXPECT_EQ(*data->first_position().y.start_point_value(), -32768);
}

TEST(Create, ReturnsErrorWhen8BitCoordinateExceedsMaximum) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeStep(128),
      .y = AnimatedParameterData<int16_t>::MakeStep(0),
      .z = AnimatedParameterData<int16_t>::MakeStep(0),
  };

  EXPECT_THAT(CartesianPositionData::Create(AnimationType::kStep,
                                            CartesianBitDepth::k8Bit, pos),
              Not(IsOk()));
}

TEST(Create, ReturnsErrorWhen8BitCoordinateBelowMinimum) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeStep(0),
      .y = AnimatedParameterData<int16_t>::MakeStep(-129),
      .z = AnimatedParameterData<int16_t>::MakeStep(0),
  };

  EXPECT_THAT(CartesianPositionData::Create(AnimationType::kStep,
                                            CartesianBitDepth::k8Bit, pos),
              Not(IsOk()));
}

TEST(Create, ReturnsErrorWhen8BitEndPointExceedsMaximum) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeInterLinear(128),
      .y = AnimatedParameterData<int16_t>::MakeInterLinear(0),
      .z = AnimatedParameterData<int16_t>::MakeInterLinear(0),
  };

  EXPECT_THAT(CartesianPositionData::Create(AnimationType::kInterLinear,
                                            CartesianBitDepth::k8Bit, pos),
              Not(IsOk()));
}

TEST(Create, ReturnsErrorWhen8BitControlPointExceedsMaximum) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeInterBezier(0, 128, 5),
      .y = AnimatedParameterData<int16_t>::MakeInterBezier(0, 0, 5),
      .z = AnimatedParameterData<int16_t>::MakeInterBezier(0, 0, 5),
  };

  EXPECT_THAT(CartesianPositionData::Create(AnimationType::kInterBezier,
                                            CartesianBitDepth::k8Bit, pos),
              Not(IsOk()));
}

TEST(Create, ReturnsErrorWhenAnimationTypeMismatchesX) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeStep(0),
      .y = AnimatedParameterData<int16_t>::MakeInterLinear(0),
      .z = AnimatedParameterData<int16_t>::MakeInterLinear(0),
  };

  EXPECT_THAT(CartesianPositionData::Create(AnimationType::kInterLinear,
                                            CartesianBitDepth::k8Bit, pos),
              Not(IsOk()));
}

TEST(Create, ReturnsErrorWhenAnimationTypeMismatchesY) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeStep(0),
      .y = AnimatedParameterData<int16_t>::MakeLinear(0, 0),
      .z = AnimatedParameterData<int16_t>::MakeStep(0),
  };

  EXPECT_THAT(CartesianPositionData::Create(AnimationType::kStep,
                                            CartesianBitDepth::k8Bit, pos),
              Not(IsOk()));
}

TEST(Create, ReturnsErrorWhenAnimationTypeMismatchesZ) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeStep(0),
      .y = AnimatedParameterData<int16_t>::MakeStep(0),
      .z = AnimatedParameterData<int16_t>::MakeLinear(0, 0),
  };

  EXPECT_THAT(CartesianPositionData::Create(AnimationType::kStep,
                                            CartesianBitDepth::k8Bit, pos),
              Not(IsOk()));
}

TEST(Create, ReturnsErrorForInvalidBitDepth) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeStep(0),
      .y = AnimatedParameterData<int16_t>::MakeStep(0),
      .z = AnimatedParameterData<int16_t>::MakeStep(0),
  };

  EXPECT_THAT(
      CartesianPositionData::Create(AnimationType::kStep,
                                    static_cast<CartesianBitDepth>(24), pos),
      Not(IsOk()));
}

// ============================================================================
// CreateDual (Dual Points) Tests
// ============================================================================

TEST(CreateDual, CreatesDualPointStepAnimation8Bit) {
  CartesianPosition pos1{
      .x = AnimatedParameterData<int16_t>::MakeStep(1),
      .y = AnimatedParameterData<int16_t>::MakeStep(2),
      .z = AnimatedParameterData<int16_t>::MakeStep(3),
  };
  CartesianPosition pos2{
      .x = AnimatedParameterData<int16_t>::MakeStep(4),
      .y = AnimatedParameterData<int16_t>::MakeStep(5),
      .z = AnimatedParameterData<int16_t>::MakeStep(6),
  };

  auto data = CartesianPositionData::CreateDual(
      AnimationType::kStep, CartesianBitDepth::k8Bit, pos1, pos2);

  ASSERT_THAT(data, IsOk());
  EXPECT_TRUE(data->is_dual());
  EXPECT_EQ(data->animation_type(), AnimationType::kStep);
  EXPECT_EQ(data->bit_depth(), CartesianBitDepth::k8Bit);
  EXPECT_EQ(*data->first_position().x.start_point_value(), 1);
  ASSERT_TRUE(data->second_position().has_value());
  EXPECT_EQ(*data->second_position()->x.start_point_value(), 4);
}

TEST(CreateDual, ReturnsErrorForDualPointLinearAnimation16Bit) {
  CartesianPosition pos1{
      .x = AnimatedParameterData<int16_t>::MakeLinear(1000, 2000),
      .y = AnimatedParameterData<int16_t>::MakeLinear(3000, 4000),
      .z = AnimatedParameterData<int16_t>::MakeLinear(5000, 6000),
  };
  CartesianPosition pos2{
      .x = AnimatedParameterData<int16_t>::MakeLinear(7000, 8000),
      .y = AnimatedParameterData<int16_t>::MakeLinear(9000, 10000),
      .z = AnimatedParameterData<int16_t>::MakeLinear(11000, 12000),
  };

  auto data = CartesianPositionData::CreateDual(
      AnimationType::kLinear, CartesianBitDepth::k16Bit, pos1, pos2);

  EXPECT_THAT(data, Not(IsOk()));
}

TEST(CreateDual, ReturnsErrorForDualPointBezierAnimation16Bit) {
  CartesianPosition pos1{
      .x = AnimatedParameterData<int16_t>::MakeBezier(1000, 2000, 1500, 64),
      .y = AnimatedParameterData<int16_t>::MakeBezier(3000, 4000, 3500, 64),
      .z = AnimatedParameterData<int16_t>::MakeBezier(5000, 6000, 5500, 64),
  };
  CartesianPosition pos2{
      .x = AnimatedParameterData<int16_t>::MakeBezier(7000, 8000, 7500, 64),
      .y = AnimatedParameterData<int16_t>::MakeBezier(9000, 10000, 9500, 64),
      .z = AnimatedParameterData<int16_t>::MakeBezier(11000, 12000, 11500, 64),
  };

  auto data = CartesianPositionData::CreateDual(
      AnimationType::kBezier, CartesianBitDepth::k16Bit, pos1, pos2);

  EXPECT_THAT(data, Not(IsOk()));
}

TEST(CreateDual, CreatesDualPointInterLinearAnimation8Bit) {
  CartesianPosition pos1{
      .x = AnimatedParameterData<int16_t>::MakeInterLinear(1),
      .y = AnimatedParameterData<int16_t>::MakeInterLinear(2),
      .z = AnimatedParameterData<int16_t>::MakeInterLinear(3),
  };
  CartesianPosition pos2{
      .x = AnimatedParameterData<int16_t>::MakeInterLinear(4),
      .y = AnimatedParameterData<int16_t>::MakeInterLinear(5),
      .z = AnimatedParameterData<int16_t>::MakeInterLinear(6),
  };

  auto data = CartesianPositionData::CreateDual(
      AnimationType::kInterLinear, CartesianBitDepth::k8Bit, pos1, pos2);

  ASSERT_THAT(data, IsOk());
  EXPECT_TRUE(data->is_dual());
  EXPECT_EQ(data->animation_type(), AnimationType::kInterLinear);
  EXPECT_EQ(data->bit_depth(), CartesianBitDepth::k8Bit);
  EXPECT_EQ(*data->first_position().x.end_point_value(), 1);
  ASSERT_TRUE(data->second_position().has_value());
  EXPECT_EQ(*data->second_position()->x.end_point_value(), 4);
}

TEST(CreateDual, CreatesDualPointInterLinearAnimation16Bit) {
  CartesianPosition pos1{
      .x = AnimatedParameterData<int16_t>::MakeInterLinear(2000),
      .y = AnimatedParameterData<int16_t>::MakeInterLinear(4000),
      .z = AnimatedParameterData<int16_t>::MakeInterLinear(6000),
  };
  CartesianPosition pos2{
      .x = AnimatedParameterData<int16_t>::MakeInterLinear(8000),
      .y = AnimatedParameterData<int16_t>::MakeInterLinear(10000),
      .z = AnimatedParameterData<int16_t>::MakeInterLinear(12000),
  };

  auto data = CartesianPositionData::CreateDual(
      AnimationType::kInterLinear, CartesianBitDepth::k16Bit, pos1, pos2);

  ASSERT_THAT(data, IsOk());
  EXPECT_TRUE(data->is_dual());
  EXPECT_EQ(data->animation_type(), AnimationType::kInterLinear);
  EXPECT_EQ(data->bit_depth(), CartesianBitDepth::k16Bit);
  EXPECT_EQ(*data->first_position().x.end_point_value(), 2000);
  ASSERT_TRUE(data->second_position().has_value());
  EXPECT_EQ(*data->second_position()->x.end_point_value(), 8000);
}

TEST(CreateDual, CreatesDualPointInterBezierAnimation16Bit) {
  CartesianPosition pos1{
      .x = AnimatedParameterData<int16_t>::MakeInterBezier(2000, 1500, 32),
      .y = AnimatedParameterData<int16_t>::MakeInterBezier(4000, 3500, 64),
      .z = AnimatedParameterData<int16_t>::MakeInterBezier(6000, 5500, 96),
  };
  CartesianPosition pos2{
      .x = AnimatedParameterData<int16_t>::MakeInterBezier(8000, 7500, 128),
      .y = AnimatedParameterData<int16_t>::MakeInterBezier(10000, 9500, 160),
      .z = AnimatedParameterData<int16_t>::MakeInterBezier(12000, 11500, 192),
  };

  auto data = CartesianPositionData::CreateDual(
      AnimationType::kInterBezier, CartesianBitDepth::k16Bit, pos1, pos2);

  ASSERT_THAT(data, IsOk());
  EXPECT_TRUE(data->is_dual());
  EXPECT_EQ(data->animation_type(), AnimationType::kInterBezier);
  EXPECT_EQ(data->bit_depth(), CartesianBitDepth::k16Bit);
  EXPECT_EQ(*data->first_position().x.control_point_value(), 1500);
  EXPECT_EQ(*data->first_position().z.control_point_relative_time(), 96);
  ASSERT_TRUE(data->second_position().has_value());
  EXPECT_EQ(*data->second_position()->x.control_point_value(), 7500);
  EXPECT_EQ(*data->second_position()->z.control_point_relative_time(), 192);
}

TEST(CreateDual, ReturnsErrorWhenFirstPositionCoordinateOutOfBounds) {
  CartesianPosition pos1{
      .x = AnimatedParameterData<int16_t>::MakeStep(128),
      .y = AnimatedParameterData<int16_t>::MakeStep(0),
      .z = AnimatedParameterData<int16_t>::MakeStep(0),
  };
  CartesianPosition pos2{
      .x = AnimatedParameterData<int16_t>::MakeStep(0),
      .y = AnimatedParameterData<int16_t>::MakeStep(0),
      .z = AnimatedParameterData<int16_t>::MakeStep(0),
  };

  EXPECT_THAT(CartesianPositionData::CreateDual(
                  AnimationType::kStep, CartesianBitDepth::k8Bit, pos1, pos2),
              Not(IsOk()));
}

TEST(CreateDual, ReturnsErrorWhenSecondPositionCoordinateOutOfBounds) {
  CartesianPosition pos1{
      .x = AnimatedParameterData<int16_t>::MakeStep(0),
      .y = AnimatedParameterData<int16_t>::MakeStep(0),
      .z = AnimatedParameterData<int16_t>::MakeStep(0),
  };
  CartesianPosition pos2{
      .x = AnimatedParameterData<int16_t>::MakeStep(0),
      .y = AnimatedParameterData<int16_t>::MakeStep(-129),
      .z = AnimatedParameterData<int16_t>::MakeStep(0),
  };

  EXPECT_THAT(CartesianPositionData::CreateDual(
                  AnimationType::kStep, CartesianBitDepth::k8Bit, pos1, pos2),
              Not(IsOk()));
}

TEST(CreateDual, ReturnsErrorWhenSecondPositionAnimationTypeMismatches) {
  CartesianPosition pos1{
      .x = AnimatedParameterData<int16_t>::MakeStep(0),
      .y = AnimatedParameterData<int16_t>::MakeStep(0),
      .z = AnimatedParameterData<int16_t>::MakeStep(0),
  };
  CartesianPosition pos2{
      .x = AnimatedParameterData<int16_t>::MakeLinear(0, 0),
      .y = AnimatedParameterData<int16_t>::MakeLinear(0, 0),
      .z = AnimatedParameterData<int16_t>::MakeLinear(0, 0),
  };

  EXPECT_THAT(CartesianPositionData::CreateDual(
                  AnimationType::kStep, CartesianBitDepth::k8Bit, pos1, pos2),
              Not(IsOk()));
}

TEST(CreateDual, ReturnsErrorForInvalidBitDepth) {
  CartesianPosition pos1{
      .x = AnimatedParameterData<int16_t>::MakeStep(0),
      .y = AnimatedParameterData<int16_t>::MakeStep(0),
      .z = AnimatedParameterData<int16_t>::MakeStep(0),
  };
  CartesianPosition pos2{
      .x = AnimatedParameterData<int16_t>::MakeStep(0),
      .y = AnimatedParameterData<int16_t>::MakeStep(0),
      .z = AnimatedParameterData<int16_t>::MakeStep(0),
  };

  EXPECT_THAT(
      CartesianPositionData::CreateDual(
          AnimationType::kStep, static_cast<CartesianBitDepth>(24), pos1, pos2),
      Not(IsOk()));
}

// ============================================================================
// Write - Single Point Tests
// ============================================================================

TEST(Write, StepAnimationWritesCorrectly8Bit) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeStep(5),
      .y = AnimatedParameterData<int16_t>::MakeStep(-10),
      .z = AnimatedParameterData<int16_t>::MakeStep(100),
  };
  const auto data = CartesianPositionData::Create(
      AnimationType::kStep, CartesianBitDepth::k8Bit, pos);
  ASSERT_THAT(data, IsOk());

  WriteBitBuffer wb(4);
  EXPECT_THAT(data->Write(wb), IsOk());
  EXPECT_EQ(wb.bit_buffer(), (std::vector<uint8_t>{
                                 // `animation_type`
                                 0x00,
                                 // `x`
                                 5,
                                 // `y` (-10 = 246)
                                 246,
                                 // `z`
                                 100,
                             }));
}

TEST(Write, InterLinearAnimationWritesCorrectly8Bit) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeInterLinear(2),
      .y = AnimatedParameterData<int16_t>::MakeInterLinear(-3),
      .z = AnimatedParameterData<int16_t>::MakeInterLinear(0),
  };
  const auto data = CartesianPositionData::Create(
      AnimationType::kInterLinear, CartesianBitDepth::k8Bit, pos);
  ASSERT_THAT(data, IsOk());

  WriteBitBuffer wb(4);
  EXPECT_THAT(data->Write(wb), IsOk());

  EXPECT_EQ(wb.bit_buffer(), (std::vector<uint8_t>{
                                 // `animation_type` (3 = kInterLinear)
                                 0x03,
                                 // `x` end
                                 0x02,
                                 // `y` end (-3 = 253)
                                 253,
                                 // `z` end
                                 0x00,
                             }));
  auto rb = MemoryBasedReadBitBuffer::CreateFromSpan(
      absl::MakeConstSpan(wb.bit_buffer()));
  const auto round_tripped = CartesianPositionData::CreateFromBuffer(
      *rb, CartesianBitDepth::k8Bit, /*is_dual=*/false);
  ASSERT_THAT(round_tripped, IsOk());
  EXPECT_EQ(*round_tripped, *data);
}

TEST(Write, InterBezierAnimationWritesCorrectly8Bit) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeInterBezier(2, 3, 5),
      .y = AnimatedParameterData<int16_t>::MakeInterBezier(-3, -4, 10),
      .z = AnimatedParameterData<int16_t>::MakeInterBezier(0, 50, 15),
  };
  const auto data = CartesianPositionData::Create(
      AnimationType::kInterBezier, CartesianBitDepth::k8Bit, pos);
  ASSERT_THAT(data, IsOk());

  WriteBitBuffer wb(10);
  EXPECT_THAT(data->Write(wb), IsOk());

  EXPECT_EQ(wb.bit_buffer(), (std::vector<uint8_t>{
                                 // `animation_type` (4 = kInterBezier)
                                 0x04,
                                 // `x` end, control, rel_time
                                 0x02,
                                 0x03,
                                 0x05,
                                 // `y` end (-3 = 253), control (-4 = 252),
                                 // rel_time
                                 253,
                                 252,
                                 0x0a,
                                 // `z` end, control, rel_time
                                 0x00,
                                 50,
                                 0x0f,
                             }));
  auto rb = MemoryBasedReadBitBuffer::CreateFromSpan(
      absl::MakeConstSpan(wb.bit_buffer()));
  const auto round_tripped = CartesianPositionData::CreateFromBuffer(
      *rb, CartesianBitDepth::k8Bit, /*is_dual=*/false);
  ASSERT_THAT(round_tripped, IsOk());
  EXPECT_EQ(*round_tripped, *data);
}

TEST(Write, StepAnimationWritesCorrectly16Bit) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeStep(1),
      .y = AnimatedParameterData<int16_t>::MakeStep(-2),
      .z = AnimatedParameterData<int16_t>::MakeStep(32767),
  };
  const auto data = CartesianPositionData::Create(
      AnimationType::kStep, CartesianBitDepth::k16Bit, pos);
  ASSERT_THAT(data, IsOk());

  WriteBitBuffer wb(7);
  EXPECT_THAT(data->Write(wb), IsOk());
  EXPECT_EQ(wb.bit_buffer(), (std::vector<uint8_t>{
                                 // `animation_type`
                                 0x00,
                                 // `x` start_value (1)
                                 0x00,
                                 0x01,
                                 // `y` start_value (-2)
                                 0xff,
                                 0xfe,
                                 // `z` start_value (32767)
                                 0x7f,
                                 0xff,
                             }));
}

TEST(Write, InterLinearAnimationWritesCorrectly16Bit) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeInterLinear(2),
      .y = AnimatedParameterData<int16_t>::MakeInterLinear(-3),
      .z = AnimatedParameterData<int16_t>::MakeInterLinear(32767),
  };
  const auto data = CartesianPositionData::Create(
      AnimationType::kInterLinear, CartesianBitDepth::k16Bit, pos);
  ASSERT_THAT(data, IsOk());

  WriteBitBuffer wb(7);
  EXPECT_THAT(data->Write(wb), IsOk());

  EXPECT_EQ(wb.bit_buffer(), (std::vector<uint8_t>{
                                 // `animation_type` (3 = kInterLinear)
                                 0x03,
                                 // `x` end (2)
                                 0x00,
                                 0x02,
                                 // `y` end (-3)
                                 0xff,
                                 0xfd,
                                 // `z` end (32767)
                                 0x7f,
                                 0xff,
                             }));
  auto rb = MemoryBasedReadBitBuffer::CreateFromSpan(
      absl::MakeConstSpan(wb.bit_buffer()));
  const auto round_tripped = CartesianPositionData::CreateFromBuffer(
      *rb, CartesianBitDepth::k16Bit, /*is_dual=*/false);
  ASSERT_THAT(round_tripped, IsOk());
  EXPECT_EQ(*round_tripped, *data);
}

TEST(Write, InterBezierAnimationWritesCorrectly16Bit) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeInterBezier(2, 3, 5),
      .y = AnimatedParameterData<int16_t>::MakeInterBezier(-3, -4, 10),
      .z = AnimatedParameterData<int16_t>::MakeInterBezier(0, 50, 15),
  };
  const auto data = CartesianPositionData::Create(
      AnimationType::kInterBezier, CartesianBitDepth::k16Bit, pos);
  ASSERT_THAT(data, IsOk());

  WriteBitBuffer wb(16);
  EXPECT_THAT(data->Write(wb), IsOk());

  EXPECT_EQ(wb.bit_buffer(), (std::vector<uint8_t>{
                                 // `animation_type` (4 = kInterBezier)
                                 0x04,
                                 // `x` end (2), control (3), rel_time (5)
                                 0x00,
                                 0x02,
                                 0x00,
                                 0x03,
                                 0x05,
                                 // `y` end (-3), control (-4), rel_time (10)
                                 0xff,
                                 0xfd,
                                 0xff,
                                 0xfc,
                                 0x0a,
                                 // `z` end (0), control (50), rel_time (15)
                                 0x00,
                                 0x00,
                                 0x00,
                                 0x32,
                                 0x0f,
                             }));
  auto rb = MemoryBasedReadBitBuffer::CreateFromSpan(
      absl::MakeConstSpan(wb.bit_buffer()));
  const auto round_tripped = CartesianPositionData::CreateFromBuffer(
      *rb, CartesianBitDepth::k16Bit, /*is_dual=*/false);
  ASSERT_THAT(round_tripped, IsOk());
  EXPECT_EQ(*round_tripped, *data);
}

// ============================================================================
// Write - Dual Point Tests
// ============================================================================

TEST(Write, StepAnimationWritesCorrectlyForDualPoints8Bit) {
  CartesianPosition pos1{
      .x = AnimatedParameterData<int16_t>::MakeStep(1),
      .y = AnimatedParameterData<int16_t>::MakeStep(2),
      .z = AnimatedParameterData<int16_t>::MakeStep(3),
  };
  CartesianPosition pos2{
      .x = AnimatedParameterData<int16_t>::MakeStep(4),
      .y = AnimatedParameterData<int16_t>::MakeStep(5),
      .z = AnimatedParameterData<int16_t>::MakeStep(6),
  };
  const auto data = CartesianPositionData::CreateDual(
      AnimationType::kStep, CartesianBitDepth::k8Bit, pos1, pos2);
  ASSERT_THAT(data, IsOk());

  WriteBitBuffer wb(7);
  EXPECT_THAT(data->Write(wb), IsOk());
  EXPECT_EQ(wb.bit_buffer(), (std::vector<uint8_t>{
                                 0x00,
                                 0x01,
                                 0x02,
                                 0x03,
                                 0x04,
                                 0x05,
                                 0x06,
                             }));
}

TEST(Write, StepAnimationWritesCorrectlyForDualPoints16Bit) {
  CartesianPosition pos1{
      .x = AnimatedParameterData<int16_t>::MakeStep(1),
      .y = AnimatedParameterData<int16_t>::MakeStep(2),
      .z = AnimatedParameterData<int16_t>::MakeStep(3),
  };
  CartesianPosition pos2{
      .x = AnimatedParameterData<int16_t>::MakeStep(4),
      .y = AnimatedParameterData<int16_t>::MakeStep(5),
      .z = AnimatedParameterData<int16_t>::MakeStep(6),
  };
  const auto data = CartesianPositionData::CreateDual(
      AnimationType::kStep, CartesianBitDepth::k16Bit, pos1, pos2);
  ASSERT_THAT(data, IsOk());

  WriteBitBuffer wb(13);
  EXPECT_THAT(data->Write(wb), IsOk());
  EXPECT_EQ(wb.bit_buffer(), (std::vector<uint8_t>{
                                 0x00,
                                 0x00,
                                 0x01,
                                 0x00,
                                 0x02,
                                 0x00,
                                 0x03,
                                 0x00,
                                 0x04,
                                 0x00,
                                 0x05,
                                 0x00,
                                 0x06,
                             }));
}

TEST(Write, InterLinearAnimationWritesCorrectlyForDualPoints8Bit) {
  CartesianPosition pos1{
      .x = AnimatedParameterData<int16_t>::MakeInterLinear(1),
      .y = AnimatedParameterData<int16_t>::MakeInterLinear(2),
      .z = AnimatedParameterData<int16_t>::MakeInterLinear(3),
  };
  CartesianPosition pos2{
      .x = AnimatedParameterData<int16_t>::MakeInterLinear(4),
      .y = AnimatedParameterData<int16_t>::MakeInterLinear(5),
      .z = AnimatedParameterData<int16_t>::MakeInterLinear(6),
  };
  const auto data = CartesianPositionData::CreateDual(
      AnimationType::kInterLinear, CartesianBitDepth::k8Bit, pos1, pos2);
  ASSERT_THAT(data, IsOk());

  WriteBitBuffer wb(7);
  EXPECT_THAT(data->Write(wb), IsOk());

  EXPECT_EQ(wb.bit_buffer(),
            (std::vector<uint8_t>{0x03, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06}));
  auto rb = MemoryBasedReadBitBuffer::CreateFromSpan(
      absl::MakeConstSpan(wb.bit_buffer()));
  const auto round_tripped = CartesianPositionData::CreateFromBuffer(
      *rb, CartesianBitDepth::k8Bit, /*is_dual=*/true);
  ASSERT_THAT(round_tripped, IsOk());
  EXPECT_EQ(*round_tripped, *data);
}

TEST(Write, InterBezierAnimationWritesCorrectlyForDualPoints16Bit) {
  CartesianPosition pos1{
      .x = AnimatedParameterData<int16_t>::MakeInterBezier(1, 2, 10),
      .y = AnimatedParameterData<int16_t>::MakeInterBezier(3, 4, 20),
      .z = AnimatedParameterData<int16_t>::MakeInterBezier(5, 6, 30),
  };
  CartesianPosition pos2{
      .x = AnimatedParameterData<int16_t>::MakeInterBezier(7, 8, 40),
      .y = AnimatedParameterData<int16_t>::MakeInterBezier(9, 10, 50),
      .z = AnimatedParameterData<int16_t>::MakeInterBezier(11, 12, 60),
  };
  const auto data = CartesianPositionData::CreateDual(
      AnimationType::kInterBezier, CartesianBitDepth::k16Bit, pos1, pos2);
  ASSERT_THAT(data, IsOk());

  WriteBitBuffer wb(31);
  EXPECT_THAT(data->Write(wb), IsOk());

  auto rb = MemoryBasedReadBitBuffer::CreateFromSpan(
      absl::MakeConstSpan(wb.bit_buffer()));
  const auto round_tripped = CartesianPositionData::CreateFromBuffer(
      *rb, CartesianBitDepth::k16Bit, /*is_dual=*/true);
  ASSERT_THAT(round_tripped, IsOk());
  EXPECT_EQ(*round_tripped, *data);
}

// ============================================================================
// AbslStringify / ToString Tests
// ============================================================================

TEST(AbslStringify, FormatsStepAnimationForSinglePoint) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeStep(5),
      .y = AnimatedParameterData<int16_t>::MakeStep(-10),
      .z = AnimatedParameterData<int16_t>::MakeStep(100),
  };
  const auto data = CartesianPositionData::Create(
      AnimationType::kStep, CartesianBitDepth::k8Bit, pos);
  ASSERT_THAT(data, IsOk());

  const std::string formatted = absl::StrCat(*data);

  EXPECT_EQ(formatted,
            "    animation_type= 0\n"
            "    x:\n"
            "     // Step\n"
            "     start_point_value= 5\n"
            "    y:\n"
            "     // Step\n"
            "     start_point_value= -10\n"
            "    z:\n"
            "     // Step\n"
            "     start_point_value= 100");
}

TEST(AbslStringify, FormatsInterLinearAnimationForSinglePoint8Bit) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeInterLinear(2),
      .y = AnimatedParameterData<int16_t>::MakeInterLinear(-3),
      .z = AnimatedParameterData<int16_t>::MakeInterLinear(0),
  };
  const auto data = CartesianPositionData::Create(
      AnimationType::kInterLinear, CartesianBitDepth::k8Bit, pos);
  ASSERT_THAT(data, IsOk());

  const std::string formatted = absl::StrCat(*data);

  EXPECT_EQ(formatted,
            "    animation_type= 3\n"
            "    x:\n"
            "     // InterLinear\n"
            "     end_point_value= 2\n"
            "    y:\n"
            "     // InterLinear\n"
            "     end_point_value= -3\n"
            "    z:\n"
            "     // InterLinear\n"
            "     end_point_value= 0");
}

TEST(AbslStringify, FormatsInterBezierAnimationForSinglePoint8Bit) {
  CartesianPosition pos{
      .x = AnimatedParameterData<int16_t>::MakeInterBezier(2, 3, 5),
      .y = AnimatedParameterData<int16_t>::MakeInterBezier(-3, -4, 10),
      .z = AnimatedParameterData<int16_t>::MakeInterBezier(0, 50, 15),
  };
  const auto data = CartesianPositionData::Create(
      AnimationType::kInterBezier, CartesianBitDepth::k8Bit, pos);
  ASSERT_THAT(data, IsOk());

  const std::string formatted = absl::StrCat(*data);

  EXPECT_EQ(formatted,
            "    animation_type= 4\n"
            "    x:\n"
            "     // InterBezier\n"
            "     end_point_value= 2\n"
            "     control_point_value= 3\n"
            "     control_point_relative_time= 5\n"
            "    y:\n"
            "     // InterBezier\n"
            "     end_point_value= -3\n"
            "     control_point_value= -4\n"
            "     control_point_relative_time= 10\n"
            "    z:\n"
            "     // InterBezier\n"
            "     end_point_value= 0\n"
            "     control_point_value= 50\n"
            "     control_point_relative_time= 15");
}

TEST(AbslStringify, FormatsStepAnimationForDualPoints) {
  CartesianPosition pos1{
      .x = AnimatedParameterData<int16_t>::MakeStep(1),
      .y = AnimatedParameterData<int16_t>::MakeStep(2),
      .z = AnimatedParameterData<int16_t>::MakeStep(3),
  };
  CartesianPosition pos2{
      .x = AnimatedParameterData<int16_t>::MakeStep(4),
      .y = AnimatedParameterData<int16_t>::MakeStep(5),
      .z = AnimatedParameterData<int16_t>::MakeStep(6),
  };
  const auto data = CartesianPositionData::CreateDual(
      AnimationType::kStep, CartesianBitDepth::k8Bit, pos1, pos2);
  ASSERT_THAT(data, IsOk());

  const std::string formatted = absl::StrCat(*data);

  EXPECT_EQ(formatted,
            "    animation_type= 0\n"
            "    first_x:\n"
            "     // Step\n"
            "     start_point_value= 1\n"
            "    first_y:\n"
            "     // Step\n"
            "     start_point_value= 2\n"
            "    first_z:\n"
            "     // Step\n"
            "     start_point_value= 3\n"
            "    second_x:\n"
            "     // Step\n"
            "     start_point_value= 4\n"
            "    second_y:\n"
            "     // Step\n"
            "     start_point_value= 5\n"
            "    second_z:\n"
            "     // Step\n"
            "     start_point_value= 6");
}

}  // namespace
}  // namespace iamf_tools
