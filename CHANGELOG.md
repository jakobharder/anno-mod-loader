# Change Log

## Unreleased

- Added `annomod serve --stdio --source <source>` for repeated game-data reads and directory browsing in one process
- Retained case-insensitive archive indexes and decoded blocks between requests, without an idle timeout
- Reduced archive-index memory by sharing archive-owned paths and preserving file spelling
- Applied archive priority, namespace rules and deletions consistently to reads, metadata and directory listings
- Reloaded archive state when source archives or archive databases change
