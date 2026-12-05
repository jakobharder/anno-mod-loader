"""Read native build ZIPs independently, including cached builds and preflight failures."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest
import zipfile
import zlib

BINARY = str(Path(sys.argv.pop(1)).resolve())


class BuildZips(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix='annomod zip ü ')
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.source = self.root / 'mods/main'
        self.output = self.root / 'out'
        self.target = self.output / '[Building] Example (Jakob)'

    def write(self, relative, data, source=None):
        path = (source or self.source) / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data if isinstance(data, bytes) else data.encode('utf-8'))
        return path

    def mod(self, source=None, **values):
        metadata = {'Anno': 7, 'ModID': 'main-mod', 'Version': '1.2.3',
                    'Category': {'English': 'Building'}, 'ModName': {'English': 'Example (Jakob)'},
                    'converter': [{'action': 'static', 'pattern': 'data/**/*'}, {'action': 'modinfo'}]}
        metadata.update(values)
        self.write('README.md', '# Mod\n\n## ' + metadata['Version'] + '\n\nRelease notes.\n', source)
        return self.write('modinfo.json', json.dumps(metadata), source)

    def build(self, *arguments, inputs=None, succeeds=True):
        result = subprocess.run([BINARY, 'build', *map(str, inputs or [self.source]),
                                 '--output', str(self.output), *map(str, arguments)],
                                cwd=self.root, capture_output=True, text=True, timeout=30)
        if succeeds:
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        else:
            self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        return result

    def test_binary_utf8_and_crc_preserve_actual_top_level_mod_folder(self):
        self.mod(ModName={'English': "Étage, Investor's Residences (Jakob)"})
        data = bytes(range(256)) * 8
        self.write('data/models/décor.rdm', data)
        self.build('--package', '{name}-{version}.zip')
        archive = self.output / 'Étage-Investors-Residences-1.2.3.zip'
        prefix = "[Building] Étage, Investor's Residences (Jakob)/"
        with zipfile.ZipFile(archive) as package:
            self.assertIsNone(package.testzip())
            self.assertEqual(set(package.namelist()), {prefix + 'modinfo.json', prefix + 'data/models/décor.rdm'})
            self.assertEqual(package.read(prefix + 'data/models/décor.rdm'), data)
            info = package.getinfo(prefix + 'data/models/décor.rdm')
            self.assertEqual(info.CRC, zlib.crc32(data))
            self.assertTrue(info.flag_bits & 0x800, 'Non-ASCII ZIP names must advertise UTF-8')

    def test_all_template_fields_are_resolved_per_explicit_mod(self):
        first = self.mod()
        second = self.mod(source=self.root / 'mods/second', ModID='second-mod', Version='2.0.0-beta.1',
                          ModName={'English': 'Second (Jakob)'})
        # Packaging can use prerelease labels when quality checks are opted out.
        self.build('--no-checks', '--package', '{id}-{name}-{version}.zip', inputs=[first, second])
        expected = {'main-mod-Example-1.2.3.zip': 'main-mod',
                    'second-mod-Second-2.0.0-beta.1.zip': 'second-mod'}
        self.assertEqual({path.name for path in self.output.glob('*.zip')}, set(expected))
        for filename, mod_id in expected.items():
            with zipfile.ZipFile(self.output / filename) as package:
                roots = {name.split('/')[0] for name in package.namelist()}
                self.assertEqual(len(roots), 1)
                metadata = json.loads(package.read(next(iter(roots)) + '/modinfo.json'))
                self.assertEqual(metadata['ModID'], mod_id)

    def test_bundled_mods_are_nested_in_parent_archive_without_separate_archives(self):
        self.mod(Development={'Bundle': ['../dependency']})
        child = self.root / 'mods/dependency'
        self.mod(source=child, ModID='shared-child', Version='9.8.7', ModName={'English': 'Dependency'})
        self.write('data/child.bin', b'\0child\xff', child)
        self.build('--package', '{name}-{version}.zip')
        self.assertEqual({path.name for path in self.output.glob('*.zip')}, {'Example-1.2.3.zip'})
        with zipfile.ZipFile(self.output / 'Example-1.2.3.zip') as package:
            prefix = self.target.name + '/'
            self.assertIn(prefix + 'shared-child/modinfo.json', package.namelist())
            self.assertEqual(package.read(prefix + 'shared-child/data/child.bin'), b'\0child\xff')
            self.assertFalse(any('.modcache' in name for name in package.namelist()))

    def test_warm_cache_creates_zip_and_template_changes_do_not_reconvert(self):
        self.mod()
        self.write('data/a.bin', b'payload')
        self.build()
        result = self.build('--package', '{name}-{version}.zip')
        self.assertIn('no update required', result.stdout)
        self.assertTrue((self.output / 'Example-1.2.3.zip').is_file())
        (self.output / 'Example-1.2.3.zip').unlink()
        self.assertIn('no update required', self.build('--package', '{name}-{version}.zip').stdout)
        self.assertTrue((self.output / 'Example-1.2.3.zip').is_file())
        self.assertIn('no update required', self.build('--package', '{id}.zip').stdout)
        self.assertTrue((self.output / 'main-mod.zip').is_file())

    def test_zip_excludes_unmanaged_destination_files_and_unrelated_output_mods(self):
        self.mod()
        self.write('data/owned.txt', 'owned')
        self.build()
        (self.target / 'user-note.txt').write_text('not a generated mod file')
        unrelated = self.output / 'other-mod'
        unrelated.mkdir()
        (unrelated / 'modinfo.json').write_text('{"ModID":"unrelated"}')
        self.build('--package', '{id}.zip')
        with zipfile.ZipFile(self.output / 'main-mod.zip') as package:
            self.assertEqual(set(package.namelist()), {
                self.target.name + '/modinfo.json', self.target.name + '/data/owned.txt'})
        self.assertEqual((self.target / 'user-note.txt').read_text(), 'not a generated mod file')

    def test_unknown_placeholder_fails_before_any_output(self):
        self.mod()
        self.build('--package', '{name}-{unknown}.zip', succeeds=False)
        self.assertFalse(self.output.exists())
        self.assertFalse((self.source / '.modcache').exists())

    def test_unsafe_zip_filenames_fail_before_any_output(self):
        self.mod()
        for template in ('../escape.zip', '..\\escape.zip', '/absolute.zip', 'C:drive.zip',
                         'file?.zip', 'file*.zip', 'CON.zip', 'folder.zip/inside.zip'):
            with self.subTest(template=template):
                self.build('--package', template, succeeds=False)
                self.assertFalse(self.output.exists())
                self.assertFalse((self.source / '.modcache').exists())

    def test_casefolded_archive_collisions_are_rejected_before_any_output(self):
        first = self.mod(Version='1.0.0-a')
        second = self.mod(source=self.root / 'mods/second', ModID='second-mod', Version='1.0.0-A',
                          ModName={'English': 'Different'})
        self.build('--package', '{version}.zip', inputs=[first, second], succeeds=False)
        self.assertFalse(self.output.exists())
        self.assertFalse((self.source / '.modcache').exists())
        self.assertFalse((second.parent / '.modcache').exists())

    def test_zip_requires_a_template_argument(self):
        self.mod()
        self.build('--package', succeeds=False)
        self.assertFalse(self.output.exists())

    def test_missing_version_is_an_error_even_when_template_does_not_use_it(self):
        metadata = self.mod()
        values = json.loads(metadata.read_text())
        del values['Version']
        metadata.write_text(json.dumps(values))
        self.build('--package', '{version}.zip', succeeds=False)
        self.assertFalse(self.output.exists())
        result = self.build('--package', '{id}.zip', succeeds=False)
        self.assertIn('Version', result.stderr)
        self.assertFalse(self.output.exists())

    def test_old_zip_option_is_rejected(self):
        self.mod()
        result = self.build('--zip', '{id}.zip', succeeds=False)
        self.assertIn('Unknown build option: --zip', result.stderr)
        self.assertFalse(self.output.exists())

    def test_failed_rebuild_leaves_existing_zip_unchanged(self):
        self.mod()
        self.write('data/a.txt', 'first release')
        self.build('--package', '{name}-{version}.zip')
        archive = self.output / 'Example-1.2.3.zip'
        previous = archive.read_bytes()
        self.mod(converter=[{'action': 'unknown'}])
        self.write('data/a.txt', 'pending update')
        self.build('--package', '{name}-{version}.zip', succeeds=False)
        self.assertEqual(archive.read_bytes(), previous)
        self.assertEqual((self.target / 'data/a.txt').read_text(), 'first release')
        with zipfile.ZipFile(archive) as package:
            self.assertEqual(package.read(self.target.name + '/data/a.txt'), b'first release')

    def test_archive_bytes_are_deterministic_across_warm_and_forced_builds(self):
        self.mod()
        self.write('data/z.bin', b'z\0\xff' * 1024)
        self.write('data/a.txt', 'first entry')
        self.build('--package', '{id}.zip')
        archive = self.output / 'main-mod.zip'
        previous = archive.read_bytes()
        self.assertIn('no update required', self.build('--package', '{id}.zip').stdout)
        self.assertEqual(archive.read_bytes(), previous)
        self.build('--force', '--package', '{id}.zip')
        self.assertEqual(archive.read_bytes(), previous)
        with zipfile.ZipFile(archive) as package:
            self.assertEqual(package.namelist(), sorted(package.namelist()))
            self.assertEqual({info.date_time for info in package.infolist()}, {(1980, 1, 1, 0, 0, 0)})

    def test_cancellation_during_compression_keeps_prior_archive_and_cleans_staging(self):
        self.mod()
        self.write('data/a.txt', 'first release')
        self.build('--package', '{id}.zip')
        archive = self.output / 'main-mod.zip'
        previous = archive.read_bytes()
        # Incompressible input keeps compression active long enough to cancel
        # after its staging file receives data, without timing-only sleeps.
        payload = os.urandom(16 * 1024 * 1024)
        self.write('data/large.bin', payload)
        self.build()
        marker = self.root / 'cancel zip'
        process = subprocess.Popen([BINARY, 'build', str(self.source), '--output', str(self.output),
                                    '--cancel-file', str(marker), '--package', '{id}.zip'],
                                   cwd=self.root, stdout=subprocess.PIPE,
                                   stderr=subprocess.PIPE, text=True)
        try:
            deadline = time.monotonic() + 20
            while process.poll() is None and time.monotonic() < deadline:
                staged = list(self.output.glob('.annomod-zip-*/archive.zip'))
                if any(path.stat().st_size > 0 for path in staged):
                    break
                time.sleep(0.002)
            self.assertTrue(process.poll() is None and any(self.output.glob('.annomod-zip-*')),
                            'ZIP compression did not remain active until its staging file appeared')
            marker.write_text('cancel')
            stdout, stderr = process.communicate(timeout=10)
            self.assertNotEqual(process.returncode, 0, stdout + stderr)
            self.assertIn('cancelled', stderr.lower())
            self.assertIn('no update required', stdout)
            self.assertEqual(archive.read_bytes(), previous)
            self.assertEqual((self.target / 'data/large.bin').read_bytes(), payload)
            self.assertFalse(list(self.output.glob('.annomod-zip-*')))
            with zipfile.ZipFile(archive) as package:
                self.assertIsNone(package.testzip())
                self.assertEqual(package.read(self.target.name + '/data/a.txt'), b'first release')
        finally:
            if process.poll() is None:
                process.kill()
                process.communicate(timeout=10)

    def test_symlink_archive_destination_is_rejected_before_build_output(self):
        self.mod()
        self.output.mkdir()
        existing = self.root / 'existing artifact'
        existing.write_bytes(b'preserved')
        alias = self.output / 'main-mod.zip'
        try:
            alias.symlink_to(existing)
        except OSError:
            self.skipTest('Symlink creation unavailable')
        self.build('--package', '{id}.zip', succeeds=False)
        self.assertEqual(existing.read_bytes(), b'preserved')
        self.assertFalse(self.target.exists())
        self.assertFalse((self.source / '.modcache').exists())
        self.assertEqual(list(self.output.iterdir()), [alias])

    def test_filesystem_unicode_archive_aliases_are_rejected_before_any_output(self):
        probe = self.root / 'filesystem probe'
        probe.mkdir()
        aliases = []
        for first, second in [('Étage', 'étage'), ('Café', 'Cafe\u0301')]:
            path = probe / first
            path.write_text('probe')
            if (probe / second).exists():
                aliases.append((first, second))
            path.unlink()
        if not aliases:
            self.skipTest('Filesystem distinguishes the tested Unicode case and normalization variants')
        for first_name, second_name in aliases:
            with self.subTest(names=(first_name, second_name)):
                first = self.mod(Category={'English': 'One'}, ModName={'English': first_name})
                second = self.mod(source=self.root / 'mods/second', ModID='second-mod',
                                  Category={'English': 'Two'}, ModName={'English': second_name})
                self.build('--package', '{name}.zip', inputs=[first, second], succeeds=False)
                self.assertFalse(self.output.exists())
                self.assertFalse((first.parent / '.modcache').exists())
                self.assertFalse((second.parent / '.modcache').exists())


if __name__ == '__main__':
    unittest.main()
