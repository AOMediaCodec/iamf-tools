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

#include "iamf/cli/mix_gain_state_tracker.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/status_macros.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "iamf/cli/parameter_block_queue.h"
#include "iamf/cli/parameter_block_with_data.h"
#include "iamf/common/q_format_or_floating_point.h"
#include "iamf/common/utils/validation_utils.h"
#include "iamf/obu/animated_parameter_data.h"
#include "iamf/obu/mix_gain_parameter_data.h"
#include "iamf/obu/param_definitions/mix_gain_param_definition.h"
#include "iamf/obu/param_definitions/param_definition_base.h"
#include "iamf/obu/parameter_block.h"
#include "iamf/obu/types.h"

namespace iamf_tools {
namespace {

using MixGainEntry = ParameterBlockQueue<MixGainParameterData>::Entry;

int16_t ExtractEndGainQ7_8(const MixGainParameterData& data) {
  if (data.GetAnimationType() == AnimationType::kStep) {
    return *data.param_data.start_point_value();
  }
  return *data.param_data.end_point_value();
}

MixGainParameterData ResolveMixGainParameterData(
    const MixGainParameterData& data, int16_t start_gain_for_inter_q7_8) {
  if (data.GetAnimationType() == AnimationType::kInterLinear) {
    return MixGainParameterData::Make(
        AnimatedParameterData<int16_t>::MakeLinear(
            start_gain_for_inter_q7_8, *data.param_data.end_point_value()));
  }
  if (data.GetAnimationType() == AnimationType::kInterBezier) {
    return MixGainParameterData::Make(
        AnimatedParameterData<int16_t>::MakeBezier(
            start_gain_for_inter_q7_8, *data.param_data.end_point_value(),
            *data.param_data.control_point_value(),
            *data.param_data.control_point_relative_time()));
  }
  return data;
}

absl::Status ValidateBlockHeader(const ParameterBlockWithData& block,
                                 DecodedUleb128 expected_parameter_id) {
  ABSL_RETURN_IF_ERROR(
      ValidateNotNull(block.obu, "ParameterBlockWithData.obu"));
  ABSL_RETURN_IF_ERROR(ValidateEqual(block.obu->parameter_id_,
                                     expected_parameter_id, "parameter_id"));
  ABSL_RETURN_IF_ERROR(ValidateEqual(
      block.obu->GetParamDefinitionType(),
      ParamDefinition::kParameterDefinitionMixGain, "param_definition_type"));
  if (block.start_timestamp >= block.end_timestamp) {
    return absl::InvalidArgumentError(
        absl::StrCat("Parameter block start_timestamp (", block.start_timestamp,
                     ") must be strictly less than end_timestamp (",
                     block.end_timestamp, ")."));
  }
  const InternalTimestamp block_duration =
      static_cast<InternalTimestamp>(block.obu->GetDuration());
  if (block.start_timestamp >
      std::numeric_limits<InternalTimestamp>::max() - block_duration) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Parameter block end timestamp overflows InternalTimestamp (start=",
        block.start_timestamp, ", duration=", block_duration, ")."));
  }
  ABSL_RETURN_IF_ERROR(ValidateEqual(block.start_timestamp + block_duration,
                                     block.end_timestamp,
                                     "block end_timestamp"));
  return ValidateContainerSizeEqual(
      "subblocks_", block.obu->subblocks_,
      static_cast<size_t>(block.obu->GetNumSubblocks()));
}

absl::Status ValidateSubblocks(const ParameterBlockObu& obu) {
  for (const auto& subblock : obu.subblocks_) {
    ABSL_RETURN_IF_ERROR(ValidateNotNull(subblock, "subblock parameter data"));
  }
  return absl::OkStatus();
}

absl::Status ValidateNotBeforeCutoff(
    InternalTimestamp timestamp,
    std::optional<InternalTimestamp> advanced_to_timestamp,
    absl::string_view label) {
  if (advanced_to_timestamp.has_value() && timestamp < *advanced_to_timestamp) {
    return absl::InvalidArgumentError(absl::StrCat(
        label, " (", timestamp, ") precedes latest AdvanceTo cutoff (",
        *advanced_to_timestamp, ")."));
  }
  return absl::OkStatus();
}

