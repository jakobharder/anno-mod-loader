"""Data-free build checks, including current registry use and publication safety."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

BINARY = str(Path(sys.argv.pop(1)).resolve())
CURL_FIXTURE = Path(sys.argv.pop(1)).resolve()


class BuildCheckTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix='annomod build checks ')
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()
        self.source = self.root / 'mod'
        self.output = self.root / 'out'
        self.target = self.output / '[Test] Example'
        self.registry = self.root / 'registry'
        self.registry.mkdir()
        self.bin = self.root / 'bin'
        self.bin.mkdir()
        shutil.copy2(CURL_FIXTURE, self.bin / ('curl.exe' if os.name == 'nt' else 'curl'))
        if os.name == 'nt':
            shutil.copy2(CURL_FIXTURE, self.root / 'curl.exe')
        self.env = {**os.environ, 'PATH': str(self.bin) + os.pathsep + os.environ.get('PATH', ''),
                    'ANNOMOD_TEST_REGISTRY': str(self.registry)}
        for game in ('1800', '117'):
            data = json.loads((Path(__file__).resolve().parents[1] / 'check_data' / (game + '.json')).read_text())
            text = 'Safe: **{} - {}**\n| User | Start ID | End ID |\n| --- | ---: | ---: |\n'.format(data['safe']['start'], data['safe']['end'])
            text += ''.join('| {name} | {start} | {end} |\n'.format(**row) for row in data['ranges'])
            (self.registry / (game + '.md')).write_text(text)
        self.mod()

    def write(self, relative, text, source=None):
        path = (source or self.source) / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
        return path

    def mod(self, source=None, **extra):
        info = {'Anno': 7, 'ModID': 'example', 'Version': '1.0.0',
                'Category': {'English': 'Test'}, 'ModName': {'English': 'Example'},
                'converter': [{'action': 'static', 'pattern': 'data/**/*'}, {'action': 'modinfo'}]}
        info.update(extra)
        if info['Anno'] == 8:
            info.setdefault('Difficulty', 'unchanged')
        self.write('README.md', '## 1.0.0\nRelease notes.\n', source)
        self.write('modinfo.json', json.dumps(info), source)
        return info

    def asset(self, guid, declaration=''):
        return self.write('data/assets.xml', '<ModOps><ModOp Type="add" Path="/Assets"><Asset>' + declaration + '<Values><Standard><GUID>' + str(guid) + '</GUID></Standard></Values></Asset></ModOp></ModOps>')

    def build(self, *args, inputs=None, succeeds=True):
        result = subprocess.run([BINARY, 'build', *map(str, inputs or [self.source]), '--output', str(self.output), *map(str, args)],
                                cwd=self.root, env=self.env, capture_output=True, text=True, timeout=60)
        if succeeds:
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        else:
            self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        return result

    def requests(self):
        path = self.registry / 'requests'
        return path.read_text().splitlines() if path.exists() else []

    def test_build_checks_generated_metadata_without_game_data(self):
        self.write('data/file.txt', 'content')
        self.build()
        info = json.loads((self.target / 'modinfo.json').read_text())
        self.assertNotIn('converter', info)
        self.assertFalse((self.source / '.vanilla').exists())
        self.assertEqual(self.requests(), [])

    def test_documented_117_fields_build_without_schema_warnings(self):
        self.mod(Anno=8, Dependencies={'Incompatible': ['other-mod']},
                 Category={'English': 'Test', 'ChineseSimplified': '测试', 'ChineseTraditional': '測試', 'Brazilian': 'Teste'})
        result = self.build()
        self.assertNotIn('[warning]', result.stderr)
        self.assertNotIn('metadata-invalid', result.stderr)

    def test_invalid_modinfo_prevents_publication(self):
        self.mod(Version="invalid")
        result = self.build(succeeds=False)
        self.assertIn('metadata-invalid:', result.stderr)
        self.assertFalse(self.target.exists())

    def test_default_nested_mods_are_checked_before_parent_publication(self):
        info = self.mod()
        info.pop('converter')
        self.write('modinfo.json', json.dumps(info))
        child = self.source / 'nested'
        self.mod(source=child, ModID='child', Version='invalid')
        result = self.build(succeeds=False)
        self.assertIn('metadata-invalid:', result.stderr)
        self.assertIn('nested', result.stderr)
        self.assertFalse(self.target.exists())

    def test_unknown_metadata_properties_warn_and_build_still_checks_assets(self):
        self.mod(UnknownProperty=True)
        result = self.build()
        self.assertIn('Unknown modinfo property "UnknownProperty".', result.stderr)
        self.assertIn('[warning]', result.stderr)
        self.asset(1337473000, '<Template>Text</Template>')
        result = self.build(succeeds=False)
        self.assertIn('Set CreatorName in modinfo when adding assets.', result.stderr)

    def test_shared_pools_creator_exception_does_not_skip_other_checks(self):
        self.mod(ModID='shared-pools-and-definitions')
        self.asset(1337473000, '<Template>Text</Template>')
        self.build()
        self.asset(2001000000, '<Template>Text</Template>')
        result = self.build(succeeds=False)
        self.assertNotIn('Missing CreatorName', result.stderr)
        self.assertIn('Do not publish personal-use GUID', result.stderr)

    def test_missing_generated_modinfo_fails_and_no_checks_allows_it(self):
        self.mod(converter=[{'action': 'static', 'pattern': 'data/**/*'}])
        self.write('data/file.txt', 'content')
        result = self.build(succeeds=False)
        self.assertIn('Build output requires modinfo.json or modinfo.jsonc.', result.stderr)
        self.assertFalse(self.target.exists())
        self.build('--no-checks')
        self.assertTrue((self.target / 'data/file.txt').exists())

    def test_creator_name_is_checked_with_and_without_guidranges(self):
        self.asset(1337473000, '<Template>Text</Template>')
        for flags in ((), ('--no-guidranges',)):
            with self.subTest(flags=flags):
                result = self.build(*flags, succeeds=False)
                self.assertIn('Set CreatorName in modinfo when adding assets.', result.stderr)
                self.assertFalse(self.target.exists())
        self.build('--no-checks')
        self.assertTrue(self.target.exists())
        self.assertEqual(self.requests(), [])

    def test_personal_guid_is_checked_but_references_are_not(self):
        self.asset(2001000000)
        result = self.build(succeeds=False)
        self.assertIn('Do not publish personal-use GUID', result.stderr)
        self.assertFalse(self.target.exists())
        self.write('data/assets.xml', '<ModOps><ModOp Type="add" Path="/Assets"><Asset><BaseAssetGUID>2001000000</BaseAssetGUID></Asset></ModOp></ModOps>')
        self.build()
        self.assertEqual(self.requests(), [])

    def test_no_guidranges_uses_snapshot_and_keeps_personal_guid_checks(self):
        self.mod(GuidRanges=['Unknown Reservation'])
        self.build('--no-guidranges')
        self.asset(2001000000)
        self.build('--no-guidranges', succeeds=False)
        self.assertEqual(self.requests(), [])

    def test_offline_build_checks_known_reservations_and_declaration_syntax(self):
        for ranges in ([{'1337473000': 'Someone Else'}], [{'20-10': 'Unknown Reservation'}], 'not-an-array'):
            with self.subTest(ranges=ranges):
                self.mod(Anno=8, GuidRanges=ranges)
                self.build('--no-guidranges', succeeds=False)
        self.mod(Anno=8, GuidRanges=['New Creator', {'3000000000': 'New Creator'}, {'1337473000': 'dennish2602'}])
        self.build('--no-guidranges')
        self.assertEqual(self.requests(), [])

    def test_dlc_warnings_do_not_block_build(self):
        self.mod(DLCDependencies=[{'DLC': 'HighLife', 'Dependant': 'Required'}, 'Docklands'])
        result = self.build()
        self.assertIn('[warning]', result.stderr)
        self.assertIn('metadata-dlc:', result.stderr)

    def test_no_checks_skips_all_added_quality_checks_and_downloads(self):
        self.mod(UnknownProperty=True, GuidRanges=['Unknown Reservation'])
        self.asset(2001000000, '<Template>Text</Template>')
        self.build('--no-checks')
        self.assertEqual(self.requests(), [])

    def test_valid_named_and_subset_reservations_use_current_registry(self):
        self.mod(Anno=8, GuidRanges=['dennish2602', {'1337473000-1337473001': 'dennish2602'}])
        self.build()
        self.assertEqual(len(self.requests()), 1)
        self.assertIn('/117/guids.md', self.requests()[0])

    def test_unknown_reservation_and_invalid_subset_fail(self):
        for ranges in (['Not Registered'], [{'1337473000-1337475000': 'dennish2602'}], [{'20-10': 'dennish2602'}]):
            with self.subTest(ranges=ranges):
                self.mod(Anno=8, GuidRanges=ranges)
                result = self.build(succeeds=False)
                self.assertIn('guid-declaration:', result.stderr)
                self.assertFalse(self.target.exists())

    def test_registry_is_downloaded_once_per_game_for_multiple_mods(self):
        self.mod(GuidRanges=['Jakob'])
        other = self.root / 'other'
        self.mod(source=other, ModID='other', ModName={'English': 'Other'}, GuidRanges=['Jakob'])
        self.build(inputs=[self.source, other])
        self.assertEqual(len(self.requests()), 1)

    def test_registry_download_failure_has_no_snapshot_fallback(self):
        self.mod(GuidRanges=['Jakob'])
        (self.registry / '1800.md').unlink()
        result = self.build(succeeds=False)
        self.assertIn('GUID registry download failed', result.stderr)
        self.assertFalse(self.target.exists())
        self.assertEqual(len(self.requests()), 1)

    def test_cached_build_rechecks_registry_and_preserves_output_and_zip(self):
        self.mod(GuidRanges=['Jakob'])
        self.write('data/file.txt', 'original')
        self.build('--package', '{id}.zip')
        archive = self.output / 'example.zip'
        before = hashlib.sha256(archive.read_bytes()).hexdigest()
        registry = self.registry / '1800.md'
        registry.write_text('\n'.join(line for line in registry.read_text().splitlines() if '| Jakob ' not in line) + '\n')
        result = self.build('--package', '{id}.zip', succeeds=False)
        self.assertIn('guid-declaration:', result.stderr)
        self.assertNotIn('no update required', result.stdout)
        self.assertEqual((self.target / 'data/file.txt').read_text(), 'original')
        self.assertEqual(hashlib.sha256(archive.read_bytes()).hexdigest(), before)
        self.assertEqual(len(self.requests()), 2)

    def test_new_validation_failure_preserves_previous_deployment_and_zip(self):
        self.write('data/file.txt', 'original')
        self.build('--package', '{id}.zip')
        archive = self.output / 'example.zip'
        before = archive.read_bytes()
        self.write('data/file.txt', 'changed')
        self.asset(2001000000)
        self.build('--package', '{id}.zip', succeeds=False)
        self.assertEqual((self.target / 'data/file.txt').read_text(), 'original')
        self.assertEqual(archive.read_bytes(), before)
        self.assertFalse((self.target / 'data/assets.xml').exists())

    def test_output_cached_with_no_checks_is_revalidated_by_default(self):
        self.asset(1337473000, '<Template>Text</Template>')
        self.build('--no-checks')
        result = self.build(succeeds=False)
        self.assertIn('Set CreatorName in modinfo when adding assets.', result.stderr)
        self.assertNotIn('no update required', result.stdout)

    def test_bundled_mod_uses_its_own_creator_name(self):
        child = self.root / 'child'
        self.mod(source=child, ModID='child', ModName={'English': 'Child'})
        self.write('data/assets.xml', '<Asset><Template>Text</Template><Values><Standard><GUID>1337473000</GUID></Standard></Values></Asset>', child)
        self.mod(CreatorName='Main Creator', Development={'Bundle': ['../child']})
        result = self.build(succeeds=False)
        self.assertIn('Set CreatorName in modinfo when adding assets.', result.stderr)
        self.assertIn('child', result.stderr)
        self.assertFalse(self.target.exists())

    def test_cached_validation_ignores_unowned_deployment_files(self):
        self.write('data/file.txt', 'generated')
        self.build('--package', '{id}.zip')
        foreign = self.target / 'user-backup'
        self.write('modinfo.json', '{"UnknownProperty": true}', foreign)
        self.write('data/assets.xml', '<Asset><Values><Standard><GUID>2001000000</GUID></Standard></Values></Asset>', foreign)
        result = self.build('--package', '{id}.zip')
        self.assertIn('no update required', result.stdout)
        self.assertTrue((foreign / 'modinfo.json').exists())

    def test_no_checks_keeps_build_safety_validation(self):
        self.mod(ModID='../unsafe')
        self.build('--no-checks', succeeds=False)
        self.assertFalse(self.target.exists())

    def test_asset_declarations_in_non_xml_include_helpers_are_checked(self):
        self.write('data/assets.xml', '<ModOps><Include File="helper.txt"/></ModOps>')
        self.write('data/helper.txt', '<ModOps><Asset><BaseAssetGUID>42</BaseAssetGUID><Values><Standard><GUID>1337473000</GUID></Standard></Values></Asset></ModOps>')
        result = self.build(succeeds=False)
        self.assertIn('Set CreatorName in modinfo when adding assets.', result.stderr)
        self.assertNotIn('helper.txt', result.stderr)

    def test_content_errors_remain_outside_the_added_build_error_checks(self):
        self.write('data/assets.xml', '<malformed')
        self.build()

    def test_117_ui_option_groups_do_not_require_defaults(self):
        self.mod(Anno=8, Options={'heading': {'type': 'group', 'label': 'Storage'},
                                 'amount': {'group': 'heading', 'default': '7'}})
        self.build()

    def test_minimal_2070_metadata_remains_supported(self):
        info = {'Anno': 5, 'ModID': 'legacy-mod', 'Version': '1.0.0'}
        self.write('modinfo.json', json.dumps(info))
        self.write('data/file.txt', 'content')
        self.build()
        self.assertTrue((self.output / 'legacy-mod/modinfo.json').exists())


if __name__ == '__main__':
    unittest.main()
