---
render_macros: false
---

# GitHub Actions

<span class="version-tag" title="Available in Anno 117 and 1800">:material-animation-outline: 117 & 1800</span>

Build and package mods with GitHub Actions, then upload releases to mod.io.
Save workflows under `.github/workflows/` in your mod repository.

## Build and Package

The action runs `annomod check` to check `modinfo.json`, GUID registrations and [other common issues](./annomod.md#rules).
Errors fail the build.

By default, the action builds and packages mods from this structure:

```shell title="mod repository structure"
├─ mods/                         # normal mods → {name}-{version}.zip
│  └─ <mod name>/
│     ├─ modinfo.json
│     └─ README.md               # version notes, e.g. ## 1.2.3
├─ shared/                       # shared mods → {id}.zip
│  └─ <shared mod name>/
│     ├─ modinfo.json
│     └─ README.md               # version notes, e.g. ## 1.2.3
└─ sub/                          # bundled components, not built separately
```

If neither `mods/` nor `shared/` exists, the action uses `**/modinfo.json` and treats
all matches as normal mods. Empty groups are skipped.

The action selects outermost mods for packaging. Subfolders containing
`modinfo.json` or `modinfo.jsonc` are copied in full into their parent's ZIP, without separate
packages or version notes. Parent build rules are unchanged.

```yaml title="build.yml"
name: Build mods
on:
  push:
    tags: ["*"]
  pull_request:
permissions:
  contents: write
jobs:
  build:
    runs-on: windows-latest
    steps:
      - uses: actions/checkout@v4
      - uses: jakobharder/anno-mod-build@v1
      - uses: softprops/action-gh-release@v3
        if: github.ref_type == 'tag'
        with:
          draft: true
          files: out/*.zip
          fail_on_unmatched_files: true
```

Tag builds create a draft GitHub release with the ZIPs from `out/` attached.
Review and publish the draft to trigger the mod.io upload below.

??? info "anno-mod-build Parameters"
    Override defaults with `with:` on the build action.
    Setting `mods` or `shared` disables automatic discovery; only the supplied
    selections are built. Keep bundled components outside these selections.

    | Parameter | Default | Purpose |
    | --- | --- | --- |
    | `mods` | Auto-discovered | Normal-mod folders, metadata files or globs. |
    | `shared` | Auto-discovered | Shared-mod folders, metadata files or globs. |
    | `package` | `true` | Create ZIPs; set to `false` to build without packaging or requiring version notes. |
    | `output` | `out` | Output directory for built mods and ZIPs. |
    | `version` | Pinned CLI version | Override the Annomod CLI version with an exact release. |

    See [anno-mod-build](https://github.com/jakobharder/anno-mod-build) for version pinning and details.

## Upload to mod.io

Set `ModioResourceId` in each mod's `modinfo.json` to its existing mod.io listing ID.
Packages without it are skipped.

```json title="modinfo.json (excerpt)"
{
  "ModioResourceId": 123456,
  "Version": "1.2.3"
}
```

Create a repository secret `MODIO_TOKEN` with a mod.io OAuth token that has write permission.

The upload action reads ZIPs attached to the GitHub release.

```yaml title="modio.yml"
name: Upload to mod.io
on:
  release:
    types: [released]
permissions:
  contents: read
jobs:
  upload:
    runs-on: ubuntu-latest
    concurrency: modio-${{ github.event.release.id }}
    steps:
      - uses: jakobharder/anno-modio-upload@v1
        with:
          modio-token: ${{ secrets.MODIO_TOKEN }}
```

Publishing a stable release or promoting a prerelease uploads its ZIP assets;
drafts and prereleases are skipped.

??? info "Versions and Retries"
    The packaged `Version` sets the mod version. README version notes provide the
    changelog, falling back to the GitHub release body.

    Retries skip identical versions and fail if the same version has different bytes.
    Successful uploads are marked active.

See [anno-modio-upload](https://github.com/jakobharder/anno-modio-upload) for all inputs and limits.
