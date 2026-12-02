cc_library(
    name = "json",
    hdrs = glob(["json/single_include/nlohmann/*.hpp"]),
    includes = [
        "json/single_include",
    ],
    # nlohmann json 3.11.2 trips MSVC C7692 on rewritten comparisons in C++20 mode; use its classic operators.
    defines = ["JSON_HAS_THREE_WAY_COMPARISON=0"],
    visibility = ["//visibility:public"],
)

cc_library(
    name = "spdlog",
    defines = ["SPDLOG_WCHAR_FILENAMES"] + select({
        "@bazel_tools//src/conditions:windows": ["SPDLOG_WCHAR_TO_UTF8_SUPPORT"],
        "//conditions:default": [],
    }),
    hdrs = glob(["spdlog/include/**/*.h"]),
    includes = [
        "spdlog/include",
    ],
    visibility = ["//visibility:public"],
)

exports_files(["minhook.BUILD"])
