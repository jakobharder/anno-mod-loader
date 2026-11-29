cc_library(
    name = "modloader7",
    srcs = glob(["*.cc"]),
    hdrs = glob(["*.h"]),
    local_defines = ["pugi=pugi7"],
    deps = ["//libs/xmlops7", "//libs/modloader:interface", "//third_party:spdlog"],
    visibility = ["//cmd/annokit:__pkg__"],
)
