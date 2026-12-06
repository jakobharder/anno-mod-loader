---
render_macros: false
---

# GitHub Actions

<span class="version-tag" title="Available in Anno 117 and 1800">:material-animation-outline: 117 & 1800</span>

Build mods in GitHub and upload release packages to mod.io.
Save workflows under `.github/workflows/` in your mod repository.

For mod.io uploads, set `ModioResourceId` in each mod's `modinfo.json` to its existing
mod.io listing ID:

```json title="modinfo.json (excerpt)"
{
  "ModioResourceId": 123456,
  "Version": "1.2.3"
}
```

Packages without `ModioResourceId` are skipped.

## Build and Package

Builds check mod metadata and GUID range registrations, including `CreatorName`,
personal-use GUIDs and declared reservations, as described in [`annomod check`](./annomod.md#check-mods).
Errors fail the build. These checks need no game data; patch execution checks require
running `annomod check` separately with `--rda`.

```yaml title="build.yml"
name: Build mods
on: [push, pull_request]
permissions:
  contents: read
jobs:
  build:
    runs-on: windows-latest
    steps:
      - uses: actions/checkout@v4
      - uses: jakobharder/anno-mod-build@v1
        with:
          version: v3.2.1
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

Set `mods` and `shared` to your mod folders, metadata files or globs; omit either
if unused. Normal packages use `{name}-{version}.zip`; shared packages use `{id}.zip`.
Keep bundled components outside these selections.

Tag builds create ZIPs and require a nonempty `README.md` chapter matching each
mod's `Version`, e.g. `## 1.2.3`. Other builds validate and build without packaging.
The action installs a pinned [Annomod CLI](https://github.com/jakobharder/anno-mod-loader/releases); `output` defaults to `out`.
See [anno-mod-build](https://github.com/jakobharder/anno-mod-build) for all inputs and version pinning.

## Upload to mod.io

Attach the package ZIPs to a GitHub release. Build artifacts alone are not release assets.
Create a repository secret `MODIO_TOKEN` containing a mod.io OAuth token with write permission.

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

Publishing a stable release or promoting a prerelease uploads its existing ZIPs;
drafts and prereleases are skipped.
The packaged `Version` selects the mod version; its README version notes supply
the changelog, falling back to the GitHub release body.

Retries skip identical existing versions and fail if the same version has different bytes.
Successful uploads are marked active. See [anno-modio-upload](https://github.com/jakobharder/anno-modio-upload)
for limits and all inputs.
