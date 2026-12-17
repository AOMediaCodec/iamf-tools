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

#ifndef CLI_PROBE_VERIFY_H_
#define CLI_PROBE_VERIFY_H_

#include <ostream>
#include <string>
#include <vector>

#include "absl/status/statusor.h"
#include "iamf/cli/probe.h"
#include "iamf/cli/proto/user_metadata.pb.h"

namespace iamf_tools {

/*!\brief One field that differs between a reference and a probed report. */
struct ProbeMismatch {
  // Path of the field, e.g. "codec_config[200].opus.mapping_family".
  std::string field;
  std::string expected;
  std::string actual;

  friend bool operator==(const ProbeMismatch&, const ProbeMismatch&) = default;

  friend std::ostream& operator<<(std::ostream& os,
                                  const ProbeMismatch& mismatch) {
    return os << mismatch.field << ": expected=" << mismatch.expected
              << " actual=" << mismatch.actual;
  }
};

/*!\brief Builds the report of the descriptor OBUs that a `UserMetadata` holds.
 *
 * Converts the IA Sequence Header, Codec Config, Audio Element and Mix
 * Presentation metadata to OBUs with the encoder's proto converters,
 * serializes them, and probes the result. The report has no temporal-unit
 * scan.
 *
 * \param user_metadata Metadata to convert.
 * \return Report on success. The converters' or the probe's error otherwise.
 */
absl::StatusOr<ProbeReport> ProbeReportFromUserMetadata(
    const iamf_tools_cli_proto::UserMetadata& user_metadata);

/*!\brief Compares the descriptor fields of two reports.
 *
 * Codec configs, audio elements and mix presentations are matched by ID, and
 * in list order when several have the same ID.
 * Every field of `ProbeReport` and the structs below it is compared, except:
 *   - `descriptor_bytes_consumed`, `descriptor_total_samples`,
 *     `descriptor_duration_seconds` and `temporal_unit_scan`.
 *   - `*_raw` fields that have a string field beside them, and the decoded
 *     float beside a `*_q7_8` field.
 *   - Fields that are derived from compared fields: the summary fields of
 *     `AudioElementReport` and `MixPresentationReport`, `num_sub_mixes`,
 *     `AmbisonicsReport::order`, and `true_peak_present`,
 *     `anchored_loudness_present` and `has_layout_extension` of a
 *     `LoudnessInfoReport`.
 *   - `integrated_loudness`, `digital_peak` and `true_peak` of a
 *     `LoudnessInfoReport`, which an encoder measures.
 *   - The value of the mix presentation tag named "iamf_encoder", which
 *     holds the version of the encoder that wrote the file.
 *
 * \param expected Reference report.
 * \param actual Report to check.
 * \return Mismatches in the order found. Empty when the reports match.
 */
std::vector<ProbeMismatch> CompareProbeReports(const ProbeReport& expected,
                                               const ProbeReport& actual);

/*!\brief Compares the parameter blocks of a scan to reference metadata.
 *
 * An encoder splits the parameter blocks of the metadata to align them with
 * audio frames, so the blocks are not compared one to one. For each
 * `parameter_id` the function compares the set of mix gain animation types
 * (`animation_type_raw`), the set of demixing modes (`dmixp_mode_raw`), and the
 * set of recon gain layer counts. A
 * `parameter_id` that the metadata does not list is not compared: metadata
 * can also hold parameter blocks as arbitrary OBUs.
 *
 * Returns no mismatches when `scan` counted parameter blocks without keeping
 * their contents, as `ScanMode::kScanCounts` does.
 *
 * \param user_metadata Reference metadata.
 * \param scan Scan of the bitstream to check.
 * \return Mismatches in the order found.
 */
std::vector<ProbeMismatch> CompareParameterBlocks(
    const iamf_tools_cli_proto::UserMetadata& user_metadata,
    const TemporalUnitScanReport& scan);

/*!\brief Verifies a probed report against reference metadata.
 *
 * Runs `ProbeReportFromUserMetadata` and `CompareProbeReports`, and
 * `CompareParameterBlocks` when `report` has a temporal-unit scan.
 *
 * \param user_metadata Reference metadata.
 * \param report Report to check.
 * \return Mismatches, or an error if `user_metadata` cannot be converted.
 */
absl::StatusOr<std::vector<ProbeMismatch>> VerifyProbeReport(
    const iamf_tools_cli_proto::UserMetadata& user_metadata,
    const ProbeReport& report);

}  // namespace iamf_tools

#endif  // CLI_PROBE_VERIFY_H_
