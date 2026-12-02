package(default_visibility = ["//visibility:private"])

load("@//tools/skylib:run_binary.bzl", "run_binary")
load("@//tools/skylib:write_file.bzl", "write_file")

write_file(
    name = "meow",
    out = "meow.bat",
    content =
        select({
            "@bazel_tools//src/conditions:windows": ["python %1 %2"],
            "//conditions:default": ["python $1 $2"],
        }),
    is_executable = True,
)

run_binary(
    name = "gen_tests",
    srcs = glob(
        [
            "**/*.xml",
            "**/*.json",
        ],
    ) + [
        "gen_tests.py",
        "runner.h",
    ],
    outs = [
        "tests.cc",
    ],
    args = [
        "$(location gen_tests.py)",
        "$(location tests.cc)",
    ],
    tool = ":meow",
)

filegroup(
    name = "test-files",
    srcs = glob([
        "**/*.xml",
        "**/*.json",
    ]),
)

cc_test(
    name = "xml-tests",
    local_defines = ["pugi=pugi8"],
    srcs = [
        "main.cc",
        "index_behavior_test.cc",
        "runner.h",
        ":gen_tests",
    ],
    data = [
        ":test-files"
    ],
    includes = ["."],
    linkopts = select({
        "@bazel_tools//src/conditions:windows": [],
        "//conditions:default": [
            "-lstdc++fs",
            "-ldl",
        ],
    }),
    deps = [
        "//libs/xmlops8",
        "@catch2//:catch2",
        "//third_party:json",
    ],
)

# ANNO 117 InfoTip FileDB serializer preservation regression.
cc_test(
    name = "infotip-filedb-regression",
    local_defines = ["pugi=pugi8"],
    srcs = [
        "main.cc",
        "infotip_filedb_roundtrip_test.cc",
    ],
    includes = ["."],
    linkopts = select({
        "@bazel_tools//src/conditions:windows": [],
        "//conditions:default": [
            "-lstdc++fs",
            "-ldl",
        ],
    }),
    deps = [
        "//libs/xmlops8",
        "@catch2//:catch2",
        "@pugixml",
    ],
)

# Logger: file format, structured callback and mod id assignment.
cc_test(
    name = "logging-tests",
    local_defines = ["pugi=pugi8"],
    srcs = [
        "main.cc",
        "logging_test.cc",
    ],
    includes = ["."],
    linkopts = select({
        "@bazel_tools//src/conditions:windows": [],
        "//conditions:default": [
            "-lstdc++fs",
            "-ldl",
        ],
    }),
    deps = [
        "//libs/xmlops8",
        "@catch2//:catch2",
    ],
)
