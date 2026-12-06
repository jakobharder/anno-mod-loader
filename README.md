# Anno Mod Loader

This is a fork of the original mod loader of the great [meow](https://github.com/xforce/anno1800-mod-loader).
Many thanks to him for creating and maintaining that project for so long.

## For Mod Users and Creators

> [!IMPORTANT]
> [Mod Loader Documentation](https://jakobharder.github.io/anno-mod-loader)
>
> You can find beginner friendly tutorials in the community [modding guide](https://github.com/anno-mods/modding-guide#readme).

## Annomod CLI

One executable for Anno 1800, Anno 117 and Anno 2070:

```sh
# Patch a local XML file
annomod patch 1800 original.xml patch.xml -o patched.xml
# Show a mod's changes against installed game data
annomod diff 117 data/base/config/export/assets.xml my-mod/data/base/config/export/assets.xml --rda "/games/Anno 117" -m my-mod
# Build mods and create ZIP packages in out/
annomod build "mods/**/modinfo.json" --package "{name}-{version}.zip"
```

See [commands](docs/annomod.md).

## Anno 2070

See [installation and mod support](docs/anno2070.md) for the Anno 2070 mod loader DLL,
derived from [lukts30's loader](https://github.com/lukts30/anno2070-mod-loader).
