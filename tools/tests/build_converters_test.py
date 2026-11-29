"""Pinned converter source identity and dependency license collection."""
import hashlib
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import build_converters as build


class ConverterRecipes(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.source = self.root / 'source'
        self.source.mkdir()
        self.destination = self.root / 'licenses'
        self.lock = self.root / 'tools.lock.json'
        self.lock.write_text('{"licenseOverrides": {}}')
        for patcher in (mock.patch.object(build, 'ROOT', self.root), mock.patch.object(build, 'LOCK', self.lock)):
            patcher.start()
            self.addCleanup(patcher.stop)

    def test_license_collector_keeps_notices_and_lowercase_names(self):
        for name in ('LICENSE-MIT', 'NOTICE', 'notice.txt', 'license.md', 'copying', 'unlicense'):
            (self.source / name).write_text(name)
        build.copy_licenses(self.source, self.destination)
        self.assertEqual({p.name for p in self.destination.iterdir()},
                         {'LICENSE-MIT', 'NOTICE', 'notice.txt', 'license.md', 'copying', 'unlicense'})

    def package(self, name='crate', version='1.0.0'):
        crate = self.source / (name + '-' + version)
        crate.mkdir()
        (crate / 'Cargo.toml').write_text('manifest')
        return {'name': name, 'version': version, 'manifest_path': str(crate / 'Cargo.toml'),
                'source': 'registry+https://github.com/rust-lang/crates.io-index',
                'license': 'MIT', 'repository': 'https://example.com/crate'}

    def collect(self, package):
        with mock.patch.object(build.subprocess, 'check_output', return_value=json.dumps({'packages': [package]})) as process:
            build.collect_rust_licenses(self.source, self.destination, 'x86_64-unknown-linux-gnu')
        self.assertIn('--locked', process.call_args.args[0])
        self.assertIn('--filter-platform', process.call_args.args[0])

    def test_rust_licenses_and_spdx_metadata_collected_from_resolved_packages(self):
        package = self.package()
        directory = Path(package['manifest_path']).parent
        (directory / 'LICENSE').write_text('upstream terms')
        (directory / 'NOTICE').write_text('upstream attribution')
        self.collect(package)
        output = self.destination / 'crates/crate-1.0.0'
        self.assertEqual((output / 'LICENSE').read_text(), 'upstream terms')
        self.assertEqual((output / 'NOTICE').read_text(), 'upstream attribution')
        notices = json.loads((self.destination / 'DEPENDENCIES.json').read_text())
        self.assertEqual(notices[0]['license'], 'MIT')

    def test_missing_license_fails_instead_of_inventing_terms(self):
        with self.assertRaisesRegex(ValueError, 'No redistribution license'):
            self.collect(self.package())

    def test_exact_pinned_license_supplement_checks_vcs_and_file_hash(self):
        package = self.package()
        directory = Path(package['manifest_path']).parent
        revision = 'a' * 40
        (directory / '.cargo_vcs_info.json').write_text(json.dumps({'git': {'sha1': revision}}))
        supplement = self.root / 'release/licenses/rust/crate-1.0.0/LICENSE'
        supplement.parent.mkdir(parents=True)
        supplement.write_text('exact upstream license')
        digest = hashlib.sha256(supplement.read_bytes()).hexdigest()
        self.lock.write_text(json.dumps({'licenseOverrides': {'crate-1.0.0': {
            'revision': revision, 'files': {'LICENSE': {'sha256': digest}}}}}))
        self.collect(package)
        self.assertEqual((self.destination / 'crates/crate-1.0.0/LICENSE').read_text(), 'exact upstream license')
        supplement.write_text('changed terms')
        with self.assertRaisesRegex(ValueError, 'checksum mismatch'):
            self.collect(package)

    def test_supplement_from_another_source_revision_is_rejected(self):
        package = self.package()
        directory = Path(package['manifest_path']).parent
        (directory / '.cargo_vcs_info.json').write_text(json.dumps({'git': {'sha1': 'a' * 40}}))
        self.lock.write_text(json.dumps({'licenseOverrides': {'crate-1.0.0': {'revision': 'b' * 40, 'files': {}}}}))
        with self.assertRaisesRegex(ValueError, 'No redistribution license'):
            self.collect(package)

    def test_binary_version_and_architecture_checked(self):
        binary = self.root / 'rdm4-bin'
        binary.write_bytes(struct.pack('<II', 0xfeedfacf, 0x100000c))
        entry = {'version': '0.12.0-alpha.1-jakob1'}
        with mock.patch.object(build.subprocess, 'check_output', return_value='rdm4-bin 0.12.0-alpha.1-jakob1\n'):
            self.assertEqual(build.validate_binary('rdm4', binary, entry, 'darwin-arm64'), hashlib.sha256(binary.read_bytes()).hexdigest())
        with mock.patch.object(build.subprocess, 'check_output', return_value='rdm4-bin old\n'):
            with self.assertRaisesRegex(ValueError, 'Expected rdm4-bin'):
                build.validate_binary('rdm4', binary, entry, 'darwin-arm64')
        with self.assertRaisesRegex(ValueError, 'architecture'):
            build.validate_binary('rdm4', binary, entry, 'linux-x64')


if __name__ == '__main__':
    unittest.main()
