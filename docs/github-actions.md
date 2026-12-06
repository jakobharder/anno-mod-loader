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

```yaml title="build.yml"
name: Build mods
on:
  push:
    tags: ["*"]
  pull_request:
permissions:
  contents: read
jobs:
  build:
    runs-on: windows-latest
    steps:
      - uses: actions/checkout@v4
      - uses: jakobharder/anno-mod-build@v1
        with:
          mods: "mods/**/modinfo.json"
          shared: "shared/**/modinfo.json"
          package: ${{ github.ref_type == 'tag' }}
      - uses: actions/upload-artifact@v4
        if: github.ref_type == 'tag'
        with:
          name: mod-packages
          path: out/*.zip
          if-no-files-found: error
```

Set `mods` and `shared` to folders, metadata files or globs; omit unused inputs.
Keep bundled components outside these selections.
Tag builds create ZIPs in `out/`.

!!! note "Version Notes Required for Packaging"
    Each mod needs a nonempty `README.md` section matching its `Version`, e.g. `## 1.2.3`.

See [anno-mod-build](https://github.com/jakobharder/anno-mod-build) for all inputs and CLI version pinning.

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
    concurrency:
      group: modio-${{ github.event.release.id }}
      cancel-in-progress: false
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
