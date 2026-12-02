cc_library(
    name = "modloader7",
    srcs = glob(["*.cc", "*.h"]) + ["//cmd/annomod:adapter_io"],
    local_defines = ["pugi=pugi7"],
    deps = ["//libs/modloader:interface"],
    implementation_deps = ["//libs/xmlops7", "//third_party:spdlog", "//third_party:json"],
    visibility = ["//cmd/annomod:__pkg__"],
)
