# Install Mods

Anno 117 and Anno 1800 include the mod loader on PC.
Anno 2070 requires the [mod loader DLL](./anno2070.md#install).

## Mod Folders

{{all}}

Place a mod in one of the following locations to use it.

=== ":material-pillar: 117"
    - `<user documents>/Anno 117 - Pax Romana/mods/`
    - `<install>/Anno 117/mods/`
=== ":material-factory: 1800"
    - `<user documents>/Anno 1800/mods/`
    - `<install>/Anno 1800/mods/`

=== ":material-submarine: 2070"
    Install the [Anno 2070 mod loader DLL](./anno2070.md#install), then extract each mod into
    `<install>/Anno 2070/mods/<mod>/`, with `modinfo.json` directly inside its folder.
    ZIP loading and collection folders are unsupported.

    `ANNO5_MODS_DIR` overrides the mods directory.

## Collection Folders

{{a1171800}}

```yaml
- mods/
  - Collection/
    - ModA/
      - data/
      - modinfo.json
    - ModB/
      - data/
      - modinfo.json
```

Collection folders do not act as mods.
They don't have activation or `ModID`s.

A mod manager may bulk enable/disable based on those folders though...

`modinfo.json` is required for mods in sub-folders.

## Zip Files

{{a1800}}

Mods can be read directly from .zip files.
Each individual mod within the .zip file is treated as a mod.

=== "Single Mod"
    ```shell
    └─ Mod.zip/
       ├─ data/
       └─ modinfo.json
    ```
=== "With Subfolder"
    ```shell
    └─ Mod.zip/
       └─ Mod/
          ├─ data/
          └─ modinfo.json
    ```
=== "Collection"
    ```shell
    └─ Collection.zip/
       ├─ ModA/
       │  ├─ data/
       │  └─ modinfo.json
       └─ ModB/
          ├─ data/
          └─ modinfo.json
    ```

!!! warning "Island files are known to have problems when loaded from .zip files."
