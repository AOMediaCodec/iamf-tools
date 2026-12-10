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
#ifndef CLI_RESOLVED_POSITION_DATA_H_
#define CLI_RESOLVED_POSITION_DATA_H_

#include <optional>
#include <utility>
#include <variant>

#include "absl/status/statusor.h"
#include "iamf/obu/cartesian_position_data.h"
#include "iamf/obu/polar_position_data.h"

namespace iamf_tools {

/*!\brief Resolved polar positions for one or two objects.
 *
 * Guarantees explicit `kStep` or `kLinear` animation matching across all axes
 * and objects, and IAMF polar bounds (azimuth `[-180, 180]`, elevation
 * `[-90, 90]`, distance `[0, 127]`).
 */
class ResolvedPolarPositions {
 public:
  /*!\brief Creates resolved polar positions.
   *
   * \param first_position First object's resolved polar position.
   * \param second_position Optional second object's resolved polar position.
   * \return Resolved polar positions or `absl::InvalidArgumentError`.
   */
  static absl::StatusOr<ResolvedPolarPositions> Create(
      PolarPosition first_position,
      std::optional<PolarPosition> second_position = std::nullopt);

  const PolarPosition& first_position() const { return first_position_; }
  const std::optional<PolarPosition>& second_position() const {
    return second_position_;
  }

 private:
  ResolvedPolarPositions(PolarPosition first_position,
                         std::optional<PolarPosition> second_position)
      : first_position_(std::move(first_position)),
        second_position_(std::move(second_position)) {}
  PolarPosition first_position_;
  std::optional<PolarPosition> second_position_;
};

/*!\brief Resolved Cartesian positions for one or two objects.
 *
 * Guarantees valid `CartesianBitDepth`, explicit `kStep`/`kLinear`/`kBezier`
 * animation matching across all axes/objects, and `[-128, 127]` for `k8Bit`.
 */
class ResolvedCartesianPositions {
 public:
  /*!\brief Creates resolved Cartesian positions.
   *
   * \param bit_depth Coordinate bit depth (`k8Bit` or `k16Bit`).
   * \param first_position First object's resolved Cartesian position.
   * \param second_position Optional second object's resolved position.
   * \return Resolved Cartesian positions or `absl::InvalidArgumentError`.
   */
  static absl::StatusOr<ResolvedCartesianPositions> Create(
      CartesianBitDepth bit_depth, CartesianPosition first_position,
      std::optional<CartesianPosition> second_position = std::nullopt);

  CartesianBitDepth bit_depth() const { return bit_depth_; }
  const CartesianPosition& first_position() const { return first_position_; }
  const std::optional<CartesianPosition>& second_position() const {
    return second_position_;
  }

 private:
  ResolvedCartesianPositions(CartesianBitDepth bit_depth,
                             CartesianPosition first_position,
                             std::optional<CartesianPosition> second_position)
      : bit_depth_(bit_depth),
        first_position_(std::move(first_position)),
        second_position_(std::move(second_position)) {}
  CartesianBitDepth bit_depth_;
  CartesianPosition first_position_;
  std::optional<CartesianPosition> second_position_;
};

/*!\brief Resolved polar or Cartesian position curves. */
using ResolvedPositionData =
    std::variant<ResolvedPolarPositions, ResolvedCartesianPositions>;

}  // namespace iamf_tools

#endif  // CLI_RESOLVED_POSITION_DATA_H_
