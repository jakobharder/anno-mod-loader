package(default_visibility = ["//visibility:private"])

py_test(
    name = "package-tests",
    srcs = ["scripts/package_runtime.py", "tests/package_test.py"],
    main = "tests/package_test.py",
    imports = ["scripts"],
    python_version = "PY3",
)

filegroup(
    name = "examples",
    srcs = glob(["examples/**/*"]),
    visibility = ["//visibility:public"],
)

cc_binary(
    name = "version.dll",
    srcs = ["src/loader.cpp", "src/proxy.cpp", "src/path.h"],
    win_def_file = "src/version.def",
    linkshared = True,
    linkstatic = True,
    local_defines = ["NOMINMAX", "WIN32_LEAN_AND_MEAN"],
    linkopts = ["user32.lib"],
    deps = ["//libs/loader2070", "//libs/xmlops8", "@minhook//:minhook"],
    target_compatible_with = select({
        "@bazel_tools//src/conditions:windows": [],
        "//conditions:default": ["@platforms//:incompatible"],
    }),
)

cc_test(
    name = "proxy-smoke",
    srcs = ["tests/proxy-smoke.cpp"],
    args = ["$(location :version.dll)"],
    data = [":version.dll"],
    local_defines = ["NOMINMAX", "WIN32_LEAN_AND_MEAN"],
    target_compatible_with = select({
        "@bazel_tools//src/conditions:windows": [],
        "//conditions:default": ["@platforms//:incompatible"],
    }),
)

cc_test(
    name = "path-test",
    srcs = ["tests/path-test.cpp", "src/path.h"],
    deps = ["//libs/loader2070"],
)
