"""Installer integrity, archive safety, platform identity and transactional replacement."""
import hashlib
import json
from pathlib import Path
import stat
import struct
import sys
import tempfile
import unittest
import warnings
from unittest import mock
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fetch_build_tools as fetch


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


def fixture(archive, target='darwin-arm64', version='3.0.0-alpha.1', mutate=None, extra=None):
    suffix = '.exe' if target.startswith('windows-') else ''
    payload = {name + suffix: executable(target) for name in ('annomod', 'rdm4-bin', 'annotex')}
    for tool in fetch.TOOL_NAMES:
        payload['licenses/' + tool + '/LICENSE'] = b'license notice'
    files = {name: fetch.sha256(data) for name, data in payload.items()}
    tools = {name: {'filename': binary + suffix, 'version': version if name == 'annomod' else '1.0.0',
                    'repository': 'https://example.com/' + name, 'revision': 'a' * 40,
                    'sha256': files[binary + suffix]} for name, binary in fetch.TOOL_NAMES.items()}
    manifest = {'formatVersion': 1, 'version': version, 'platform': target, 'tools': tools, 'files': files}
    if mutate:
        mutate(manifest, payload)
    with zipfile.ZipFile(archive, 'w') as package:
        for name, data in payload.items():
            info = zipfile.ZipInfo(name)
            info.create_system = 3
            info.external_attr = 0o100644 << 16
            package.writestr(info, data)
        package.writestr('manifest.json', json.dumps(manifest))
        if extra:
            info, data = extra
            package.writestr(info, data)
    archive.with_name(archive.name + '.sha256').write_text(fetch.sha256(archive.read_bytes()) + '  ' + archive.name + '\n', encoding='utf-8')
    return manifest


