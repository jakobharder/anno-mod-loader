# Contributing

- Anno 1800 uses its frozen XML engine. Anno 117 and Anno 2070 deliberately share `xmlops8` and its pinned parser; keep their game adapters independent.
- Do not change `libs/xmlops7`; preserve behavior identical to Anno 1800's game implementation.
- Keep Annomod CLI, archive and indexing dependencies out of the xmlops libraries.
- Keep parser headers, macros and objects within their matching engine/adapter.
- Preserve frozen source provenance and dependency licenses.
- Use the repository's pinned Bazel and dependency versions.
- Run relevant engine and CLI tests before submitting.
- Use Conventional Commits: `type(scope): short imperative description`, without a trailing period.

## Before pushing

- Run affected checks from the CI workflows locally; use `mkdocs build --strict` for site changes.
- Check Windows behavior, including paths and CRLF output. Compare console text with `splitlines()`; keep binary comparisons exact.
- Exercise real build and packaging fixtures with valid metadata against the intended bundle, including its installer. Mocked downloads alone do not verify release readiness.

## Documentation

- Keep docs short and practical: state the behavior, show a minimal example, explain only what needs explanation.
- Avoid bold emphasis in ordinary explanatory prose.
- Don't document developer details. Documentation is for users only.
- Document general user-facing rules. Omit hardcoded exceptions for specific mods, identifiers, or legacy compatibility unless users need them to take action.
- Extend existing pages and link instead of repeating. Keep READMEs brief.
- Match nearby formatting. Include only prerequisites, defaults and limitations that affect usage.

## Terms

- Use “Annomod CLI” in prose and headings.
- Use `annomod` for the executable and commands, such as `annomod check`.
- Use “mod loader” in prose and headings for the component that loads mods in the game. Add the game name when needed, e.g. “Anno 117 mod loader”.
- Use “built-in mod loader” for the loader included with a game and “Anno 2070 mod loader DLL” for the separately installed DLL. Avoid “native mod loader”.
- Preserve identifiers, paths, filenames, URLs and release naming formats.

## Releases

- Name releases `annomod v<version>` and tags `v<version>`.
- Name legacy releases `xmltest v2 (loader v<version>)` for loader v11.x, or `xmltest (loader v<version>)` for loader v10.x.
- Name download bundles `annomod-tools-<platform>.zip`; keep the executable name `annomod`.
- Highlight major changes in bullet points in the release description.

Release order for Annomod CLI and the build action:

1. Merge the CLI changes after CI passes, then push the version tag.
2. Wait for all platform release checks, publish the CLI release, and verify its bundles and checksums are publicly downloadable.
3. Only then push the action's CLI pin update. After its CI passes against the published bundle, merge, release the action and advance its moving `v1` tag.
