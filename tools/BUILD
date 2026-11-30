exports_files(["fetch_build_tools.py"], visibility = ["//visibility:public"])

py_test(
    name = "verify-linux-runtime-tests",
    srcs = ["verify_linux_runtime.py", "tests/verify_linux_runtime_test.py"],
    main = "tests/verify_linux_runtime_test.py",
    imports = ["."],
    python_version = "PY3",
)

py_test(
    name = "fetch-build-tools-tests",
    srcs = ["fetch_build_tools.py", "tests/fetch_build_tools_test.py"],
    main = "tests/fetch_build_tools_test.py",
    imports = ["."],
    python_version = "PY3",
)

py_test(
    name = "fetch-converters-tests",
    srcs = ["fetch_converters.py", "fetch_build_tools.py", "tests/fetch_converters_test.py"],
    main = "tests/fetch_converters_test.py",
    imports = ["."],
    python_version = "PY3",
)
