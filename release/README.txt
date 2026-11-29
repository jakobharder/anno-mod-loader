annomod - Anno 1800 and Anno 117 modding tools

Run annomod --help for commands and annomod --version for the tool and embedded engine versions.
Use annomod.exe on Windows. Extract this ZIP before running it.
annomod uses semantic versioning from v3, as the successor to xmltest2.
Embedded loader versions remain independent of the annomod version.
provenance.json records the tool version, engine versions, build revision and executable SHA-256.
Third-party licenses are under licenses/.

The optional annomod-tools-<platform>.zip bundle also contains rdm4-bin and annotex.
Its manifest.json records all tool versions, source revisions and payload SHA-256s.
Use tools/fetch_build_tools.py or the setup-annomod action to verify and install it.
Bundle version pins all three executables together; see docs/build-tools.md.

Build and optionally archive mods in one command:
  annomod build "mods/**/modinfo.json" --output out --package "{name}-{version}.zip"
--package requires a filename template supporting {id}, {name}, and {version}.
Packaging requires README.md release notes matching each selected mod's Version.
Omit --package for development builds and PR checks.
Each explicitly selected mod gets its own archive under --output using its own
metadata version, with the deployed folder and nested bundles inside.