absl::Status AppendDefaultGapSegment(
    InternalTimestamp gap_start, InternalTimestamp gap_end,
    QFormatOrFloatingPoint default_mix_gain,
    std::vector<MixGainStateTracker::MixGainSegment>& output_segments) {
  const uint64_t duration =
      static_cast<uint64_t>(gap_end) - static_cast<uint64_t>(gap_start);
  if (duration > std::numeric_limits<uint32_t>::max()) {
    return absl::InvalidArgumentError(
        absl::StrCat("Gap duration (", duration, ") exceeds uint32_t."));
  }
  output_segments.push_back(MixGainStateTracker::MixGainSegment{
      .duration = static_cast<uint32_t>(duration),
      .mix_gain_parameter_data = MixGainParameterData::Make(
          AnimatedParameterData<int16_t>::MakeStep(default_mix_gain.GetQ7_8())),
  });
  return absl::OkStatus();
}

absl::Status AppendOverlappingEntry(
    const MixGainEntry& entry, InternalTimestamp start_timestamp,
    std::optional<InternalTimestamp> advanced_to_timestamp,
    QFormatOrFloatingPoint default_mix_gain, InternalTimestamp& cursor,
    std::vector<MixGainStateTracker::MixGainSegment>& output_segments) {
  if (entry.start_timestamp() < start_timestamp) {
    // Only the first overlapping entry can start before `start_timestamp`
    // because queued entries are sorted and non-overlapping.
    if (advanced_to_timestamp != start_timestamp) {
      return absl::InvalidArgumentError(absl::StrCat(
          "Query start_timestamp (", start_timestamp,
          ") falls strictly inside queued subblock [", entry.start_timestamp(),
          ", ", entry.end_timestamp(), ") without AdvanceTo(", start_timestamp,
          ") having been called."));
    }
    // The straddling subblock started in an earlier window and was already
    // emitted uncut there; resume scanning at its end timestamp.
    cursor = entry.end_timestamp();
    return absl::OkStatus();
  }

  if (entry.start_timestamp() > cursor) {
    ABSL_RETURN_IF_ERROR(AppendDefaultGapSegment(
        cursor, entry.start_timestamp(), default_mix_gain, output_segments));
  }

  output_segments.push_back(MixGainStateTracker::MixGainSegment{
      .duration = static_cast<uint32_t>(entry.end_timestamp() -
                                        entry.start_timestamp()),
      .mix_gain_parameter_data = entry.data(),
  });
  cursor = entry.end_timestamp();
  return absl::OkStatus();
}

absl::Status AppendSegmentsStartingIn(
    const ParameterBlockQueue<MixGainParameterData>& queue,
    std::optional<InternalTimestamp> advanced_to_timestamp,
    QFormatOrFloatingPoint default_mix_gain, InternalTimestamp start_timestamp,
    InternalTimestamp end_timestamp,
    std::vector<MixGainStateTracker::MixGainSegment>& output_segments) {
  InternalTimestamp cursor = start_timestamp;
  ABSL_RETURN_IF_ERROR(queue.ForEachEntryOverlappingWindow(
      start_timestamp, end_timestamp, [&](const MixGainEntry& entry) {
        return AppendOverlappingEntry(entry, start_timestamp,
                                      advanced_to_timestamp, default_mix_gain,
                                      cursor, output_segments);
      }));

  if (cursor < end_timestamp) {
    ABSL_RETURN_IF_ERROR(AppendDefaultGapSegment(
        cursor, end_timestamp, default_mix_gain, output_segments));
  }

  return absl::OkStatus();
}

}  // namespace

MixGainStateTracker MixGainStateTracker::Make(
    const MixGainParamDefinition& param_definition) {
  return MixGainStateTracker(param_definition.GetParameterId(),
                             param_definition.default_mix_gain_);
}

