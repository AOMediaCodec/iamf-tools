load("@rules_cc//cc:cc_library.bzl", "cc_library")
load("@rules_cc//cc:cc_static_library.bzl", "cc_static_library")

# keep-sorted start block=yes prefix_order=cc_library newline_separated=yes
cc_library(
    name = "iamf_decoder_factory",
    srcs = ["iamf_decoder_factory.cc"],
    hdrs = ["iamf_decoder_factory.h"],
    visibility = [
        "//iamf/api/internal_utils:__pkg__",
        "//iamf/cli:__pkg__",
        "//iamf/include/iamf_tools/tests:__pkg__",
    ],
    deps = [
        ":iamf_decoder_interface",
        ":iamf_tools_api_types",
        "//iamf/api/decoder:iamf_decoder",
        "@abseil-cpp//absl/log:absl_log",
    ],
)

cc_library(
    name = "iamf_decoder_interface",
    hdrs = ["iamf_decoder_interface.h"],
    visibility = [
        "//iamf/api/decoder:__pkg__",
        "//iamf/api/internal_utils:__pkg__",
        "//iamf/cli:__pkg__",
    ],
    deps = [
        ":iamf_tools_api_types",
    ],
)

cc_library(
    name = "iamf_encoder_factory",
    srcs = ["iamf_encoder_factory.cc"],
    hdrs = ["iamf_encoder_factory.h"],
    visibility = [
        "//iamf/api:__subpackages__",
        "//iamf/include/iamf_tools/tests:__pkg__",
    ],
    deps = [
        ":iamf_encoder_interface",
        "//iamf/cli:iamf_components",
        "//iamf/cli:iamf_encoder",
        "//iamf/cli:obu_sequencer_base",
        "//iamf/cli:obu_sequencer_iamf",
        "//iamf/cli:rendering_mix_presentation_finalizer",
        "//iamf/cli/proto:temporal_delimiter_cc_proto",
        "//iamf/cli/proto:user_metadata_cc_proto",
        "//iamf/cli/proto_conversion:proto_iamf_encoder",
        "//iamf/cli/proto_conversion:proto_utils",
        "//iamf/obu:types",
        "@abseil-cpp//absl/log:absl_log",
    ],
)

cc_library(
    name = "iamf_encoder_interface",
    hdrs = ["iamf_encoder_interface.h"],
    visibility = [
        "//iamf/api:__subpackages__",
        "//iamf/cli/proto_conversion:__pkg__",
        "//iamf/include/iamf_tools/tests:__pkg__",
    ],
    deps = [
        ":iamf_lite_encoder_interface",
        ":iamf_tools_api_types",
        ":iamf_tools_encoder_api_types",
    ],
)

cc_library(
    name = "iamf_lite_encoder_factory",
    srcs = ["iamf_lite_encoder_factory.cc"],
    hdrs = ["iamf_lite_encoder_factory.h"],
    visibility = [
        "//iamf/api:__subpackages__",
        "//iamf/include/iamf_tools/tests:__pkg__",
    ],
    deps = [
        ":iamf_lite_encoder_interface",
        ":iamf_tools_encoder_api_types",
        "//iamf/cli:descriptor_obus",
        "//iamf/cli:downmixer",
        "//iamf/cli:downmixer_manager",
        "//iamf/cli:iamf_components",
        "//iamf/cli:iamf_encoder",
        "//iamf/cli:iamf_lite_encoder_factory_utils",
        "//iamf/cli:rendering_mix_presentation_finalizer",
        "//iamf/obu:codec_config",
        "//iamf/obu:types",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/log:absl_log",
    ],
)

cc_library(
    name = "iamf_lite_encoder_interface",
    hdrs = ["iamf_lite_encoder_interface.h"],
    visibility = [
        "//iamf/api:__subpackages__",
        "//iamf/cli:__pkg__",
        "//iamf/include/iamf_tools/tests:__pkg__",
    ],
    deps = [
        ":iamf_tools_api_types",
    ],
)

cc_library(
    name = "iamf_tools_api_types",
    srcs = ["iamf_tools_api_types.cc"],
    hdrs = ["iamf_tools_api_types.h"],
    visibility = [
        "//iamf/api:__subpackages__",
        "//iamf/cli:__subpackages__",
        "//iamf/include/iamf_tools/tests:__pkg__",
    ],
)

cc_library(
    name = "iamf_tools_encoder_api_types",
    hdrs = ["iamf_tools_encoder_api_types.h"],
    visibility = [
        "//iamf/api:__subpackages__",
        "//iamf/cli:__pkg__",
        "//iamf/cli/proto_conversion:__pkg__",
        "//iamf/cli/tests:__pkg__",
        "//iamf/include/iamf_tools/tests:__pkg__",
    ],
)

# This target can be used to bundle the decoder into one static lib.
cc_static_library(
    name = "iamf_decoder_static",
    deps = [":iamf_decoder_factory"],
)

# keep-sorted end
