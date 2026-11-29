# Contributing

- Make changes in the branch for the intended game: `release/1800` or `release/117`.
- Keep shared xmltest archive and database behavior consistent across both game branches.
- Use the pinned dependency versions and the repository's Bazel version.
- Run the build and tests relevant to your changes before submitting.
- Preserve the packaged 1800 Windows binary unless deliberately updating it.
- Use Conventional Commits: `type(scope): short description`. Scope is optional.
- Write commit descriptions in the imperative, without a trailing period.
- Use the same commit convention for squash-merge PR titles.

Build and test instructions: [xmltest development](docs/xmltest-development.md).
