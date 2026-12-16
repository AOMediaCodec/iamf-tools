/*
 * Copyright (c) 2025, Alliance for Open Media. All rights reserved
 *
 * This source code is subject to the terms of the BSD 3-Clause Clear License
 * and the Alliance for Open Media Patent License 1.0. If the BSD 3-Clause Clear
 * License was not distributed with this source code in the LICENSE file, you
 * can obtain it at www.aomedia.org/license/software-license/bsd-3-c-c. If the
 * Alliance for Open Media Patent License 1.0 was not distributed with this
 * source code in the PATENTS file, you can obtain it at
 * www.aomedia.org/license/patent.
 */

#ifndef CLI_PROTO_CONVERSION_CODEC_CONFIG_UTILS_H_
#define CLI_PROTO_CONVERSION_CODEC_CONFIG_UTILS_H_

#include "absl/status/statusor.h"
#include "iamf/cli/proto/codec_config.pb.h"
#include "iamf/obu/audio_element.h"
#include "iamf/obu/substream_channel_count.h"
#include "iamf/obu/types.h"

// These defines are not part of an official API and are likely to change or be
// removed. Please do not depend on them.
#ifndef IAMF_TOOLS_DISABLE_OPUS_ENCODER
#include "iamf/cli/codec/opus_encoder.h"
#endif

namespace iamf_tools {

#ifndef IAMF_TOOLS_DISABLE_OPUS_ENCODER
/*!\brief Creates `OpusEncoder::Settings` from the input protocol buffer.
 *
 * \param opus_encoder_metadata  Input protocol buffer.
 * \param channel_count Number of substream channels.
 * \param substream_id Substream ID.
 * \param audio_element_type Type of Audio Element being encoded.
 * \return `OpusEncoder::Settings` on success. A specific status on failure.
 */
absl::StatusOr<OpusEncoder::Settings> CreateOpusEncoderSettings(
    const iamf_tools_cli_proto::OpusEncoderMetadata& opus_encoder_metadata,
    SubstreamChannelCount channel_count, DecodedUleb128 substream_id,
    AudioElementObu::AudioElementType audio_element_type);
#endif

}  // namespace iamf_tools

#endif  // CLI_PROTO_CONVERSION_CODEC_CONFIG_UTILS_H_
