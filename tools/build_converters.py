"""Build pinned rdm4 and annotex binaries and collect their redistribution licenses.

No Node/npm is used. Requires Git, Cargo (locked toolchain), and CMake/C++.
--input-dir reuses already-built host binaries for local bundle verification;
source revisions and binary versions are still checked and recorded.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from fetch_build_tools import binary_matches, host_platform

ROOT = Path(__file__).resolve().parents[1]
LOCK = ROOT / 'release/tools.lock.json'
TARGETS = {'darwin-arm64': 'aarch64-apple-darwin',
           'linux-x64': 'x86_64-unknown-linux-gnu',
           'windows-x64': 'x86_64-pc-windows-msvc'}


def run(args, cwd=None, env=None):
    subprocess.run(list(map(str, args)), cwd=cwd, env=env, check=True)


def git(source, *args):
    return subprocess.check_output(['git', '-C', str(source), *args], text=True).strip()


def checkout(name, entry, cache):
    source = cache / 'sources' / (name + '-' + entry['revision'][:12])
    if not (source / '.git').exists():
        source.mkdir(parents=True, exist_ok=True)
        run(['git', 'init', '--quiet', source])
        run(['git', 'remote', 'add', 'origin', entry['repository']], source)
        run(['git', 'fetch', '--depth', '1', 'origin', entry['revision']], source)
        run(['git', 'checkout', '--detach', 'FETCH_HEAD'], source)
    if git(source, 'rev-parse', 'HEAD') != entry['revision']:
        raise ValueError('Source revision does not match lock: ' + name)
    if git(source, 'status', '--porcelain', '--untracked-files=no'):
        raise ValueError('Pinned source checkout has tracked modifications: ' + name)
    return source


def license_files(root):
    return sorted({p for pattern in ('LICENSE*', 'LICENCE*', 'COPYING*', 'UNLICENSE*', 'License*', 'Copyright*', 'NOTICE*', 'notice*', 'license*', 'licence*', 'copying*', 'unlicense*')
                   for p in root.glob(pattern) if p.is_file()})


def copy_licenses(source, destination):
    files = license_files(source)
    if not files:
        raise ValueError('Missing source license in ' + str(source))
    destination.mkdir(parents=True, exist_ok=True)
    for file in files:
        shutil.copy2(file, destination / file.name)


def collect_rust_licenses(source, destination, target):
    # Cargo metadata names exact lockfile-resolved dependencies and their source
    # directories, including platform-specific and transitive crates.
    metadata = json.loads(subprocess.check_output(
        ['cargo', 'metadata', '--locked', '--format-version', '1', '--filter-platform', target],
        cwd=source, text=True))
    notices = []
    for package in sorted(metadata['packages'], key=lambda item: (item['name'], item['version'])):
        directory = Path(package['manifest_path']).parent
        folder = destination / 'crates' / (package['name'] + '-' + package['version'])
        files = license_files(directory)
        if package.get('license_file'):
            explicit = directory / package['license_file']
            if explicit.is_file() and explicit not in files:
                files.append(explicit)
        # Workspace members may inherit the license at the workspace root.
        if not files and package.get('source') is None and source in directory.parents:
            files = license_files(source)
        if not files:
            key = package['name'] + '-' + package['version']
            override = json.loads(LOCK.read_text(encoding='utf-8')).get('licenseOverrides', {}).get(key)
            vcs_file = directory / '.cargo_vcs_info.json'
            vcs = json.loads(vcs_file.read_text(encoding='utf-8')) if vcs_file.exists() else {}
            if override and vcs.get('git', {}).get('sha1') == override['revision']:
                for filename, record in override['files'].items():
                    supplement = ROOT / 'release/licenses/rust' / key / filename
                    if hashlib.sha256(supplement.read_bytes()).hexdigest() != record['sha256']:
                        raise ValueError('Redistribution license supplement checksum mismatch: ' + key)
                    files.append(supplement)
            if not files:
                raise ValueError(f'No redistribution license found for Cargo package {package["name"]} {package["version"]}')
        folder.mkdir(parents=True, exist_ok=True)
        for index, file in enumerate(files):
            name = file.name
            if (folder / name).exists():
                name = str(index) + '-' + name
            shutil.copy2(file, folder / name)
        notices.append({'name': package['name'], 'version': package['version'],
                        'license': package.get('license'), 'repository': package.get('repository'),
                        'source': package.get('source')})
    destination.mkdir(parents=True, exist_ok=True)
    (destination / 'DEPENDENCIES.json').write_text(json.dumps(notices, indent=2) + '\n', encoding='utf-8')


def collect_annotex_licenses(source, destination):
    copy_licenses(source, destination)
    # Upstream's aggregate license includes LodePNG. Retain source notices too;
    # miniz and bc7e refer to Apache 2.0, whose full text is shipped alongside.
    for name in ('lodepng.h', 'bc7e.ispc', 'miniz.h'):
        data = (source / name).read_text(encoding='utf-8')
        if name == 'bc7e.ispc':
            notice = '\n'.join(data.splitlines()[:4]) + '\n'
        else:
            start = data.find('/*')
            end = data.find('*/', start)
            if start < 0 or end < 0:
                raise ValueError('Cannot locate upstream license notice in ' + name)
            notice = data[start:end + 2] + '\n'
        (destination / (name + '.NOTICE')).write_text(notice, encoding='utf-8')
    # Verbatim standard Apache 2.0 text, pinned with the Rust license
    # supplements. The annotex source notices above retain its own copyrights.
    apache = ROOT / 'release/licenses/rust/defmt-parser-1.0.0/LICENSE-APACHE'
    shutil.copy2(apache, destination / 'LICENSE-APACHE-2.0')


def validate_binary(name, binary, entry, target):
    data = binary.read_bytes()
    if not binary_matches(data, target):
        raise ValueError(f'{name} executable architecture does not match {target}')
    if name == 'rdm4':
        output = subprocess.check_output([str(binary), '--version'], text=True).strip()
        expected = 'rdm4-bin ' + entry['version']
        if output != expected:
            raise ValueError(f'Expected {expected}, got {output}')
    else:
        result = subprocess.run([str(binary)], text=True, capture_output=True, check=False)
        if not result.stdout.startswith('annotex ' + entry['version'] + ' - '):
            raise ValueError('Unexpected annotex executable version: ' + result.stdout[:100])
    return hashlib.sha256(data).hexdigest()


def build(output, cache, rdm4_source=None, annotex_source=None, input_dir=None):
    lock = json.loads(LOCK.read_text(encoding='utf-8'))
    target = host_platform()
    output, cache = Path(output).resolve(), Path(cache).resolve()
    output.mkdir(parents=True, exist_ok=True)
    cache.mkdir(parents=True, exist_ok=True)
    if not input_dir:
        compiler = subprocess.check_output(['rustc', '--version'], text=True).split()
        if len(compiler) < 2 or compiler[1] != lock['rustToolchain']:
            raise ValueError('Use the pinned Rust toolchain ' + lock['rustToolchain'] + ' from release/tools.lock.json')
    tools = {}
    for name in ('rdm4', 'annotex'):
        entry = lock['tools'][name]
        override = rdm4_source if name == 'rdm4' else annotex_source
        source = Path(override).resolve() if override else checkout(name, entry, cache)
        revision = git(source, 'rev-parse', 'HEAD')
        dirty = bool(git(source, 'status', '--porcelain', '--untracked-files=no'))
        destination = output / (entry['filename'] + ('.exe' if target.startswith('windows-') else ''))
        if input_dir:
            shutil.copy2(Path(input_dir) / destination.name, destination)
        elif name == 'rdm4':
            build_dir = cache / ('rdm4-' + TARGETS[target])
            environment = dict(os.environ)
            if target == 'windows-x64':
                environment['RUSTFLAGS'] = environment.get('RUSTFLAGS', '') + ' -C target-feature=+crt-static'
            run(['cargo', 'build', '--release', '--locked', '--target', TARGETS[target],
                 '--target-dir', build_dir, '--bin', 'rdm4-bin'], source, env=environment)
            shutil.copy2(build_dir / TARGETS[target] / 'release' / destination.name, destination)
        else:
            with tempfile.TemporaryDirectory(prefix='annotex-source-', dir=cache) as temporary:
                copied = Path(temporary) / 'source'
                shutil.copytree(source, copied, ignore=shutil.ignore_patterns('.git', 'build', 'out', '.vs'))
                build_dir = Path(temporary) / 'build'
                arguments = ['cmake', '-S', copied, '-B', build_dir, '-DCMAKE_BUILD_TYPE=Release',
                             '-DBUILD_TESTING=OFF', '-DSUPPORT_BC7E=OFF', '-DCMAKE_DISABLE_FIND_PACKAGE_OpenMP=TRUE']
                if target == 'darwin-arm64':
                    arguments.append('-DCMAKE_OSX_DEPLOYMENT_TARGET=11.0')
                elif target == 'windows-x64':
                    arguments += ['-DCMAKE_POLICY_DEFAULT_CMP0091=NEW', '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded']
                else:
                    arguments.append('-DCMAKE_EXE_LINKER_FLAGS=-static-libstdc++ -static-libgcc')
                run(arguments)
                run(['cmake', '--build', build_dir, '--config', 'Release', '--parallel', '2'])
                built = build_dir / ('Release/annotex.exe' if target.startswith('windows-') else 'annotex')
                shutil.copy2(built, destination)
        destination.chmod(0o755)
        digest = validate_binary(name, destination, entry, target)
        licenses = output / 'licenses' / name
        if name == 'rdm4':
            copy_licenses(source, licenses)
            collect_rust_licenses(source, licenses, TARGETS[target])
        else:
            collect_annotex_licenses(source, licenses)
        tools[name] = {'filename': destination.name, 'version': entry['version'],
                       'repository': entry['repository'], 'revision': revision,
                       'sourceModified': dirty, 'sourceOverride': bool(override), 'sha256': digest}
    manifest = {'formatVersion': 1, 'platform': target, 'tools': tools,
                'rustToolchain': subprocess.check_output(['cargo', '--version'], text=True).strip(),
                'recipe_sha256': hashlib.sha256(Path(__file__).read_bytes()).hexdigest()}
    manifest['files'] = {p.relative_to(output).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
                         for p in sorted(output.rglob('*')) if p.is_file() and p.name != 'converters.json'}
    (output / 'converters.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
    print('Built converter set for ' + target + ': ' + str(output))
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--cache', type=Path, default=ROOT / 'build/converters')
    parser.add_argument('--rdm4-source', type=Path)
    parser.add_argument('--annotex-source', type=Path)
    parser.add_argument('--input-dir', type=Path, help='Reuse host binaries; still resolve sources/licenses and verify versions')
    args = parser.parse_args()
    build(args.output, args.cache, args.rdm4_source, args.annotex_source, args.input_dir)


if __name__ == '__main__':
    main()
