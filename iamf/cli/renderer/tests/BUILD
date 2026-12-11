load("@rules_cc//cc:cc_test.bzl", "cc_test")

package(default_visibility = ["//iamf/cli/renderer/tests:__subpackages__"])

# keep-sorted start block=yes prefix_order=cc_test newline_separated=yes
cc_test(
    name = "audio_element_renderer_ambisonics_to_channel_benchmark",
    srcs = ["audio_element_renderer_ambisonics_to_channel_benchmark.cc"],
    deps = [
        "//iamf/cli:audio_element_with_data",
        "//iamf/cli:channel_label",
        "//iamf/cli:labeled_frame",
        "//iamf/cli:obu_with_data_generator",
        "//iamf/cli/renderer:audio_element_renderer_ambisonics_to_channel",
        "//iamf/common/utils:numeric_utils",
        "//iamf/obu:ambisonics_config",
        "//iamf/obu:audio_element",
        "//iamf/obu:mix_presentation",
        "//iamf/obu:obu_header",
        "//iamf/obu:types",
        "//iamf/obu/tests:obu_test_utils",
        "@abseil-cpp//absl/log:absl_check",
        "@abseil-cpp//absl/status:statusor",
        "@google_benchmark//:benchmark_main",
    ],
)

cc_test(
    name = "audio_element_renderer_ambisonics_to_channel_test",
    srcs = ["audio_element_renderer_ambisonics_to_channel_test.cc"],
    deps = [
        "//iamf/cli:audio_element_with_data",
        "//iamf/cli:channel_label",
        "//iamf/cli:labeled_frame",
        "//iamf/cli/renderer:audio_element_renderer_ambisonics_to_channel",
        "//iamf/cli/tests:cli_test_utils",
        "//iamf/obu:ambisonics_config",
        "//iamf/obu:mix_presentation",
        "//iamf/obu:types",
        "//iamf/obu/tests:obu_test_utils",
        "@abseil-cpp//absl/status:status_matchers",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "audio_element_renderer_base_test",
    srcs = ["audio_element_renderer_base_test.cc"],
    deps = [
        "//iamf/cli/renderer:audio_element_renderer_base",
        "//iamf/cli/tests:cli_test_utils",
        "//iamf/obu:types",
        "@abseil-cpp//absl/base:core_headers",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/types:span",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "audio_element_renderer_channel_to_channel_test",
    srcs = ["audio_element_renderer_channel_to_channel_test.cc"],
    deps = [
        "//iamf/cli:channel_label",
        "//iamf/cli:labeled_frame",
        "//iamf/cli/renderer:audio_element_renderer_channel_to_channel",
        "//iamf/cli/tests:cli_test_utils",
        "//iamf/obu:audio_element",
        "//iamf/obu:mix_presentation",
        "//iamf/obu:parameter_data",
        "//iamf/obu:types",
        "@abseil-cpp//absl/status:status_matchers",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "audio_element_renderer_passthrough_test",
    srcs = ["audio_element_renderer_passthrough_test.cc"],
    deps = [
        "//iamf/cli:channel_label",
        "//iamf/cli:labeled_frame",
        "//iamf/cli/renderer:audio_element_renderer_passthrough",
        "//iamf/cli/tests:cli_test_utils",
        "//iamf/obu:audio_element",
        "//iamf/obu:mix_presentation",
        "//iamf/obu:types",
        "@abseil-cpp//absl/status:status_matchers",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "default_layout_renderer_test",
    srcs = ["default_layout_renderer_test.cc"],
    deps = [
        "//iamf/cli:audio_element_with_data",
        "//iamf/cli:channel_label",
        "//iamf/cli:demixing_manager",
        "//iamf/cli:descriptor_obus",
        "//iamf/cli:labeled_frame",
        "//iamf/cli:parameter_block_with_data",
        "//iamf/cli:renderer_factory",
        "//iamf/cli/renderer:audio_element_renderer_base",
        "//iamf/cli/renderer:default_layout_renderer",
        "//iamf/cli/tests:cli_test_utils",
        "//iamf/cli/user_metadata_builder:iamf_input_layout",
        "//iamf/common:q_format_or_floating_point",
        "//iamf/obu:animated_parameter_data",
        "//iamf/obu:audio_element",
        "//iamf/obu:element_gain_offset_config",
        "//iamf/obu:mix_presentation",
        "//iamf/obu:obu_header",
        "//iamf/obu:parameter_block",
        "//iamf/obu:parameter_data",
        "//iamf/obu:rendering_config",
        "//iamf/obu:types",
        "//iamf/obu/param_definitions:mix_gain_param_definition",
        "//iamf/obu/tests:obu_test_utils",
        "@abseil-cpp//absl/base:core_headers",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/types:span",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "loudspeakers_renderer_test",
    srcs = ["loudspeakers_renderer_test.cc"],
    deps = [
        "//iamf/cli/renderer:loudspeakers_renderer",
        "//iamf/cli/tests:cli_test_utils",
        "//iamf/obu:parameter_data",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/strings:string_view",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "oar_layout_renderer_test",
    srcs = ["oar_layout_renderer_test.cc"],
    deps = [
        "//iamf/cli:audio_element_with_data",
        "//iamf/cli:channel_label",
        "//iamf/cli:demixing_manager",
        "//iamf/cli:descriptor_obus",
        "//iamf/cli:labeled_frame",
        "//iamf/cli:obu_with_data_generator",
        "//iamf/cli:parameter_block_with_data",
        "//iamf/cli/renderer:oar_layout_renderer",
        "//iamf/common:q_format_or_floating_point",
        "//iamf/obu:ambisonics_config",
        "//iamf/obu:animated_parameter_data",
        "//iamf/obu:audio_element",
        "//iamf/obu:cartesian_position_data",
        "//iamf/obu:codec_config",
        "//iamf/obu:element_gain_offset_config",
        "//iamf/obu:mix_presentation",
        "//iamf/obu:obu_header",
        "//iamf/obu:parameter_block",
        "//iamf/obu:parameter_data",
        "//iamf/obu:polar_position_data",
        "//iamf/obu:rendering_config",
        "//iamf/obu:types",
        "//iamf/obu/decoder_config:lpcm_decoder_config",
        "//iamf/obu/param_definitions:cart8_param_definition",
        "//iamf/obu/param_definitions:demixing_param_definition",
        "//iamf/obu/param_definitions:dual_cart8_param_definition",
        "//iamf/obu/param_definitions:dual_polar_param_definition",
        "//iamf/obu/param_definitions:mix_gain_param_definition",
        "//iamf/obu/param_definitions:polar_param_definition",
        "//iamf/obu/tests:obu_test_utils",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/types:span",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "oar_wrapper_test",
    srcs = ["oar_wrapper_test.cc"],
    deps = [
        "//iamf/cli/renderer:oar_wrapper",
        "//iamf/obu:ambisonics_config",
        "//iamf/obu:animated_parameter_data",
        "//iamf/obu:audio_element",
        "//iamf/obu:cartesian_position_data",
        "//iamf/obu:mix_presentation",
        "//iamf/obu:obu_header",
        "//iamf/obu:parameter_data",
        "//iamf/obu:polar_position_data",
        "//iamf/obu:rendering_config",
        "//iamf/obu:types",
        "//iamf/obu/param_definitions:cart16_param_definition",
        "//iamf/obu/param_definitions:cart8_param_definition",
        "//iamf/obu/param_definitions:demixing_param_definition",
        "//iamf/obu/param_definitions:dual_cart16_param_definition",
        "//iamf/obu/param_definitions:dual_cart8_param_definition",
        "//iamf/obu/param_definitions:dual_polar_param_definition",
        "//iamf/obu/param_definitions:polar_param_definition",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/types:span",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "renderer_utils_test",
    srcs = ["renderer_utils_test.cc"],
    deps = [
        "//iamf/cli:audio_element_with_data",
        "//iamf/cli:channel_label",
        "//iamf/cli/renderer:renderer_utils",
        "//iamf/cli/tests:cli_test_utils",
        "//iamf/obu:ambisonics_config",
        "//iamf/obu:mix_presentation",
        "//iamf/obu:types",
        "//iamf/obu/tests:obu_test_utils",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/types:span",
        "@googletest//:gtest_main",
    ],
)

# keep-sorted end
