"""Package one annokit executable with both embedded engines and dependency licenses."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import xml.etree.ElementTree as ET
import zipfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binary', required=True, type=Path)
    parser.add_argument('--output', type=Path, default=ROOT / 'dist/annokit.zip')
    parser.add_argument('--extra-license', action='append', type=Path, default=[])
    args = parser.parse_args()
    binary = args.binary.resolve()
    capabilities = json.loads(subprocess.check_output([str(binary), '--capabilities'], text=True))
    if capabilities.get('tool') != 'annokit' or set(capabilities.get('games', {})) != {'1800', '117'}:
        raise ValueError('Expected annokit with both supported games')
    version = subprocess.check_output([str(binary), '--version'], text=True).strip()
    # Test both implementations in the executable being distributed.
    with tempfile.TemporaryDirectory() as directory:
        output = Path(directory) / 'patched.xml'
        for game in ('1800', '117'):
            subprocess.run([str(binary), 'patch', game, '-o', str(output),
                str(ROOT / 'tests/xml/legacy-add/simple_add_input.xml'),
                str(ROOT / 'tests/xml/legacy-add/simple_add_patch.xml')], cwd=ROOT, check=True)
            if ET.parse(output).find('./Node/Cat') is None:
                raise ValueError('Packaged executable failed smoke test for ' + game)
            output.unlink()
    content = binary.read_bytes()
    manifest = {
        'version': capabilities['version'], 'engines': version.splitlines()[1:],
        'build_commit': subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip(),
        'working_tree_dirty': bool(subprocess.check_output(['git', 'status', '--porcelain'], cwd=ROOT)),
        'filename': binary.name, 'sha256': hashlib.sha256(content).hexdigest(),
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(args.output, 'w', zipfile.ZIP_DEFLATED) as archive:
        archive.write(binary, binary.name)
        archive.write(ROOT / 'LICENSE', 'LICENSE')
        archive.write(ROOT / 'release/README.txt', 'README.txt')
        for library in ('pugixml', 'pugixml7', 'spdlog', 'json'):
            for license in (ROOT / 'third_party' / library).glob('LICENSE*'):
                if license.is_file(): archive.write(license, f'licenses/{library}/{license.name}')
        for license in args.extra_license:
            archive.write(license, 'licenses/fast_float/' + license.name)
        archive.writestr('provenance.json', json.dumps(manifest, indent=2) + '\n')
    checksum = args.output.with_name(args.output.name + '.sha256')
    checksum.write_text(f'{hashlib.sha256(args.output.read_bytes()).hexdigest()}  {args.output.name}\n')
    print(f'Created {args.output} and {checksum}')


if __name__ == '__main__': main()
