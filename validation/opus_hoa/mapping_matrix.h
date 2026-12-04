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
#ifndef OPUS_HOA_MAPPING_MATRIX_H_
#define OPUS_HOA_MAPPING_MATRIX_H_

#include <array>
#include <cstdint>

namespace iamf_tools {
namespace opus_hoa {

// External ground-truth Opus Channel Mapping Family 3 demixing reference data
// linked directly from upstream libopus (defined in src/mapping_matrix.c).
// Dimensions include 2 additional channels for non-diegetic stereo:
// - mapping_matrix_fourthoa_demixing_data: Fourth-Order Ambisonics
//   (4OA, N=4), 27x27 (25 HOA + 2 non-diegetic).
extern "C" {
extern const int16_t mapping_matrix_fourthoa_demixing_data[729];
}

// Helper function to derive the IAMF Ambisonics projection submatrix (dropping
// non-diegetic stereo head-locked loudspeaker virtual feeds) at runtime.
template <int OpusSize, int IamfSize>
std::array<int16_t, IamfSize * IamfSize> DeriveIamfDemixingMatrix(
    const int16_t* opus_matrix) {
  std::array<int16_t, IamfSize * IamfSize> iamf_matrix = {};
  for (int col = 0; col < IamfSize; ++col) {
    for (int row = 0; row < IamfSize; ++row) {
      iamf_matrix[col * IamfSize + row] = opus_matrix[col * OpusSize + row];
    }
  }
  return iamf_matrix;
}

// Legacy IAMF projection reference matrix for 3OA (16 rows x 16 cols), frozen
// from libopus 1.6.1 so upgrading libopus does not drop legacy acceptance.
inline constexpr std::array<int16_t, 256> kIamfDemixingMatrix3OALegacy = {
    8192,   8192,   8192,   8192,   8192,   8192,   8192,   8192,   8192,
    8192,   8192,   8192,   8192,   8192,   8192,   8192,   0,      -9779,
    9779,   6263,   8857,   0,      6263,   13829,  9779,   -13829, 0,
    -6263,  0,      -8857,  -6263,  -9779,  -3413,  3413,   3413,   -11359,
    11359,  11359,  -11359, -3413,  3413,   -3413,  -3413,  -11359, 11359,
    11359,  -11359, 3413,   13829,  9779,   -9779,  6263,   0,      8857,
    -6263,  0,      9779,   0,      -13829, 6263,   -8857,  0,      -6263,
    -9779,  0,      -15617, -15617, 6406,   0,      0,      -6406,  0,
    15617,  0,      0,      -6406,  0,      0,      6406,   15617,  0,
    -5003,  5003,   -10664, 15081,  0,      -10664, -7075,  5003,   7075,
    0,      10664,  0,      -15081, 10664,  -5003,  -8176,  -8176,  -8176,
    8208,   8208,   8208,   8208,   -8176,  -8176,  -8176,  -8176,  8208,
    8208,   8208,   8208,   -8176,  -7075,  5003,   -5003,  -10664, 0,
    15081,  10664,  0,      5003,   0,      7075,   -10664, -15081, 0,
    10664,  -5003,  15617,  0,      0,      0,      -6406,  6406,   0,
    -15617, 0,      -15617, 15617,  0,      6406,   -6406,  0,      0,
    0,      -11393, 11393,  2993,   -4233,  0,      2993,   -16112, 11393,
    16112,  0,      -2993,  0,      4233,   -2993,  -11393, 0,      -9974,
    -9974,  -13617, 0,      0,      13617,  0,      9974,   0,      0,
    13617,  0,      0,      -13617, 9974,   0,      5579,   -5579,  10185,
    14403,  0,      10185,  -7890,  -5579,  7890,   0,      -10185, 0,
    -14403, -10185, 5579,   11826,  -11826, -11826, -901,   901,    901,
    -901,   11826,  -11826, 11826,  11826,  -901,   901,    901,    -901,
    -11826, -7890,  -5579,  5579,   10185,  0,      14403,  -10185, 0,
    -5579,  0,      7890,   10185,  -14403, 0,      -10185, 5579,   -9974,
    0,      0,      0,      -13617, 13617,  0,      9974,   0,      9974,
    -9974,  0,      13617,  -13617, 0,      0,      16112,  -11393, 11393,
    -2993,  0,      4233,   2993,   0,      -11393, 0,      -16112, -2993,
    -4233,  0,      2993,   11393,
};

// IAMF projection reference matrix for 3OA (16 rows x 16 cols) from upstream
// libopus (https://github.com/xiph/opus/pull/499), carried here until libopus
// is upgraded past 1.6.1.
inline constexpr std::array<int16_t, 256> kIamfDemixingMatrix3OA = {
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

// IAMF projection reference matrix for 4OA (25 rows x 25 cols).
inline const auto kIamfDemixingMatrix4OA =
    DeriveIamfDemixingMatrix<27, 25>(mapping_matrix_fourthoa_demixing_data);

}  // namespace opus_hoa
}  // namespace iamf_tools

#endif  // OPUS_HOA_MAPPING_MATRIX_H_
