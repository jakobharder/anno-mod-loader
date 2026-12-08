"""Exercise the unified CLI and both embedded engines through the public interface."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET

BINARY = str(Path(sys.argv.pop(1)).resolve())


class CliTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.target = self.root / 'original.xml'
        self.patch = self.root / 'patch.xml'
        self.output = self.root / 'patched.xml'
        self.target.write_text('<Assets><Asset><Values><Standard><GUID>42</GUID><Name>Before</Name></Standard></Values></Asset></Assets>')
        self.body = '<ModOps><ModOp Type="replace" GUID="42" Path="/Values/Standard/Name"><Name>After</Name></ModOp></ModOps>'
        self.patch.write_text(self.body)

    def run_cli(self, *args, **kwargs):
        return subprocess.run([BINARY, *map(str, args)], cwd=self.root,
                              capture_output=True, text=True, timeout=30, **kwargs)

    def test_versions_and_game_capabilities(self):
        result = self.run_cli('--version')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertRegex(result.stdout.splitlines()[0], r'^annomod \d+\.\d+\.\d+(?:[-+][0-9A-Za-z.+-]+)?$')
        version = result.stdout.splitlines()[0].removeprefix('annomod ')
        for text in ('Anno 1800: loader 10.2, pugixml 1.10', 'Anno 117: loader 11.3-dev, pugixml 1.15'):
            self.assertIn(text, result.stdout)
        result = self.run_cli('--capabilities')
        self.assertEqual(result.returncode, 0, result.stderr)
        capabilities = json.loads(result.stdout)
        self.assertEqual(capabilities['tool'], 'annomod')
        self.assertEqual(capabilities['version'], version)
        self.assertEqual(set(capabilities['games']), {'1800', '117', '2070'})
        self.assertEqual(capabilities['gameDataVersion'], 2)
        self.assertEqual(capabilities['fcVersion'], 1)
        self.assertEqual(capabilities['rdpVersion'], 1)
        self.assertEqual(capabilities['buildVersion'], 1)
        self.assertEqual(capabilities['buildZipVersion'], 1)
        self.assertEqual(set(capabilities['commands']),
                         {'patch', 'diff', 'show', 'index', 'list', 'read', 'extract', 'fc', 'rdp', 'build', 'check', 'serve'})
        for name, game in capabilities['games'].items():
            expected = {'patch', 'diff', 'show', 'build', 'check'}
            if name != '2070': expected.add('index')
            self.assertEqual(set(game['commands']), expected)

    def test_help_for_every_command(self):
        for command in ('patch', 'diff', 'show', 'index', 'list', 'read', 'extract', 'fc', 'build', 'check'):
            with self.subTest(command=command):
                result = self.run_cli(command, '--help')
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn('annomod ' + command, result.stdout)

    def test_help_uses_positional_sources_and_rda_for_patch_commands(self):
        for command in ('extract', 'list', 'read', 'index'):
            result = self.run_cli(command, '--help')
            usage = result.stdout.splitlines()[0]
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn('<source>', usage)
            self.assertNotIn('--rda', usage)
            self.assertNotIn('--source', usage)
        for command in ('patch', 'diff', 'show', 'check', 'build'):
            result = self.run_cli(command, '--help')
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn('--rda', result.stdout)

    def test_both_engines_patch_show_and_diff(self):
        for game in ('1800', '117'):
            with self.subTest(game=game):
                result = self.run_cli('patch', game, self.target, self.patch, '--mod', self.root, '--output', self.output)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn('<Name>After</Name>', self.output.read_text())
                result = self.run_cli('show', game, self.output, '42')
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn('<Name>After</Name>', result.stdout)
                result = self.run_cli('diff', game, self.target, self.patch, '-m', self.root)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                _, patched, original = result.stdout.split('##annodiff##')
                self.assertIn('<Name>After</Name>', patched)
                self.assertIn('<Name>Before</Name>', original)

    def test_unchanged_diffs_explain_empty_results_without_changing_patch_output(self):
        comment = '<!-- No changes with the current options. -->'
        patches = (self.body.replace('After', 'Before'),
                   self.body.replace('<ModOp ', '<ModOp Condition="false()" '), '<ModOps/>')
        for game in ('1800', '117', '2070'):
            for body in patches:
                with self.subTest(game=game, body=body):
                    self.patch.write_text(body)
                    result = self.run_cli('diff', game, self.target, self.patch, '-m', self.root)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    _, patched, original = result.stdout.split('##annodiff##')
                    for side in (patched, original):
                        self.assertEqual(side.count(comment), 1)
                        self.assertEqual(ET.fromstring(side).tag, 'Assets')
                        self.assertEqual(len(ET.fromstring(side)), 0)
                    result = self.run_cli('patch', game, self.target, self.patch, '-m', self.root, '-o', self.output)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    self.assertNotIn(comment, self.output.read_text())
                    self.assertEqual(ET.parse(self.output).findtext('.//Name'), 'Before')

    def test_changed_diffs_do_not_claim_no_changes_on_an_empty_side(self):
        added = '<Asset><Values><Standard><GUID>43</GUID></Standard></Values></Asset>'
        patches = (self.body, '<ModOps><ModOp Type="add" Path="/Assets">' + added + '</ModOp></ModOps>',
                   '<ModOps><ModOp Type="remove" GUID="42"/></ModOps>')
        for game in ('1800', '117', '2070'):
            for body in patches:
                with self.subTest(game=game, body=body):
                    self.patch.write_text(body)
                    result = self.run_cli('diff', game, self.target, self.patch, '-m', self.root)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    _, patched, original = result.stdout.split('##annodiff##')
                    self.assertNotIn('No changes', patched + original)
                    self.assertTrue(len(ET.fromstring(patched)) or len(ET.fromstring(original)))

    def test_stdin_no_output_and_diff_output_file(self):
        for game in ('1800', '117'):
            with self.subTest(game=game):
                self.patch.unlink(missing_ok=True)
                result = self.run_cli('patch', game, self.target, self.patch, '-m', self.root, '--stdin', '--no-output', input=self.body)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertFalse(self.output.exists())
                result = self.run_cli('diff', game, self.target, self.patch, '-m', self.root, '--stdin', '-o', self.output, input=self.body)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn('##annodiff##', self.output.read_text())
                self.output.unlink()

    def test_invalid_invocations_fail_before_writing(self):
        for args in [
            ['patch'], ['patch', '2205', self.target, self.patch],
            ['patch', self.target, self.patch], ['index', '2070', '--source', self.root, '-o', self.output],
            ['patch', '117', self.target], ['patch', '117', self.target, self.patch, '--output'],
            ['patch', '117', self.target, self.patch, '-s', '-o', self.output],
            ['patch', '117', self.target, self.patch, '-o', self.output, '--output', self.output],
            ['diff', '1800', self.target, self.patch, '--no-output'],
            ['show', '1800', self.target, "42' or '1'='1"], ['show', '117', self.target, ''],
            ['show', '117', self.target, '42', '--stdin'],
            ['list', '117', '--source', self.root], ['--version', 'extra'],
            ['--capabilities', 'extra'], ['unknown'],
        ]:
            with self.subTest(args=args):
                result = self.run_cli(*args)
                self.assertNotEqual(result.returncode, 0, result.stdout)
                self.assertFalse(self.output.exists())

    def test_output_cannot_alias_an_input(self):
        alias = self.root / 'alias.xml'
        alias.hardlink_to(self.target)
        for game in ('1800', '117'):
            for command in ('patch', 'diff', 'show'):
                for output in (self.target, alias):
                    with self.subTest(game=game, command=command, output=output):
                        before = self.target.read_bytes()
                        result = self.run_cli(command, game, self.target,
                            '42' if command == 'show' else self.patch, '-o', output)
                        self.assertNotEqual(result.returncode, 0)
                        self.assertEqual(self.target.read_bytes(), before)
                        self.assertIn('must not overwrite', result.stderr)
        before = self.patch.read_bytes()
        result = self.run_cli('diff', '117', self.target, self.patch, '-o', self.patch)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.patch.read_bytes(), before)

    def test_invalid_targets_and_missing_inputs_preserve_existing_output(self):
        valid_target = self.target.read_text()
        for game in ('1800', '117'):
            for command in ('patch', 'diff', 'show'):
                for invalid in ('target', 'missing-patch'):
                    if command == 'show' and invalid != 'target': continue
                    with self.subTest(game=game, command=command, invalid=invalid):
                        self.target.write_text('<Assets>' if invalid == 'target' else valid_target)
                        self.patch.write_text(self.body[:-9] if invalid == 'patch' else self.body)
                        if invalid == 'missing-patch': self.patch.unlink()
                        self.output.write_text('keep existing output')
                        result = self.run_cli(command, game, self.target,
                            '42' if command == 'show' else self.patch, '-o', self.output)
                        self.assertNotEqual(result.returncode, 0, result.stdout)
                        self.assertEqual(self.output.read_text(), 'keep existing output')
                        self.assertFalse(list(self.root.glob('.annomod-output-*')))

    def test_invalid_mod_xml_is_a_logged_diagnostic(self):
        for game in ('1800', '117', '2070'):
            with self.subTest(game=game):
                self.patch.write_text('<ModOps>')
                result = self.run_cli('patch', game, self.target, self.patch, '-m', self.root, '--no-output')
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn('[error]', result.stdout + result.stderr)

    def test_mod_errors_and_warnings_remain_successful(self):
        for game in ('1800', '117'):
            with self.subTest(game=game):
                self.patch.write_text('<ModOps><Include File="missing.xml"/></ModOps>')
                result = self.run_cli('patch', game, self.target, self.patch, '-m', self.root, '--no-output')
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn('[error]', result.stdout)
                self.patch.write_text('<ModOps><ModOp Type="remove" Path="/Missing"/></ModOps>')
                result = self.run_cli('patch', game, self.target, self.patch, '-m', self.root, '--no-output')
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn('[warning]', result.stdout)

    def test_successful_outputs_replace_existing_files(self):
        for game in ('1800', '117'):
            for command in ('patch', 'diff', 'show'):
                with self.subTest(game=game, command=command):
                    self.output.write_text('previous result')
                    result = self.run_cli(command, game, self.target,
                        '42' if command == 'show' else self.patch, '-o', self.output)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    self.assertNotIn('previous result', self.output.read_text())
                    self.assertFalse(list(self.root.glob('.annomod-output-*')))

    def test_no_output_accepts_a_target_named_like_the_default_output(self):
        target = self.root / 'patched.xml'
        self.target.rename(target)
        before = target.read_bytes()
        for game in ('1800', '117'):
            result = self.run_cli('patch', game, target, self.patch, '--no-output')
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertEqual(target.read_bytes(), before)
            self.assertFalse(list(self.root.glob('.annomod-output-*')))

    def test_missing_input_and_unwritable_output_fail(self):
        for game in ('1800', '117'):
            result = self.run_cli('patch', game, self.root / 'missing.xml', self.patch, '-m', self.root, '-o', self.output)
            self.assertNotEqual(result.returncode, 0)
            self.assertFalse(self.output.exists())
            result = self.run_cli('patch', game, self.target, self.patch, '-m', self.root, '-o', self.root / 'absent/output.xml')
            self.assertNotEqual(result.returncode, 0)


if __name__ == '__main__': unittest.main()
