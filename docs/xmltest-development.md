# Build and Test xmltest

`release/1800` maintains Anno 1800 (loader 10), and `release/117` maintains
Anno 117 (loader 11). The Bazel targets are `//cmd/xmltest:xmltest1800` and
`//cmd/xmltest:xmltest117` in the corresponding branches. `--version` identifies
the game and loader; xmltest has no independent version sequence.

## Build and test with Bazel

Initialize dependencies with `git submodule update --init --recursive` and use
Bazelisk to select the pinned Bazel version. Windows needs the Visual Studio 2022
C++ tools:

```sh
bazel build //... -c opt
bazel test //tests/xml/... //cmd/xmltest/... -c opt --test_output=errors
```

On Linux:

```sh
bazel --noworkspace_rc --bazelrc=.linux.bazelrc build //cmd/... //tests/... -c opt
bazel --noworkspace_rc --bazelrc=.linux.bazelrc test //tests/xml/... //cmd/xmltest/... -c opt --test_output=errors
```

Bazel builds use the pinned zlib source archive on all platforms.

## Local VS Code development

With sibling `anno-mod-loader`, `anno-mod-loader-1800` and `vscode-anno` checkouts,
run this from `vscode-anno` to build native tools into the platform-specific tool folder:

```sh
npm run tools:build -- --only xmltest117 xmltest1800 \
  --xmltest117-source ../anno-mod-loader \
  --xmltest1800-source ../anno-mod-loader-1800
npm run compile
```

Native builds need a C++17 compiler, pinned pugixml/spdlog/json submodules, and
system zlib headers (the `zlib1g-dev` package on Ubuntu). Windows builds use Bazel;
copy the resulting executables into `vscode-anno/external/` for local testing.
Native builds do not replace the tracked Windows executables.

Open `vscode-anno` and run **Run Anno Modding Tools** (F5). Configure
`anno.rdaFolder` for 1800 or `anno.117.gamePath` for 117. Test patch diagnostics,
diffs, asset definitions and archive-backed indexing for the affected games.

## Release packaging

The 117 release package includes both Windows tools. Packaging uses the fresh
117 executable and the preserved 1800 executable in `release/anno1800/`, whose
checksum and origin are recorded beside it:

```sh
python release/package.py --binary bazel-bin/cmd/xmltest/xmltest117.exe
```
