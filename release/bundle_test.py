"""Build-tools bundle contents, provenance, executable modes and failure preservation."""
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import unittest
from unittest import mock
import zipfile

import bundle


class BuildToolsBundle(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()
        self.converters = self.root / 'converters'
        self.converters.mkdir()
        self.binary = self.root / 'annomod'
        self.binary.write_bytes(struct.pack('<II', 0xfeedfacf, 0x100000c) + b'annomod')
        self.output = self.root / 'dist/annomod-tools-darwin-arm64.zip'
        self.version = '3.0.0-alpha.1'
        self.tag = 'v' + self.version
        self.lock = {'tools': {name: {'filename': filename, 'version': '1.0.0',
                                     'repository': 'https://example.com/' + name, 'revision': 'a' * 40}
                               for name, filename in [('rdm4', 'rdm4-bin'), ('annotex', 'annotex')]}}
        (self.root / 'release').mkdir()
        (self.root / 'release/README.txt').write_text('Run annomod --help.')
        (self.root / 'release/tools.lock.json').write_text(json.dumps(self.lock))
        (self.root / 'LICENSE').write_text('tool license')
        for library in ('pugixml', 'pugixml7', 'spdlog', 'json', 'libyaml'):
            directory = self.root / 'third_party' / library
            directory.mkdir(parents=True)
            (directory / 'LICENSE').write_text(library + ' license')
        zlib = self.root / 'release/licenses/zlib'
        zlib.mkdir(parents=True)
        (zlib / 'LICENSE').write_text('zlib license')
        self.metadata = {'formatVersion': 1, 'platform': 'darwin-arm64', 'tools': {}, 'files': {}}
        for name, entry in self.lock['tools'].items():
            binary = self.converters / entry['filename']
            binary.write_bytes(struct.pack('<II', 0xfeedfacf, 0x100000c) + name.encode())
            license = self.converters / 'licenses' / name / 'LICENSE'
            license.parent.mkdir(parents=True)
            license.write_text(name + ' license')
            digest = bundle.fetch.sha256(binary.read_bytes())
            self.metadata['tools'][name] = {**entry, 'sha256': digest, 'sourceModified': False}
            for path in (binary, license):
                self.metadata['files'][path.relative_to(self.converters).as_posix()] = bundle.fetch.sha256(path.read_bytes())
        self.write_metadata()
        for patcher in (mock.patch.object(bundle, 'ROOT', self.root),
                        mock.patch.object(bundle.subprocess, 'check_output', side_effect=self.check_output)):
            patcher.start()
            self.addCleanup(patcher.stop)

    def write_metadata(self):
        (self.converters / 'converters.json').write_text(json.dumps(self.metadata))

    def check_output(self, args, **kwargs):
        if args == [str(self.binary), '--capabilities']:
            return json.dumps({'tool': 'annomod', 'version': self.version, 'buildVersion': 1, 'buildZipVersion': 1,
                               'games': {'1800': {}, '117': {}}})
        if args == [str(self.binary), '--version']:
            return 'annomod ' + self.version + '\nAnno 1800: loader separate\nAnno 117: loader separate\n'
        if args == ['git', 'rev-parse', 'HEAD']:
            return 'b' * 40 + '\n'
        if args == ['git', 'status', '--porcelain']:
            return b''
        raise AssertionError(args)

    def package(self):
        return bundle.package_bundle(self.binary, self.converters, self.output, self.tag, 'darwin-arm64')

    def test_bundle_verified_contents_modes_and_pinned_provenance(self):
        manifest = self.package()
        self.assertEqual(manifest['version'], self.version)
        self.assertEqual(set(manifest['tools']), {'annomod', 'rdm4', 'annotex'})
        self.assertEqual(manifest['tools']['annomod']['revision'], 'b' * 40)
        self.assertEqual(manifest['tools']['rdm4']['revision'], 'a' * 40)
        self.assertEqual(bundle.fetch.verify_bundle(self.output, self.tag, 'darwin-arm64'), manifest)
        with zipfile.ZipFile(self.output) as package:
            self.assertEqual(set(package.namelist()), set(manifest['files']) | {'manifest.json'})
            for name in ('annomod', 'rdm4-bin', 'annotex'):
                self.assertTrue(package.getinfo(name).external_attr >> 16 & 0o111)
            self.assertIn('licenses/annomod/zlib/LICENSE', package.namelist())
            self.assertEqual(package.read('README.txt'), b'Run annomod --help.')
        expected = hashlib.sha256(self.output.read_bytes()).hexdigest()
        self.assertTrue(self.output.with_name(self.output.name + '.sha256').read_text().startswith(expected))

    def test_mismatch_preserves_existing_bundle_and_checksum(self):
        self.package()
        before = self.output.read_bytes()
        checksum = self.output.with_name(self.output.name + '.sha256')
        previous_checksum = checksum.read_bytes()
        self.version = '3.0.1'
        with self.assertRaisesRegex(ValueError, 'does not match'):
            self.package()
        self.assertEqual(self.output.read_bytes(), before)
        self.assertEqual(checksum.read_bytes(), previous_checksum)

    def test_dirty_or_unpinned_converter_sources_are_rejected(self):
        for key, value in [('revision', 'c' * 40), ('sourceModified', True), ('version', '2.0.0')]:
            with self.subTest(key=key):
                original = self.metadata['tools']['rdm4'][key]
                self.metadata['tools']['rdm4'][key] = value
                self.write_metadata()
                with self.assertRaisesRegex(ValueError, 'locked source'):
                    self.package()
                self.metadata['tools']['rdm4'][key] = original
                self.assertFalse(self.output.exists())

    def test_modified_converter_binary_rejected(self):
        (self.converters / 'rdm4-bin').write_bytes(b'tampered')
        with self.assertRaisesRegex(ValueError, 'checksum mismatch'):
            self.package()
        self.assertFalse(self.output.exists())

    def test_converter_archive_must_match_release_pin(self):
        self.lock['tools']['rdm4']['assets'] = {'darwin-arm64': {
            'url': 'https://example.com/release.zip', 'sha256': 'd' * 64}}
        (self.root / 'release/README.txt').write_text('Run annomod --help.')
        (self.root / 'release/tools.lock.json').write_text(json.dumps(self.lock))
        self.metadata['tools']['rdm4'].update(archive_url='https://example.com/release.zip', archive_sha256='e' * 64)
        self.write_metadata()
        with self.assertRaisesRegex(ValueError, 'archive does not match'):
            self.package()
        self.assertFalse(self.output.exists())

    def test_build_without_zip_support_is_rejected(self):
        def old_binary(args, **kwargs):
            result = self.check_output(args, **kwargs)
            if args == [str(self.binary), '--capabilities']:
                capabilities = json.loads(result)
                del capabilities['buildZipVersion']
                return json.dumps(capabilities)
            return result
        with mock.patch.object(bundle.subprocess, 'check_output', side_effect=old_binary):
            with self.assertRaisesRegex(ValueError, 'ZIP packaging'):
                self.package()
        self.assertFalse(self.output.exists())

    def test_wrong_converter_platform_rejected(self):
        self.metadata['platform'] = 'linux-x64'
        self.write_metadata()
        with self.assertRaisesRegex(ValueError, 'platform'):
            self.package()

    def test_package_cannot_overwrite_an_input(self):
        self.output = self.binary
        with self.assertRaisesRegex(ValueError, 'overwrite'):
            self.package()
        self.assertTrue(self.binary.read_bytes().endswith(b'annomod'))


if __name__ == '__main__':
    unittest.main()
