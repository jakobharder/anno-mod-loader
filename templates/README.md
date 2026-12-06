# Mod Templates

Copy a template folder and set `ModID` and `CreatorName` in `modinfo.json`.

| Folder | Game | Contents |
| --- | --- | --- |
| `anno117` | 117 | Basic mod, XML includes and English texts using `LineId`. |
| `anno1800` | 1800 | Basic mod, XML includes and English texts. |
| `anno2070` | 2070 | Basic mod and an empty asset patch. |
| `anno1800-product` | 1800 | Product, storage and product lists, expeditions and Docklands. |
| `anno1800-production-chain` | 1800 | Factory, chain menu and population unlock; requires the product template. |

The examples use personal GUIDs (`2001000000–2001009999`). Use separate IDs for
additional copies. Before publishing, register your own range in
[GuidRanges](https://github.com/anno-mods/GuidRanges) and replace all personal GUID
definitions and references, including localization. Mods on mod.io are moderated against these ranges.

For local experiments:

```powershell
annomod build "C:\anno\my-mod" --output "C:\Games\Anno 117\mods" --no-checks
```

See the [quickstart](https://jakobharder.github.io/anno-mod-loader/get-started/) for validation and deployment.

Basic layouts come from [vscode-anno](https://github.com/anno-mods/vscode-anno/tree/main/templates)
and its template command. Product and production-chain organization is inspired by
[shared-jakob](https://github.com/anno-mods/shared-jakob); the examples reuse vanilla graphics.
