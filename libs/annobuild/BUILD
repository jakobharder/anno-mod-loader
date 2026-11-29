cc_library(
    name = "annobuild",
    srcs = glob(["*.cc"]),
    hdrs = ["build.h", "internal.h"],
    local_defines = ["pugi=pugi8"],
    deps = [
        "//libs/annocodec",
        "//libs/modloader:interface",
        "//third_party:json",
        "//third_party/libyaml",
        "@pugixml",
        "@zlib//:zlib",
    ],
    visibility = ["//visibility:public"],
)