MixGainStateTracker::MixGainStateTracker(
    DecodedUleb128 parameter_id, QFormatOrFloatingPoint default_mix_gain)
    : parameter_id_(parameter_id), default_mix_gain_(default_mix_gain) {}

absl::Status MixGainStateTracker::AddBlock(
    const ParameterBlockWithData& block) {
  ABSL_RETURN_IF_ERROR(ValidateBlockHeader(block, parameter_id_));
  ABSL_RETURN_IF_ERROR(ValidateSubblocks(*block.obu));
  ABSL_RETURN_IF_ERROR(
      ValidateNotBeforeCutoff(block.start_timestamp, advanced_to_timestamp_,
                              "Parameter block start_timestamp"));

  const std::optional<MixGainEntry> latest_entry =
      queue_.FindLatestEntryEndingAtOrBefore(
          std::numeric_limits<InternalTimestamp>::max());
  std::optional<int16_t> contiguous_prev_gain_q7_8;
  if (latest_entry.has_value() &&
      latest_entry->end_timestamp() == block.start_timestamp) {
    contiguous_prev_gain_q7_8 = ExtractEndGainQ7_8(latest_entry->data());
  }

  // All subblocks were validated above and are contiguous with positive
  // durations, so the first `AddEntry()` checks monotonicity atomically before
  // any queue mutation and `ParameterBlockQueue::AddEntry` enforces capacity.
  const DecodedUleb128 num_subblocks = block.obu->GetNumSubblocks();
  const int16_t default_mix_gain_q7_8 = default_mix_gain_.GetQ7_8();
  InternalTimestamp cursor = block.start_timestamp;
  for (DecodedUleb128 i = 0; i < num_subblocks; ++i) {
    ABSL_ASSIGN_OR_RETURN(const DecodedUleb128 subblock_duration,
                          block.obu->GetSubblockDuration(static_cast<int>(i)));
    const InternalTimestamp subblock_end =
        cursor + static_cast<InternalTimestamp>(subblock_duration);
    // `GetParamDefinitionType()` verified this OBU holds mix gain subblocks,
    // allowing a `static_cast` without requiring RTTI.
    const auto* mix_gain_data = static_cast<const MixGainParameterData*>(
        block.obu->subblocks_[i].get());
    const MixGainParameterData resolved_data = ResolveMixGainParameterData(
        *mix_gain_data,
        contiguous_prev_gain_q7_8.value_or(default_mix_gain_q7_8));
    contiguous_prev_gain_q7_8 = ExtractEndGainQ7_8(resolved_data);
    ABSL_ASSIGN_OR_RETURN(
        MixGainEntry entry,
        MixGainEntry::Create(cursor, subblock_end, resolved_data));
    ABSL_RETURN_IF_ERROR(queue_.AddEntry(std::move(entry)));
    cursor = subblock_end;
  }
  return absl::OkStatus();
}

absl::Status MixGainStateTracker::GetSegmentsStartingIn(
    InternalTimestamp start_timestamp, InternalTimestamp end_timestamp,
    std::vector<MixGainSegment>& output_segments) const {
  output_segments.clear();
  if (start_timestamp >= end_timestamp) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Query start_timestamp (", start_timestamp,
        ") must be strictly less than end_timestamp (", end_timestamp, ")."));
  }
  ABSL_RETURN_IF_ERROR(ValidateNotBeforeCutoff(
      start_timestamp, advanced_to_timestamp_, "Query start_timestamp"));

  const absl::Status status = AppendSegmentsStartingIn(
      queue_, advanced_to_timestamp_, default_mix_gain_, start_timestamp,
      end_timestamp, output_segments);
  if (!status.ok()) {
    output_segments.clear();
  }
  return status;
}

void MixGainStateTracker::AdvanceTo(InternalTimestamp cutoff_timestamp) {
  if (advanced_to_timestamp_.has_value() &&
      cutoff_timestamp <= *advanced_to_timestamp_) {
    return;
  }
  advanced_to_timestamp_ = cutoff_timestamp;
  queue_.EvictExpiredEntries(cutoff_timestamp);
}

}  // namespace iamf_tools
