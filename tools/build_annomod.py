"""Build the Annomod CLI and its isolated static libraries without Bazel (macOS/Linux)."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import sys


def build(root, output, build_dir, fast_float=None, jobs=4):
    compiler = os.environ.get('CXX', 'c++')
    # Match Bazel: retain char-based UTF-8 paths and json's classic comparisons.
    common = ['-std=c++20', '-fno-char8_t', '-DJSON_HAS_THREE_WAY_COMPARISON=0', '-O2', '-pthread']
    if sys.platform == 'darwin':
        # libc++'s floating-point std::format support requires macOS 13.3.
        common += ['-mmacosx-version-min=13.3']
    includes = [root, build_dir, root / 'third_party/spdlog/include']
    interface = root / 'libs/modloader/include'
    archives = []
    build_dir.mkdir(parents=True, exist_ok=True)
    subprocess.run([sys.executable, str(root / 'cmd/annomod/embed_check_data.py'),
                    str(build_dir / 'cmd/annomod/check_data.h'),
                    *map(str, sorted((root / 'cmd/annomod/check_data').glob('*.json')))], check=True)

    def library(name, sources, headers, defines=()):
        directory = build_dir / name
        directory.mkdir(parents=True, exist_ok=True)
        def compile_source(source):
            obj = directory / (source.stem + '.o')
            subprocess.run([compiler, *common, *['-D' + value for value in defines],
                *['-I' + str(path) for path in [*includes, *headers]], '-c', str(source), '-o', str(obj)], check=True)
            return obj
        with ThreadPoolExecutor(max_workers=jobs) as pool:
            objects = list(pool.map(compile_source, sources))
        archive = build_dir / ('lib' + name + '.a')
        archive.unlink(missing_ok=True)
        subprocess.run([os.environ.get('AR', 'ar'), 'rcs', str(archive), *map(str, objects)], check=True)
        archives.append(archive)
        return archive

    parsers, engines, adapters = [], [], []
    for game in (7, 8):
        pugi = root / ('third_party/pugixml7/src' if game == 7 else 'third_party/pugixml/src')
        if not (pugi / 'pugixml.cpp').exists():
            raise RuntimeError('Initialize the pinned pugixml, spdlog and json submodules first')
        defines = ['pugi=pugi' + str(game)]
        parsers.append(library('pugi' + str(game), [pugi / 'pugixml.cpp'], [pugi], defines))
        engine = root / ('libs/xmlops' + str(game))
        sources = sorted((engine / 'src').glob('*.cc'))
        headers = [engine / 'include', engine / 'src', pugi]
        if fast_float:
            # Keep the legacy engine source frozen; adapt only float from_chars for older libc++.
            reader = engine / 'src/xml_filedb_reader.cc'
            original = 'std::from_chars(value.data(), value.data() + value.size(), *reinterpret_cast<float*>(buffer.data()));'
            code = reader.read_text()
            if code.count(original) != 1:
                raise RuntimeError('Unexpected FileDB float parser source')
            generated = build_dir / ('xml_filedb_reader' + str(game) + '.cc')
            generated.write_text('#include "fast_float/fast_float.h"\n' + code.replace(original, original.replace('std::', 'fast_float::', 1)))
            sources = [generated if source == reader else source for source in sources]
            headers.append(fast_float)
        engines.append(library('xmlops' + str(game), sources, headers, defines))
        adapter = root / ('cmd/annomod/modloader' + str(game))
        adapters.append(library('modloader' + str(game), sorted(adapter.glob('*.cc')),
            [*headers, interface, root / 'third_party/json/single_include'], defines))
    shared2070 = library('loader2070', sorted((root / 'libs/loader2070/src').glob('*.cc')),
        [root / 'libs/loader2070/include', root / 'libs/xmlops8/include', root / 'third_party/pugixml/src',
         root / 'third_party/json/single_include'], ['pugi=pugi8'])
    adapters.append(library('modloader2070', sorted((root / 'cmd/annomod/modloader2070').glob('*.cc')),
        [interface, root / 'libs/loader2070/include', root / 'libs/xmlops8/include', root / 'third_party/pugixml/src', root / 'third_party/json/single_include'], ['pugi=pugi8']))
    codec = library('annocodec', sorted((root / 'libs/annocodec').glob('*.cc')),
        [root / 'third_party/pugixml/src'], ['pugi=pugi8'])
    yaml_root = root / 'third_party/libyaml'
    yaml_dir = build_dir / 'libyaml'
    yaml_dir.mkdir(parents=True, exist_ok=True)
    yaml_objects = []
    for source in sorted((yaml_root / 'src').glob('*.c')):
        obj = yaml_dir / (source.stem + '.o')
        subprocess.run([os.environ.get('CC', 'cc'), '-std=c99', '-O2',
            *(['-mmacosx-version-min=13.3'] if sys.platform == 'darwin' else []),
            '-DYAML_DECLARE_STATIC', '-DHAVE_CONFIG_H=1', '-I' + str(yaml_root / 'include'),
            '-c', str(source), '-o', str(obj)], check=True)
        yaml_objects.append(obj)
    yaml_archive = build_dir / 'libyaml.a'
    yaml_archive.unlink(missing_ok=True)
    subprocess.run([os.environ.get('AR', 'ar'), 'rcs', str(yaml_archive), *map(str, yaml_objects)], check=True)
    builder = library('annobuild', sorted((root / 'libs/annobuild').glob('*.cc')),
        [interface, root / 'third_party/json/single_include', root / 'third_party/pugixml/src', yaml_root / 'include'],
        ['pugi=pugi8', 'YAML_DECLARE_STATIC'])
    frontend = library('annomod', sorted((root / 'cmd/annomod/src').glob('*.cc')),
        [interface, root / 'third_party/json/single_include', root / 'third_party/pugixml/src'], ['pugi=pugi8'])
    output.parent.mkdir(parents=True, exist_ok=True)
    flags = ['-static-libstdc++', '-static-libgcc'] if sys.platform == 'linux' else []
    subprocess.run([compiler, *common, *flags, str(frontend), str(builder), *map(str, adapters),
        str(shared2070), *map(str, engines), str(codec), str(yaml_archive), *map(str, parsers), '-lz', '-o', str(output)], check=True)
    subprocess.run([str(output), '--version'], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--build-dir', type=Path)
    parser.add_argument('--fast-float-include', type=Path, help='Optional pinned fast_float include directory for the legacy FileDB parsers')
    parser.add_argument('--jobs', type=int, default=4)
    args = parser.parse_args()
    if sys.platform == 'win32': parser.error('Use bazel build //cmd/annomod:annomod on Windows')
    root = args.source.resolve()
    build(root, args.output.resolve(), (args.build_dir or root / 'build-annomod').resolve(), args.fast_float_include, args.jobs)


if __name__ == '__main__': main()
