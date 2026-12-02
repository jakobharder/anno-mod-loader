import hashlib
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest import mock
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import package_runtime


class PackageTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.binary = self.root / 'version.dll'
        content = bytearray(88)
        content[:2] = b'MZ'
        struct.pack_into('<I', content, 60, 64)
        content[64:68] = b'PE\0\0'
        struct.pack_into('<H', content, 68, 0x8664)
        struct.pack_into('<H', content, 86, 0x2000)
        self.binary.write_bytes(content)
        self.output = self.root / 'dist/runtime.zip'
        for name in ['cmd/loader2070/LICENSE', 'LICENSE',
                     'third_party/pugixml/LICENSE.md', 'third_party/json/LICENSE.MIT', 'minhook.txt']:
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(name)
        patcher = mock.patch.object(package_runtime, 'ROOT', self.root)
        patcher.start(); self.addCleanup(patcher.stop)
        patcher = mock.patch.object(package_runtime.subprocess, 'check_output', return_value='local-commit\n')
        patcher.start(); self.addCleanup(patcher.stop)

    def package(self):
        return package_runtime.package(self.binary, self.output, self.root / 'minhook.txt')

    def test_includes_runtime_all_licenses_provenance_and_checksum(self):
        self.package()
        with zipfile.ZipFile(self.output) as archive:
            self.assertEqual(archive.read('version.dll'), self.binary.read_bytes())
            self.assertEqual(archive.read('licenses/minhook.txt'), b'minhook.txt')
            self.assertEqual(archive.read('licenses/json.txt'), b'third_party/json/LICENSE.MIT')
            self.assertEqual(archive.read('LICENSE'), b'cmd/loader2070/LICENSE')
            self.assertEqual(json.loads(archive.read('provenance.json'))['xmlEngine'], 'xmlops8')
            self.assertNotIn('annomod.exe', archive.namelist())
            self.assertFalse(any(Path(name).name.lower().startswith('readme') for name in archive.namelist()))
        self.assertEqual(self.output.with_name('runtime.zip.sha256').read_text(),
                         hashlib.sha256(self.output.read_bytes()).hexdigest() + '  runtime.zip\n')

    def test_invalid_binary_and_missing_license_preserve_previous_package(self):
        self.output.parent.mkdir()
        self.output.write_bytes(b'previous')
        (self.root / 'minhook.txt').unlink()
        with self.assertRaises(FileNotFoundError): self.package()
        self.assertEqual(self.output.read_bytes(), b'previous')
        self.binary.write_bytes(b'not a DLL')
        with self.assertRaises(ValueError): self.package()
        self.assertEqual(self.output.read_bytes(), b'previous')


if __name__ == '__main__': unittest.main()
