"""SemVer release identity and packaged executable provenance."""
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest import mock
import zipfile

import package


class ReleaseVersions(unittest.TestCase):
    def test_accepts_semver_stable_prerelease_and_build_metadata(self):
        for version in ('3.0.0', '3.1.12', '10.20.30', '0.0.0',
                        '3.0.0-alpha.1', '3.0.0-beta', '3.0.0-rc.0',
                        '3.0.0-0', '3.0.0-01a', '3.0.0-a-b.1',
                        '3.0.0+build.001', '3.0.0-alpha.1+build-2026.001'):
            with self.subTest(version=version):
                self.assertEqual(package.validate_version(version), version)
                self.assertEqual(package.release_version('v' + version), version)
                self.assertEqual(package.validate_release_tag('v' + version, version), version)

    def test_rejects_malformed_versions(self):
        for version in ('', None, 3, 'v3.0.0', '3', '3.0', '3.0.0.1',
                        '03.0.0', '3.00.0', '3.0.01', '3.0.0-01',
                        '3.0.0-alpha.01', '3.0.0-', '3.0.0+',
                        '3.0.0-alpha..1', '3.0.0+build..1', '3.0.0+a+b',
                        '3.0.0_alpha', '3.0.0-alpha_1', '3.0.0+build_1',
                        '3.0.0\n', ' 3.0.0', '3.0.0 ', '３.0.0'):
            with self.subTest(version=version), self.assertRaises(ValueError):
                package.validate_version(version)

    def test_rejects_legacy_and_prefixed_tags(self):
        for tag in ('annomod-2026-11-29', 'annomod-2026-11-29-abcdef0',
                    'annomod-v3.0.0', 'annomod-3.0.0', 'v3.0', '', None):
            with self.subTest(tag=tag), self.assertRaises(ValueError):
                package.release_version(tag)

    def test_tag_must_match_exact_binary_identity(self):
        for tag, binary in (('v3.0.0', '3.0.0-alpha.1'),
                            ('v3.0.1', '3.0.0'),
                            ('v3.0.0+one', '3.0.0+two')):
            with self.subTest(tag=tag, binary=binary), self.assertRaises(ValueError):
                package.validate_release_tag(tag, binary)

    def test_build_metadata_does_not_make_a_prerelease(self):
        for version in ('3.0.0', '3.0.0+build-alpha.001'):
            self.assertFalse(package.is_prerelease(version))
        for version in ('3.0.0-alpha.1', '3.0.0-rc.1+build-alpha.001'):
            self.assertTrue(package.is_prerelease(version))
        with self.assertRaises(ValueError):
            package.is_prerelease('3.0')


