---
render_macros: false
---

# Build tools

Download `annomod-tools-<platform>.zip` from [releases](https://github.com/jakobharder/anno-mod-loader/releases).
Bundles contain annomod, rdm4 and annotex for Windows x64, Linux x64 or macOS arm64.
Linux bundles require glibc 2.35 or newer (Ubuntu 22.04+).

To install and verify a pinned release:

```sh
python3 tools/fetch_build_tools.py --version v3.0.1 --output .tools
```

For GitHub Actions:

```yaml
- uses: actions/checkout@v4
- uses: jakobharder/anno-mod-build@v1
  with:
    mods: "mods/**/modinfo.json"
    shared: "shared/**/modinfo.json"
    package: ${{ github.ref_type == 'tag' }}
```

Use `mods/` for normal packages (`{name}-{version}.zip`), `shared/` for standalone
shared packages (`{id}.zip`), and `sub/` for bundled components. Either selection
may be empty. Packaging checks README version notes; ordinary builds do not.
Generated CFG/IFO/FC XML uses CRLF; copied files retain their original bytes.

See [anno-mod-build](https://github.com/jakobharder/anno-mod-build) for action inputs
and its tools pin, [anno-modio-upload](https://github.com/jakobharder/anno-modio-upload)
for release uploads, and [build instructions](annomod-development.md) for development.
