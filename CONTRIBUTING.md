# Contributing

- Anno 1800 uses its frozen XML engine. Anno 117 and Anno 2070 deliberately share `xmlops8` and its pinned parser; keep their game adapters independent.
- Do not change `libs/xmlops7`; preserve behavior identical to Anno 1800's game implementation.
- Keep annomod, archive and indexing dependencies out of the xmlops libraries.
- Keep parser headers, macros and objects within their matching engine/adapter.
- Preserve frozen source provenance and dependency licenses.
- Use the repository's pinned Bazel and dependency versions.
- Run relevant engine and CLI tests before submitting.
- Use Conventional Commits: `type(scope): short imperative description`, without a trailing period.

## Documentation

- Keep docs short and practical: state the behavior, show a minimal example, explain only what needs explanation.
- Avoid bold emphasis in ordinary explanatory prose.
- Don't document developer details. Documentation is for users only.
- Document general user-facing rules. Omit hardcoded exceptions for specific mods, identifiers, or legacy compatibility unless users need them to take action.
- Extend existing pages and link instead of repeating. Keep READMEs brief.
- Match nearby formatting. Include only prerequisites, defaults and limitations that affect usage.

## Releases

- Name releases `annomod v<version>` and tags `v<version>`.
- Name legacy releases `xmltest v2 (loader v<version>)` for loader v11.x, or `xmltest (loader v<version>)` for loader v10.x.
- Name download bundles `annomod-tools-<platform>.zip`; keep the executable name `annomod`.
- Highlight major changes in bullet points in the release description.
