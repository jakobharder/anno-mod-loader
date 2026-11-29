cc_library(
    name = "modloader8",
    srcs = glob(["*.cc", "*.h"]) + ["//cmd/annomod:adapter_io"],
    local_defines = ["pugi=pugi8"],
    deps = ["//libs/modloader:interface"],
    implementation_deps = ["//libs/xmlops8", "//third_party:spdlog", "//third_party:json"],
    visibility = ["//cmd/annomod:__pkg__"],
)
