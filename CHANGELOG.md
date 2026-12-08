# Change Log

## 3.3.0

- Added `annomod serve --stdio --source <source>` for repeated game-data reads,
  file metadata and directory browsing, retaining archive indexes and refreshing changed sources.
- Added incremental RDA extraction with compact manifests, filtered updates, archive progress
  and `--force` to rewrite selected files, including external edits.
- Fixed false warnings for supported `<Assets>` shorthand in Anno 117 and Anno 2070 checks.
- Fixed staging-directory cleanup after cancelling converters on Windows.
- Added an `llms.txt` documentation guide for AI-assisted modding.
