cc_library(
    name = "modloader8",
    srcs = glob(["*.cc"]),
    hdrs = glob(["*.h"]),
    local_defines = ["pugi=pugi8"],
    deps = ["//libs/xmlops8", "//libs/modloader:interface", "//third_party:spdlog", "//third_party:json"],
    visibility = ["//cmd/annokit:__pkg__"],
)
