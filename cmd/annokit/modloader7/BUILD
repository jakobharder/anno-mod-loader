cc_library(
    name = "modloader7",
    srcs = glob(["*.cc", "*.h"]),
    local_defines = ["pugi=pugi7"],
    deps = ["//libs/modloader:interface"],
    implementation_deps = ["//libs/xmlops7", "//third_party:spdlog"],
    visibility = ["//cmd/annokit:__pkg__"],
)