class Installer(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix='annomod installer ü ')
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.archive = self.root / 'tools.zip'
        self.output = self.root / 'installed tools ü'

    def install(self, **kwargs):
        return fetch.install('v3.0.0-alpha.1', self.output, archive=self.archive, target='darwin-arm64', **kwargs)

    def test_local_install_all_platforms_and_permissions(self):
        for target in fetch.PLATFORMS:
            with self.subTest(target=target):
                manifest = fixture(self.archive, target)
                output = self.root / target
                actual = fetch.install('v3.0.0-alpha.1', output, archive=self.archive, target=target)
                self.assertEqual(actual, manifest)
                tool = output / manifest['tools']['annomod']['filename']
                self.assertEqual(tool.read_bytes(), executable(target))
                if sys.platform != 'win32':
                    self.assertTrue(tool.stat().st_mode & 0o111)
                self.assertEqual(json.loads((output / 'manifest.json').read_text()), manifest)

    def test_bad_archive_digest_does_not_replace_existing_install(self):
        fixture(self.archive)
        self.install()
        before = (self.output / 'manifest.json').read_bytes()
        with self.assertRaisesRegex(ValueError, 'SHA-256 mismatch'):
            self.install(sha256='0' * 64)
        self.assertEqual((self.output / 'manifest.json').read_bytes(), before)

    def test_payload_tampering_is_rejected_even_with_matching_archive_checksum(self):
        fixture(self.archive, mutate=lambda manifest, payload: payload.update({'annomod': b'changed'}))
        with self.assertRaisesRegex(ValueError, 'Payload checksum mismatch'):
            self.install()
        self.assertFalse(self.output.exists())

    def test_manifest_version_platform_and_tool_identity_are_checked(self):
        mutations = [lambda m, p: m.update(version='3.0.1'),
                     lambda m, p: m.update(platform='linux-x64'),
                     lambda m, p: m['tools']['annomod'].update(version='3.0.1'),
                     lambda m, p: m['tools']['rdm4'].update(filename='wrong'),
                     lambda m, p: m['tools']['rdm4'].update(revision='not-a-commit'),
                     lambda m, p: m['files'].pop('licenses/rdm4/LICENSE')]
        for mutate in mutations:
            with self.subTest(mutate=mutate):
                fixture(self.archive, mutate=mutate)
                with self.assertRaises(ValueError):
                    self.install()
                self.assertFalse(self.output.exists())

    def test_wrong_architecture_is_rejected(self):
        def mutate(manifest, payload):
            payload['rdm4-bin'] = executable('linux-x64')
            manifest['files']['rdm4-bin'] = fetch.sha256(payload['rdm4-bin'])
            manifest['tools']['rdm4']['sha256'] = manifest['files']['rdm4-bin']
        fixture(self.archive, mutate=mutate)
        with self.assertRaisesRegex(ValueError, 'architecture'):
            self.install()

    def test_traversal_symlink_duplicate_and_case_collisions_rejected(self):
        entries = [zipfile.ZipInfo('../outside'), zipfile.ZipInfo('/absolute'),
                   zipfile.ZipInfo('licenses\\escape'), zipfile.ZipInfo('CON'),
                   zipfile.ZipInfo('annomod'), zipfile.ZipInfo('ANNOMOD')]
        symlink = zipfile.ZipInfo('link')
        symlink.create_system = 3
        symlink.external_attr = (stat.S_IFLNK | 0o777) << 16
        entries.append(symlink)
        for entry in entries:
            with self.subTest(entry=entry.filename):
                with warnings.catch_warnings():
                    warnings.simplefilter('ignore', UserWarning)
                    fixture(self.archive, extra=(entry, b'outside'))
                with self.assertRaises(ValueError):
                    self.install()
                self.assertFalse(self.output.exists())
        self.assertFalse((self.root / 'outside').exists())

    def test_unrelated_nonempty_directory_is_preserved(self):
        fixture(self.archive)
        self.output.mkdir()
        marker = self.output / 'important.txt'
        marker.write_text('keep')
        with self.assertRaisesRegex(ValueError, 'dedicated'):
            self.install()
        self.assertEqual(marker.read_text(), 'keep')

    def test_valid_existing_install_can_be_replaced(self):
        fixture(self.archive)
        self.install()
        fixture(self.archive)
        self.install()
        self.assertTrue((self.output / 'annomod').exists())
        self.assertFalse(list(self.root.glob('.annomod-*')))

    def test_failed_publish_restores_existing_install(self):
        fixture(self.archive)
        self.install()
        original = (self.output / 'manifest.json').read_bytes()
        rename = Path.rename
        def fail_payload(path, destination):
            if path.name == 'payload':
                raise OSError('simulated publish failure')
            return rename(path, destination)
        with mock.patch.object(Path, 'rename', fail_payload):
            with self.assertRaises(OSError):
                self.install()
        self.assertEqual((self.output / 'manifest.json').read_bytes(), original)

    def test_normal_download_uses_exact_v_release_and_verifies_checksum(self):
        fixture(self.archive)
        urls = []
        def download(url, destination):
            urls.append(url)
            source = self.archive.with_name(self.archive.name + '.sha256') if url.endswith('.sha256') else self.archive
            data = source.read_bytes()
            if url.endswith('.sha256'):
                data = data.replace(b'tools.zip', b'annomod-tools-darwin-arm64.zip')
            Path(destination).write_bytes(data)
        with mock.patch.object(fetch, 'download', download):
            fetch.install('v3.0.0-alpha.1', self.output, target='darwin-arm64')
        base = 'https://github.com/jakobharder/anno-mod-loader/releases/download/v3.0.0-alpha.1/'
        self.assertEqual(urls, [base + 'annomod-tools-darwin-arm64.zip', base + 'annomod-tools-darwin-arm64.zip.sha256'])

    def test_exact_tags_and_checksums_required(self):
        for value in ('latest', '3.0.0', 'v03.0.0', 'v3.0.0-01', 'annomod-v3.0.0'):
            with self.subTest(value=value), self.assertRaises(ValueError):
                fetch.release_version(value)
        self.assertEqual(fetch.release_version('v3.0.0-alpha.1+build.001'), '3.0.0-alpha.1+build.001')
        for text in ('garbage', '0' * 64 + '  wrong.zip', '0' * 64 + '\n' + '1' * 64):
            with self.subTest(text=text), self.assertRaises(ValueError):
                fetch.checksum_value(text, 'tools.zip')


if __name__ == '__main__':
    unittest.main()
