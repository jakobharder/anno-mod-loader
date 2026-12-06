# Example Goods Production

Requires the product from `anno1800-product`.

Adds a workshop using the vanilla Framework Knitters model and recipe input:
Sheep Farm → Wool → Example Workshop → Example Goods.
The chain appears in the Old World Materials menu and unlocks at 150 farmers.

| GUID | Purpose |
| --- | --- |
| `2001000000` | Product defined by the companion mod; reference only here. |
| `2001000100` | Workshop and its English name. |
| `2001000101` | Chain menu; uses the product's name. |
| `2001000102` | Population unlock. |

Edit the recipe in `buildings.include.xml` and menu placement and unlocks in `menu.include.xml`.
Keep the product mod's hidden main factory recipe aligned.

These are personal GUIDs. Register and replace them in both mods before publishing.

## 1.0.0

- Add Example Goods production.
