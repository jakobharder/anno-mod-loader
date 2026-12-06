# XPath Cheat Sheet

ModOps use **XPath 1.0**, with the loader extensions listed below.
Standard syntax applies to Anno 1800, 117 and 2070.

## Paths

| Expression | Selects |
| --- | --- |
| `/AssetList/Groups` | A path from the document root. |
| `Values/Standard` | Children relative to the current node. |
| `//FactoryBase` | Matching elements anywhere in the document. |
| `.//Item` | Matching descendants of the current node. |
| `*` | All child elements. |
| `.` / `..` | The current node / its parent. |
| `Item/@Amount` | An XML attribute, not a child element. |
| `Item/text()` | Direct text nodes. |
| `node()` | Child nodes of any type. |
| <code>A &#124; B</code> | Union of two node sets. |

Names and string comparisons are case-sensitive. XML attributes (`@Amount`) and
elements (`Amount`) are different. With a loader lookup helper, paths use the
helper's context instead; see [loader extensions](#loader-extensions).

### Axes

| Axis | Selects |
| --- | --- |
| `child::Item` | Direct children; same as `Item`. |
| `descendant::Item` | Descendants at any depth. |
| `descendant-or-self::node()` | The current node and its descendants. |
| `self::node()` | The current node. |
| `parent::*` | The parent element. |
| `ancestor::Asset` | Matching ancestors. |
| `ancestor-or-self::Asset` | Matching ancestors, including the current node. |
| `following-sibling::Item` / `preceding-sibling::Item` | Matching siblings after / before the current node. |
| `following::Item` / `preceding::Item` | Matching nodes later / earlier in the document, excluding descendants / ancestors. |
| `attribute::Amount` | Same as `@Amount`. |

## Predicates

| Expression | Selects |
| --- | --- |
| `Item[Product='1010197']` | Items with a matching child value. |
| `Item[Amount > 1]` | Items matching a numeric comparison. |
| `Item[Product]` / `Item[not(Product)]` | Items with / without that child. |
| `Item[Product='1010197' and Amount > 1]` | Both conditions must match. |
| `Item[Product='1010197' or Product='1010196']` | Either condition may match. |
| `Item[1]` / `Item[last()]` | First / last matching child of each parent. |
| `(//Item)[1]` | First item in the whole result. |
| `Item[position() > 1]` | All but the first item of each parent. |
| `Item[Amount > 1][1]` | First item remaining after the value filter. |
| `Item[1][Amount > 1]` | First item, only if it passes the value filter. |

Positions start at **1**. Predicates run in order.
`Product='123'` matches if **any** selected `Product` has that value.
Use `not(Product='123')` when none may match; `Product!='123'` means any value differs.

| Operators | Meaning |
| --- | --- |
| `=`, `!=`, `<`, `<=`, `>`, `>=` | Comparisons. |
| `and`, `or`, `not(...)` | Boolean logic; parentheses group expressions. |
| `+`, `-`, `*`, `div`, `mod` | Arithmetic; `/` is a path separator. |

In XML attributes, write `<` as `&lt;` and `&` as `&amp;`:

```xml
<ModOp Type="remove" Path="//Item[Amount &lt; 1]" />
```

## Functions

These are supported by pugixml; examples show their use inside predicates.

| Purpose | Functions / example |
| --- | --- |
| Position and count | `position()`, `last()`, `count(Item)` |
| Existence and logic | `boolean(Item)`, `not(Item)`, `true()`, `false()` |
| Text matching | `contains(Name, 'Farm')`, `starts-with(Name, 'Farm')` |
| Text conversion | `string(Amount)`, `normalize-space(Name)` |
| Text construction | `concat(Name, ' suffix')`, `translate(Name, 'ABC', 'abc')` |
| Text slicing | `substring(Name, 1, 4)`, `substring-before(Name, '-')`, `substring-after(Name, '-')` |
| Text length | `string-length(Name)` |
| Numbers | `number(Amount)`, `sum(Item/Amount)`, `floor(Amount)`, `ceiling(Amount)`, `round(Amount)` |
| Node names | `name()`, `local-name()`, `namespace-uri()` |
| XML language | `lang('en')` tests inherited `xml:lang`; it does not select Anno localization files. |

For example: `//Values[contains(Standard/Name, 'Farm') and count(FactoryBase/FactoryOutputs/Item) > 0]`.

Mutation paths must select nodes. In Anno 1800, conditions and copied content also
require node sets; functions and comparisons can be used inside predicates.
Anno 117 and 2070 additionally support boolean conditions and scalar
[content calculations](./content.md#insert-calculations).

## Loader Extensions

**These are mod loader features, not standard XPath.**

| Extension | Games | Meaning |
| --- | --- | --- |
| `@123/FactoryBase` | 1800, 117, 2070 | Starts at asset `123`'s `Values`, equivalent to `//Values[Standard/GUID='123']/FactoryBase`. Only supported at the start of a lookup expression. |
| `GUID="123"` | 1800, 117, 2070 | Selects an asset before evaluating the path. Comma-separated GUIDs apply the operation to each asset. |
| `Template="Name"` | 1800, 117, 2070 | Selects `//Template[Name='Name']` in template files. |
| `Property="FactoryBase"` | 117, 2070 | Selects property nodes present in assets, without expanding inherited properties. |
| `.[predicate]` | 117, 2070 | At the start of a GUID/property-relative path, shorthand for `self::node()[predicate]`. |
| `Condition="!@123"` | 1800, 117, 2070 | Leading `!` negates a condition; this example tests that asset `123` is absent. |
| `Condition="#other-mod"` | 1800, 117, 2070 | Tests whether a ModID is active. In 117/2070, expressions can combine ModID checks with `and`, `or` and `not(...)`. |
| `$option`, `$mod-id.option` | 117 | [Option values](../options.md) in expressions; an unqualified name refers to the current mod. |
| `~/Values/Product` | 1800, 117, 2070 | Legacy explicit relative lookup using the operation's GUID or template helper, e.g. in `Condition` or `Content`. |

### Helper Context

Legacy `Type` + `Path` starts at the **Asset** when using `GUID`.
Short operations in 117/2070 start at **Values**. `@123` starts at **Values** in all games.
These operations select the same node:

```xml
<!-- 1800, 117, 2070 -->
<ModOp GUID="1010372" Type="merge" Path="/Values/Building" />
<ModOp Type="merge" Path="@1010372/Building" />

<!-- 117, 2070 -->
<ModOp GUID="1010372" Merge="Building" />
```

`@123/..` reaches the Asset itself. In 117/2070, leading `//` ignores lookup helpers.
In 1800, omit `GUID`/`Template` for a document-wide `Path`.
A bare `/` selects the document element, or the helper's node when a helper is supplied.
See [lookup helpers](./index.md#lookup-helper), [conditions](./control.md#condition)
and [dynamic content](./content.md) for examples.

## Unsupported Features and Limits

- No XPath 2.0/3.x functions or syntax: `matches()`, `ends-with()`, `lower-case()`,
  `if … then … else`, sequences and regular expressions are unavailable.
  Use `translate()` for simple case mapping and `substring()` for suffix tests.
- `id()` and `namespace::` return empty node sets. Select Anno assets by GUID instead.
  Namespace name tests match literal XML prefixes, not interchangeable namespace bindings.
- String slicing, lengths and character translation are not fully Unicode-aware.
  Adjacent text and CDATA nodes remain separate nodes.

See [pugixml's XPath conformance notes](https://pugixml.org/docs/manual.html#xpath.w3c).
