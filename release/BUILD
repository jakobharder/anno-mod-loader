py_test(
    name = "package-tests",
    srcs = ["package_test.py", "package.py"],
    main = "package_test.py",
    imports = ["."],
    python_version = "PY3",
)

py_test(
    name = "bundle-tests",
    srcs = ["bundle_test.py", "bundle.py", "package.py"],
    data = ["//tools:fetch_build_tools.py"],
    main = "bundle_test.py",
    imports = ["."],
    python_version = "PY3",
)
