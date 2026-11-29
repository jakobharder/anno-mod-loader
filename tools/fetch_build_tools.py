"""Fetch and verify an annomod build-tools release using Python's standard library.

This file is self-contained so consumers may vendor it unchanged. The canonical
source is jakobharder/anno-mod-loader/tools/fetch_build_tools.py.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import platform
import re
import shutil
import stat
import struct
import sys
import tempfile
import urllib.request
import zipfile

DEFAULT_REPOSITORY = 'jakobharder/anno-mod-loader'
PLATFORMS = ('windows-x64', 'linux-x64', 'darwin-arm64')
TOOL_NAMES = {'annomod': 'annomod', 'rdm4': 'rdm4-bin', 'annotex': 'annotex'}
SEMVER = re.compile(r'(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)(?:-(?:0|[1-9][0-9]*|[0-9]*[A-Za-z-][0-9A-Za-z-]*)(?:\.(?:0|[1-9][0-9]*|[0-9]*[A-Za-z-][0-9A-Za-z-]*))*)?(?:\+[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?')
DIGEST = re.compile(r'[0-9a-f]{64}')
REVISION = re.compile(r'[0-9a-f]{40}')
MAX_PAYLOAD = 512 * 1024 * 1024
MAX_TOTAL = 1024 * 1024 * 1024


def release_version(tag):
    if not isinstance(tag, str) or not tag.startswith('v') or not SEMVER.fullmatch(tag[1:]):
        raise ValueError('Expected an exact release tag such as v3.0.0-alpha.1')
    return tag[1:]


def host_platform():
    arch = {'amd64': 'x64', 'x86_64': 'x64', 'aarch64': 'arm64', 'arm64': 'arm64'}.get(platform.machine().lower())
    system = {'win32': 'windows', 'linux': 'linux', 'darwin': 'darwin'}.get(sys.platform)
    target = f'{system}-{arch}'
    if target not in PLATFORMS:
        raise ValueError(f'Unsupported build-tools host: {sys.platform}/{platform.machine()}')
    return target


def asset_name(target):
    if target not in PLATFORMS:
        raise ValueError('Unsupported build-tools platform: ' + str(target))
    return f'annomod-tools-{target}.zip'


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def safe_name(name):
    if not isinstance(name, str) or not name or '\\' in name or '\x00' in name or name.endswith('/'):
        raise ValueError('Unsafe bundle entry: ' + repr(name))
    path = PurePosixPath(name)
    if path.is_absolute() or path.as_posix() != name:
        raise ValueError('Unsafe bundle entry: ' + name)
    for part in path.parts:
        if part in ('.', '..') or part.endswith((' ', '.')) or any(c in part for c in '<>:"|?*\r\n'):
            raise ValueError('Unsafe bundle entry: ' + name)
        stem = part.split('.')[0].upper()
        if stem in {'CON', 'PRN', 'AUX', 'NUL', *(f'COM{i}' for i in range(1, 10)), *(f'LPT{i}' for i in range(1, 10))}:
            raise ValueError('Nonportable bundle entry: ' + name)
    return path


def binary_matches(data, target):
    try:
        if target == 'darwin-arm64':
            return struct.unpack_from('<II', data) == (0xFEEDFACF, 0x100000C)
        if target == 'linux-x64':
            return data[:6] == b'\x7fELF\x02\x01' and struct.unpack_from('<H', data, 18)[0] == 62
        if target == 'windows-x64':
            offset = struct.unpack_from('<I', data, 60)[0]
            return data[:2] == b'MZ' and data[offset:offset + 4] == b'PE\0\0' and struct.unpack_from('<H', data, offset + 4)[0] == 0x8664
    except struct.error:
        return False
    return False


def verify_bundle(archive, version, target):
    """Validate an archive without executing or extracting any payload."""
    expected_version = release_version(version)
    asset_name(target)
    with zipfile.ZipFile(archive) as package:
        entries = {}
        portable = set()
        total = 0
        for info in package.infolist():
            safe_name(info.filename)
            folded = info.filename.casefold()
            if folded in portable:
                raise ValueError('Duplicate bundle entry: ' + info.filename)
            portable.add(folded)
            mode = info.external_attr >> 16
            if info.is_dir() or stat.S_IFMT(mode) not in (0, stat.S_IFREG):
                raise ValueError('Bundle entries must be regular files: ' + info.filename)
            if info.flag_bits & 1 or info.file_size > MAX_PAYLOAD:
                raise ValueError('Encrypted or oversized bundle entry: ' + info.filename)
            total += info.file_size
            if total > MAX_TOTAL:
                raise ValueError('Bundle payload exceeds size limit')
            entries[info.filename] = info
        if 'manifest.json' not in entries or entries['manifest.json'].file_size > 1024 * 1024:
            raise ValueError('Missing or oversized bundle manifest')
        manifest = json.loads(package.read('manifest.json'))
        if (not isinstance(manifest, dict) or manifest.get('formatVersion') != 1
                or manifest.get('version') != expected_version or manifest.get('platform') != target):
            raise ValueError('Bundle manifest version or platform does not match the request')
        files, tools = manifest.get('files'), manifest.get('tools')
        if not isinstance(files, dict) or set(files) != set(entries) - {'manifest.json'}:
            raise ValueError('Bundle manifest must list every payload file exactly once')
        if not isinstance(tools, dict) or set(tools) != set(TOOL_NAMES):
            raise ValueError('Bundle must contain annomod, rdm4 and annotex')
        for name, digest in files.items():
            safe_name(name)
            if not isinstance(digest, str) or not DIGEST.fullmatch(digest):
                raise ValueError('Invalid payload SHA-256: ' + name)
            if sha256(package.read(name)) != digest:
                raise ValueError('Payload checksum mismatch: ' + name)
        for name, basename in TOOL_NAMES.items():
            tool = tools[name]
            filename = basename + ('.exe' if target.startswith('windows-') else '')
            if (not isinstance(tool, dict) or tool.get('filename') != filename
                    or filename not in files or tool.get('sha256') != files[filename]
                    or not isinstance(tool.get('version'), str) or not tool['version']
                    or not isinstance(tool.get('repository'), str) or not tool['repository'].startswith('https://')
                    or not isinstance(tool.get('revision'), str) or not REVISION.fullmatch(tool['revision'])):
                raise ValueError('Invalid tool provenance: ' + name)
            if name == 'annomod' and tool['version'] != expected_version:
                raise ValueError('annomod tool version differs from bundle version')
            if not binary_matches(package.read(filename), target):
                raise ValueError('Tool binary architecture does not match bundle platform: ' + name)
            if not any(path.startswith('licenses/' + name + '/') for path in files):
                raise ValueError('Missing tool license: ' + name)
        return manifest


def download(url, destination):
    request = urllib.request.Request(url, headers={'User-Agent': 'annomod-build-tools'})
    with urllib.request.urlopen(request, timeout=120) as response, Path(destination).open('wb') as output:
        shutil.copyfileobj(response, output)


def checksum_value(text, filename):
    lines = text.strip().splitlines()
    if len(lines) != 1:
        raise ValueError('Expected a single SHA-256 checksum record')
    fields = lines[0].split()
    if not fields or not DIGEST.fullmatch(fields[0].lower()):
        raise ValueError('Invalid archive SHA-256')
    if len(fields) > 2 or (len(fields) == 2 and fields[1].lstrip('*') != filename):
        raise ValueError('Checksum filename does not match archive')
    return fields[0].lower()


def _managed_destination(output):
    if output.is_symlink():
        raise ValueError('Refusing symlink installation directory')
    if not output.exists():
        return
    if not output.is_dir():
        raise ValueError('Installation output must be a directory')
    if not any(output.iterdir()):
        return
    marker = output / 'manifest.json'
    try:
        manifest = json.loads(marker.read_text(encoding='utf-8'))
        expected = set(manifest['files']) | {'manifest.json'}
        actual = {p.relative_to(output).as_posix() for p in output.rglob('*') if p.is_file()}
        if manifest['formatVersion'] == 1 and set(manifest['tools']) == set(TOOL_NAMES) and actual == expected:
            return
    except (OSError, ValueError, KeyError, TypeError):
        pass
    raise ValueError('Refusing to replace a nonempty directory that is not a dedicated annomod tools installation')


def install(version, output, archive=None, sha256=None, target=None, repository=DEFAULT_REPOSITORY):
    """Install an exact release, optionally from a local unpublished ZIP."""
    release_version(version)
    target = target or host_platform()
    filename = asset_name(target)
    if not re.fullmatch(r'[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+', repository):
        raise ValueError('Expected repository in owner/name form')
    if sha256 is not None and (not isinstance(sha256, str) or not DIGEST.fullmatch(sha256.lower())):
        raise ValueError('Expected an archive SHA-256 hex digest')
    output = Path(output).absolute()
    if '\n' in str(output) or '\r' in str(output):
        raise ValueError('Installation path may not contain newlines')
    # Check before resolving, so a symlink cannot hide an unrelated directory.
    _managed_destination(output)
    output = output.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.annomod-download-', dir=output.parent) as temporary:
        staging = Path(temporary)
        if archive is None:
            base = f'https://github.com/{repository}/releases/download/{version}/'
            local = staging / filename
            download(base + filename, local)
            if sha256 is None:
                checksum = staging / (filename + '.sha256')
                download(base + checksum.name, checksum)
                sha256 = checksum_value(checksum.read_text(encoding='utf-8'), filename)
        else:
            local = Path(archive).resolve()
            if sha256 is None:
                sha256 = checksum_value(local.with_name(local.name + '.sha256').read_text(encoding='utf-8'), local.name)
        digest = hashlib.sha256(local.read_bytes()).hexdigest()
        if digest != sha256.lower():
            raise ValueError('Archive SHA-256 mismatch')
        manifest = verify_bundle(local, version, target)
        payload = staging / 'payload'
        payload.mkdir()
        with zipfile.ZipFile(local) as package:
            for name in package.namelist():
                path = payload / Path(*PurePosixPath(name).parts)
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(package.read(name))
                executable = name in {entry['filename'] for entry in manifest['tools'].values()}
                path.chmod(0o755 if executable else 0o644)
        backup = staging / 'previous'
        existed = output.exists()
        if existed:
            output.rename(backup)
        try:
            payload.rename(output)
        except BaseException:
            if existed:
                backup.rename(output)
            raise
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--version', required=True, help='Exact release tag, e.g. v3.0.0-alpha.1')
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--archive', type=Path, help='Use a local ZIP plus its .sha256 instead of downloading')
    parser.add_argument('--sha256', help='Expected archive checksum (otherwise use release/adjacent .sha256)')
    parser.add_argument('--platform', choices=PLATFORMS)
    parser.add_argument('--repository', default=DEFAULT_REPOSITORY)
    parser.add_argument('--github-path', type=Path)
    parser.add_argument('--github-output', type=Path)
    args = parser.parse_args()
    try:
        manifest = install(args.version, args.output, args.archive, args.sha256, args.platform, args.repository)
        output = str(args.output.resolve())
        if args.github_path:
            with args.github_path.open('a', encoding='utf-8') as stream:
                stream.write(output + '\n')
        if args.github_output:
            with args.github_output.open('a', encoding='utf-8') as stream:
                stream.write('path=' + output + '\nversion=' + manifest['version'] + '\n')
        print(f'Installed annomod {manifest["version"]} tools for {manifest["platform"]} into {output}')
    except (OSError, ValueError, zipfile.BadZipFile) as error:
        parser.exit(1, f'annomod tools: {error}\n')


if __name__ == '__main__':
    main()
