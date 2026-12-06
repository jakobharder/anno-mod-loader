Annomod CLI - Anno 1800, Anno 117 and Anno 2070 modding tools

Run annomod --help for commands and annomod --version for the tool and embedded engine versions.
Use annomod.exe on Windows. Extract this ZIP before running it.
The Annomod CLI uses semantic versioning from v3, as the successor to xmltest2.
Embedded loader versions remain independent of the Annomod CLI version.
The Anno 2070 game loader (version.dll) is packaged separately.
Releases provide one annomod-tools-<platform>.zip bundle containing annomod,
rdm4-bin and annotex. manifest.json records tool versions, source revisions and
payload SHA-256s. Third-party licenses are under licenses/.
Use tools/fetch_build_tools.py or the setup-annomod action to verify and install it.
See https://jakobharder.github.io/anno-mod-loader/annomod/ for setup and commands.

Local packages containing only the Annomod CLI use provenance.json to record the tool version,
engine versions, build revision and executable SHA-256.

Build and optionally archive mods in one command:
  annomod build "mods/**/modinfo.json" --output out --package "{name}-{version}.zip"
--package requires a filename template supporting {id}, {name}, and {version}.
Packaging requires README.md release notes matching each selected mod's Version.
Omit --package for development builds and PR checks.
Each explicitly selected mod gets its own archive under --output using its own
metadata version, with the deployed folder and nested bundles inside.
