# Options

{{a117}}

The mod loader reads option defaults and user overrides for use in XPath.
Mod managers can provide a UI for editing those overrides.

## Mod Loader API

### Defaults

Define value options in `modinfo.json`, each with a `default`.
Numeric defaults are quoted strings such as `"10"`; boolean defaults can be
`true`/`false` or `"true"`/`"false"`.

```json title="modinfo.json (excerpt)"
{
  "ModID": "example-mod",
  "Options": {
    "range": { "default": "10" },
    "useInfluence": { "default": "true" }
  }
}
```

### Use in XPath Expressions

`$example-mod.range` accesses an option by ModID and key. Within the same mod,
`$range` is equivalent. Options can be used in conditions, inserted values and
[calculations](./modops/content.md#insert-calculations).

#### Use as Condition

```xml
<ModOp Condition="$useInfluence" Merge="@123/Costs">
  <Influence>3</Influence>
</ModOp>
```

#### Use As Value

<!-- --8<-- [start:use-as-value] -->

```xml
<ModOp Merge="@123">
  <PublicServiceRange><ModValue Insert="$example-mod.range" /></PublicServiceRange>
</ModOp>
```

<!-- --8<-- [end:use-as-value] -->

### User Overrides

The loader reads `active-options.jsonc` from the user's Documents
`Anno 117 - Pax Romana/mods/` folder. User values override the defaults at the next game launch.
The file can be edited manually or written by a mod manager:

```json title="active-options.jsonc"
{
  "example-mod": {
    "range": "20",
    "useInfluence": "false"
  }
}
```

Defaults come from `modinfo.json` when no user override is set.
[Annomod CLI patch tests](./annomod.md#test-patches) use defaults, not user overrides.

## Mod Manager Metadata

The following fields define how mod managers present `Options` to users.
They extend the same option definitions with UI metadata, separate from the loader API.
[Taludas's Mod Manager](https://github.com/Taludas/Anno-117-Mod-Manager#tweaking-tab)
supports these controls and groups.

| Field | Applies to | Meaning |
| --- | --- | --- |
| `label` | Options and groups | Display name. |
| `type` | Options and groups | `enum` (dropdown), `toggle` (checkbox), `slider` or `group` (section). |
| `default` | Value options | Initial value; see [loader defaults](#defaults). |
| `values` | Enum / slider | Enum choices / slider `[min, max, step]`. |
| `labels` | Enum / toggle / slider | Descriptions for each enum choice; true then false for toggles; first entry is a hint for sliders. |
| `group` | Value options | Key of the containing group. |
| `collapsed` | Groups | Initially closed when `true`; default is `false`. |

Groups have no default or XPath value and are not written to `active-options.jsonc`.

### Enum

`values` contains the choices; `labels` provides descriptions in the same order.

```json title="Options entry"
"range": {
  "label": "Electricity Range",
  "type": "enum",
  "default": "10",
  "values": [ "10", "20", "30" ],
  "labels": [ "10 Street Range", "20 Street Range", "30 Street Range" ]
}
```

### Toggle

Optional `labels` describe the enabled value first, then the disabled value.

```json title="Options entry"
"useInfluence": {
  "label": "Use Influence Cost",
  "type": "toggle",
  "default": "true",
  "labels": [ "Influence required", "No influence cost" ]
}
```

### Slider

`values` contains the minimum, maximum and step, in that order.

```json title="Options entry"
"range": {
  "label": "Electricity Range",
  "type": "slider",
  "default": "10",
  "values": [ "5", "30", "5" ]
}
```

### Group

Options belong to a group through `"group": "services"`, regardless of their position.
A group does not collect subsequent entries until the next group.

```json title="modinfo.json (excerpt)"
{
  "Options": {
    "services": {
      "label": "Services",
      "type": "group",
      "collapsed": true
    },
    "range": {
      "group": "services",
      "label": "Electricity Range",
      "type": "enum",
      "default": "10",
      "values": [ "10", "20", "30" ],
      "labels": [ "10 Street Range", "20 Street Range", "30 Street Range" ]
    },
    "useInfluence": {
      "group": "services",
      "label": "Use Influence Cost",
      "type": "toggle",
      "default": "true"
    }
  }
}
```
