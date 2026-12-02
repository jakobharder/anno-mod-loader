# Anno Mod Loader

This is a fork of the original mod loader of the great [meow](https://github.com/xforce/anno1800-mod-loader).
Many thanks to him for creating and maintaining that project for so long.

## For Mod Users and Creators

> [!IMPORTANT]
> [Modloader Reference Documentation](https://jakobharder.github.io/anno-mod-loader)
>
> You can find beginner friendly tutorials in the community [modding guide](https://github.com/anno-mods/modding-guide#readme).

## annomod (Anno Mod Tools)

One executable for Anno 1800, Anno 117 and Anno 2070 (source builds):

```sh
annomod patch 1800 assets.xml my-mod/data/config/export/main/asset/assets.xml -m my-mod -o patched.xml
annomod patch 117 assets.xml my-mod/data/base/config/export/assets.xml -m my-mod -o patched.xml
annomod index 117 --source "/games/Anno 117" -o generated
annomod build "mods/**/modinfo.json" --output out --package "{name}-{version}.zip"
```

See [commands](docs/annomod.md) and [build instructions](docs/annomod-development.md).

## Anno 2070

See [installation and mod support](docs/anno2070.md) for the native loader,
derived from [lukts30's loader](https://github.com/lukts30/anno2070-mod-loader).
