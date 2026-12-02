"""Package the native Anno 2070 runtime separately from annomod tools."""

import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[3]


def package(binary, output, minhook_license):
    binary, output, minhook_license = map(
        lambda path: Path(path).resolve(), (binary, output, minhook_license)
    )
    content = binary.read_bytes()
    if len(content) < 64 or content[:2] != b"MZ":
        raise ValueError("Expected a Windows x64 DLL")
    pe = struct.unpack_from("<I", content, 60)[0]
    if (
        pe > len(content) - 24
        or content[pe : pe + 4] != b"PE\0\0"
        or struct.unpack_from("<H", content, pe + 4)[0] != 0x8664
        or not struct.unpack_from("<H", content, pe + 22)[0] & 0x2000
    ):
        raise ValueError("Expected a Windows x64 DLL")
    files = {
        "version.dll": content,
        "README.md": (ROOT / "cmd/loader2070/README.md").read_bytes(),
        "LICENSE": (ROOT / "cmd/loader2070/LICENSE").read_bytes(),
        "licenses/xmlops8.txt": (ROOT / "LICENSE").read_bytes(),
        "licenses/pugixml.txt": (ROOT / "third_party/pugixml/LICENSE.md").read_bytes(),
        "licenses/json.txt": (ROOT / "third_party/json/LICENSE.MIT").read_bytes(),
        "licenses/minhook.txt": minhook_license.read_bytes(),
    }
    checksum = output.with_name(output.name + ".sha256")
    inputs = {
        binary,
        minhook_license,
        ROOT / "cmd/loader2070/README.md",
        ROOT / "cmd/loader2070/LICENSE",
        ROOT / "LICENSE",
        ROOT / "third_party/pugixml/LICENSE.md",
        ROOT / "third_party/json/LICENSE.MIT",
    }
    if output in inputs or checksum in inputs:
        raise ValueError("Package outputs must not overwrite inputs")
    commit = subprocess.check_output(
        ["git", "rev-parse", "HEAD"], cwd=ROOT, text=True
    ).strip()
    provenance = {
        "game": "2070",
        "gameBuild": "3.00.8051",
        "xmlEngine": "xmlops8",
        "buildCommit": commit,
        "upstream": "https://github.com/lukts30/anno2070-mod-loader",
        "upstreamCommit": "805f9e13c3c4cdfe208f5fc58523d69630cdaad7",
        "sha256": hashlib.sha256(content).hexdigest(),
    }
    files["provenance.json"] = (json.dumps(provenance, indent=2) + "\n").encode()
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(
        prefix=".loader2070-package-", dir=output.parent
    ) as directory:
        staged = Path(directory) / output.name
        with zipfile.ZipFile(staged, "w", zipfile.ZIP_DEFLATED) as archive:
            for name, data in files.items():
                archive.writestr(name, data)
        digest = hashlib.sha256(staged.read_bytes()).hexdigest()
        staged_checksum = Path(directory) / checksum.name
        staged_checksum.write_text(digest + "  " + output.name + "\n", encoding="utf-8")
        staged.replace(output)
        staged_checksum.replace(checksum)
    return provenance


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument(
        "--output", type=Path, default=ROOT / "dist/anno2070-modloader.zip"
    )
    parser.add_argument("--minhook-license", type=Path, required=True)
    args = parser.parse_args()
    package(args.binary, args.output, args.minhook_license)
