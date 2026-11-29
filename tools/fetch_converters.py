"""Fetch verified converter release binaries and retain their accompanying notices."""
import argparse
import json
from pathlib import Path, PurePosixPath
import stat
import subprocess
import tempfile
import zipfile

import fetch_build_tools as fetch

ROOT = Path(__file__).resolve().parents[1]
LOCK = ROOT / 'release/tools.lock.json'


def validate_binary(name, binary, entry, target):
    data = binary.read_bytes()
    if not fetch.binary_matches(data, target):
        raise ValueError(f'{name} executable architecture does not match {target}')
    if target == fetch.host_platform():
        if name == 'rdm4':
            actual = subprocess.check_output([str(binary), '--version'], text=True).strip()
            if actual != 'rdm4-bin ' + entry['version']:
                raise ValueError('Unexpected rdm4 version: ' + actual)
        else:
            result = subprocess.run([str(binary)], text=True, capture_output=True, check=False)
            if not result.stdout.startswith('annotex ' + entry['version'] + ' - '):
                raise ValueError('Unexpected annotex version: ' + result.stdout[:100])
    return fetch.sha256(data)


def cached_archive(name, target, record, cache):
    digest = record['sha256']
    if not fetch.DIGEST.fullmatch(digest) or not record['url'].startswith('https://github.com/'):
        raise ValueError('Invalid converter release pin: ' + name)
    archive = cache / f'{name}-{target}-{digest}.zip'
    if not archive.exists():
        with tempfile.TemporaryDirectory(prefix='download-', dir=cache) as directory:
            temporary = Path(directory) / 'archive.zip'
            fetch.download(record['url'], temporary)
            if fetch.sha256(temporary.read_bytes()) != digest:
                raise ValueError('Converter release checksum mismatch: ' + name)
            temporary.replace(archive)
    if fetch.sha256(archive.read_bytes()) != digest:
        raise ValueError('Cached converter release checksum mismatch: ' + name)
    return archive


def unpack(name, archive, entry, target, output):
    filename = entry['filename'] + ('.exe' if target == 'windows-x64' else '')
    with zipfile.ZipFile(archive) as package:
        members = {}
        for info in package.infolist():
            if info.is_dir():
                continue
            fetch.safe_name(info.filename)
            if (info.filename.casefold() in members or info.file_size > fetch.MAX_PAYLOAD
                    or stat.S_ISLNK(info.external_attr >> 16) or info.flag_bits & 1):
                raise ValueError('Unsafe converter release archive: ' + name)
            members[info.filename.casefold()] = info
        binaries = [info for info in members.values() if PurePosixPath(info.filename).name == filename]
        if len(binaries) != 1:
            raise ValueError('Expected one converter executable: ' + name)
        binary_info = binaries[0]
        prefix = PurePosixPath(binary_info.filename).parent
        metadata_path = str(prefix / 'build.json')
        license_path = str(prefix / 'LICENSE')
        if metadata_path.casefold() not in members or license_path.casefold() not in members:
            raise ValueError('Converter release requires build.json and LICENSE: ' + name)
        metadata = json.loads(package.read(members[metadata_path.casefold()]))
        expected_version = 'rdm4-bin ' + entry['version'] if name == 'rdm4' else entry['version']
        data = package.read(binary_info)
        if (metadata.get('revision') != entry['revision'] or metadata.get('version') != expected_version
                or metadata.get('binary_sha256') != fetch.sha256(data)):
            raise ValueError('Converter release provenance mismatch: ' + name)
        binary = output / filename
        binary.write_bytes(data)
        binary.chmod(0o755)
        for info in members.values():
            if info == binary_info:
                continue
            try:
                relative = PurePosixPath(info.filename).relative_to(prefix)
            except ValueError:
                raise ValueError('Unexpected converter archive root: ' + name) from None
            destination = output / 'licenses' / name / Path(*relative.parts)
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(package.read(info))
    return {'filename': filename, 'version': entry['version'], 'repository': entry['repository'],
            'revision': entry['revision'], 'sourceModified': False,
            'releaseTag': entry['releaseTag'], 'archive_url': entry['assets'][target]['url'],
            'archive_sha256': entry['assets'][target]['sha256'],
            'sha256': validate_binary(name, binary, entry, target)}


def fetch_converters(output, cache, target=None):
    target = target or fetch.host_platform()
    fetch.asset_name(target)
    if Path(output).is_symlink():
        raise ValueError('Converter output must not be a symlink')
    output, cache = Path(output).resolve(), Path(cache).resolve()
    if output == cache or output in cache.parents or cache in output.parents:
        raise ValueError('Use distinct dedicated converter output and cache directories')
    lock = json.loads(LOCK.read_text(encoding='utf-8'))
    cache.mkdir(parents=True, exist_ok=True)
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.converters-', dir=output.parent) as directory:
        temporary = Path(directory)
        payload = temporary / 'payload'
        payload.mkdir()
        tools = {}
        for name in ('rdm4', 'annotex'):
            entry = lock['tools'][name]
            archive = cached_archive(name, target, entry['assets'][target], cache)
            tools[name] = unpack(name, archive, entry, target, payload)
        manifest = {'formatVersion': 1, 'platform': target, 'tools': tools,
                    'recipe_sha256': fetch.sha256(Path(__file__).read_bytes())}
        manifest['files'] = {p.relative_to(payload).as_posix(): fetch.sha256(p.read_bytes())
                             for p in sorted(payload.rglob('*')) if p.is_file()}
        (payload / 'converters.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
        backup = temporary / 'previous'
        existed = output.exists()
        if existed:
            output.rename(backup)
        try:
            payload.rename(output)
        except BaseException:
            if existed:
                backup.rename(output)
            raise
    print('Fetched converter release builds for ' + target + ': ' + str(output))
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--cache', type=Path, default=ROOT / 'build/converter-downloads')
    parser.add_argument('--platform', choices=fetch.PLATFORMS)
    args = parser.parse_args()
    fetch_converters(args.output, args.cache, args.platform)


if __name__ == '__main__':
    main()
