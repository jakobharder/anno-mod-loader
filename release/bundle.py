"""Package the Annomod CLI with pinned rdm4 and annotex as one verified bundle."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import fetch_build_tools as fetch
from package import binary_version, validate_release_tag


def read_json(path):
    return json.loads(Path(path).read_text(encoding='utf-8'))


def verify_executables(directory, version):
    directory = Path(directory).resolve()
    target = fetch.host_platform()
    suffix = '.exe' if target.startswith('windows-') else ''
    binary = directory / ('annomod' + suffix)
    capabilities = json.loads(subprocess.check_output([str(binary), '--capabilities'], text=True))
    human = subprocess.check_output([str(binary), '--version'], text=True).strip()
    actual = binary_version(human, capabilities)
    validate_release_tag(version, actual)
    if capabilities.get('buildVersion') != 1 or 'build' not in capabilities.get('commands', []):
        raise ValueError('Bundle requires native build support')
    if capabilities.get('buildZipVersion') != 1:
        raise ValueError('Bundle requires native ZIP packaging support')
    lock = read_json(ROOT / 'release/tools.lock.json')
    rdm = subprocess.check_output([str(directory / ('rdm4-bin' + suffix)), '--version'], text=True).strip()
    if rdm != 'rdm4-bin ' + lock['tools']['rdm4']['version']:
        raise ValueError('Bundled rdm4 version does not match lock')
    annotex = subprocess.run([str(directory / ('annotex' + suffix))], capture_output=True, text=True, check=False)
    if not annotex.stdout.startswith('annotex ' + lock['tools']['annotex']['version'] + ' - '):
        raise ValueError('Bundled annotex version does not match lock')
    # Exercise tool discovery and actual conversion through the extracted CLI.
    # These dependency-free fixtures include a minimal glTF triangle and PNG.
    with tempfile.TemporaryDirectory(prefix='annomod bundle smoke ') as temporary:
        root = Path(temporary)
        mod = root / 'mod'
        mod.mkdir()
        (mod / 'README.md').write_text('## 1.0.0\n\nBuild-tools bundle smoke test.\n', encoding='utf-8')
        (mod / 'modinfo.json').write_text(json.dumps({'Anno': 7, 'ModID': 'bundle_smoke', 'Version': '1.0.0',
            'Category': {'English': 'Test'}, 'ModName': {'English': 'Bundle Smoke'}, 'converter': [
            {'action': 'gltf', 'pattern': '*.gltf', 'lods': 0},
            {'action': 'texture', 'pattern': '*.png', 'lods': 0},
            {'action': 'modinfo'},
        ]}), encoding='utf-8')
        import base64
        import struct
        import zlib
        vertices = struct.pack('<9f3H', 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 1, 2)
        model = {'asset': {'version': '2.0'}, 'scene': 0, 'scenes': [{'nodes': [0]}],
                 'nodes': [{'mesh': 0}], 'meshes': [{'primitives': [{'attributes': {'POSITION': 0}, 'indices': 1}]}],
                 'buffers': [{'byteLength': len(vertices), 'uri': 'data:application/octet-stream;base64,' + base64.b64encode(vertices).decode()}],
                 'bufferViews': [{'buffer': 0, 'byteOffset': 0, 'byteLength': 36}, {'buffer': 0, 'byteOffset': 36, 'byteLength': 6}],
                 'accessors': [{'bufferView': 0, 'componentType': 5126, 'count': 3, 'type': 'VEC3', 'min': [0, 0, 0], 'max': [1, 1, 0]},
                               {'bufferView': 1, 'componentType': 5123, 'count': 3, 'type': 'SCALAR'}]}
        # rdm4 requires normals and UVs for the normal vertex format.
        extra = struct.pack('<9f6f', *( [0, 0, 1] * 3 + [0, 0, 1, 0, 0, 1]))
        offset = len(vertices)
        vertices += b'\0' * ((-offset) % 4)
        offset = len(vertices)
        vertices += extra
        model['buffers'][0] = {'byteLength': len(vertices), 'uri': 'data:application/octet-stream;base64,' + base64.b64encode(vertices).decode()}
        model['bufferViews'] += [{'buffer': 0, 'byteOffset': offset, 'byteLength': 36}, {'buffer': 0, 'byteOffset': offset + 36, 'byteLength': 24}]
        model['accessors'] += [{'bufferView': 2, 'componentType': 5126, 'count': 3, 'type': 'VEC3'}, {'bufferView': 3, 'componentType': 5126, 'count': 3, 'type': 'VEC2'}]
        model['meshes'][0]['primitives'][0]['attributes'].update({'NORMAL': 2, 'TEXCOORD_0': 3})
        (mod / 'triangle.gltf').write_text(json.dumps(model), encoding='utf-8')
        def chunk(kind, data):
            return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data) & 0xffffffff)
        png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>2I5B', 4, 4, 8, 6, 0, 0, 0))
        png += chunk(b'IDAT', zlib.compress((b'\0' + b'\xff\x80\x40\xff' * 4) * 4)) + chunk(b'IEND', b'')
        (mod / 'texture_diff.png').write_bytes(png)
        nested = mod / 'finished-child'
        (nested / 'data').mkdir(parents=True)
        nested_info = json.dumps({'Anno': 7, 'ModID': 'finished_child', 'Version': '1.0.0',
            'Category': {'English': 'Test'}, 'ModName': {'English': 'Finished Child'}}).encode()
        (nested / 'modinfo.json').write_bytes(nested_info)
        (nested / 'data/payload.bin').write_bytes(b'finished nested payload\x00\r\n')
        subprocess.run([str(binary), 'build', str(mod), '--output', str(root / 'out'), '--package', '{id}.zip'], check=True)
        if not list((root / 'out').rglob('*.rdm')) or not list((root / 'out').rglob('*.dds')):
            raise ValueError('Extracted bundle failed native model/texture build smoke test')
        built_child = root / 'out/[Test] Bundle Smoke/finished-child'
        if ((built_child / 'modinfo.json').read_bytes() != nested_info or
                (built_child / 'data/payload.bin').read_bytes() != (nested / 'data/payload.bin').read_bytes()):
            raise ValueError('Extracted bundle failed nested mod copying smoke test')
        with zipfile.ZipFile(root / 'out/bundle_smoke.zip') as archive:
            expected = {path.relative_to(root / 'out').as_posix(): path.read_bytes()
                        for path in (root / 'out/[Test] Bundle Smoke').rglob('*') if path.is_file()}
            if set(archive.namelist()) != set(expected) or any(archive.read(name) != content for name, content in expected.items()):
                raise ValueError('Extracted bundle failed native ZIP packaging smoke test')
    return actual


def package_bundle(binary, converters, output, release_tag, target=None, extra_licenses=()):
    target = target or fetch.host_platform()
    version = fetch.release_version(release_tag)
    fetch.asset_name(target)
    binary, converters, output = Path(binary).resolve(), Path(converters).resolve(), Path(output).resolve()
    checksum = output.with_name(output.name + '.sha256')
    metadata = read_json(converters / 'converters.json')
    lock = read_json(ROOT / 'release/tools.lock.json')
    if metadata.get('formatVersion') != 1 or metadata.get('platform') != target:
        raise ValueError('Converter build metadata platform does not match bundle')
    tools = metadata.get('tools', {})
    if set(tools) != {'rdm4', 'annotex'}:
        raise ValueError('Converter build metadata must contain rdm4 and annotex')
    for name, entry in tools.items():
        expected = lock['tools'][name]
        if any(entry.get(key) != expected[key] for key in ('version', 'repository', 'revision')) or entry.get('sourceModified'):
            raise ValueError('Bundle converter must match clean locked source: ' + name)
        archive = expected.get('assets', {}).get(target)
        if archive and (entry.get('archive_sha256') != archive['sha256'] or entry.get('archive_url') != archive['url']):
            raise ValueError('Converter archive does not match release pin: ' + name)
    payload = {}
    for name, digest in metadata.get('files', {}).items():
        fetch.safe_name(name)
        path = converters / name
        if path.is_symlink() or not path.is_file() or fetch.sha256(path.read_bytes()) != digest:
            raise ValueError('Converter build payload checksum mismatch: ' + name)
        if not Path(name).name.lower().startswith('readme'):
            payload[name] = path
    annomod_name = 'annomod.exe' if target.startswith('windows-') else 'annomod'
    payload[annomod_name] = binary
    capabilities = json.loads(subprocess.check_output([str(binary), '--capabilities'], text=True))
    actual = binary_version(subprocess.check_output([str(binary), '--version'], text=True).strip(), capabilities)
    validate_release_tag(release_tag, actual)
    if capabilities.get('buildVersion') != 1:
        raise ValueError('Bundle executable must support the native build protocol')
    if capabilities.get('buildZipVersion') != 1:
        raise ValueError('Bundle executable must support native ZIP packaging')
    tools['annomod'] = {'filename': annomod_name, 'version': version,
                        'repository': 'https://github.com/jakobharder/anno-mod-loader.git',
                        'revision': subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip(),
                        'sourceModified': bool(subprocess.check_output(['git', 'status', '--porcelain'], cwd=ROOT)),
                        'sha256': fetch.sha256(binary.read_bytes())}
    payload['licenses/annomod/LICENSE'] = ROOT / 'LICENSE'
    for library in ('pugixml', 'pugixml7', 'spdlog', 'json', 'libyaml'):
        files = [p for p in (ROOT / 'third_party' / library).glob('LICENSE*') if p.is_file()]
        if not files:
            raise ValueError('Missing annomod dependency license: ' + library)
        for path in files:
            payload[f'licenses/annomod/{library}/{path.name}'] = path
    zlib_license = ROOT / 'release/licenses/zlib/LICENSE'
    if zlib_license.exists():
        payload['licenses/annomod/zlib/LICENSE'] = zlib_license
    else:
        raise ValueError('Missing bundled zlib redistribution license')
    for path in extra_licenses:
        path = Path(path)
        payload['licenses/annomod/fast_float/' + path.name] = path
    for path in payload.values():
        for destination in (output, checksum):
            if destination == path.resolve() or (destination.exists() and destination.samefile(path)):
                raise ValueError('Bundle outputs may not overwrite their inputs')
    manifest = {'formatVersion': 1, 'version': version, 'platform': target,
                'tools': tools, 'converterBuild': {key: metadata[key] for key in ('rustToolchain', 'recipe_sha256') if key in metadata}, 'files': {name: fetch.sha256(path.read_bytes()) for name, path in sorted(payload.items())}}
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.annomod-bundle-', dir=output.parent) as temporary:
        temporary = Path(temporary)
        archive = temporary / output.name
        with zipfile.ZipFile(archive, 'w', zipfile.ZIP_DEFLATED) as package:
            executables = {entry['filename'] for entry in tools.values()}
            for name, path in sorted(payload.items()):
                info = zipfile.ZipInfo(name)
                info.create_system = 3
                info.external_attr = (0o100755 if name in executables else 0o100644) << 16
                info.compress_type = zipfile.ZIP_DEFLATED
                package.writestr(info, path.read_bytes())
            info = zipfile.ZipInfo('manifest.json')
            info.create_system = 3
            info.external_attr = 0o100644 << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            package.writestr(info, json.dumps(manifest, indent=2) + '\n')
        fetch.verify_bundle(archive, release_tag, target)
        staged_checksum = temporary / checksum.name
        staged_checksum.write_text(fetch.sha256(archive.read_bytes()) + '  ' + output.name + '\n', encoding='utf-8')
        archive.replace(output)
        staged_checksum.replace(checksum)
    print('Created ' + str(output))
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--annomod', type=Path)
    parser.add_argument('--converters', type=Path)
    parser.add_argument('--output', type=Path)
    parser.add_argument('--release-tag', required=True)
    parser.add_argument('--platform', choices=fetch.PLATFORMS)
    parser.add_argument('--extra-license', action='append', type=Path, default=[])
    parser.add_argument('--verify-dir', type=Path, help='Execute all host tools and a real conversion smoke build')
    args = parser.parse_args()
    if args.verify_dir:
        verify_executables(args.verify_dir, args.release_tag)
    elif args.annomod and args.converters and args.output:
        package_bundle(args.annomod, args.converters, args.output, args.release_tag, args.platform, args.extra_license)
    else:
        parser.error('Specify --annomod, --converters and --output, or --verify-dir')


if __name__ == '__main__':
    main()
