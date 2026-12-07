"""Read-only mod checking through the public CLI, with real patch engines and archives."""
import hashlib
import json
import os
import shutil
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from rda_fixture import archive

BINARY = str(Path(sys.argv.pop(1)).resolve())
CURL_FIXTURE = Path(sys.argv.pop(1)).resolve()
PATHS = {'1800': 'data/config/export/main/asset/assets.xml',
         '117': 'data/base/config/export/assets.xml', '2070': 'data/config/game/assets.xml'}
VANILLA = '<Assets><Asset><Values><Standard><GUID>42</GUID><Name>Original</Name></Standard></Values></Asset></Assets>'
PATCH = '<ModOps><ModOp Type="replace" GUID="42" Path="/Values/Standard/Name"><Name>Changed</Name></ModOp></ModOps>'


class CheckTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.mod = self.root / 'mod'
        self.source = self.root / 'source'
        self.registry = self.root / 'registry'
        self.registry.mkdir()
        self.bin = self.root / 'bin'
        self.bin.mkdir()
        shutil.copy2(CURL_FIXTURE, self.bin / ('curl.exe' if os.name == 'nt' else 'curl'))
        if os.name == 'nt':
            # CreateProcess searches the working directory before system32's curl.
            shutil.copy2(CURL_FIXTURE, self.root / 'curl.exe')
        self.env = {**os.environ, 'PATH': str(self.bin) + os.pathsep + os.environ.get('PATH', ''),
                    'ANNOMOD_TEST_REGISTRY': str(self.registry)}
        for game in ('1800', '117'):
            data = json.loads((Path(__file__).resolve().parents[1] / 'check_data' / (game + '.json')).read_text())
            # Include a registered legacy interval outside the signed 32-bit range.
            data['ranges'].append({'name': 'Legacy', 'start': 3000000000, 'end': 3000000099})
            data['ranges'].append({'name': 'Legacy', 'start': -100, 'end': -1})
            text = '# GUID ranges\nSafe: **{} - {}**.\n| User | Start ID | End ID |\n| --- | ---: | ---: |\n'.format(data['safe']['start'], data['safe']['end'])
            text += ''.join('| {name} | {start} | {end} |\n'.format(**row) for row in data['ranges'])
            (self.registry / (game + '.md')).write_text(text)
        self.configure()

    def write(self, file, text):
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(text, encoding='utf-8')

    def configure(self, game='117', **extra):
        self.game = game
        self.info = {'Anno': {'117': 8, '1800': 7, '2070': 5}[game], 'ModID': 'quality-test',
                     'Version': '1.0.0', 'Category': {'English': 'Test'}, 'ModName': {'English': 'Test'}}
        if game == '117': self.info['Difficulty'] = 'unchanged'
        self.info.update(extra)
        self.metadata()
        self.patch = self.mod / PATHS[game]
        self.write(self.patch, PATCH)
        self.write(self.source / PATHS[game], VANILLA)

    def metadata(self):
        self.write(self.mod / 'modinfo.json', json.dumps(self.info))

    def check(self, *args, source=True):
        command = [BINARY, 'check', str(self.mod), '--json']
        if source: command += ['--rda', str(self.source)]
        result = subprocess.run([*command, *map(str, args)], cwd=self.root, capture_output=True, text=True, encoding='utf-8', timeout=30, env=self.env)
        self.assertEqual(result.stderr, '', result.stderr)
        report = json.loads(result.stdout)
        self.assertEqual(report['formatVersion'], 1)
        return result.returncode, report

    def codes(self, report):
        return {item['code'] for item in report['diagnostics']}

    def snapshot(self):
        return {str(p.relative_to(self.root)): hashlib.sha256(p.read_bytes()).hexdigest()
                for p in self.root.rglob('*') if p.is_file() and p.name != 'requests'}

    def test_all_games_apply_in_memory_and_write_no_files(self):
        for game in PATHS:
            with self.subTest(game=game):
                self.configure(game)
                # Remove the other games' test files between configurations.
                for other, path in PATHS.items():
                    if other != game: (self.mod / path).unlink(missing_ok=True)
                before = self.snapshot()
                status, report = self.check()
                self.assertEqual(status, 0, report)
                self.assertEqual(report['summary']['checked'], 1)
                self.assertEqual(report['summary']['errors'], 0)
                self.assertEqual(before, self.snapshot())
                if game != '2070': self.assertTrue(report['summary']['complete'])

    def test_static_only_reports_skipped_coverage(self):
        status, report = self.check(source=False)
        self.assertEqual(status, 0)
        self.assertEqual(report['summary']['checked'], 0)
        self.assertFalse(report['summary']['complete'])
        self.assertIn('patch-skipped', self.codes(report))

    def test_include_cycle_points_at_triggering_include(self):
        helper = self.patch.parent / 'cycle.include.xml'
        self.write(self.patch, '<ModOps>\n<Include File="cycle.include.xml"/>\n</ModOps>')
        self.write(helper, '<ModOps>\n\n<Include File="assets.xml"/>\n</ModOps>')
        status, report = self.check('--no-guidranges', source=False)
        findings = [d for d in report['diagnostics'] if d['code'] == 'include-cycle']
        self.assertEqual(len(findings), 1, report)
        self.assertEqual(findings[0]['file'], helper.resolve().as_posix())
        self.assertEqual(findings[0]['line'], 3)
        self.assertIn('cycle', findings[0]['message'])

    def test_guid_ownership_message_names_owner_and_keeps_reservation_evidence(self):
        self.info['CreatorName'] = 'Different Creator'
        self.metadata()
        self.write(self.patch, '<ModOps>\n<Asset><Values><Standard>\n<GUID>1337473000</GUID>\n</Standard></Values></Asset></ModOps>')
        status, report = self.check('--no-guidranges', source=False)
        finding = next(d for d in report['diagnostics'] if d['code'] == 'guid-ownership')
        self.assertEqual(finding['line'], 3)
        self.assertIn('1337473000', finding['message'])
        self.assertIn('dennish2602', finding['message'])
        self.assertIn('Different Creator', finding['message'])
        self.assertEqual(finding['reservations'][0]['owner'], 'dennish2602')
        self.assertEqual(finding['guid'], 1337473000)

    def test_invalid_identity_and_version_are_not_reported_twice(self):
        for game, extra in [('117', {'ModID': ''}), ('117', {'ModID': None}),
                            ('2070', {'Version': 'invalid'}), ('2070', {'Version': '1.0'})]:
            with self.subTest(game=game, extra=extra):
                self.configure(game, **extra)
                status, report = self.check('--no-guidranges', source=False)
                findings = [d for d in report['diagnostics'] if d['code'] == 'metadata-invalid']
                self.assertEqual(len(findings), 1, findings)

    def test_actionable_text_is_one_line_and_keeps_json_evidence(self):
        self.info.update({'Version': 'invalid', 'GameSetup': {'Campaign': 'yes'}, 'CreatorName': 'Khayi'})
        text = json.dumps(self.info, indent=2)
        self.write(self.mod / 'modinfo.json', text)
        self.write(self.mod / 'data/Bad Path.txt', 'content')
        status, report = self.check('--no-guidranges', source=False)
        self.assertEqual(status, 1, report)
        errors = [d for d in report['diagnostics'] if d['code'] == 'metadata-invalid']
        self.assertEqual(len(errors), 2, errors)
        for name, value in [('Version', 'invalid'), ('Campaign', 'yes')]:
            d = next(d for d in errors if name in d['message'])
            self.assertEqual(d['line'], next(i for i, line in enumerate(text.splitlines(), 1) if '"' + name + '"' in line))
            self.assertIn(value, d['message'])
            self.assertIn(name, d['details'])
        result = subprocess.run([BINARY, 'check', str(self.mod), '--no-guidranges'],
                                cwd=self.root, capture_output=True, text=True, env=self.env)
        self.assertEqual(result.stdout, '')
        # Exactly one physical line for each issue, plus the final summary.
        self.assertEqual(len(result.stderr.splitlines()), len(report['diagnostics']) + 1, result.stderr)
        self.assertNotIn('$/', result.stderr)
        self.assertNotIn('Invalid modinfo:\n', result.stderr)

    def test_missing_nested_property_and_unterminated_comment_use_source_lines(self):
        self.info['ModName'] = {'German': 'Test'}
        self.write(self.mod / 'modinfo.json', json.dumps(self.info, indent=2))
        status, report = self.check('--no-guidranges', source=False)
        findings = [d for d in report['diagnostics'] if d['code'] == 'metadata-invalid']
        self.assertTrue(findings, report)
        self.assertTrue(all(d['line'] > 1 for d in findings), findings)
        self.assertTrue(any('missing required property' in d['message'] for d in findings))
        self.write(self.mod / 'modinfo.json', '{\n "CreatorContact": "/* decoy",\n // /* another decoy\n /* unclosed comment')
        status, report = self.check('--no-guidranges', source=False)
        finding = next(d for d in report['diagnostics'] if d['code'] == 'metadata-invalid')
        self.assertEqual(finding['line'], 4)
        self.assertIn('Unterminated JSONC comment', finding['message'])
        self.assertIn('Unterminated JSONC comment', finding['details'])

    def test_metadata_duplicate_and_parse_errors_use_actual_lines(self):
        self.write(self.mod / 'modinfo.json', json.dumps(self.info, indent=2)[:-1] + ',\n"Version": "1.0.0"\n}')
        status, report = self.check('--no-guidranges', source=False)
        d = next(d for d in report['diagnostics'] if d.get('metadataCode') == 'metadata-duplicate-key')
        self.assertEqual(d['line'], len((self.mod / 'modinfo.json').read_text().splitlines()) - 1)
        self.assertIn('Version', d['message'])
        self.write(self.mod / 'modinfo.json', '{\n "Anno": 8,\n "Version": }')
        status, report = self.check('--no-guidranges', source=False)
        d = next(d for d in report['diagnostics'] if d.get('metadataCode') == 'metadata-json')
        self.assertEqual(d['line'], 3)
        self.assertIn('Malformed modinfo JSON', d['message'])
        self.assertIn('parse_error', d['details'])

    def test_engine_diagnostics_locate_included_source_for_both_engines(self):
        for game in ['1800', '117']:
            with self.subTest(game=game):
                shutil.rmtree(self.mod)
                shutil.rmtree(self.source)
                self.configure(game)
                included = self.patch.parent / 'with (parentheses).include.xml'
                self.write(self.patch, '<ModOps>\n<Include File="with (parentheses).include.xml"/>\n</ModOps>')
                self.write(included, '<ModOps>\n\n<ModOp Type="invalid" Path="/"/>\n<ModOp Type="remove" GUID="999"/>\n</ModOps>')
                status, report = self.check('--no-guidranges')
                diagnostics = [d for d in report['diagnostics'] if d['code'] == 'patch-diagnostic']
                self.assertTrue(diagnostics, report)
                self.assertTrue(all(d['file'] == included.resolve().as_posix() for d in diagnostics), diagnostics)
                self.assertEqual({d['line'] for d in diagnostics}, {3, 4})
                self.assertTrue(all('with (parentheses)' not in d['message'] for d in diagnostics))
                self.assertTrue(all('with (parentheses)' in d['details'] for d in diagnostics))

    def test_assets_shorthand_matches_each_engine(self):
        for game in ['117', '2070', '1800']:
            with self.subTest(game=game):
                self.configure(game, CreatorName='dennish2602')
                if game == '117':
                    self.write(self.source / PATHS[game], '<AssetList><Groups><Group><Assets/></Group></Groups></AssetList>')
                self.write(self.patch, '<ModOps><Assets><Asset><Template>Text</Template><Values><Standard><GUID>1337473000</GUID><Name>Test</Name></Standard></Values></Asset></Assets></ModOps>')
                status, report = self.check('--no-guidranges', source=game == '117')
                self.assertEqual('modop-element' in self.codes(report), game == '1800', report)
                if game == '117':
                    self.assertEqual(status, 0, report)
                    self.assertEqual(report['summary']['warnings'], 0, report)
                    self.assertEqual(report['summary']['checked'], 1, report)

    def test_engine_errors_and_warnings_are_structured(self):
        self.write(self.patch, '<ModOps><ModOp Type="invalid" Path="/"/><ModOp Type="remove" GUID="999"/></ModOps>')
        status, report = self.check()
        self.assertEqual(status, 0, report)
        diagnostics = [d for d in report['diagnostics'] if d['code'] == 'patch-diagnostic']
        self.assertTrue(all(d['severity'] == 'warning' for d in diagnostics), report)
        self.assertTrue(any(d['severity'] == 'warning' for d in diagnostics), report)
        self.assertTrue(any('invalid' in d['message'] for d in diagnostics), diagnostics)
        self.assertTrue(any('No matching node' in d['message'] for d in diagnostics), diagnostics)
        self.assertTrue(all('details' in d for d in diagnostics))
        self.assertEqual(report['summary']['checked'], 1)

    def test_each_patch_and_missing_targets_are_checked(self):
        self.write(self.mod / 'data/missing.xml', PATCH)
        status, report = self.check()
        self.assertEqual(status, 0)
        self.assertEqual(report['summary']['patches'], 2)
        self.assertIn('patch-skipped', self.codes(report))

    def test_metadata_schema_checks_nested_fields_and_unknown_properties(self):
        self.info.update({'ModID': 'Invalid ID', 'Version': 'no', 'Unknown': True,
                          'GameSetup': {'Campaign': 'yes'}, 'Options': {'cost': {'default': 2}},
                          'Scripts': {'Modules': ['UPPER.LUA']}})
        self.metadata()
        status, report = self.check()
        self.assertEqual(status, 1)
        messages = '\n'.join(d.get('details', d['message']) for d in report['diagnostics'])
        for value in ('ModID', 'Version', 'Unknown', 'Campaign', 'default', 'Modules'):
            self.assertIn(value, messages)

    def test_unknown_metadata_properties_warn_without_disabling_checks(self):
        self.info.update({'Extra': True, 'Dependencies': {'Unrecognized': ['other-mod']}})
        self.metadata()
        status, report = self.check()
        self.assertEqual(status, 0, report)
        self.assertEqual(report['summary']['checked'], 1)
        self.assertNotIn('metadata-invalid', self.codes(report))
        warnings = [d for d in report['diagnostics'] if d['code'] == 'metadata-unknown-property']
        self.assertEqual(len(warnings), 2)
        self.assertTrue(all(d['severity'] == 'warning' for d in warnings))
        self.assertEqual({d['message'] for d in warnings},
                         {'Unknown modinfo property "Extra".', 'Unknown modinfo property "Unrecognized".'})
        self.assertTrue(all('details' not in d for d in warnings))
        self.write(self.patch, '<ModOps><Asset><Template>Text</Template><Values><Standard><GUID>1337473000</GUID></Standard></Values></Asset></ModOps>')
        status, report = self.check(source=False)
        self.assertEqual(status, 1, report)
        self.assertIn('creator-missing', self.codes(report))

    def test_same_unknown_name_on_same_line_is_reported_for_each_property(self):
        self.info.update({'Extra': True, 'Dependencies': {'Extra': []}})
        self.metadata()
        status, report = self.check('--no-guidranges', source=False)
        self.assertEqual(status, 0, report)
        warnings = [d for d in report['diagnostics'] if d['code'] == 'metadata-unknown-property']
        self.assertEqual(len(warnings), 2)
        self.assertTrue(all(d['line'] == 1 for d in warnings))

    def test_unknown_properties_point_to_actual_jsonc_keys(self):
        text = '\ufeff' + json.dumps(self.info, indent=2)[:-1] + ",\n" + '\n'.join([
            '  // "Extra": false,',
            '  "CreatorContact": "Extra and AssetsPath",',
            '  "Extra": true,',
            '  "Dependencies": {',
            '    /* "Extra": false */',
            '    "Extra": [],',
            '  },',
            '  "GuidRanges": [{"1556000000-1556009999": "Test",',
            '    "Extra": "Test"}],',
            '  "Escaped\\u004bey": null,',
            '  "slash/key~": null,',
            '}',
        ])
        self.write(self.mod / 'modinfo.json', text)
        status, report = self.check('--no-guidranges', source=False)
        self.assertEqual(status, 1, report)  # Invalid GuidRanges key is also an error.
        warnings = [d for d in report['diagnostics'] if d['code'] == 'metadata-unknown-property']
        expected = [(i, name) for i, line in enumerate(text.splitlines(), 1)
                    for name in ['Extra', 'EscapedKey', 'slash/key~']
                    if (line.lstrip().startswith('"' + name + '"') or
                        name == 'EscapedKey' and line.lstrip().startswith('"Escaped\\u004bey"'))]
        # GuidRanges permits arbitrary interval-shaped keys only; Extra is unknown there.
        self.assertEqual([(d['line'], json.loads(d['message'][len('Unknown modinfo property '):-1]))
                          for d in warnings], expected)
        self.assertTrue(all('details' not in d for d in warnings))
        command = [BINARY, 'check', str(self.mod), '--no-guidranges']
        result = subprocess.run(command, cwd=self.root, capture_output=True, text=True, env=self.env)
        actual = [line for line in result.stderr.splitlines() if 'metadata-unknown-property:' in line]
        self.assertEqual(len(actual), len(expected), result.stderr)
        for line, (number, name) in zip(actual, expected):
            self.assertIn(f'modinfo.json:{number}:', line)
            self.assertTrue(line.endswith('Unknown modinfo property ' + json.dumps(name) + '.'))

    def test_documented_117_metadata_fields_do_not_warn(self):
        localized = {'English': 'Test', 'ChineseSimplified': '测试', 'ChineseTraditional': '測試', 'Brazilian': 'Teste'}
        self.info.update({
            'Dependencies': {'Require': [], 'Optional': ['other-mod'], 'LoadAfter': ['*'],
                             'Deprecate': ['old-mod'], 'Incompatible': ['incompatible-mod']},
            'GameSetup': {'RequiresNewGame': False, 'SafeToRemove': True, 'Multiplayer': True, 'Campaign': True},
            'Category': localized, 'ModName': localized, 'Description': localized,
            'Development': {'Dependencies': ['helper'], 'DeployPath': 'C:\\Mods\\my-mod', 'Bundle': ['helper']},
            'OptionalDependencies': ['helper'], 'out': 'C:\\Mods\\my-mod', 'bundle': ['helper'],
            'Custom': {'anything': [{'nested': 42}]},
            'ModioResourceId': 123456,
        })
        self.metadata()
        status, report = self.check('--no-guidranges', source=False)
        self.assertEqual(status, 0, report)
        self.assertEqual(report['summary']['warnings'], 0, report)
        self.assertEqual(report['summary']['errors'], 0, report)

    def test_documented_117_fields_still_validate_types(self):
        cases = [({'Dependencies': {'Incompatible': 'other-mod'}}, 'Dependencies/Incompatible'),
                 ({'Dependencies': {'Incompatible': [42]}}, 'Dependencies/Incompatible/0'),
                 ({'OptionalDependencies': 42}, 'OptionalDependencies'),
                 ({'out': 42}, 'out'), ({'bundle': [42]}, 'bundle/0'),
                 ({'Category': {'English': 'Test', 'Brazilian': 42}}, 'Category/Brazilian'),
                 ({'ModName': {'English': 'Test', 'ChineseSimplified': 42}}, 'ModName/ChineseSimplified'),
                 ({'Description': {'English': 'Test', 'ChineseTraditional': 42}}, 'Description/ChineseTraditional'),
                 ({'Description': 'text'}, 'Description'), ({'Custom': []}, 'Custom'),
                 ({'ModioResourceId': '123456'}, 'ModioResourceId')]
        for extra, field in cases:
            with self.subTest(field=field):
                self.configure(**extra)
                status, report = self.check('--no-guidranges', source=False)
                self.assertEqual(status, 1, report)
                diagnostic = next(d for d in report['diagnostics'] if d['code'] == 'metadata-invalid')
                self.assertIn(field, diagnostic['details'])
                self.assertNotIn('metadata-unknown-property', self.codes(report))

    def test_117_localization_keys_do_not_change_1800_schema(self):
        self.configure('1800', Category={'English': 'Test', 'Brazilian': 'Teste'})
        status, report = self.check('--no-guidranges', source=False)
        self.assertEqual(status, 0, report)
        warning = next(d for d in report['diagnostics'] if d['code'] == 'metadata-unknown-property')
        self.assertIn('Brazilian', warning['message'])

    def test_invalid_known_values_remain_errors_with_additional_properties(self):
        for field, value in [('Anno', 9), ('Anno', '8'), ('Version', 'invalid'), ('ModID', 'Invalid ID')]:
            with self.subTest(field=field):
                self.configure(**{field: value, 'Extra': True})
                status, report = self.check(source=False)
                self.assertEqual(status, 1, report)
                self.assertIn('metadata-invalid', self.codes(report))

    def test_shared_pools_creator_exception_matches_only_exact_mod_id(self):
        self.configure('1800', ModID='shared-pools-and-definitions')
        self.write(self.patch, '<ModOps><ModOp Type="add" Path="/Assets"><Asset><Template>Text</Template><Values><Standard><GUID>2001000000</GUID></Standard></Values></Asset></ModOp></ModOps>')
        status, report = self.check(source=False)
        self.assertNotIn('creator-missing', self.codes(report))
        self.assertIn('guid-personal', self.codes(report))
        self.info['ModID'] = 'shared-pools-and-definitions-copy'
        self.metadata()
        self.assertIn('creator-missing', self.codes(self.check(source=False)[1]))

    def test_dlc_declaration_problems_warn_without_disabling_other_checks(self):
        self.configure('1800', DLCDependencies=[{'DLC': 'HighLife', 'Dependant': 'Required'}, 'Docklands'])
        status, report = self.check('--no-guidranges', source=False)
        self.assertEqual(status, 0, report)
        warning = next(d for d in report['diagnostics'] if d['code'] == 'metadata-dlc')
        self.assertEqual(warning['severity'], 'warning')
        self.assertIn('DLCDependencies', warning['details'])
        self.assertNotIn('metadata-invalid', self.codes(report))
        self.info['Version'] = 'invalid'
        self.metadata()
        status, report = self.check('--no-guidranges', source=False)
        self.assertEqual(status, 1, report)
        self.assertIn('metadata-dlc', self.codes(report))
        self.assertIn('metadata-invalid', self.codes(report))

    def test_non_utf8_metadata_warns_and_json_output_remains_readable(self):
        original = json.dumps({**self.info, 'ModName': {'English': 'Test', 'Chinese': '猫咪需求拓展'}}, ensure_ascii=False).encode('gbk')
        metadata = self.mod / 'modinfo.json'
        metadata.write_bytes(original)
        status, report = self.check('--no-guidranges', source=False)
        self.assertEqual(status, 0, report)
        self.assertEqual(report['summary']['errors'], 0)
        self.assertFalse(report['summary']['operationalError'])
        self.assertFalse(report['summary']['complete'])
        self.assertNotIn('metadata-invalid', self.codes(report))
        warning = next(d for d in report['diagnostics'] if d['code'] == 'metadata-encoding')
        self.assertEqual(warning['severity'], 'warning')
        self.assertIn('Metadata is not UTF-8', warning['message'])
        self.assertIn('skipped', warning['details'])
        self.assertEqual(metadata.read_bytes(), original)
        self.assertEqual(self.check('--no-guidranges', '--warnings-as-errors', source=False)[0], 1)

    def test_malformed_json_with_valid_utf8_remains_a_metadata_error(self):
        self.write(self.mod / 'modinfo.json', '{"ModName": }')
        status, report = self.check('--no-guidranges', source=False)
        self.assertEqual(status, 1, report)
        self.assertIn('metadata-invalid', self.codes(report))
        self.assertNotIn('metadata-encoding', self.codes(report))

    def test_json_output_replaces_non_utf8_bytes_in_engine_diagnostics(self):
        self.patch.write_bytes(b'<ModOps><ModOp Type="broken-\xff" Path="/Assets" /></ModOps>')
        status, report = self.check('--no-guidranges')
        self.assertEqual(status, 0, report)
        finding = next(d for d in report['diagnostics'] if d['code'] == 'patch-diagnostic')
        self.assertIn('broken-\ufffd', finding['details'])
        self.assertEqual(report['summary']['checked'], 1)

    def test_line_numbers_remain_correct_across_xml_and_guid_checks(self):
        self.patch.write_bytes(('<?xml version="1.0" encoding="utf-8"?>\r\n'
                                '<ModOps>\r\n'
                                '<!-- ä -- invalid comment -->\r\n'
                                '<ModOp/>\r\n'
                                '<Include File="missing.xml"/>\r\n'
                                '<ModOp Type="add" Path="/Assets">\r\n'
                                '<Asset>\r\n'
                                '<Template>Text</Template>\r\n'
                                '<Values><Standard>\r\n'
                                '<GUID>2001000000</GUID>\r\n'
                                '</Standard></Values></Asset></ModOp>\r\n'
                                '</ModOps>\r\n').encode('utf-8'))
        helper = self.patch.parent / 'helper.include.xml'
        self.write(helper, '<ModOps>\n<Asset><Values><Standard>\n<GUID>2001000001</GUID>\n</Standard></Values></Asset></ModOps>')
        status, report = self.check('--no-guidranges', source=False)
        self.assertEqual(status, 1, report)
        findings = report['diagnostics']
        for code, line in [('xml-comment', 3), ('modop-type', 4), ('include-file', 5)]:
            finding = next(d for d in findings if d['code'] == code)
            self.assertEqual(finding['line'], line, finding)
        personal = {Path(d['file']).name: d['line'] for d in findings if d['code'] == 'guid-personal'}
        self.assertEqual(personal, {'assets.xml': 10, 'helper.include.xml': 3})
        creator = next(d for d in findings if d['code'] == 'creator-missing')
        self.assertIn(self.patch.resolve().as_posix() + ':7', creator['details'])

    def test_large_single_line_patch_finishes_with_static_coverage(self):
        self.info['CreatorName'] = 'dennish2602'
        self.metadata()
        asset = '<Asset><Template>Text</Template><Values><Standard><GUID>1337473000</GUID><Name>' + 'x' * 64 + '</Name></Standard></Values></Asset>'
        self.write(self.patch, '<ModOps><ModOp Type="add" Path="/Assets">' + asset * 50000 + '</ModOp></ModOps>')
        # The regular 30-second test timeout catches repeated whole-file line scans.
        status, report = self.check('--no-guidranges', source=False)
        self.assertEqual(status, 0, report)
        self.assertEqual(report['summary']['patches'], 1)
        self.assertEqual(report['summary']['errors'], 0)
        self.assertFalse(report['summary']['complete'])

    def test_jsonc_trailing_commas_and_duplicate_properties(self):
        text = json.dumps(self.info)
        self.write(self.mod / 'modinfo.json', '// comment\n' + text[:-1] + ',}')
        self.assertEqual(self.check()[0], 0)
        self.write(self.mod / 'modinfo.json', text[:-1] + ',"Version":"1.0.0"}')
        status, report = self.check()
        self.assertEqual(status, 1)
        self.assertIn('metadata-invalid', self.codes(report))

    def test_jsonc_metadata_defaults_are_used_by_every_adapter(self):
        for game in PATHS:
            with self.subTest(game=game):
                self.configure(game)
                for other, path in PATHS.items():
                    if other != game: (self.mod / path).unlink(missing_ok=True)
                (self.mod / 'modinfo.json').unlink()
                self.write(self.mod / 'modinfo.jsonc', '// source metadata\n' + json.dumps(self.info)[:-1] + ',}')
                status, report = self.check()
                self.assertEqual(status, 0, report)
                self.assertEqual(report['summary']['checked'], 1)
                (self.mod / 'modinfo.jsonc').unlink()

    def test_bad_metadata_does_not_hide_other_mods(self):
        other = self.mod / 'submod'
        self.write(other / 'modinfo.json', json.dumps({**self.info, 'ModID': 'other-test'}))
        self.write(other / PATHS['117'], PATCH)
        self.write(self.mod / 'modinfo.json', '{invalid')
        status, report = self.check()
        self.assertEqual(status, 1)
        self.assertEqual(report['summary']['checked'], 1)
        self.assertIn('metadata-invalid', self.codes(report))

    def test_game_and_duplicate_mod_ids(self):
        other = self.mod / 'submod'
        self.write(other / 'modinfo.json', json.dumps(self.info))
        status, report = self.check('--game', '1800')
        self.assertEqual(status, 1)
        self.assertIn('metadata-invalid', self.codes(report))
        status, report = self.check()
        self.assertNotIn('metadata-duplicate-id', self.codes(report))

    def test_case_warning_and_warning_exit_policy(self):
        self.write(self.mod / 'data/UI/Icon.png', 'image')
        status, report = self.check()
        self.assertEqual(status, 0, report)
        self.assertIn('path-format', self.codes(report))
        self.assertEqual(self.check('--warnings-as-errors')[0], 1)

    def test_case_collision_is_not_reported(self):
        first = self.mod / 'data/name.xml'
        second = self.mod / 'data/NAME.xml'
        self.write(first, '<Root/>')
        self.write(second, '<Root/>')
        self.assertNotIn('path-collision', self.codes(self.check()[1]))

    def test_editor_static_xml_checks_and_resource_paths(self):
        self.write(self.patch, '<ModOps><ModOp Merge="@42/Values/Name" Unexpected="1"/><ModOp/><Include/></ModOps>')
        self.write(self.mod / 'data/wrong/assets.xml', '<ModOps/>')
        status, report = self.check(source=False)
        self.assertEqual(status, 0)
        self.assertTrue({'modop-type', 'include-file'} <= self.codes(report))
        self.assertTrue({'modop-attribute', 'patch-path', 'xpath-at-values', 'xpath-short-values'}.isdisjoint(self.codes(report)))

    def test_resource_lookup_is_not_a_rule(self):
        self.write(self.patch, '<ModOps><ModOp Type="add" GUID="42" Path="/Values"><IconFilename>data/ui/missing.png</IconFilename></ModOp></ModOps>')
        self.assertNotIn('resource-missing', self.codes(self.check()[1]))
        self.assertNotIn('resource-skipped', self.codes(self.check(source=False)[1]))

    def test_include_cycles_are_reported_before_engine_application(self):
        self.write(self.patch, '<ModOps><Include File="/helper.include.xml"/></ModOps>')
        self.write(self.mod / 'helper.include.xml', '<ModOps><Include File="helper.include.xml"/></ModOps>')
        status, report = self.check()
        self.assertEqual(status, 0)
        self.assertIn('include-cycle', self.codes(report))
        self.assertEqual(report['summary']['checked'], 0)

    def test_included_files_outside_resource_folders_receive_static_checks(self):
        self.write(self.patch, '<ModOps><Include File="/helper.txt"/></ModOps>')
        self.write(self.mod / 'helper.txt', '<ModOps><ModOp/></ModOps>')
        status, report = self.check(source=False)
        self.assertEqual(status, 0)
        self.assertIn('modop-type', self.codes(report))

    def test_balanced_diamond_includes_do_not_report_a_cycle(self):
        self.write(self.patch, '<ModOps><Include File="/a.include.xml"/><Include File="/b.include.xml"/></ModOps>')
        for name in ('a', 'b'):
            self.write(self.mod / (name + '.include.xml'), '<ModOps><Include File="c.include.xml"/></ModOps>')
        self.write(self.mod / 'c.include.xml', '<ModOps/>')
        status, report = self.check()
        self.assertEqual(status, 0, report)
        self.assertNotIn('include-cycle', self.codes(report))

    def add_asset(self, guid, declaration=""):
        self.write(self.patch, '<ModOps><ModOp Type="add" Path="/Assets"><Asset>' + declaration + '<Values><Standard><GUID>' + str(guid) + '</GUID></Standard></Values></Asset></ModOp></ModOps>')

    def test_guid_creator_and_named_additional_reservation(self):
        self.info['CreatorName'] = 'Dennish2602 (annotation [nested])'
        self.metadata()
        self.add_asset(1337473000)
        self.assertEqual(self.check()[0], 0)
        self.info['CreatorName'] = 'Someone Else'
        self.metadata()
        self.assertIn('guid-ownership', self.codes(self.check()[1]))
        self.info['GuidRanges'] = ['dennish2602']
        self.metadata()
        self.assertEqual(self.check()[0], 0)

    def test_guid_explicit_subset_and_registry_validation(self):
        self.info.update(CreatorName='Someone Else', GuidRanges=[{'1337473000-1337473001': 'dennish2602'}])
        self.metadata()
        self.add_asset(1337473000)
        self.assertEqual(self.check()[0], 0)
        self.add_asset(1337473002)
        self.assertIn('guid-ownership', self.codes(self.check()[1]))
        self.info['GuidRanges'] = [{'1337473000-1337475000': 'dennish2602'}]
        self.metadata()
        self.assertIn('guid-declaration', self.codes(self.check()[1]))
        self.info['GuidRanges'] = [{'20-10': 'dennish2602'}]
        self.metadata()
        self.assertIn('guid-declaration', self.codes(self.check()[1]))

    def test_guid_personal_unregistered_reserved_and_computed(self):
        for guid, code in ((2001000000, 'guid-personal'), (1337476000, 'guid-unregistered'),
                           (1337471142, 'guid-reserved'), ('[computed]', 'guid-unresolved'),
                           (2147483648, 'guid-invalid'), (0, 'guid-invalid')):
            with self.subTest(guid=guid):
                self.add_asset(guid)
                self.assertIn(code, self.codes(self.check()[1]))

    def test_creator_required_for_asset_declarations_without_game_data(self):
        for declaration in ('<Template>Text</Template>', '<BaseAssetGUID>42</BaseAssetGUID>'):
            with self.subTest(declaration=declaration):
                self.add_asset(1337473000, declaration)
                status, report = self.check('--no-guidranges', source=False)
                self.assertEqual(status, 1, report)
                findings = [d for d in report['diagnostics'] if d['code'] == 'creator-missing']
                self.assertEqual(len(findings), 1)
                self.assertEqual(findings[0]['message'], 'Set CreatorName in modinfo when adding assets.')
                self.assertIn(self.patch.resolve().as_posix(), findings[0]['details'])
        self.assertFalse((self.registry / 'requests').exists())

    def test_creator_declaration_rule_does_not_exempt_vanilla_guids(self):
        self.add_asset(42, '<Template>Text</Template>')
        status, report = self.check()
        self.assertEqual(status, 1, report)
        self.assertIn('creator-missing', self.codes(report))
        self.assertNotIn('guid-ownership', self.codes(report))

    def test_creator_is_optional_for_partial_assets_and_references(self):
        for asset in ('<Asset><Values><Standard><GUID>42</GUID></Standard></Values></Asset>',
                      '<Asset><Template>Text</Template></Asset>',
                      '<Asset><BaseAssetGUID>42</BaseAssetGUID></Asset>'):
            with self.subTest(asset=asset):
                self.write(self.patch, '<ModOps><ModOp Type="add" Path="/Assets">' + asset + '</ModOp></ModOps>')
                status, report = self.check('--no-guidranges', source=False)
                self.assertEqual(status, 0, report)
                self.assertNotIn('creator-missing', self.codes(report))

    def test_creator_declarations_in_includes_use_the_owning_mod_metadata(self):
        self.write(self.patch, '<ModOps><Include File="/helper.txt"/></ModOps>')
        self.write(self.mod / 'helper.txt', '<ModOps><Asset><Template>Text</Template><Values><Standard><GUID>[computed]</GUID></Standard></Values></Asset></ModOps>')
        status, report = self.check('--no-guidranges', source=False)
        self.assertEqual(status, 1, report)
        finding = next(d for d in report['diagnostics'] if d['code'] == 'creator-missing')
        self.assertIn('helper.txt', finding['details'])
        self.info['CreatorName'] = 'Actual Creator'
        self.metadata()
        status, report = self.check('--no-guidranges', source=False)
        self.assertEqual(status, 0, report)
        self.assertNotIn('creator-missing', self.codes(report))

    def test_creator_declaration_rule_runs_even_when_registry_download_fails(self):
        self.add_asset(1337473000, '<Template>Text</Template>')
        (self.registry / '117.md').unlink()
        status, report = self.check(source=False)
        self.assertEqual(status, 2, report)
        self.assertIn('creator-missing', self.codes(report))

    def test_archive_source_and_multiple_patches(self):
        rda = self.root / 'config.rda'
        archive(rda, {PATHS['117']: VANILLA.encode(), 'data/custom.xml': b'<Root><Name>Original</Name></Root>'})
        self.write(self.mod / 'data/custom.xml', '<ModOps><ModOp Type="replace" Path="/Root/Name"><Name>Changed</Name></ModOp></ModOps>')
        result = subprocess.run([BINARY, 'check', str(self.mod), '--json', '--rda', str(rda)], cwd=self.root, capture_output=True, text=True, encoding='utf-8', timeout=30, env=self.env)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(json.loads(result.stdout)['summary']['checked'], 2)

    def test_dependency_presence_and_cycles(self):
        self.info['Dependencies'] = {'Require': ['missing-mod']}
        self.metadata()
        self.assertNotIn('dependency-missing', self.codes(self.check()[1]))
        other = self.mod / 'submod'
        self.write(other / 'modinfo.json', json.dumps({**self.info, 'ModID': 'missing-mod', 'Dependencies': {'Require': ['quality-test']}}))
        self.assertNotIn('dependency-cycle', self.codes(self.check()[1]))

    def test_dependency_alternatives_and_incompatibilities(self):
        self.info['Dependencies'] = {'Require': [{'oneOf': ['absent-one', 'absent-two']}]}
        self.metadata()
        status, report = self.check()
        self.assertEqual(status, 0, report)
        self.assertNotIn('dependency-missing', self.codes(report))
        self.assertNotIn('metadata-schema', self.codes(report))
        self.write(self.mod / 'submod/modinfo.json', json.dumps({**self.info, 'ModID': 'absent-two', 'Dependencies': {}}))
        self.info['IncompatibleIds'] = ['absent-two']
        self.metadata()
        status, report = self.check()
        self.assertEqual(status, 0)
        self.assertNotIn('dependency-incompatible', self.codes(report))
        self.assertNotIn('dependency-missing', self.codes(report))

    def test_nested_required_mod_is_prepatched_and_activated(self):
        self.info['Dependencies'] = {'Require': ['dependency-mod']}
        self.metadata()
        dependency = self.mod / 'submod'
        self.write(dependency / 'modinfo.json', json.dumps({**self.info, 'ModID': 'dependency-mod', 'Dependencies': {}}))
        self.write(dependency / PATHS['117'], PATCH)
        self.write(self.patch, '<ModOps><ModOp Type="replace" Path="//Name[text()=\'Changed\']" Condition="#dependency-mod"><Name>Twice</Name></ModOp></ModOps>')
        status, report = self.check()
        self.assertEqual(status, 0, report)
        self.assertEqual(report['summary']['warnings'], 0, report)
        self.info['Dependencies'] = {'Require': [{'oneOf': ['absent-mod', 'dependency-mod']}]}
        self.metadata()
        status, report = self.check()
        self.assertEqual(status, 0, report)
        self.assertEqual(report['summary']['warnings'], 0, report)

    def test_plain_output_goes_to_stderr_and_commands_do_not_publish_files(self):
        before = self.snapshot()
        result = subprocess.run([BINARY, 'check', str(self.mod)], cwd=self.root, capture_output=True, text=True, encoding='utf-8', timeout=30, env=self.env)
        self.assertEqual(result.stdout, '')
        self.assertIn('some checks skipped', result.stderr)
        self.assertEqual(before, self.snapshot())

    def test_no_guidranges_uses_embedded_snapshot_without_downloads(self):
        self.info.update(CreatorName='Someone Else', GuidRanges=['Not Registered'])
        self.metadata()
        self.add_asset(2001000000)
        (self.registry / '117.md').unlink()
        status, report = self.check('--no-guidranges')
        self.assertEqual(status, 1, report)
        self.assertIn('guid-personal', self.codes(report))
        self.assertNotIn('guid-declaration', self.codes(report))
        self.assertFalse(report['summary']['complete'])
        self.assertFalse((self.registry / 'requests').exists())
        policy = report['rules']['guidRanges']['117']
        self.assertEqual(policy['mode'], 'bundled')
        self.assertIn('commit', policy)
        self.assertTrue(policy['snapshot']['ranges'])

    def test_offline_snapshot_respects_known_ownership_and_explicit_authorization(self):
        self.info.update(CreatorName='Someone Else')
        self.metadata()
        self.add_asset(1337473000)
        status, report = self.check('--no-guidranges')
        self.assertEqual(status, 1, report)
        self.assertIn('guid-ownership', self.codes(report))
        self.info['GuidRanges'] = ['dennish2602']
        self.metadata()
        self.assertEqual(self.check('--no-guidranges')[0], 0)
        self.info['GuidRanges'] = [{'1337473000': 'Someone Else'}]
        self.metadata()
        self.assertIn('guid-declaration', self.codes(self.check('--no-guidranges')[1]))
        self.assertFalse((self.registry / 'requests').exists())

    def test_offline_snapshot_does_not_reject_absent_ranges_or_legacy_registrations(self):
        self.info.update(CreatorName='New Creator', GuidRanges=['New Creator', {'3000000000-3000000099': 'New Creator'}])
        self.metadata()
        for guid in (1337476000, 3000000000):
            with self.subTest(guid=guid):
                self.add_asset(guid)
                status, report = self.check('--no-guidranges')
                self.assertEqual(status, 0, report)
                self.assertFalse(self.codes(report) & {'guid-unregistered', 'guid-invalid', 'guid-declaration'})
        self.assertFalse((self.registry / 'requests').exists())

    def test_offline_snapshot_allows_unknown_extensions_but_rejects_known_conflicts(self):
        self.info['GuidRanges'] = [{'1337475999-1337476000': 'Sabunata'}]
        self.metadata()
        self.assertEqual(self.check('--no-guidranges')[0], 0)
        self.info['GuidRanges'] = [{'1337475999-1337476000': 'New Creator'}]
        self.metadata()
        self.assertIn('guid-declaration', self.codes(self.check('--no-guidranges')[1]))
        self.info['GuidRanges'] = [{'20-10': 'New Creator'}]
        self.metadata()
        self.assertIn('guid-declaration', self.codes(self.check('--no-guidranges')[1]))

    def test_standalone_executable_embeds_schemas_and_guid_ranges(self):
        standalone = self.root / 'standalone' / Path(BINARY).name
        standalone.parent.mkdir()
        shutil.copy2(BINARY, standalone)
        self.info.update(CreatorName='Someone Else', Extra=True)
        self.metadata()
        self.add_asset(1337473000)
        result = subprocess.run([str(standalone), 'check', str(self.mod), '--rda', str(self.source), '--no-guidranges', '--json'],
                                cwd=standalone.parent, env=self.env, capture_output=True, text=True, encoding='utf-8', timeout=30)
        self.assertEqual(result.stderr, '')
        report = json.loads(result.stdout)
        self.assertEqual(result.returncode, 1, report)
        self.assertIn('metadata-unknown-property', self.codes(report))
        self.assertIn('guid-ownership', self.codes(report))
        self.assertFalse((self.registry / 'requests').exists())

    def test_download_failure_is_operational_and_has_no_snapshot_fallback(self):
        self.info['CreatorName'] = 'dennish2602'
        self.metadata()
        self.add_asset(1337473000)
        (self.registry / '117.md').unlink()
        status, report = self.check()
        self.assertEqual(status, 2, report)
        self.assertTrue(report['summary']['operationalError'])
        self.assertFalse(report['summary']['complete'])
        self.assertEqual(report['summary']['errors'], 0)
        self.assertIn('fixture download failed', report['rules']['guidRanges']['117']['error'])
        self.assertNotIn('guid-ownership', self.codes(report))

    def test_malformed_registry_is_not_used_for_findings(self):
        (self.registry / '117.md').write_text('Safe: **100 - 200**\n| Someone | broken | 150 |\n')
        status, report = self.check()
        self.assertEqual(status, 2, report)
        self.assertFalse(report['summary']['complete'])
        self.assertEqual(report['summary']['errors'], 0)

    def test_registry_changes_take_effect_on_next_run(self):
        self.info['CreatorName'] = 'Fresh Reservation'
        self.metadata()
        self.add_asset(1337476000)
        self.assertIn('guid-unregistered', self.codes(self.check()[1]))
        with (self.registry / '117.md').open('a') as file:
            file.write('| Fresh Reservation | 1.337.476.000 | 1.337.476.999 |\n')
        status, report = self.check()
        self.assertEqual(status, 0, report)
        self.assertNotIn('guid-unregistered', self.codes(report))
        self.assertNotIn('guid-ownership', self.codes(report))
        self.assertEqual(len((self.registry / 'requests').read_text().splitlines()), 2)
        snapshot = report['rules']['guidRanges']['117']['snapshot']
        self.assertEqual(snapshot['ranges'][-1]['name'], 'Fresh Reservation')

    def test_registry_downloaded_once_per_game_in_a_run(self):
        for name in ('one', 'two'):
            self.write(self.mod / name / 'modinfo.json', json.dumps({**self.info, 'ModID': name}))
            self.write(self.mod / name / PATHS['117'], PATCH)
        status, report = self.check()
        self.assertEqual(status, 0, report)
        self.assertEqual(report['summary']['checked'], 3)
        self.assertEqual(len((self.registry / 'requests').read_text().splitlines()), 1)

    def test_registered_legacy_guids_are_allowed(self):
        for game, creator, guid in (('1800', 'Jakob', 2268), ('117', 'Legacy', 3000000000), ('117', 'Legacy', -10)):
            with self.subTest(game=game, guid=guid):
                self.configure(game, CreatorName=creator)
                for other, path in PATHS.items():
                    if other != game: (self.mod / path).unlink(missing_ok=True)
                self.add_asset(guid)
                status, report = self.check()
                self.assertEqual(status, 0, report)
                self.assertEqual(report['summary']['errors'], 0)
                self.assertNotIn('guid-invalid', self.codes(report))
                self.assertNotIn('guid-ownership', self.codes(report))

    def test_guid_definitions_are_checked_with_or_without_game_data(self):
        self.info['CreatorName'] = 'Someone Else'
        self.metadata()
        for guid, code in [(42, 'guid-invalid'), (1337473000, 'guid-ownership'),
                           (1337476000, 'guid-unregistered'), (2001000000, 'guid-personal')]:
            # Even a definition present in game data must pass the same reservation rules.
            self.write(self.source / PATHS['117'], '<Assets><Asset><Values><Standard><GUID>' + str(guid) + '</GUID></Standard></Values></Asset></Assets>')
            self.add_asset(guid)
            for source in (False, True):
                with self.subTest(guid=guid, source=source):
                    status, report = self.check(source=source)
                    self.assertEqual(status, 1, report)
                    self.assertIn(code, self.codes(report))
                    self.assertNotIn('guid-skipped', self.codes(report))

    def test_offline_known_ownership_is_checked_without_game_data(self):
        self.info['CreatorName'] = 'Someone Else'
        self.metadata()
        self.add_asset(1337473000)
        status, report = self.check('--no-guidranges', source=False)
        self.assertEqual(status, 1, report)
        self.assertIn('guid-ownership', self.codes(report))
        self.info['GuidRanges'] = ['dennish2602']
        self.metadata()
        self.assertEqual(self.check('--no-guidranges', source=False)[0], 0)

    def test_guid_references_are_not_asset_definitions(self):
        self.write(self.patch, '<ModOps><ModOp Type="addNextSibling" GUID="42"><Asset><BaseAssetGUID>42</BaseAssetGUID></Asset></ModOp></ModOps>')
        status, report = self.check(source=False)
        self.assertEqual(status, 0, report)
        self.assertFalse(any(d['code'].startswith('guid-') for d in report['diagnostics']))

    def test_ambiguous_reservations_are_information_not_ownership_errors(self):
        self.info['CreatorName'] = 'Other Creator'
        self.metadata()
        self.add_asset(1337473000)
        with (self.registry / '117.md').open('a') as file:
            file.write('| Overlapping Creator | 1337473000 | 1337473001 |\n')
        status, report = self.check()
        self.assertEqual(status, 0, report)
        self.assertIn('guid-ambiguous', self.codes(report))
        self.assertNotIn('guid-ownership', self.codes(report))
        self.assertFalse(report['summary']['complete'])
        self.assertTrue(all(d['severity'] == 'info' for d in report['diagnostics']))

    def test_invalid_declarations_suppress_ownership_followups(self):
        self.info.update(CreatorName='Someone Else', GuidRanges=[{'10-20': 'dennish2602'}])
        self.metadata()
        self.add_asset(1337473000)
        status, report = self.check()
        self.assertEqual(status, 1, report)
        self.assertIn('guid-declaration', self.codes(report))
        self.assertNotIn('guid-ownership', self.codes(report))

    def test_uppercase_and_spaces_are_reported_per_file_without_parent_duplicates(self):
        self.write(self.mod / 'data/My Folder/a.txt', 'a')
        self.write(self.mod / 'data/My Folder/b.txt', 'b')
        status, report = self.check()
        self.assertEqual(status, 0, report)
        findings = [d for d in report['diagnostics'] if d['code'] == 'path-format']
        self.assertEqual(len(findings), 2)
        self.assertEqual({d['file'] for d in findings},
                         {(self.mod / 'data/My Folder/a.txt').resolve().as_posix(),
                          (self.mod / 'data/My Folder/b.txt').resolve().as_posix()})
        self.assertTrue(all(d['severity'] == 'warning' and d['line'] == 1 for d in findings))
        self.assertTrue(all(d['message'] == 'Resource path must be lowercase and contain no spaces.' for d in findings))
        self.assertEqual({d['details'] for d in findings}, {'data/My Folder/a.txt', 'data/My Folder/b.txt'})

    def test_content_errors_warn_and_warnings_as_errors_is_opt_in(self):
        for content, code in (('<ModOps><', 'xml-syntax'),
                              ('<ModOps><Include File="missing.xml"/></ModOps>', 'include-file'),
                              ('<ModOps><ModOp/></ModOps>', 'modop-type'),
                              ('<ModOps><ModOp Type="invalid" Path="/"/></ModOps>', 'patch-diagnostic')):
            with self.subTest(code=code):
                self.write(self.patch, content)
                status, report = self.check()
                self.assertEqual(status, 0, report)
                self.assertIn(code, self.codes(report))
                self.assertEqual(report['summary']['errors'], 0)
                self.assertTrue(all(d['severity'] != 'error' for d in report['diagnostics']))
                self.assertEqual(self.check('--warnings-as-errors')[0], 1)
                self.assertNotIn('patch-failed', self.codes(report))

    def test_deprecated_maintenance_selector_is_not_checked(self):
        self.configure('1800')
        (self.mod / PATHS['117']).unlink()
        self.write(self.patch, '<ModOps><ModOp Type="remove" GUID="190611" AllowNoMatch="1"/></ModOps>')
        status, report = self.check()
        self.assertEqual(status, 0, report)
        self.assertNotIn('game-buildings-with-maintenance', self.codes(report))

    def test_collision_prone_folder_advice_is_not_a_check_rule(self):
        self.write(self.mod / 'data/modgraphics/file.bin', 'content')
        status, report = self.check()
        self.assertEqual(status, 0, report)
        self.assertEqual(report['summary']['warnings'], 0, report)

    def test_dependency_search_only_supplies_context(self):
        self.info['Dependencies'] = {'Require': ['dependency-mod']}
        self.metadata()
        dependency = self.root / 'available' / 'dependency'
        self.write(dependency / 'modinfo.json', json.dumps({**self.info, 'ModID': 'dependency-mod', 'Dependencies': {'Require': ['workspace-mod']}}))
        self.write(dependency / PATHS['117'], PATCH)
        self.write(dependency / 'data/Not Lowercase.xml', '<malformed')
        workspace_mod = self.root / 'workspace' / 'another-mod'
        self.write(workspace_mod / 'modinfo.json', json.dumps({**self.info, 'ModID': 'workspace-mod', 'Dependencies': {}}))
        self.write(workspace_mod / PATHS['117'], PATCH)
        self.write(self.patch, '<ModOps><ModOp Type="replace" Path="//Name[text()=\'Changed\']" Condition="#dependency-mod"><Name>Twice</Name></ModOp></ModOps>')
        status, report = self.check('--mods', self.root / 'workspace', '--mods', self.root / 'available')
        self.assertEqual(status, 0, report)
        self.assertEqual(report['summary']['checked'], 1)
        self.assertEqual(report['summary']['warnings'], 0, report)
        self.assertTrue(report['summary']['complete'])
        self.assertFalse(any(str(dependency) in d['file'] for d in report['diagnostics']))

    def test_optional_and_load_after_mods_are_not_activated(self):
        self.info.update(Dependencies={'Optional': ['other-mod'], 'LoadAfter': ['other-mod']},
                         LoadAfterIds=['other-mod'])
        self.metadata()
        other = self.root / 'available' / 'other'
        self.write(other / 'modinfo.json', json.dumps({**self.info, 'ModID': 'other-mod', 'Dependencies': {}, 'LoadAfterIds': []}))
        self.write(other / PATHS['117'], PATCH)
        self.write(self.patch, '<ModOps><ModOp Type="replace" Path="//Name[text()=\'Original\']"><Name>Changed</Name></ModOp></ModOps>')
        status, report = self.check('--mods', self.root / 'available')
        self.assertEqual(status, 0, report)
        self.assertEqual(report['summary']['checked'], 1)
        self.assertEqual(report['summary']['warnings'], 0, report)
        self.assertTrue(report['summary']['complete'])

    def test_removed_check_options_are_rejected(self):
        for option in ('--prepatch', '-p', '--dependency-folder', '-d'):
            with self.subTest(option=option):
                result = subprocess.run([BINARY, 'check', str(self.mod), option, str(self.root)],
                                        cwd=self.root, env=self.env, capture_output=True, text=True, encoding='utf-8', timeout=30)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('Unknown check option: ' + option, result.stderr)
        self.assertFalse((self.registry / 'requests').exists())

    def test_missing_dependency_context_does_not_produce_target_findings(self):
        self.info['Dependencies'] = {'Require': ['not-present']}
        self.metadata()
        self.write(self.patch, '<ModOps><ModOp Type="remove" GUID="999"/></ModOps>')
        status, report = self.check()
        self.assertEqual(status, 0, report)
        self.assertEqual(report['summary']['checked'], 0)
        self.assertFalse(report['summary']['complete'])
        self.assertIn('patch-skipped', self.codes(report))
        self.assertNotIn('patch-diagnostic', self.codes(report))
        self.assertNotIn('dependency-missing', self.codes(report))


    def nested_mod(self, relative, creator=None):
        root = self.mod / relative
        info = {**self.info, 'ModID': relative.replace('/', '-')}
        info.pop('CreatorName', None)
        if creator is not None:
            info['CreatorName'] = creator
        self.write(root / 'modinfo.json', json.dumps(info))
        self.write(root / PATHS['117'], PATCH)
        self.write(root / 'data/Bad Path.txt', 'content')
        return root.resolve()

    def test_nested_modes_default_to_all_and_filter_against_root_creator(self):
        self.info['CreatorName'] = 'Root Creator'
        self.metadata()
        same = self.nested_mod('same', 'root.creator (annotation)')
        other = self.nested_mod('other', 'Other Creator')
        unknown = self.nested_mod('unknown')
        grandchild = self.nested_mod('other/grandchild', 'Root Creator')
        for args, checked, expected_roots in (
                ((), 5, {same, other, unknown, grandchild}),
                (('--nested', 'all'), 5, {same, other, unknown, grandchild}),
                (('--nested', 'author'), 3, {same, grandchild}),
                (('--nested', 'none'), 1, set())):
            with self.subTest(args=args):
                status, report = self.check(*args)
                self.assertEqual(status, 0, report)
                self.assertEqual(report['summary']['checked'], checked)
                actual = {Path(d['file']) for d in report['diagnostics'] if d['code'] == 'path-format'}
                self.assertEqual(actual, {p / 'data/Bad Path.txt' for p in expected_roots})
                self.assertTrue(report['summary']['complete'])

    def test_same_author_does_not_match_missing_or_empty_creators(self):
        self.nested_mod('unknown')
        self.nested_mod('empty', '[] !!!')
        status, report = self.check('--nested', 'author')
        self.assertEqual(status, 0, report)
        self.assertEqual(report['summary']['checked'], 1)
        self.assertEqual(report['summary']['warnings'], 0)

    def test_explicit_nested_input_is_checked_even_with_nested_none(self):
        child = self.nested_mod('child', 'Other Creator')
        status, report = self.check('--nested', 'none', child / 'modinfo.json')
        self.assertEqual(status, 0, report)
        self.assertEqual(report['summary']['checked'], 2)
        self.assertEqual({d['file'] for d in report['diagnostics'] if d['code'] == 'path-format'}, {(child / 'data/Bad Path.txt').as_posix()})

    def test_excluded_nested_metadata_errors_are_not_reported(self):
        self.info['CreatorName'] = 'Root Creator'
        self.metadata()
        child = self.nested_mod('invalid')
        self.write(child / 'modinfo.json', '{invalid')
        status, report = self.check('--nested', 'author')
        self.assertEqual(status, 0, report)
        self.assertEqual(report['summary']['errors'], 0)
        self.assertEqual(report['summary']['checked'], 1)
        self.assertTrue(report['summary']['complete'])
        self.assertIn('metadata-invalid', self.codes(self.check()[1]))

    def test_nested_none_still_applies_required_nested_mods_as_context(self):
        self.info.update(CreatorName='Root Creator', Dependencies={'Require': ['dependency']})
        self.metadata()
        dependency = self.nested_mod('dependency', 'Other Creator')
        info = {**self.info, 'ModID': 'dependency', 'CreatorName': 'Other Creator', 'Dependencies': {}}
        self.write(dependency / 'modinfo.json', json.dumps(info))
        self.write(self.patch, '<ModOps><ModOp Type="replace" Path="//Name[text()=\'Changed\']"><Name>Twice</Name></ModOp></ModOps>')
        for mode in ('none', 'author'):
            with self.subTest(mode=mode):
                status, report = self.check('--nested', mode)
                self.assertEqual(status, 0, report)
                self.assertEqual(report['summary']['checked'], 1)
                self.assertEqual(report['summary']['warnings'], 0, report)
                self.assertTrue(report['summary']['complete'])

    def test_collection_roots_remain_selected_with_nested_none(self):
        collection = self.root / 'collection'
        for name in ('first', 'second'):
            mod = collection / name
            self.write(mod / 'modinfo.json', json.dumps({**self.info, 'ModID': name}))
            self.write(mod / PATHS['117'], PATCH)
        result = subprocess.run([BINARY, 'check', str(collection), '--nested', 'none', '--json', '--rda', str(self.source)],
                                cwd=self.root, env=self.env, capture_output=True, text=True, encoding='utf-8', timeout=30)
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
        report = json.loads(result.stdout)
        self.assertEqual(report['summary']['checked'], 2)

    def test_invalid_nested_mode_is_rejected(self):
        result = subprocess.run([BINARY, 'check', str(self.mod), '--nested', 'invalid'],
                                cwd=self.root, env=self.env, capture_output=True, text=True, encoding='utf-8', timeout=30)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('--nested must be none, author or all', result.stderr)
        self.assertFalse((self.registry / 'requests').exists())



if __name__ == '__main__': unittest.main()
