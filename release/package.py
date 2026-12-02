"""Package one annomod executable with embedded engines and dependency licenses."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tempfile
import xml.etree.ElementTree as ET
import zipfile

ROOT = Path(__file__).resolve().parents[1]


# SemVer 2.0.0: numeric prerelease identifiers may not contain leading zeros.
NUMBER = r'(?:0|[1-9][0-9]*)'
IDENTIFIER = r'(?:0|[1-9][0-9]*|[0-9]*[A-Za-z-][0-9A-Za-z-]*)'
SEMVER = re.compile(
    rf'{NUMBER}\.{NUMBER}\.{NUMBER}'
    rf'(?:-(?P<prerelease>{IDENTIFIER}(?:\.{IDENTIFIER})*))?'
    r'(?:\+(?P<metadata>[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*))?')


def validate_version(version):
    if not isinstance(version, str) or SEMVER.fullmatch(version) is None:
        raise ValueError('Expected a SemVer version, such as 3.0.0 or 3.0.0-alpha.1')
    return version


def release_version(tag):
    prefix = 'v'
    if not isinstance(tag, str) or not tag.startswith(prefix):
        raise ValueError('Expected v<SemVer>, such as v3.0.0')
    return validate_version(tag[len(prefix):])


def validate_release_tag(tag, version):
    tagged = release_version(tag)
    if tagged != validate_version(version):
        raise ValueError(f'Release tag version {tagged} does not match binary version {version}')
    return tagged


def is_prerelease(version):
    return SEMVER.fullmatch(validate_version(version)).group('prerelease') is not None


def binary_version(version_output, capabilities):
    if (not isinstance(capabilities, dict) or capabilities.get('tool') != 'annomod'
            or not isinstance(capabilities.get('games'), dict)
            or set(capabilities['games']) not in ({'1800', '117'}, {'1800', '117', '2070'})):
        raise ValueError('Expected annomod with both supported games')
    lines = version_output.splitlines()
    if not lines or not lines[0].startswith('annomod '):
        raise ValueError('Expected versioned annomod executable; rebuild with SemVer support')
    version = validate_version(lines[0][len('annomod '):])
    if capabilities.get('version') != version:
        raise ValueError('annomod --version and --capabilities versions do not match')
    return version


def package_binary(binary, output, release_tag=None, extra_licenses=()):
    binary = binary.resolve()
    output = output.resolve()
    checksum = output.with_name(output.name + '.sha256')
    for destination in (output, checksum):
        if destination == binary or (destination.exists() and destination.samefile(binary)):
            raise ValueError('Package outputs must not overwrite the executable')
    capabilities = json.loads(subprocess.check_output([str(binary), '--capabilities'], text=True))
    version_output = subprocess.check_output([str(binary), '--version'], text=True).strip()
    version = binary_version(version_output, capabilities)
    if release_tag is not None:
        validate_release_tag(release_tag, version)
    commit = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip()
    # Test both implementations in the executable being distributed.
    with tempfile.TemporaryDirectory() as directory:
        patched = Path(directory) / 'patched.xml'
        for game in capabilities['games']:
            subprocess.run([str(binary), 'patch', game, '-o', str(patched),
                str(ROOT / 'tests/xml/legacy-add/simple_add_input.xml'),
                str(ROOT / 'tests/xml/legacy-add/simple_add_patch.xml')], cwd=ROOT, check=True)
            if ET.parse(patched).find('./Node/Cat') is None:
                raise ValueError('Packaged executable failed smoke test for ' + game)
            patched.unlink()
    content = binary.read_bytes()
    manifest = {
        'version': version, 'release_tag': release_tag, 'engines': version_output.splitlines()[1:],
        'build_commit': commit,
        'working_tree_dirty': bool(subprocess.check_output(['git', 'status', '--porcelain'], cwd=ROOT)),
        'filename': binary.name, 'sha256': hashlib.sha256(content).hexdigest(),
    }
    output.parent.mkdir(parents=True, exist_ok=True)
    # Build the archive completely before replacing any previous package.
    with tempfile.TemporaryDirectory(prefix='.annomod-package-', dir=output.parent) as directory:
        staged = Path(directory) / output.name
        with zipfile.ZipFile(staged, 'w', zipfile.ZIP_DEFLATED) as archive:
            archive.write(binary, binary.name)
            archive.write(ROOT / 'LICENSE', 'LICENSE')
            archive.write(ROOT / 'release/README.txt', 'README.txt')
            archive.write(ROOT / 'release/licenses/zlib/LICENSE', 'licenses/zlib/LICENSE')
            for library in ('pugixml', 'pugixml7', 'spdlog', 'json', 'libyaml'):
                for license in (ROOT / 'third_party' / library).glob('LICENSE*'):
                    if license.is_file(): archive.write(license, f'licenses/{library}/{license.name}')
            for license in extra_licenses:
                archive.write(license, 'licenses/fast_float/' + license.name)
            archive.writestr('provenance.json', json.dumps(manifest, indent=2) + '\n')
        staged_checksum = Path(directory) / checksum.name
        staged_checksum.write_text(f'{hashlib.sha256(staged.read_bytes()).hexdigest()}  {output.name}\n')
        staged.replace(output)
        staged_checksum.replace(checksum)
    print(f'Created {output} and {checksum}')
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binary', required=True, type=Path)
    parser.add_argument('--output', type=Path, default=ROOT / 'dist/annomod.zip')
    parser.add_argument('--extra-license', action='append', type=Path, default=[])
    parser.add_argument('--release-tag', help='v<SemVer>; must match the binary version; omit for a local package')
    args = parser.parse_args()
    package_binary(args.binary, args.output, args.release_tag, args.extra_license)


if __name__ == '__main__': main()
