# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/)
and this project adheres to
[Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

Unreleased changes will be listed here.

## [4.2.0] - 2026-12-18

### Added

-   `IamfDecoderInterface` supports IAMF v2.0.0:
    -   Add and enable by default `ProfileVersion::kIamfBaseAdvancedProfile`,
        `ProfileVersion::kIamfAdvanced1Profile`, and
        `ProfileVersion::kIamfAdvanced2Profile` in
        `IamfDecoderFactory::Settings::requested_profile_versions`.
    -   Support decoding and rendering static and dynamic object-based audio
        elements, including default and animated polar and Cartesian (8-bit and
        16-bit) object positions.
    -   Support multi-frame parameter blocks, parameter block gaps, and
        inter-block linear and Bezier animation for mix gain and object position
        parameters.
    -   Support decoding IAMF v2.0.0 expanded loudspeaker layouts (including
        `7.1.5.4` and `10.2.9.3`), `ElementGainOffsetConfig`,
        `BinauralFilterProfile`, and `MomentaryLoudness` parameter blocks.
-   Add `AmbisonicsPreset` proto enums for 4th-order and horizontal mixed-order
    Ambisonics.

### Fixed

-   Fix `7.1.5.4` channel ordering (`TpC`, `BtFL`/`BtFR`) and LFE gain when
    rendering `9.1.6` to `7.1.5.4`.
-   Fix spec compliance for `ElementGainOffsetConfig` range validation (treat
    `min`/`max` offsets as additive relative to `default_element_gain_offset`).
-   Improve Ambisonics Opus encoding quality by using low-delay CELT-only mode
    for scene-based Opus and updated 3OA matrices from `libopus`.

## [4.1.0] - 2026-11-30

### Added

-   Added `IamfLiteEncoderFactory` which allows creating a simple encoder for a
    single audio element without depending on ProtoBuf.

### Changed

-   Default `iamf_encoder` tag in Mix Presentation OBUs now includes the build
    version (`GitHub/iamf-tools@<version>`).

## [4.0.0] - 2026-10-22

### Changed

-   Changed the encoder API to remove Abseil dependencies, preferring to use std
    types or `IamfStatus` so that consumers of the library do not have to depend
    on Abseil directly.
-   [ROAR](http://www.github.com/aomediacodec/roar/) is now the default renderer
    for all output types (binaural and loudspeaker) and the only renderer for
    binaural output. Loudspeaker-only rendering is still available by passing
    the flag `--//iamf/cli:enable_roar=False`.

## [3.0.0] - 2026-09-28

### Added

-   `IamfDecoderInterface`:
    -   Add `TrimmingSettings` to control whether the decoder automatically
        trims audio.
    -   Add `OutputLayout::kIAMF_Binaural`.
-   `IamfEncoderInterface` supports IAMF v2.0.0:
    -   Add `PROFILE_VERSION_BASE_ADVANCED`, `PROFILE_VERSION_ADVANCED1`, and
        `PROFILE_VERSION_ADVANCED2` profiles.
    -   Support object-based audio elements.
    -   Add layouts for 10.2.9.3 and 7.1.5.4.
    -   Support `MetadataObu`.
    -   Support `ElementGainOffsetConfig`, `BinauralFilterProfile`, and
        `MixPresentationOptionalFields`, and `LOUDNESS_INFO_TYPE_LIVE`.
    -   Add `GetEncoderDelay` to retrieve the total encoder delay.
    -   Add `AmbisonicsPreset` modes, which automatically configure ambisonics
        projection or ambisonics modes when it is the best practice to do so.
    -   Support encoding streams with multiple Codec Config OBUs.
-   Add a [`Probe` library](iamf/cli/probe.h) and
    [command-line binary](docs/iamf_probe_main.md) to inspect standalone IAMF
    files without decoding audio. This library is experimental and its API is
    subject to change.
-   Support 7.1.4 DirectSpeakers packs and spherical block positions in ADM
    conversion.

### Removed

-   Drop support `channel_ids` and `channel_labels` in `AudioElementObuMetadata`
    in favor of `ChannelMetadata`.
-   Drop support of `language_labels` in favor of `annotations_language`.
-   Drop support of `MixPresentationAnnotations` and
    `mix_presentation_annotations_array` in favor of
    `localized_presentation_annotations`.
-   Drop support of `MixPresentationElementAnnotations` and
    `mix_presentation_element_annotations_array` in favor of
    `localized_element_annotations`.
-   Drop support of `element_mix_config` and `output_mix_config` in favor of
    `element_mix_gain` and `output_mix_gain`.
-   Drop support of `num_sub_mixes`, `num_audio_elements`, `num_layouts`,
    `num_anchored_loudness`, and `num_tags` in `MixPresentationObuMetadata` and
    related structures.
-   Drop support of `deprecated_info_type` in favor of `info_type_bitmasks`.
-   Drop support of `num_substreams`, `num_parameters`, and `num_layers` in
    `AudioElementObuMetadata` in favor of determining the count from related
    elements.
-   Drop support of `num_subblocks` in `ParamDefinition` and
    `ParameterBlockMetadata` in favor of determining the count from related
    elements.
-   Drop support of `extension_header_size` in `ObuHeaderMetadata` in favor of
    determining the size from related elements.
-   Drop support of `output_wav_file_bit_depth_override` in `TestVectorMetadata`
    in favor of `output_rendered_file_format` in `EncoderControlMetadata`.
-   Drop `automatically_override_roll_distance` parameter from
    `CodecConfigObu::Create` in favor of always automatically determining it.

### Deprecated

-   Drop support of `ia_code`, in favor of always inserting the correct one.
-   Deprecate `AAC_SAMPLE_FREQUENCY_INDEX_ESCAPE_VALUE` and explicit
    `sampling_frequency`, these are usually forbidden by the IAMF spec.
-   Deprecate `AmbisonicsMode` enum and `AmbisonicsConfig::ambisonics_mode`
    field. Infer the type based on which `ambisonics_config` is present.
-   Deprecate `AnimationType` enum and `MixGainParameterData::animation_type`
    field. Infer the type based on which `param_data` is present.
-   Deprecate the spelling of `HEADPHONES_RENDERING_MODE_BINAURAL` in favor of
    `HEADPHONES_RENDERING_MODE_BINAURAL_WORLD_LOCKED`.
-   Deprecate the spelling of `HEADPHONES_RENDERING_MODE_RESERVED_2` in favor of
    `HEADPHONES_RENDERING_MODE_BINAURAL_HEAD_LOCKED`.
-   Deprecate `OpusDecoderConfig::output_channel_count` field in favor of always
    using the fixed value required by the IAMF specification (2).
-   Deprecate `OpusDecoderConfig::output_gain` field in favor of always using
    the fixed value required by the IAMF specification (0).
-   Deprecate `OpusDecoderConfig::mapping_family` field in favor of always using
    the fixed value required by the IAMF specification (0).
-   Deprecate `automatically_override_codec_delay` and
    `OpusDecoderConfig::pre_skip` in favor of always automatically determining
    the codec delay.
-   Deprecate `automatically_override_audio_roll_distance` and
    `CodecConfig::audio_roll_distance` in favor of always automatically
    determining the audio roll distance.
-   Deprecate `CodecId` enum and `CodecConfig::codec_id` field. Infer the codec
    based on which `decoder_config` is present.
-   Deprecate `ChannelAudioLayerConfig::substream_count` and
    `ChannelAudioLayerConfig::coupled_substream_count` in favor of automatically
    determining them from the `loudspeaker_layout`.
-   Deprecate fixed fields in `AacDecoderConfig`
    (`decoder_config_descriptor_tag`, `object_type_indication`, `stream_type`,
    `upstream`, `reserved`, `ga_specific_config`), `AacDecoderSpecificInfo`
    (`decoder_specific_info_descriptor_tag`, `audio_object_type`,
    `channel_configuration`), and `AacGaSpecificConfig` (`frame_length_flag`,
    `depends_on_core_coder`, `extension_flag`) in favor of always using the
    fixed values required by the IAMF specification.
-   Deprecate fixed and inferred fields in `FlacMetaBlockStreamInfo`
    (`minimum_block_size`, `maximum_block_size`, `minimum_frame_size`,
    `maximum_frame_size`, `number_of_channels`, `md5_signature`) in favor of
    inferring the block sizes from `CodecConfig.num_samples_per_frame` and using
    the fixed values required by the IAMF specification.
-   Deprecate `OBU_IA_RESERVED_24` in favor of `OBU_IA_METADATA`.
-   Deprecate `LOUDNESS_INFO_TYPE_RESERVED_4` in favor of
    `LOUDNESS_INFO_TYPE_LIVE`.
-   Deprecate `MixGainParamDefinition::default_mix_gain` in favor of
    `MixGainParamDefinition::default_mix_gain_db` (`QFormatOrFloatingPoint`).
-   Deprecate `ChannelAudioLayerConfig::output_gain` in favor of
    `ChannelAudioLayerConfig::output_gain_db` (`QFormatOrFloatingPoint`).

### Changed

-   Select creator-preferred stereo and binaural layouts by default in the
    decoder per IAMF specification §7.4.1.
-   Compress precomputed loudspeaker gain tables and optimize ambisonics and
    parameter block processing to reduce binary size and CPU/memory usage.
-   Update several library dependencies.

### Fixed

-   Forbid encoding or decoding with multiple Codec Config OBUs under Simple,
    Base, and Base-Enhanced profiles.
-   Improve spec compliance, when decoding streams with unknown Descriptor OBUs
    or redundant IA Sequence Headers.
-   Fix decoding of IEEE float WAV inputs in `WavReader`.

### Security

-   Fix potential buffer overflows, integer overflows, divide-by-zero, invalid
    memory access, or excessive memory allocation for certain bitstreams.

## [2.1.0] - 2025-11-06

### Added

-   Add an [example binary](docs/iamf_decoder_main.md) to decode IAMF.

### Deprecated

-   Deprecate `MixPresentationObuMetadata::count_label`, in favor of calculating
    the size from related elements.
-   Deprecate `MixPresentationObuMetadata::info_type_size`, in favor of
    calculating the size from related elements.
-   Deprecate `MixPresentationObuMetadata::rendering_config_extension_size`, in
    favor of calculating the size from related elements.
-   Deprecate `FlacMetaBlockHeader::last_metadata_block_flag` and
    `metadata_data_block_length` in favor of automatically determining the
    related values.
-   Deprecate `param_definition_size`, in favor of calculating the size from
    related elements.
-   Deprecate `param_data_size`, in favor of calculating the size from related
    elements.

### Changed

-   Changed encoder API to take in serialized protos. The previous API was buggy
    due to directly taking in C++ proto classes, which is
    [strongly discouraged](https://protobuf.dev/support/cross-version-runtime-guarantee/).
-   Update several library dependencies.
-   Use `ABSL_LOG` and `ABSL_CHECK` family of functions, to avoid conflicts with
    users that need other logging libraries.
-   Avoid use of global static initializers.
-   Fix issues when building under `-Wnullability-completeness`.

### Fixed

-   Fix a bug where the encoder would fail to finalize loudness under certain
    circumstances.
-   Improve spec compliance, when decoding streams with unknown parameter
    blocks.
-   Improve CPU/memory efficiency when decoding streams with multiple layouts
    and/or mix presentations.

### Security

-   Fix potential buffer overflows, invalid memory access, or excessive memory
    usage for certain bitstreams.

## [2.0.0] - 2025-08-18

### Added

-   Add a library to process ADM files into `UserMetadata`.
-   Add support for ADM input in the encoder.
-   Add support for binary proto input in the encoder.
-   Add support for encoding [Standalone IAMF Representation] for Base-Enhanced.
    profile based on [IAMF v1.1.0]("Expanded" layouts, Mix Presentation Tags).
-   Add an iterative [encoding API](docs/iamf_encoder_interface.md).
-   Add an iterative [decoding API](docs/iamf_decoder_interface.md).

### Deprecated

-   Deprecate several fields and prefer using field names based on
    [IAMF v1.1.0]:
    -   Deprecate `language_labels` in favor of `annotations_language`.
    -   Deprecate `MixPresentationAnnotations` and
        `mix_presentation_annotations_array` in favor of
        `localized_presentation_annotations`.
    -   Deprecate `MixPresentationElementAnnotations` and
        `mix_presentation_element_annotations_array` in favor of
        `localized_element_annotations`.
    -   Deprecate `OutputMixConfig` and `output_mix_config` in favor of
        `output_mix_gain`.
    -   Deprecate `ElementMixConfig` and `element_mix_config` in favor of
        `element_mix_gain`.
-   Deprecate `channel_ids` and `channel_labels` in `AudioElementObuMetadata` in
    favor of `ChannelMetadata`.
-   Deprecate several fields which redundantly provided the size. In favor of
    calculating the size from related elements.
    -   Deprecate `num_substreams`, `num_parameters`, `num_layers` in
        `AudioElementObuMetadata`.
    -   Deprecate `num_subblocks` in `ParamDefinition` and
        `ParameterBlockMetadata`.
    -   Deprecate `extension_header_size` in `ObuHeaderMetadata`.
    -   Deprecate `num_sub_mixes`, `num_audio_elements`, `num_layouts`,
        `num_anchored_loudness`, and `num_tags` in `MixPresentationObuMetadata`.

### Removed

-   Remove support for integral `deprecated_codec_id`, `deprecated_info_type`,
    `deprecated_param_definition_type`, `deprecated_loudspeaker_layout` in favor
    of enumeration-based fields.

### Changed

-   Set sensible defaults for some proto fields.
-   Default to automatically determining the correct
    `CodecConfig::audio_roll_distance`, instead of throwing an error when user
    input was incorrect.
-   Default to automatically determining the correct
    `OpusDecoderConfig::pre_skip`, instead of throwing an error when user input
    was incorrect.
-   Update Simple and Base profile to be based on [IAMF v1.0.0-errata].
-   Update several library dependencies.

### Fixed

-   Fix parsing multi-byte UTF-8 characters on certain platforms.
-   Fix crashes when attempting to encode audio frames without the correct
    number of `substream_id`s.
-   Prevent encoding Mix Presentation OBUs with an inconsistent number of
    annotations.
-   Fix compliance with ISO 14496-1:2010 when writing AAC Codec Config OBUs
    (AOMediaCodec/libiamf#119).
-   Fix issues decoding FLAC
    [https://github.com/AOMediaCodec/iamf-tools/commit/8c1a71378].
-   Fix issues when using AAC with a 24 kHz sample rate.
-   Permit one fully trimmed audio frame at the end of a substream.
-   Fix several CPU and memory inefficiencies to improve performance.
-   Avoid use of run-time type information (RTTI).

## [1.0.0] - 2024-01-26

### Added

-   Add an IAMF encoder which takes in `UserMetadata` and outputs IAMF files.
-   Add support for encoding [Standalone IAMF Representation] for Simple and
    Base profiles based on [IAMF v1.0.0].
-   Fork a test suite from
    [`libiamf`](https://github.com/AOMediaCodec/libiamf/commit/f9cdea5c).
    -   `*.proto`: A schema to describe IA Sequences and metadata to process
        them. `UserMetadata` is the "top-level" file.
    -   `*.textproto`: A suite of `UserMetadata` textproto files to generate
        test IAMF files.

### Deprecated

-   Deprecate `deprecated_codec_id`, `deprecated_info_type`,
    `deprecated_param_definition_type`, `deprecated_loudspeaker_layout` from the
    forked `.protos`.

[Unreleased]: https://github.com/AOMediaCodec/iamf-tools/compare/v4.2.0...HEAD
[4.2.0]: https://github.com/AOMediaCodec/iamf-tools/compare/v4.1.0...v4.2.0
[4.1.0]: https://github.com/AOMediaCodec/iamf-tools/compare/v4.0.0...v4.1.0
[4.0.0]: https://github.com/AOMediaCodec/iamf-tools/compare/v3.0.0...v4.0.0
[3.0.0]: https://github.com/AOMediaCodec/iamf-tools/compare/v2.1.0...v3.0.0
[2.1.0]: https://github.com/AOMediaCodec/iamf-tools/compare/v2.0.0...v2.1.0
[2.0.0]: https://github.com/AOMediaCodec/iamf-tools/compare/v1.0.0...v2.0.0
[1.0.0]: https://github.com/AOMediaCodec/iamf-tools/releases/tag/v1.0.0
[Standalone IAMF Representation]: https://aomediacodec.github.io/iamf/#standalone
[IAMF v1.0.0]: https://aomediacodec.github.io/iamf/v1.0.0.html
[IAMF v1.0.0-errata]: https://aomediacodec.github.io/iamf/v1.0.0.html
[IAMF v1.1.0]: https://aomediacodec.github.io/iamf/v1.1.0.html
