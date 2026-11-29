"""Exercise the unified CLI and both embedded engines through the public interface."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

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
        for text in ('annokit', '1800', '117', 'pugixml 1.10', 'pugixml 1.15'):
            self.assertIn(text, result.stdout)
        capabilities = json.loads(self.run_cli('--capabilities').stdout)
        self.assertEqual(set(capabilities['games']), {'1800', '117'})
        for game in capabilities['games'].values():
            self.assertEqual(set(game['commands']), {'patch', 'diff', 'show', 'index'})

    def test_help_for_every_command(self):
        for command in ('patch', 'diff', 'show', 'index', 'list', 'read', 'extract'):
            with self.subTest(command=command):
                result = self.run_cli(command, '--help')
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn('annokit ' + command, result.stdout)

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
            ['patch'], ['patch', '2070', self.target, self.patch],
            ['patch', self.target, self.patch], ['index', '2070', '--source', self.root, '-o', self.output],
            ['patch', '117', self.target], ['patch', '117', self.target, self.patch, '--output'],
            ['patch', '117', self.target, self.patch, '-s', '-o', self.output],
            ['patch', '117', self.target, self.patch, '-o', self.output, '--output', self.output],
            ['diff', '1800', self.target, self.patch, '--no-output'],
            ['show', '1800', self.target, "42' or '1'='1"],
            ['show', '117', self.target, '42', '--stdin'],
            ['list', '117', '--source', self.root], ['--version', 'extra'],
            ['--capabilities', 'extra'], ['unknown'],
        ]:
            with self.subTest(args=args):
                result = self.run_cli(*args)
                self.assertNotEqual(result.returncode, 0, result.stdout)
                self.assertFalse(self.output.exists())

    def test_missing_input_and_unwritable_output_fail(self):
        for game in ('1800', '117'):
            result = self.run_cli('patch', game, self.root / 'missing.xml', self.patch, '-m', self.root, '-o', self.output)
            self.assertNotEqual(result.returncode, 0)
            self.assertFalse(self.output.exists())
            result = self.run_cli('patch', game, self.target, self.patch, '-m', self.root, '-o', self.root / 'absent/output.xml')
            self.assertNotEqual(result.returncode, 0)


if __name__ == '__main__': unittest.main()
