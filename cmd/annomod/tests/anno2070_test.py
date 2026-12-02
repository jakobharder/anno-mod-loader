"""Exercise the shared xmlops8-backed Anno 2070 pipeline through annomod."""
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET
import zipfile

from rda_fixture import archive

BINARY = str(Path(sys.argv.pop(1)).resolve())
ASSETS = Path('data/config/game/assets.xml')
VANILLA = ('<AssetList><Assets><Asset><Values><Standard><GUID>10035</GUID></Standard>'
           '<Warehouse><Capacity>40</Capacity></Warehouse></Values></Asset></Assets></AssetList>')
PATCH = ('<ModOps><ModOp Type="replace" GUID="10035" Path="/Values/Warehouse/Capacity">'
         '<Capacity>80</Capacity></ModOp></ModOps>')


class Anno2070Tests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.mod = self.root / 'warehouse'
        self.target = self.root / 'original.xml'
        self.output = self.root / 'patched.xml'
        self.write(self.target, VANILLA)
        self.write(self.mod / ASSETS, PATCH)

    def write(self, path, text):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding='utf-8')

    def run_cli(self, *args, **kwargs):
        return subprocess.run([BINARY, *map(str, args)], cwd=self.root, capture_output=True,
                              text=True, timeout=30, **kwargs)

    def patch(self, *extra, target=None):
        result = self.run_cli('patch', '2070', target or self.target, self.mod / ASSETS,
                              '-m', self.mod, '-o', self.output, *extra)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return ET.parse(self.output)

    def test_missing_include_is_a_mod_diagnostic(self):
        self.write(self.mod / ASSETS, '<ModOps><Include File="missing.xml"/></ModOps>')
        result = self.run_cli('patch', '2070', self.target, self.mod / ASSETS, '-m', self.mod, '-o', self.output)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('[error]', result.stderr)
        self.assertEqual(ET.parse(self.output).findtext('.//Warehouse/Capacity'), '40')

    def test_empty_patches_are_successful_noops(self):
        for patch in ('<ModOps/>', '<ModOps><!-- empty --></ModOps>', '<ModOps><Group/></ModOps>'):
            with self.subTest(patch=patch):
                self.write(self.mod / ASSETS, patch)
                self.assertEqual(self.patch().findtext('.//Warehouse/Capacity'), '40')
                diff = self.run_cli('diff', '2070', self.target, self.mod / ASSETS, '-m', self.mod)
                self.assertEqual(diff.returncode, 0, diff.stderr)
                sections = diff.stdout.split('##annodiff##')
                self.assertEqual(len(sections), 3)
                self.assertIsNone(ET.fromstring(sections[1]).find('Asset'))
                self.assertIsNone(ET.fromstring(sections[2]).find('Asset'))

    def test_mod_diagnostics_do_not_abort_later_operations(self):
        for operation, severity in (('<ModOp Type="invalid" Path="/"/>', 'error'),
                                    ('<ModOp Remove="/Missing"/>', 'warning')):
            with self.subTest(severity=severity):
                self.write(self.mod / ASSETS, '<ModOps>' + operation + PATCH.removeprefix('<ModOps>'))
                self.assertEqual(self.patch().findtext('.//Warehouse/Capacity'), '80')
                result = self.run_cli('patch', '2070', self.target, self.mod / ASSETS, '-m', self.mod, '-s')
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn('[' + severity + ']', result.stderr)
                self.assertNotIn('annomod 2070:', result.stderr)

    def test_patch_show_diff_and_xmlops8_version(self):
        self.assertEqual(self.patch().findtext('.//Warehouse/Capacity'), '80')
        shown = self.run_cli('show', '2070', self.target, '10035')
        self.assertEqual(shown.returncode, 0, shown.stderr)
        self.assertEqual(ET.fromstring(shown.stdout).findtext('.//Capacity'), '40')
        diff = self.run_cli('diff', '2070', self.target, self.mod / ASSETS, '-m', self.mod)
        self.assertEqual(diff.returncode, 0, diff.stderr)
        sections = diff.stdout.split('##annodiff##')
        self.assertEqual(len(sections), 3)
        self.assertEqual(ET.fromstring(sections[1]).findtext('.//Capacity'), '80')
        self.assertEqual(ET.fromstring(sections[2]).findtext('.//Capacity'), '40')
        self.assertIn('Anno 2070: loader 11.3-dev, pugixml 1.15', self.run_cli('--version').stdout)

    def test_prepatch_uses_2070_paths_and_declared_modid_conditions(self):
        dependency = self.root / 'dependency'
        self.write(dependency / ASSETS, PATCH.replace('80', '60'))
        self.write(dependency / 'modinfo.json', json.dumps({'Anno': 5, 'ModID': 'declared-dependency', 'Version': '1.0.0'}))
        self.write(self.mod / 'modinfo.json', json.dumps({'Anno': 5, 'ModID': 'declared-main', 'Version': '1.0.0'}))
        self.write(self.mod / ASSETS, '<ModOps><Group Condition="#declared-dependency and #declared-main and not(#dependency) and not(#warehouse)">'
                   '<ModOp Merge="@10035/Warehouse/Capacity"><Capacity><ModValue Insert="number(.) * 2"/>'
                   '</Capacity></ModOp></Group></ModOps>')
        self.assertEqual(self.patch('--prepatch', dependency).findtext('.//Capacity'), '120')

    def test_verbose_live_analysis_reports_timings_and_errors_on_stderr(self):
        self.write(self.mod / 'modinfo.json', json.dumps({'Anno': 5, 'ModID': 'live-test', 'Version': '1.0.0'}))
        body = '<ModOps>\n<ModOp Merge="@10035/Warehouse"><Capacity>80</Capacity></ModOp>\n</ModOps>'
        self.write(self.mod / ASSETS, body)
        result = self.run_cli('patch', '2070', self.target, self.mod / ASSETS, '-m', self.mod, '-s', '-v')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, '')
        self.assertRegex(result.stderr, r'\[debug\] live-test: Time: \d+ms ModOp \(data/config/game/assets.xml:2\)')
        self.assertRegex(result.stderr, r'\[debug\] live-test: Time: \d+ms Group \(data/config/game/assets.xml:0\)')
        quiet = self.run_cli('patch', '2070', self.target, self.mod / ASSETS, '-m', self.mod, '-s')
        self.assertEqual(quiet.returncode, 0, quiet.stderr)
        self.assertNotIn('Time:', quiet.stderr)
        self.write(self.mod / ASSETS, body.replace('Merge="@10035/Warehouse"', 'Type="invalid" Path="/"'))
        invalid = self.run_cli('patch', '2070', self.target, self.mod / ASSETS, '-m', self.mod, '-s', '-v')
        self.assertEqual(invalid.returncode, 0, invalid.stderr)
        self.assertRegex(invalid.stderr, r'\[error\] live-test: Unknown ModOp invalid \(data/config/game/assets.xml:2\)')

    def test_diagnostics_use_declared_modid_for_include_errors(self):
        self.write(self.mod / 'modinfo.json', json.dumps({'Anno': 5, 'ModID': 'declared-main', 'Version': '1.0.0'}))
        self.write(self.mod / ASSETS, '<ModOps><Include File="/helper.include.xml"/></ModOps>')
        self.write(self.mod / 'helper.include.xml', '<ModOps><ModOp Remove="/Missing"/></ModOps>')
        result = self.run_cli('patch', '2070', self.target, self.mod / ASSETS, '-m', self.mod, '-o', self.output)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('declared-main: No matching node', result.stderr)
        self.assertNotIn('warehouse: No matching node', result.stderr)

    def test_stdin_main_and_included_patch(self):
        result = self.run_cli('patch', '2070', self.target, self.mod / ASSETS, '-m', self.mod,
                              '-o', self.output, '--stdin', input=PATCH.replace('80', '90'))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(ET.parse(self.output).findtext('.//Capacity'), '90')
        self.write(self.mod / ASSETS, '<ModOps><Include File="/unsaved.include.xml"/></ModOps>')
        result = self.run_cli('patch', '2070', self.target, self.mod / ASSETS, '-m', self.mod,
                              '-o', self.output, '--stdin-path', 'unsaved.include.xml', input=PATCH)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(ET.parse(self.output).findtext('.//Capacity'), '80')

    def test_patch_from_legacy_rda_and_game_install_with_empty_patch_block(self):
        game = self.root / 'game'
        archive(game / 'maindata/data0.rda', {ASSETS.as_posix(): VANILLA.encode()}, flags=1, legacy=True)
        header = bytearray(1048)
        magic = 'Resource File V2.0'.encode('utf-16le')
        header[:len(magic)] = magic
        header[-4:] = struct.pack('<I', len(header))
        (game / 'maindata/patch9.rda').write_bytes(header + struct.pack('<5I', 1, 0, 0, 0, 0xffffffff))
        self.assertEqual(self.patch('--source', game, target=ASSETS).findtext('.//Capacity'), '80')
        self.assertEqual(self.patch('--source', game / 'maindata/data0.rda', target=ASSETS).findtext('.//Capacity'), '80')

    def test_addon_archives_and_extracted_files_are_visible(self):
        game = self.root / 'game'
        archive(game / 'maindata/data0.rda', {ASSETS.as_posix(): VANILLA.encode()}, legacy=True)
        addon = 'addondata/config/game/assets.xml'
        archive(game / 'addondata/addon0.rda', {addon: VANILLA.encode()}, legacy=True)
        (game / 'maindata/Checksums.RDA').write_bytes(b'not an archive')
        (game / 'addondata/Addon_Checksums.RDA').write_bytes(b'not an archive')
        self.assertEqual(self.patch('--source', game, target=addon).findtext('.//Capacity'), '80')
        extracted = self.root / 'extracted'
        self.write(extracted / 'addondata/config/game/Assets.xml', VANILLA)
        self.assertEqual(self.patch('--source', extracted, target=addon.upper()).findtext('.//Capacity'), '80')
        listed = self.run_cli('list', '--source', extracted, '--json')
        self.assertEqual(listed.returncode, 0, listed.stderr)
        self.assertEqual(len(json.loads(listed.stdout)), 1)

    def test_failed_patch_keeps_previous_output(self):
        self.write(self.output, 'previous output')
        result = self.run_cli('patch', '2070', self.root / 'missing.xml', self.mod / ASSETS, '-m', self.mod, '-o', self.output)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.output.read_text(), 'previous output')

    def test_multiple_include_roots_are_not_silently_ignored(self):
        other = self.root / 'other'
        other.mkdir()
        result = self.run_cli('patch', '2070', self.target, self.mod / ASSETS,
                              '-m', self.mod, '-m', other, '-o', self.output)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('one --mod', result.stderr)
        self.assertFalse(self.output.exists())

    def test_utf16_target_preserves_encoding(self):
        self.target.write_bytes(('<?xml version="1.0" encoding="utf-16"?>' + VANILLA).encode('utf-16'))
        self.patch()
        self.assertEqual(self.output.read_bytes()[:2], self.target.read_bytes()[:2])

    def test_metadata_indexing_is_not_advertised(self):
        capabilities = json.loads(self.run_cli('--capabilities').stdout)
        self.assertNotIn('index', capabilities['games']['2070']['commands'])
        result = self.run_cli('index', '2070', '--source', self.root, '-o', '-')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('not available', result.stderr)

    def test_build_2070_packages_include_runtime_modinfo_and_copy_addon_data(self):
        for index, game in enumerate(({'Anno': 5}, {'Anno': '2070'}, {'Anno': 5, 'Game': 8})):
            with self.subTest(game=game):
                self.write(self.mod / 'modinfo.json', json.dumps({**game, 'ModID': 'warehouse',
                           'ModName': {'English': 'Warehouse example'}, 'Version': '1.0.0',
                           'Development': {'Dependencies': []}}))
                self.write(self.mod / 'addondata/example.cfg', '<Config/>')
                self.write(self.mod / 'tests/warehouse-input.xml', VANILLA)
                self.write(self.mod / 'tests/warehouse-expectation.xml', VANILLA.replace('40', '80'))
                output = self.root / ('built-' + str(index))
                result = self.run_cli('build', self.mod, '-o', output)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertTrue((output / 'warehouse' / ASSETS).is_file())
                self.assertEqual((output / 'warehouse/addondata/example.cfg').read_text(), '<Config/>')
                metadata = json.loads((output / 'warehouse/modinfo.json').read_text())
                self.assertNotIn('Game', metadata)
                self.assertEqual(metadata['Anno'], 5)
                self.assertEqual(metadata['ModID'], 'warehouse')
                self.assertNotIn('Development', metadata)
                self.assertIn('Test warehouse-input.xml OK', result.stdout)

    def test_build_rejects_dependency_metadata_unsupported_by_runtime(self):
        self.write(self.mod / 'modinfo.json', json.dumps({'Anno': 5, 'ModID': 'warehouse', 'Version': '1.0.0', 'ModDependencies': ['other']}))
        result = self.run_cli('build', self.mod, '-o', self.root / 'built')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('dependency ordering', result.stderr)

    def test_build_zip_has_a_runtime_package_root_with_anno5_modinfo(self):
        self.write(self.mod / 'modinfo.json', json.dumps({'Anno': 5, 'ModID': 'warehouse', 'Version': '1.0.0'}))
        self.write(self.mod / 'README.md', '## 1.0.0\n\nWarehouse capacity.\n')
        output = self.root / 'packages'
        result = self.run_cli('build', self.mod, '-o', output, '--package', '{id}-{version}.zip')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        with zipfile.ZipFile(output / 'warehouse-1.0.0.zip') as package:
            self.assertIn('warehouse/' + ASSETS.as_posix(), package.namelist())
            self.assertEqual(json.loads(package.read('warehouse/modinfo.json'))['Anno'], 5)

    def test_build_rejects_missing_or_invalid_mandatory_2070_metadata(self):
        valid = {'Anno': 5, 'ModID': 'warehouse', 'Version': '1.0.0'}
        cases = []
        for field, value in [('ModID', None), ('ModID', ''), ('ModID', 42),
                             ('Version', None), ('Version', '1.0'), ('Version', 1)]:
            metadata = {**valid, field: value}
            if value is None:
                del metadata[field]
            cases.append(metadata)
        cases.append({'Game': 5, 'ModID': 'warehouse', 'Version': '1.0.0'})
        for metadata in cases:
            with self.subTest(metadata=metadata):
                self.write(self.mod / 'modinfo.json', json.dumps(metadata))
                result = self.run_cli('build', self.mod, '-o', self.root / 'built')
                self.assertNotEqual(result.returncode, 0)



if __name__ == '__main__':
    unittest.main()
