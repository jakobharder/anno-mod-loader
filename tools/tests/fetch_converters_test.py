"""Release archive pins, provenance, licenses and transactional installation."""
import json
from pathlib import Path
import shutil
import stat
import struct
import sys
import tempfile
import unittest
from unittest import mock
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fetch_converters as converters


def executable(target):
    if target == 'darwin-arm64':
        return struct.pack('<II', 0xfeedfacf, 0x100000c) + b'fixture'
    if target == 'linux-x64':
        data = bytearray(64)
        data[:6] = b'\x7fELF\x02\x01'
        struct.pack_into('<H', data, 18, 62)
        return bytes(data)
    data = bytearray(128)
    data[:2] = b'MZ'
    struct.pack_into('<I', data, 60, 64)
    data[64:68] = b'PE\0\0'
    struct.pack_into('<H', data, 68, 0x8664)
    return bytes(data)


class FetchConverters(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()
        self.output = self.root / 'converters'
        self.cache = self.root / 'cache'
        self.lock_path = self.root / 'lock.json'
        self.lock = {'tools': {name: {'filename': filename, 'version': '1.0.0',
                     'repository': 'https://github.com/example/' + name + '.git',
                     'revision': 'a' * 40, 'releaseTag': 'v1.0.0', 'assets': {}}
                     for name, filename in [('rdm4', 'rdm4-bin'), ('annotex', 'annotex')]}}
        self.archives = {}
        self.enterContext(mock.patch.object(converters, 'LOCK', self.lock_path))
        self.download = self.enterContext(mock.patch.object(converters.fetch, 'download', side_effect=self.copy_download))
        self.enterContext(mock.patch.object(converters.subprocess, 'check_output', return_value='rdm4-bin 1.0.0\n'))
        self.enterContext(mock.patch.object(converters.subprocess, 'run', return_value=mock.Mock(stdout='annotex 1.0.0 - tool')))
        for target in converters.fetch.PLATFORMS:
            for name in ('rdm4', 'annotex'):
                self.archive(name, target)

    def copy_download(self, url, destination):
        shutil.copyfile(self.archives[url], destination)

    def archive(self, name, target, mutate=None):
        entry = self.lock['tools'][name]
        filename = entry['filename'] + ('.exe' if target == 'windows-x64' else '')
        binary = executable(target)
        metadata = {'revision': entry['revision'], 'version': ('rdm4-bin ' if name == 'rdm4' else '') + entry['version'],
                    'binary_sha256': converters.fetch.sha256(binary)}
        entries = {'release/' + filename: binary, 'release/LICENSE': b'Published license\n',
                   'release/README.md': b'Published documentation', 'release/build.json': json.dumps(metadata).encode()}
        if mutate:
            mutate(entries)
        path = self.root / f'{name}-{target}.zip'
        with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as package:
            for member, data in entries.items():
                package.writestr(member, data)
        url = f'https://github.com/example/{name}/releases/download/v1.0.0/{target}.zip'
        self.archives[url] = path
        entry['assets'][target] = {'url': url, 'sha256': converters.fetch.sha256(path.read_bytes())}
        self.lock_path.write_text(json.dumps(self.lock))

    def fetch(self, target='darwin-arm64'):
        return converters.fetch_converters(self.output, self.cache, target)

    def test_release_binaries_and_notices_are_preserved_for_all_platforms(self):
        for target in converters.fetch.PLATFORMS:
            with self.subTest(target=target):
                manifest = self.fetch(target)
                self.assertEqual(manifest['platform'], target)
                for name, tool in manifest['tools'].items():
                    self.assertEqual((self.output / tool['filename']).read_bytes(), executable(target))
                    self.assertEqual((self.output / 'licenses' / name / 'LICENSE').read_bytes(), b'Published license\n')
                    self.assertTrue((self.output / 'licenses' / name / 'build.json').exists())
                    self.assertEqual(tool['archive_sha256'], self.lock['tools'][name]['assets'][target]['sha256'])
                    self.assertFalse(tool['sourceModified'])
                self.assertNotIn('rustToolchain', manifest)

    def test_verified_downloads_are_cached(self):
        self.fetch()
        self.fetch()
        self.assertEqual(self.download.call_count, 2)

    def test_bad_archive_digest_preserves_previous_install(self):
        self.fetch()
        before = (self.output / 'converters.json').read_bytes()
        self.lock['tools']['rdm4']['assets']['darwin-arm64']['sha256'] = '0' * 64
        self.lock_path.write_text(json.dumps(self.lock))
        with self.assertRaisesRegex(ValueError, 'checksum mismatch'):
            self.fetch()
        self.assertEqual((self.output / 'converters.json').read_bytes(), before)

    def test_corrupt_cache_is_rejected(self):
        self.fetch()
        next(self.cache.glob('rdm4-*.zip')).write_bytes(b'corrupt')
        with self.assertRaisesRegex(ValueError, 'Cached converter'):
            self.fetch()

    def test_missing_notices_wrong_revision_and_wrong_binary_hash_are_rejected(self):
        changes = [lambda files: files.pop('release/LICENSE'),
                   lambda files: files.update({'release/build.json': json.dumps({'revision': 'wrong'}).encode()}),
                   lambda files: files.update({'release/rdm4-bin': b'wrong binary'})]
        for change in changes:
            with self.subTest(change=change):
                self.archive('rdm4', 'darwin-arm64', change)
                with self.assertRaises(ValueError):
                    self.fetch()
                self.assertFalse(self.output.exists())

    def test_unsafe_archive_path_is_rejected(self):
        self.archive('rdm4', 'darwin-arm64', lambda files: files.update({'../escape': b'bad'}))
        with self.assertRaisesRegex(ValueError, 'Unsafe'):
            self.fetch()
        self.assertFalse((self.root / 'escape').exists())

    def test_wrong_executable_architecture_is_rejected(self):
        path = self.root / 'binary'
        path.write_bytes(executable('linux-x64'))
        with self.assertRaisesRegex(ValueError, 'architecture'):
            converters.validate_binary('rdm4', path, self.lock['tools']['rdm4'], 'darwin-arm64')

    def test_runtime_version_is_checked_on_host(self):
        target = converters.fetch.host_platform()
        path = self.root / 'binary'
        path.write_bytes(executable(target))
        with mock.patch.object(converters.subprocess, 'check_output', return_value='rdm4-bin wrong'):
            with self.assertRaisesRegex(ValueError, 'Unexpected rdm4'):
                converters.validate_binary('rdm4', path, self.lock['tools']['rdm4'], target)

    def test_overlapping_cache_and_output_are_rejected(self):
        with self.assertRaisesRegex(ValueError, 'distinct'):
            converters.fetch_converters(self.cache / 'output', self.cache)
        self.download.assert_not_called()


if __name__ == '__main__':
    unittest.main()