class PackageExecutable(unittest.TestCase):
    version = '3.0.0-alpha.1'
    commit = 'abcdef0123456789abcdef0123456789abcdef01'
    engines = ['Anno 1800: loader 0.9.5, pugixml 1.13',
               'Anno 117: loader 11.3.608001.1, pugixml 1.15']

    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()
        self.binary = self.root / 'annomod'
        self.binary.write_bytes(b'executable fixture')
        self.output = self.root / 'dist/annomod-test.zip'
        (self.root / 'LICENSE').write_text('tool license')
        (self.root / 'release').mkdir()
        (self.root / 'release/licenses/zlib').mkdir(parents=True)
        (self.root / 'release/licenses/zlib/LICENSE').write_text('zlib license')
        (self.root / 'third_party/pugixml').mkdir(parents=True)
        (self.root / 'third_party/pugixml/LICENSE.md').write_text('parser license')
        self.capabilities = {'tool': 'annomod', 'version': self.version,
                             'games': {'1800': {}, '117': {}}}
        self.version_output = '\n'.join(['annomod ' + self.version, *self.engines]) + '\n'
        self.smoke_games = []
        for patcher in (mock.patch.object(package, 'ROOT', self.root),
                        mock.patch.object(package.subprocess, 'check_output', side_effect=self.check_output),
                        mock.patch.object(package.subprocess, 'run', side_effect=self.run_patch)):
            patcher.start()
            self.addCleanup(patcher.stop)

    def check_output(self, args, **kwargs):
        if args == [str(self.binary), '--capabilities']:
            return json.dumps(self.capabilities)
        if args == [str(self.binary), '--version']:
            return self.version_output
        if args == ['git', 'rev-parse', 'HEAD']:
            return self.commit + '\n'
        if args == ['git', 'status', '--porcelain']:
            return b''
        raise AssertionError(f'Unexpected subprocess: {args}')

    def run_patch(self, args, **kwargs):
        self.assertEqual(args[1], 'patch')
        self.assertTrue(kwargs['check'])
        self.smoke_games.append(args[2])
        Path(args[args.index('-o') + 1]).write_text('<Root><Node><Cat/></Node></Root>')

    def package(self, tag=None, **kwargs):
        return package.package_binary(self.binary, self.output, tag, **kwargs)

    def preserve_previous_output(self):
        self.output.parent.mkdir()
        self.output.write_bytes(b'previous package')
        checksum = self.output.with_name(self.output.name + '.sha256')
        checksum.write_bytes(b'previous checksum')
        return checksum

    def assert_previous_output(self, checksum):
        self.assertEqual(self.output.read_bytes(), b'previous package')
        self.assertEqual(checksum.read_bytes(), b'previous checksum')
        self.assertEqual(sorted(path.name for path in self.output.parent.iterdir()),
                         [self.output.name, checksum.name])

    def test_packages_version_engines_commit_binary_and_checksum(self):
        tag = 'v' + self.version
        self.package(tag)
        self.assertEqual(self.smoke_games, ['1800', '117'])
        with zipfile.ZipFile(self.output) as archive:
            manifest = json.loads(archive.read('provenance.json'))
            self.assertEqual(manifest, {
                'version': self.version, 'release_tag': tag, 'engines': self.engines,
                'build_commit': self.commit, 'working_tree_dirty': False,
                'filename': self.binary.name,
                'sha256': hashlib.sha256(self.binary.read_bytes()).hexdigest(),
            })
            self.assertEqual(archive.read(self.binary.name), self.binary.read_bytes())
            self.assertEqual(archive.read('licenses/pugixml/LICENSE.md'), b'parser license')
            self.assertFalse(any(Path(name).name.lower().startswith('readme') for name in archive.namelist()))
        checksum = self.output.with_name(self.output.name + '.sha256')
        self.assertEqual(checksum.read_text(),
                         hashlib.sha256(self.output.read_bytes()).hexdigest() + '  ' + self.output.name + '\n')

    def test_local_package_does_not_require_release_tag(self):
        manifest = self.package()
        self.assertEqual(manifest['version'], self.version)
        self.assertIsNone(manifest['release_tag'])

    def test_tag_mismatch_preserves_previous_outputs_before_smoke_tests(self):
        checksum = self.preserve_previous_output()
        with self.assertRaises(ValueError):
            self.package('v3.0.0')
        self.assert_previous_output(checksum)
        self.assertEqual(self.smoke_games, [])

    def test_explicit_empty_tag_is_rejected_before_output(self):
        with self.assertRaises(ValueError):
            self.package('')
        self.assertFalse(self.output.parent.exists())
        self.assertEqual(self.smoke_games, [])

    def test_rejects_unversioned_and_inconsistent_binaries_before_output(self):
        cases = [('annomod\n' + '\n'.join(self.engines), self.version),
                 (self.version_output, None),
                 (self.version_output, '3.0.0'),
                 ('annomod 03.0.0\n' + '\n'.join(self.engines), '03.0.0')]
        for output, capability_version in cases:
            with self.subTest(output=output, capability_version=capability_version):
                self.version_output = output
                self.capabilities['version'] = capability_version
                with self.assertRaises(ValueError):
                    self.package()
                self.assertFalse(self.output.parent.exists())
                self.assertEqual(self.smoke_games, [])

    def test_missing_engine_is_rejected(self):
        del self.capabilities['games']['117']
        with self.assertRaises(ValueError):
            self.package()
        self.assertFalse(self.output.parent.exists())

    def test_packages_and_smokes_optional_2070_engine(self):
        self.capabilities['games']['2070'] = {}
        self.package()
        self.assertEqual(self.smoke_games, ['1800', '117', '2070'])

    def test_smoke_failure_preserves_previous_outputs(self):
        checksum = self.preserve_previous_output()
        package.subprocess.run.side_effect = subprocess.CalledProcessError(1, 'annomod')
        with self.assertRaises(subprocess.CalledProcessError):
            self.package()
        self.assert_previous_output(checksum)

    def test_archive_failure_preserves_previous_outputs(self):
        checksum = self.preserve_previous_output()
        with self.assertRaises(FileNotFoundError):
            self.package(extra_licenses=[self.root / 'missing-license'])
        self.assert_previous_output(checksum)

    def test_cannot_overwrite_input_binary(self):
        with self.assertRaises(ValueError):
            package.package_binary(self.binary, self.binary)
        self.assertEqual(self.binary.read_bytes(), b'executable fixture')

    def test_checksum_cannot_overwrite_input_binary(self):
        binary = self.output.with_name(self.output.name + '.sha256')
        binary.parent.mkdir()
        binary.write_bytes(b'executable fixture')
        with self.assertRaises(ValueError):
            package.package_binary(binary, self.output)
        self.assertEqual(binary.read_bytes(), b'executable fixture')
        self.assertFalse(self.output.exists())

    def test_output_hardlink_cannot_overwrite_input_binary(self):
        self.output.parent.mkdir()
        self.output.hardlink_to(self.binary)
        with self.assertRaises(ValueError):
            self.package()
        self.assertEqual(self.binary.read_bytes(), b'executable fixture')

    def test_checksum_hardlink_cannot_overwrite_input_binary(self):
        self.output.parent.mkdir()
        checksum = self.output.with_name(self.output.name + '.sha256')
        checksum.hardlink_to(self.binary)
        with self.assertRaises(ValueError):
            self.package()
        self.assertEqual(self.binary.read_bytes(), b'executable fixture')
        self.assertFalse(self.output.exists())


if __name__ == '__main__': unittest.main()
