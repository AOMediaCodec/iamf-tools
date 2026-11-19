/*
 * Copyright (c) 2024, Alliance for Open Media. All rights reserved
 *
 * This source code is subject to the terms of the BSD 3-Clause Clear License
 * and the Alliance for Open Media Patent License 1.0. If the BSD 3-Clause Clear
 * License was not distributed with this source code in the LICENSE file, you
 * can obtain it at www.aomedia.org/license/software-license/bsd-3-c-c. If the
 * Alliance for Open Media Patent License 1.0 was not distributed with this
 * source code in the PATENTS file, you can obtain it at
 * www.aomedia.org/license/patent.
 */

#include "iamf/cli/adm_to_user_metadata/adm/wav_file_splicer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "absl/log/absl_check.h"
#include "absl/log/absl_log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "iamf/cli/adm_to_user_metadata/adm/adm_elements.h"
#include "iamf/cli/adm_to_user_metadata/adm/bw64_reader.h"
#include "iamf/cli/adm_to_user_metadata/adm/format_info_chunk.h"
#include "iamf/cli/adm_to_user_metadata/adm/panner.h"
#include "iamf/cli/wav_writer.h"
#include "iamf/common/utils/macros.h"
#include "iamf/obu/ia_sequence_header.h"

namespace iamf_tools {
namespace adm_to_user_metadata {

namespace {

constexpr int32_t kBitsPerByte = 8;
constexpr size_t kSizeToFlush = 4096;

// Arbitrary limit on how many samples will be written to the wav file at
// once. Chosen to agree with `kSizeToFlush`, even if there are 16-bit
// samples and one channel.
constexpr size_t kMaxNumSamplesPerFrame = kSizeToFlush / 2;

// Error tolerance set to the minimum precision allowed by ADM file to describe
// timing related parameters.
constexpr double kErrorTolerance = 1e-5;
// Floating-point duration math can cause per-segment sample accumulation to
// round down, leaving at most one unread sample.
constexpr int64_t kMaxSpliceRoundingDriftSamples = 1;
// Total number of channels allowed per mix for the IAMF base enhanced profile.
constexpr int kMaxChannelsPerMixBaseEnhanced = 28;
// Max LFE channels allowed per mix for the IAMF base enhanced profile.
constexpr int kMaxLfeChannelsAllowed =
    kMaxChannelsPerMixBaseEnhanced - kOutputWavChannels;

// Reads back the `data` chunk of a wav file this tool has just written.
//
// The geometry of that file is not something to assume. `WavWriter` emits an
// extensible `fmt ` chunk plus a `fact` chunk whenever there is more than one
// pair of channels or more than 16 bits per sample, and a plain 16-byte
// `fmt ` chunk otherwise, which puts the `data` chunk header at offset 72 in
// the first case and at offset 36 in the second. Index the chunks the way
// `Bw64Reader` does instead of encoding either number here.
absl::StatusOr<Bw64Reader::ChunkInfo> ReadBackDataChunkInfo(
    std::istream& stream) {
  stream.clear();
  stream.seekg(0, std::ios::end);
  const auto file_size = static_cast<size_t>(stream.tellg());
  stream.clear();
  // Skip the "RIFF" ID, the RIFF chunk size and the "WAVE" ID.
  stream.seekg(Bw64Reader::kChunkHeaderOffset + Bw64Reader::kChunkNameSize);

  while (true) {
    std::vector<char> chunk_id(Bw64Reader::kChunkNameSize);
    uint32_t chunk_size = 0;
    if (!stream.read(chunk_id.data(), Bw64Reader::kChunkNameSize) ||
        !stream.read(reinterpret_cast<char*>(&chunk_size),
                     Bw64Reader::kChunkLengthSize)) {
      return absl::NotFoundError("Could not find a `data` chunk.");
    }
    const auto chunk_data_offset = static_cast<size_t>(stream.tellg());
    if (std::string(chunk_id.begin(), chunk_id.end()) == "data") {
      if (chunk_data_offset + chunk_size > file_size) {
        return absl::InvalidArgumentError(
            "The `data` chunk runs past the end of the file.");
      }
      return Bw64Reader::ChunkInfo{
          chunk_size, chunk_data_offset - Bw64Reader::kChunkHeaderOffset};
    }
    // Chunks are padded to an even number of bytes.
    stream.seekg(chunk_size + (chunk_size & 1), std::ios::cur);
  }
}

// Creates a map for the audioObject(s) and the audioTrack(s) present within.
std::vector<std::vector<int32_t>> GetAudioTracksForAudioObjects(
    const std::vector<struct AudioObject>& audio_objects) {
  std::vector<std::vector<int32_t>> audio_tracks_for_audio_objects(
      audio_objects.size(), std::vector<int32_t>());
  int32_t audio_object_index = -1;
  int32_t audio_track_index = -1;
  for (const auto& audio_object : audio_objects) {
    auto& audio_tracks_for_audio_object =
        audio_tracks_for_audio_objects[++audio_object_index];
    for ([[maybe_unused]] auto unused_audio_track :
         audio_object.audio_track_uid_ref) {
      audio_tracks_for_audio_object.push_back(++audio_track_index);
    }
  }
  return audio_tracks_for_audio_objects;
}

void AbortAllWavWriters(
    std::vector<std::unique_ptr<WavWriter>>& audio_object_index_to_wav_writer) {
  for (auto& wav_writer : audio_object_index_to_wav_writer) {
    wav_writer->Abort();
  }
}

absl::Status FlushToWavWriter(std::vector<uint8_t>& samples_to_flush,
                              WavWriter& wav_writer) {
  RETURN_IF_NOT_OK(wav_writer.WritePcmSamples(samples_to_flush));
  samples_to_flush.clear();
  return absl::OkStatus();
}

// Returns a vector of pairs, each with a segment size and wav writer index.
// Non-LFE segments use index 0, and LFE segments are indexed starting from 1.
//
// For e.g., consider an input wav with layout 3.1.2 (where the 4th channel
// corresponds to LFE).
// Channel layout : {L3, R3, Centre, LFE, Ltf3, Rtf3}
// Input LFE-Id list : {4}
//
// The segmentation required:[L3, R3, Centre]; [LFE]; [Ltf3, Rtf3]
// Segment layout obtained: <3,0>, <1,1>, <2,0>
absl::StatusOr<std::vector<std::pair<int, int>>> GenerateSegmentLayout(
    const std::vector<int>& lfe_ids, const int num_channels) {
  int previous_lfe_id = 0;
  for (const int lfe_id : lfe_ids) {
    if (lfe_id <= previous_lfe_id || lfe_id > num_channels) {
      return absl::InvalidArgumentError(
          "LFE channel IDs must be ordered, unique, and within the WAV "
          "channel count.");
    }
    previous_lfe_id = lfe_id;
  }

  std::vector<std::pair<int, int>> segment_layout;
  for (size_t lfe_index = 0; lfe_index <= lfe_ids.size(); ++lfe_index) {
    const int start_index = (lfe_index == 0) ? 0 : lfe_ids[lfe_index - 1];
    const int end_index =
        (lfe_index < lfe_ids.size()) ? lfe_ids[lfe_index] - 1 : num_channels;

    // Store the segment length corresponding to non-LFE channels and update the
    // wav writer index as 0.
    segment_layout.push_back({end_index - start_index, 0});

    // Store the segment length corresponding to LFE channel (always 1) and
    // update the wav writer index incrementally starting from 1.
    if (lfe_index < lfe_ids.size()) {
      segment_layout.push_back({1, lfe_index + 1});
    }
  }
  return segment_layout;
}

absl::Status ValidateFlushParameters(
    const std::vector<char>& buffer, const size_t bytes_to_read,
    const int num_channels, const int32_t bytes_per_sample,
    const std::vector<std::pair<int, int>>& segment_layout,
    const std::vector<std::unique_ptr<WavWriter>>& writers) {
  if (bytes_per_sample <= 0 || num_channels <= 0) {
    return absl::InvalidArgumentError(
        "Bytes per sample and channel count must be positive.");
  }
  const size_t bytes_per_frame =
      static_cast<size_t>(bytes_per_sample) * num_channels;
  if (bytes_to_read > buffer.size() || bytes_to_read % bytes_per_frame != 0) {
    return absl::InvalidArgumentError(
        "Input buffer does not contain a whole number of audio frames.");
  }
  int channels_in_layout = 0;
  for (const auto& [segment_size, writer_index] : segment_layout) {
    if (segment_size < 0 || writer_index < 0 ||
        static_cast<size_t>(writer_index) >= writers.size()) {
      return absl::InvalidArgumentError("Invalid channel segment layout.");
    }
    channels_in_layout += segment_size;
  }
  if (channels_in_layout != num_channels) {
    return absl::InvalidArgumentError(
        "Channel segment layout does not match the WAV channel count.");
  }
  return absl::OkStatus();
}

// Distributes audio samples from the input buffer to WavWriter objects,
// segmenting them by LFE and non-LFE channels based on the provided layout.
// Samples are transformed and periodically flushed to each WavWriter upon
// reaching kSizeToFlush.
absl::Status FlushLfeNonLfeWavs(
    const std::vector<char>& buffer, const size_t bytes_to_read,
    const int num_channels, const int32_t bytes_per_sample,
    const std::vector<std::pair<int, int>>& segment_layout,
    std::vector<std::unique_ptr<WavWriter>>& writers) {
  RETURN_IF_NOT_OK(ValidateFlushParameters(buffer, bytes_to_read, num_channels,
                                           bytes_per_sample, segment_layout,
                                           writers));

  // A vector of buffers to store the samples corresponding to non-LFE and LFE
  // channels respectively.
  std::vector<std::vector<uint8_t>> nonlfe_lfe_buffer(writers.size(),
                                                      std::vector<uint8_t>());
  for (size_t sample_index = 0; sample_index < bytes_to_read;
       sample_index += static_cast<size_t>(bytes_per_sample) * num_channels) {
    int channel_offset = 0;
    for (const auto& [segment_size, writer_index] : segment_layout) {
      const size_t offset =
          sample_index + static_cast<size_t>(channel_offset) * bytes_per_sample;
      std::transform(buffer.begin() + offset,
                     buffer.begin() + offset +
                         static_cast<size_t>(segment_size) * bytes_per_sample,
                     std::back_inserter(nonlfe_lfe_buffer[writer_index]),
                     [](char c) { return static_cast<uint8_t>(c); });

      channel_offset += segment_size;
    }

    // Occasionally flush the buffer to the corresponding wav writer.
    // To avoid intermittent padding, ensure that the samples to flush is always
    // even.
    for (size_t index = 0; index < writers.size(); ++index) {
      auto buffer_size = nonlfe_lfe_buffer[index].size();
      if (buffer_size >= kSizeToFlush && buffer_size % 2 == 0) {
        RETURN_IF_NOT_OK(
            FlushToWavWriter(nonlfe_lfe_buffer[index], *writers[index]));
      }
    }
  }

  // Flush the remaining buffers.
  for (size_t index = 0; index < writers.size(); ++index) {
    RETURN_IF_NOT_OK(
        FlushToWavWriter(nonlfe_lfe_buffer[index], *writers[index]));
  }

  return absl::OkStatus();
}

// Splices the wav to obtain the wav segment.
absl::Status SpliceWavSegment(std::istream& input_stream,
                              const size_t& sample_length,
                              const size_t& total_channel_size,
                              std::vector<uint8_t>& samples_buffer,
                              WavWriter& wav_writer) {
  for (size_t data_chunk_pos = 0;
       data_chunk_pos < sample_length * total_channel_size;
       data_chunk_pos += total_channel_size) {
    std::vector<char> sample(total_channel_size);
    if (!input_stream.read(sample.data(), sample.size())) {
      wav_writer.Abort();
      return absl::OutOfRangeError(
          "Reached end of stream before the implied end of the `data` "
          "chunk.");
    }
    std::transform(sample.begin(), sample.end(),
                   std::back_inserter(samples_buffer),
                   [](char c) { return static_cast<uint8_t>(c); });
    auto buffer_size = samples_buffer.size();
    if (buffer_size >= kSizeToFlush && buffer_size % 2 == 0) {
      RETURN_IF_NOT_OK(FlushToWavWriter(samples_buffer, wav_writer));
    }
  }
  RETURN_IF_NOT_OK(FlushToWavWriter(samples_buffer, wav_writer));
  return absl::OkStatus();
}

absl::StatusOr<size_t> CalculateTotalSamplesPerChannel(
    size_t data_chunk_size, size_t total_channel_size) {
  if (total_channel_size == 0) {
    return absl::InvalidArgumentError("Total channel size must be non-zero.");
  }
  if (data_chunk_size % total_channel_size != 0) {
    return absl::InvalidArgumentError(
        "Data chunk size is not a multiple of the total channel size.");
  }
  return data_chunk_size / total_channel_size;
}

// Calculates the total duration of the wav file.
double CalculateTotalDuration(size_t total_samples_per_channel,
                              uint32_t samples_per_sec) {
  return static_cast<double>(total_samples_per_channel) /
         static_cast<double>(samples_per_sec);
}

// Computes the duration in seconds.
double ConvertTimeToSeconds(const BlockTime& time) {
  return time.hour * 3600.0 + time.minute * 60.0 + time.second;
}

// Computes the audio block duration as the diff of start time between 2
// consecutive blocks.
double CalculateBlockDuration(const std::vector<AudioBlockFormat>& audio_block,
                              const int& block_index) {
  double seg_duration = 0.0;
  if (static_cast<size_t>(block_index + 1) < audio_block.size()) {
    const auto block_rtime =
        ConvertTimeToSeconds(audio_block[block_index].rtime);
    const auto next_block_rtime =
        ConvertTimeToSeconds(audio_block[block_index + 1].rtime);
    seg_duration = (next_block_rtime - block_rtime);
  } else {
    seg_duration = ConvertTimeToSeconds(audio_block[block_index].duration);
  }
  return seg_duration;
}

// Retrieves LFE channel IDs from the audio channels list, adds them to
// "lfe_ids" vector, and checks if the count exceeds the allowed limit.
std::vector<int> GetLfeChannelIDs(
    const std::vector<AudioChannelFormat>& audio_channels) {
  std::vector<int> lfe_ids;
  for (size_t index = 0; index < audio_channels.size(); ++index) {
    if (audio_channels[index].name == "RoomCentricLFE") {
      if (lfe_ids.size() < kMaxLfeChannelsAllowed) {
        lfe_ids.push_back(index + 1);
      } else {
        ABSL_LOG(WARNING)
            << "The number of LFE channels exceeds the allowed limit. Only the "
               "first "
            << kMaxLfeChannelsAllowed
            << " LFE channels will be processed as unique audio element(s). "
               "The remaining LFE channels would be panned with rest of the "
               "channels to obtain 3OA.";
        break;
      }
    }
  }
  return lfe_ids;
}

// Updates wav splicing parameters such as remaining durations and block indices
// for each audio channel.
void UpdateWavSplicingParams(
    const double& this_seg_duration,
    const std::vector<AudioChannelFormat>& audio_channels,
    std::vector<double>& seg_duration,
    std::vector<size_t>& audio_block_indices) {
  // `seg_duration` and `audio_block_indices` are sized from the wav file's
  // channel count, while `audio_channels` comes from the ADM and may be
  // longer -- an audioChannelFormat that no audioPackFormat references still
  // lands in this vector. Only the channels the wav actually carries have
  // splicing state to update.
  const size_t num_channels_to_update = std::min(
      {audio_channels.size(), seg_duration.size(), audio_block_indices.size()});
  for (size_t ch = 0; ch < num_channels_to_update; ++ch) {
    if (seg_duration[ch] > kErrorTolerance)
      seg_duration[ch] -= this_seg_duration;
    if (seg_duration[ch] <= kErrorTolerance) {
      size_t next_index = audio_block_indices[ch] + 1;
      const auto& this_channel_block = audio_channels[ch].audio_blocks;
      if (next_index < this_channel_block.size()) {
        audio_block_indices[ch] = next_index;
        seg_duration[ch] =
            CalculateBlockDuration(this_channel_block, next_index);
      } else {
        seg_duration[ch] = 0.0;
      }
    }
  }
}

// This function handles the splicing of wav data into segments to respect the
// positional metadata defined by audioBlockFormat and invokes the panner to
// obtain 3OA. The panned wav for each segment is appended to obtain the final
// output wav.
absl::Status ConvertFromObjectsTo3OA(
    const std::filesystem::path& output_file_path,
    absl::string_view file_prefix, const ADM& input_adm,
    const FormatInfoChunk& wav_file_fmt, std::istream& input_stream,
    const iamf_tools::adm_to_user_metadata::Bw64Reader::ChunkInfo&
        data_chunk_info) {
  for (const auto& audio_channel : input_adm.audio_channels) {
    if (audio_channel.audio_blocks.empty()) {
      return absl::InvalidArgumentError(
          "Every ADM audio channel must contain an audioBlockFormat.");
    }
  }
  // The ADM's audioChannelFormats are consumed positionally against the wav
  // file's channels, both here and in `PanObjectsToAmbisonics`. An ADM that
  // describes fewer channels than the `fmt ` chunk declares would index past
  // the end of `audio_channels`.
  if (input_adm.audio_channels.size() <
      static_cast<size_t>(wav_file_fmt.num_channels)) {
    return absl::InvalidArgumentError(absl::StrCat(
        "The ADM describes ", input_adm.audio_channels.size(),
        " audioChannelFormat(s), fewer than the ", wav_file_fmt.num_channels,
        " channel(s) declared by the wav file."));
  }
  const std::streamoff audio_data_position =
      data_chunk_info.offset + Bw64Reader::kChunkHeaderOffset;
  input_stream.seekg(audio_data_position);

  // Buffer to temporarily store audio samples before writing to file.
  std::vector<uint8_t> samples_buffer;
  samples_buffer.reserve(kSizeToFlush);

  // Prepare the file paths and initialize necessary file handling.
  const auto temp_file_dir = std::filesystem::temp_directory_path();
  std::filesystem::path input_file =
      temp_file_dir / absl::StrCat(file_prefix, "_adm_segment.wav");
  std::filesystem::path output_file =
      output_file_path / absl::StrCat(file_prefix, "_converted1.wav");

  // Output channels set to 16 as objects get panned to 3OA.
  auto output_wav_writer = WavWriter::Create(
      output_file.string(), kOutputWavChannels, wav_file_fmt.samples_per_sec,
      wav_file_fmt.bits_per_sample, kMaxNumSamplesPerFrame);
  if (output_wav_writer == nullptr) {
    return absl::InvalidArgumentError("Failed to create output WAV writer.");
  }

  // Calculate number of bytes per sample based on bits per sample.
  const int32_t bytes_per_sample =
      static_cast<int32_t>(wav_file_fmt.bits_per_sample) / kBitsPerByte;
  const int32_t total_channels = wav_file_fmt.num_channels;
  const size_t total_channel_size =
      static_cast<size_t>(bytes_per_sample) * wav_file_fmt.num_channels;
  const auto total_samples_per_channel =
      CalculateTotalSamplesPerChannel(data_chunk_info.size, total_channel_size);
  if (!total_samples_per_channel.ok()) {
    return total_samples_per_channel.status();
  }
  const double total_duration = CalculateTotalDuration(
      *total_samples_per_channel, wav_file_fmt.samples_per_sec);

  // Initialize vectors required to hold intermediate values.
  std::vector<size_t> audio_block_indices(total_channels, 0);
  std::vector<double> seg_duration(total_channels, 0);

  // Holds the duration of current segment.
  double this_seg_duration = 0.0;
  double total_processed_duration = 0.0;
  // Holds the number of samples left over from the previous segment due to
  // rounding error.
  double leftover_sample_duration = 0.0;
  int64_t num_samples_count = 0;

  // Initialize segment duration for all channels with the corresponding first
  // audio block duration.
  auto& audio_channels = input_adm.audio_channels;
  for (int ch = 0; ch < total_channels; ++ch) {
    seg_duration[ch] =
        CalculateBlockDuration(audio_channels[ch].audio_blocks, 0);
    if (seg_duration[ch] <= kErrorTolerance) {
      seg_duration[ch] = total_duration;
    }
  }

  // Iterate over the audio blocks within the audio channel which holds
  // time-varying positional metadata. Splice the channels into segments such
  // that segments in each channels have a constant metadata. Invoke the panner
  // for the wav segments to obtain 3OA and later append the output wav file.
  //
  // For e.g., Consider 2 channels (containing 10 samples each) having varying
  // positional metadata associated with it during different time duration as
  // below:
  //
  // CH1 -----|---|--|
  // CH2 ---|---|----|
  //
  // The above wav data will be spliced to 5 wav segments as below:
  //
  //     seg1|seg2|seg3|seg4|seg5
  // CH1  ---| -- | -  | -- | --
  // CH2  ---| -- | -  | -- | --
  while (true) {
    // Find the minimum non-zero segment duration.
    auto min_duration = std::min_element(
        seg_duration.begin(), seg_duration.end(), [](double a, double b) {
          return (a > kErrorTolerance && (b <= kErrorTolerance || a < b));
        });

    if (*min_duration > kErrorTolerance) {
      this_seg_duration = *min_duration;
    } else if (*min_duration < kErrorTolerance) {
      break;
    } else {
      ABSL_CHECK_GE(*min_duration, -kErrorTolerance)
          << "Minimum duration should not be negative";
    }

    total_processed_duration += this_seg_duration;

    // Read audio samples corresponding to the minimum segment duration
    // and write to an intermediate wav file which will be input to the
    // panner.
    {
      auto wav_writer = WavWriter::Create(
          input_file.string(), wav_file_fmt.num_channels,
          wav_file_fmt.samples_per_sec, wav_file_fmt.bits_per_sample,
          kMaxNumSamplesPerFrame);
      if (wav_writer == nullptr) {
        return absl::InvalidArgumentError(
            "Failed to create temporary WAV writer.");
      }
      // Compute the length of audio samples corresponding to the current
      // segment duration. The samples excluded due the rounding error at each
      // segment is accounted in the next segment.
      const double this_seg_length =
          (this_seg_duration * wav_file_fmt.samples_per_sec) +
          leftover_sample_duration;
      // Length of the processed audio segment. Samples are rounded off for the
      // current segment.
      const auto processed_seg_length =
          static_cast<int64_t>(std::floor(this_seg_length));
      leftover_sample_duration =
          this_seg_length - static_cast<double>(processed_seg_length);

      num_samples_count += processed_seg_length;

      if (processed_seg_length >
          static_cast<int64_t>(*total_samples_per_channel)) {
        return absl::InvalidArgumentError(absl::StrCat(
            "Segment length (", processed_seg_length,
            ") should not be greater than the actual samples per channel (",
            *total_samples_per_channel, ") in the wav file."));
      }

      RETURN_IF_NOT_OK(SpliceWavSegment(input_stream, processed_seg_length,
                                        total_channel_size, samples_buffer,
                                        *wav_writer));
    }

    // Pan the current wav segment to 3OA and append the output wav.
    RETURN_IF_NOT_OK(PanObjectsToAmbisonics(input_file.string(), input_adm,
                                            audio_block_indices,
                                            *output_wav_writer));

    UpdateWavSplicingParams(this_seg_duration, audio_channels, seg_duration,
                            audio_block_indices);
  }

  if (fabs(total_processed_duration - total_duration) > kErrorTolerance) {
    return absl::InvalidArgumentError(
        absl::StrCat("Total processed duration (", total_processed_duration,
                     ") does not reconcile with the wav file duration (",
                     total_duration, ")."));
  }
  // Reconcile the spliced sample count. A shortfall within
  // `kMaxSpliceRoundingDriftSamples` is caused by benign floating-point
  // rounding; splice the unread remaining sample through the panner to keep
  // output sample-exact.
  const int64_t sample_count_drift =
      static_cast<int64_t>(*total_samples_per_channel) - num_samples_count;
  if (sample_count_drift < 0 ||
      sample_count_drift > kMaxSpliceRoundingDriftSamples) {
    return absl::InternalError(absl::StrCat(
        "Spliced sample count (", num_samples_count,
        ") does not reconcile with the samples per channel in the wav file (",
        *total_samples_per_channel, ")."));
  }
  if (sample_count_drift > 0) {
    {
      auto wav_writer = WavWriter::Create(
          input_file.string(), wav_file_fmt.num_channels,
          wav_file_fmt.samples_per_sec, wav_file_fmt.bits_per_sample,
          kMaxNumSamplesPerFrame);
      RETURN_IF_NOT_OK(SpliceWavSegment(input_stream, sample_count_drift,
                                        total_channel_size, samples_buffer,
                                        *wav_writer));
    }
    RETURN_IF_NOT_OK(PanObjectsToAmbisonics(input_file.string(), input_adm,
                                            audio_block_indices,
                                            *output_wav_writer));
  }

  // Delete the temporary files.
  if (!std::filesystem::remove(input_file)) {
    return absl::InternalError("Error while removing temporary file.");
  }
  return absl::OkStatus();
}

// Separates each LFE channel present in the channel bed to individual wav
// file(s).
absl::Status SeparateLfeChannels(const std::filesystem::path& output_file_path,
                                 absl::string_view file_prefix,
                                 const std::string& non_lfe_file_path,
                                 std::istream& input_stream,
                                 const FormatInfoChunk& wav_file_fmt,
                                 const Bw64Reader::ChunkInfo& data_chunk_info,
                                 const std::vector<int>& lfe_ids) {
  const size_t bits_per_sample = wav_file_fmt.bits_per_sample;
  const int32_t bytes_per_sample = bits_per_sample / kBitsPerByte;
  const int num_channels = wav_file_fmt.num_channels;
  const size_t samples_per_sec = wav_file_fmt.samples_per_sec;
  const int lfe_count = lfe_ids.size();
  const int non_lfe_count = num_channels - lfe_count;

  // Create wav writers to separate LFE and non-LFE channels. Index 0 holds
  // the wav writer corresponding to non-LFE channels and subsequent indices
  // correspond to each LFE channel present.
  std::vector<std::unique_ptr<WavWriter>> nonlfe_lfe_wav_writer;
  nonlfe_lfe_wav_writer.emplace_back(
      WavWriter::Create(non_lfe_file_path, non_lfe_count, samples_per_sec,
                        bits_per_sample, kMaxNumSamplesPerFrame));
  for (size_t lfe_index = 1; lfe_index <= lfe_ids.size(); ++lfe_index) {
    nonlfe_lfe_wav_writer.emplace_back(WavWriter::Create(
        (output_file_path /
         absl::StrCat(file_prefix, "_converted", lfe_index + 1, ".wav"))
            .string(),
        1, samples_per_sec, bits_per_sample, kMaxNumSamplesPerFrame));
  }
  if (std::any_of(nonlfe_lfe_wav_writer.begin(), nonlfe_lfe_wav_writer.end(),
                  [](const auto& writer) { return writer == nullptr; })) {
    return absl::InvalidArgumentError("Failed to create channel WAV writer.");
  }

  // The samples in the input wav are packed in a channel-interleaved fashion.
  // To facilitate the splicing of LFE channels from non-LFE channels, a
  // segment layout is generated, which is a vector of size equal to the total
  // number of channels, and each element in the vector contains a pair that
  // holds the size of the segment (which equals the number of channels in a
  // segment) and the writer index respectively. The writer index for non-LFE
  // channels is 0 and LFE channels have a writer index starting from 1
  // (increasing in 1 increments). The channels are grouped together in
  // sequence if they are non-LFE.
  const auto segment_layout = GenerateSegmentLayout(lfe_ids, num_channels);
  if (!segment_layout.ok()) {
    return segment_layout.status();
  }

  const std::streamoff audio_data_position =
      data_chunk_info.offset + Bw64Reader::kChunkHeaderOffset;
  input_stream.seekg(audio_data_position);

  size_t num_samples_to_read = kSizeToFlush;
  std::vector<char> temp_buffer(num_samples_to_read * bytes_per_sample *
                                num_channels);
  // The buffer is reused for every chunk; its logical size is the chunk size
  // and must stay constant for the lifetime of the loop below. Bind it once
  // rather than querying the vector, so that the read size, the loop stride
  // and the buffer's extent cannot drift apart.
  const size_t bytes_per_read = temp_buffer.size();

  // Perform the file read in chunks and use the temporary buffer for further
  // processing.
  for (size_t data_chunk_pos = 0; data_chunk_pos < data_chunk_info.size;
       data_chunk_pos += bytes_per_read) {
    const size_t bytes_to_read =
        std::min(bytes_per_read, data_chunk_info.size - data_chunk_pos);
    if (!input_stream.read(temp_buffer.data(), bytes_to_read)) {
      AbortAllWavWriters(nonlfe_lfe_wav_writer);
      return absl::OutOfRangeError(
          "Reached end of stream before the implied end of the `data` "
          "chunk.");
    }

    RETURN_IF_NOT_OK(FlushLfeNonLfeWavs(
        temp_buffer, bytes_to_read, num_channels, bytes_per_sample,
        *segment_layout, nonlfe_lfe_wav_writer));
  }
  return absl::OkStatus();
}

// Separates each LFE channel present in the channel bed to individual wav
// file(s). The non-LFE channels and audio object(s) are panned to obtain
// 3rd-order ambisonics (3OA).
absl::Status SeparateLfeAndConvertTo3OA(
    const std::filesystem::path& output_file_path,
    absl::string_view file_prefix, const Bw64Reader& reader,
    std::istream& input_stream, const Bw64Reader::ChunkInfo& data_chunk_info,
    int& lfe_count) {
  std::string non_lfe_file_name = absl::StrCat(file_prefix, "_non_lfe.wav");
  const FormatInfoChunk& wav_file_fmt = reader.format_info_;
  const int num_channels = wav_file_fmt.num_channels;

  // Holds the track position corresponding to LFE channels.
  std::vector<int> lfe_ids = GetLfeChannelIDs(reader.adm_.audio_channels);
  lfe_count = lfe_ids.size();

  if (lfe_count == 0) {
    // If no LFE channels are present, pan all the channels to 3OA.
    return ConvertFromObjectsTo3OA(output_file_path, file_prefix, reader.adm_,
                                   reader.format_info_, input_stream,
                                   data_chunk_info);
  }

  if (lfe_count >= num_channels) {
    return absl::InvalidArgumentError(
        "The number of LFE channels must be less than the WAV channel count.");
  }
  const int non_lfe_count = num_channels - lfe_count;
  const auto& non_lfe_file_path =
      (output_file_path / non_lfe_file_name).string();

  // Separate LFE channels to individual wavs
  RETURN_IF_NOT_OK(SeparateLfeChannels(output_file_path, file_prefix,
                                       non_lfe_file_path, input_stream,
                                       wav_file_fmt, data_chunk_info, lfe_ids));

  std::ifstream non_lfe_file(non_lfe_file_path,
                             std::ios::binary | std::ios::in);

  // Remove LFE channel related info from ADM before invoking the panner for
  // non-LFE channels. The vector lfe_ids is sorted, so erasing in reverse does
  // not invalidate the iterators, allows safe removal of lfe channels from the
  // ADM.
  ADM non_lfe_adm = reader.adm_;
  for (int index = lfe_count - 1; index >= 0; --index) {
    non_lfe_adm.audio_channels.erase(non_lfe_adm.audio_channels.begin() +
                                     (lfe_ids[index] - 1));
  }

  // Modify FormatInfoChunk with non-LFE channel count before invoking the
  // panner.
  FormatInfoChunk non_lfe_format_info = reader.format_info_;
  non_lfe_format_info.num_channels = non_lfe_count;

  // Read back the `data` chunk of the generated non-LFE file and invoke the
  // panner for it.
  const auto non_lfe_data_chunk_info = ReadBackDataChunkInfo(non_lfe_file);
  if (!non_lfe_data_chunk_info.ok()) {
    return non_lfe_data_chunk_info.status();
  }
  RETURN_IF_NOT_OK(ConvertFromObjectsTo3OA(
      output_file_path, file_prefix, non_lfe_adm, non_lfe_format_info,
      non_lfe_file, *non_lfe_data_chunk_info));
  non_lfe_file.close();

  // Delete the temporary file.
  if (!std::filesystem::remove(non_lfe_file_path)) {
    return absl::InternalError("Error while removing temporary file.");
  }
  return absl::OkStatus();
}

}  // namespace

// Splices the input wav file depending on the ADM file type.
absl::Status SpliceWavFilesFromAdm(
    const std::filesystem::path& output_file_path,
    absl::string_view file_prefix, ProfileVersion profile_version,
    const Bw64Reader& reader, std::istream& input_stream, int& lfe_count) {
  const auto& data_chunk_info = reader.GetChunkInfo("data");
  const auto& fmt_chunk_info = reader.GetChunkInfo("fmt ");
  if (!data_chunk_info.ok() || !fmt_chunk_info.ok()) {
    return absl::NotFoundError("Missing data or fmt chunk.");
  }
  auto adm_file_type = reader.adm_.file_type;

  // Separates the input wav file to 'n' number of wav file(s), where 'n' is the
  // number of audioObject(s) present in the XML metadata.
  if (adm_file_type == kAdmFileTypeDefault) {
    const auto audio_tracks_for_audio_objects =
        GetAudioTracksForAudioObjects(reader.adm_.audio_objects);

    if (audio_tracks_for_audio_objects.empty()) {
      return absl::NotFoundError("No audioObject present.");
    };

    // Construct the wav writers to use a file name of the form 'converted'
    // followed by the 1-indexed content.
    std::vector<std::unique_ptr<WavWriter>> audio_object_index_to_wav_writer;
    audio_object_index_to_wav_writer.reserve(
        audio_tracks_for_audio_objects.size());
    const FormatInfoChunk& wav_file_fmt = reader.format_info_;
    for (size_t audio_object_index = 0;
         audio_object_index < audio_tracks_for_audio_objects.size();
         ++audio_object_index) {
      audio_object_index_to_wav_writer.emplace_back(WavWriter::Create(
          (output_file_path / absl::StrCat(file_prefix, "_converted",
                                           audio_object_index + 1, ".wav"))
              .string(),
          audio_tracks_for_audio_objects[audio_object_index].size(),
          wav_file_fmt.samples_per_sec, wav_file_fmt.bits_per_sample,
          kMaxNumSamplesPerFrame));
    }
    if (std::any_of(audio_object_index_to_wav_writer.begin(),
                    audio_object_index_to_wav_writer.end(),
                    [](const auto& writer) { return writer == nullptr; })) {
      return absl::InvalidArgumentError("Failed to create output WAV writer.");
    }

    // Write audio samples into the corresponding output wav file(s).
    const std::streamoff audio_data_position =
        data_chunk_info->offset + Bw64Reader::kChunkHeaderOffset;
    input_stream.seekg(audio_data_position);

    // Buffer to store samples per audio object. They will be flushed
    // occasionally when the buffer is full. The buffer will expand, so it is OK
    // if it goes over the target size to flush.
    std::vector<std::vector<uint8_t>> interlaced_samples_for_audio_objects(
        audio_tracks_for_audio_objects.size(), std::vector<uint8_t>());

    // Read audio samples from the buffer and organize them into individual
    // audio tracks, based on the mapping specified in
    // 'audio_tracks_for_audio_objects'. Write the audio track data to
    // corresponding `WavWriter`s.
    const int32_t bytes_per_sample =
        static_cast<int32_t>(wav_file_fmt.bits_per_sample) / kBitsPerByte;
    const int32_t channels = wav_file_fmt.num_channels;
    for (size_t data_chunk_pos = 0; data_chunk_pos < data_chunk_info->size;
         data_chunk_pos += static_cast<size_t>(bytes_per_sample) * channels) {
      for (size_t audio_object_index = 0;
           audio_object_index < audio_tracks_for_audio_objects.size();
           ++audio_object_index) {
        // Read in the samples for the current audio object.
        std::vector<char> sample(
            static_cast<size_t>(bytes_per_sample) *
            audio_tracks_for_audio_objects[audio_object_index].size());

        if (!input_stream.read(sample.data(), sample.size())) {
          AbortAllWavWriters(audio_object_index_to_wav_writer);
          return absl::OutOfRangeError(
              "Reached end of stream before the implied end of the `data` "
              "chunk.");
        }

        // Store the samples in the buffer.
        auto& samples_for_audio_object =
            interlaced_samples_for_audio_objects[audio_object_index];
        std::transform(sample.begin(), sample.end(),
                       std::back_inserter(samples_for_audio_object),
                       [](char c) { return static_cast<uint8_t>(c); });

        // Occasionally flush the buffer to the corresponding wav writer.
        if (samples_for_audio_object.size() >= kSizeToFlush) {
          RETURN_IF_NOT_OK(FlushToWavWriter(
              samples_for_audio_object,
              *audio_object_index_to_wav_writer[audio_object_index]));
        }
      }
    }

    // Flush the remaining buffers.
    for (size_t audio_object_index = 0;
         audio_object_index < audio_tracks_for_audio_objects.size();
         ++audio_object_index) {
      RETURN_IF_NOT_OK(FlushToWavWriter(
          interlaced_samples_for_audio_objects[audio_object_index],
          *audio_object_index_to_wav_writer[audio_object_index]));
    }
  } else {
    ABSL_CHECK_EQ(adm_file_type, kAdmFileTypeDolby);
    using enum iamf_tools::ProfileVersion;
    if (profile_version == kIamfBaseProfile) {
      // For base profile version, convert the channel beds and audio objects
      // present to 3OA (16 channels) to facilitate IAMF encoding.
      RETURN_IF_NOT_OK(ConvertFromObjectsTo3OA(
          output_file_path, file_prefix, reader.adm_, reader.format_info_,
          input_stream, data_chunk_info.value()));
    } else {
      ABSL_CHECK_EQ(static_cast<int>(profile_version),
                    static_cast<int>(kIamfBaseEnhancedProfile));
      // For base enhanced profile version, convert the LFE channel(s) (if
      // present) to separate wav file(s) and the remaining channels to 3OA (16
      // channels) to facilitate IAMF encoding.
      RETURN_IF_NOT_OK(SeparateLfeAndConvertTo3OA(
          output_file_path, file_prefix, reader, input_stream,
          data_chunk_info.value(), lfe_count));
    }
  }
  return absl::OkStatus();
}

}  // namespace adm_to_user_metadata
}  // namespace iamf_tools
