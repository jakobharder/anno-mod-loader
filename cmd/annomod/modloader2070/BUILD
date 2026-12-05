cc_library(
    name = "modloader2070",
    srcs = ["adapter.cc"],
    local_defines = ["pugi=pugi8"],
    deps = ["//libs/modloader:interface"],
    implementation_deps = ["//libs/loader2070", "//libs/xmlops8", "//third_party:json"],
    visibility = ["//cmd/annomod:__pkg__"],
)
