cc_test(
    name = "session-tests",
    srcs = ["main.cc", "session_test.cc"],
    local_defines = ["pugi=pugi8"],
    deps = ["//libs/loader2070", "@catch2//:catch2", "@pugixml"],
    data = ["//cmd/loader2070:examples"],
)
