# Anno Mod Loader

This is a fork of the original mod loader of the great [meow](https://github.com/xforce/anno1800-mod-loader).
Many thanks to him for creating and maintaining that project for so long.

## For Mod Users and Creators

> [!IMPORTANT]
> [Modloader Reference Documentation](https://jakobharder.github.io/anno-mod-loader)
>
> You can find beginner friendly tutorials in the community [modding guide](https://github.com/anno-mods/modding-guide#readme).

## annomod (Anno Mod Kit)

One executable for Anno 1800 and Anno 117:

```sh
annomod patch 1800 assets.xml my-mod/data/config/export/main/asset/assets.xml -m my-mod -o patched.xml
annomod patch 117 assets.xml my-mod/data/base/config/export/assets.xml -m my-mod -o patched.xml
annomod index 117 --source "/games/Anno 117" -o generated
annomod build "mods/**/modinfo.json" --output out --package "{name}-{version}.zip"
```

See [commands](docs/annomod.md) and [build instructions](docs/annomod-development.md).

`libs/xmlops7` and `libs/xmlops8` are independent game libraries. Each uses its own
pugixml version; only the current parser is a submodule. The `modloader7` and
`modloader8` adapters expose a parser-independent interface to annomod.
Archive handling, indexing and CLI dependencies belong to annomod.
