# Release license supplements

`zlib/LICENSE` is the verbatim zlib 1.3.1 license, from the pinned source archive
in WORKSPACE (https://github.com/madler/zlib/releases/tag/v1.3.1).

The Rust crate archives named in `tools.lock.json` omit their repository-root
license files. `rust/` contains those exact upstream notices. Source commits,
URLs, and file SHA-256 values are recorded in `tools.lock.json`; the collector
checks the crate's `.cargo_vcs_info.json` revision before using a supplement.
No license text or copyright attribution is synthesized.
