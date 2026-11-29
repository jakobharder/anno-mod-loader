cc_binary(
    name = "annokit",
    linkstatic = True,
    srcs = glob(["src/*.cc", "src/*.h"]),
    local_defines = ["pugi=pugi8"],
    deps = [
        "//libs/modloader:interface",
        "//cmd/annokit/modloader7",
        "//cmd/annokit/modloader8",
        "//third_party:json",
        "@pugixml",
        "@zlib//:zlib",
    ],
)

py_test(
    name = "prepatch-tests",
    srcs = ["tests/prepatch_test.py"],
    main = "tests/prepatch_test.py",
    args = ["$(location :annokit)"],
    data = [":annokit"],
    python_version = "PY3",
)

py_test(
    name = "defaults-tests",
    srcs = ["tests/defaults_test.py"],
    main = "tests/defaults_test.py",
    args = ["$(location :annokit)"],
    data = [":annokit"],
    python_version = "PY3",
)

py_test(
    name = "rda7-tests",
    srcs = ["tests/rda_test.py"],
    main = "tests/rda_test.py",
    args = ["$(location :annokit)", "1800"],
    data = [":annokit"],
    python_version = "PY3",
)

py_test(
    name = "rda8-tests",
    srcs = ["tests/rda_test.py"],
    main = "tests/rda_test.py",
    args = ["$(location :annokit)", "117"],
    data = [":annokit"],
    python_version = "PY3",
)

py_test(
    name = "cli-tests",
    srcs = ["tests/cli_test.py"],
    main = "tests/cli_test.py",
    args = ["$(location :annokit)"],
    data = [":annokit"],
    python_version = "PY3",
)
