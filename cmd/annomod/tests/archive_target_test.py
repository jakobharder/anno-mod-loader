"""Archive-backed patch, diff and show targets preserve both engines' behavior."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from rda_fixture import archive

BINARY = str(Path(sys.argv.pop(1)).resolve())


class ArchiveTargets(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix='anno archive 日本語 ')
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)

    def cli(self, *args, ok=True, **kwargs):
        result = subprocess.run([BINARY, *map(str, args)], cwd=self.root, capture_output=True, timeout=30, **kwargs)
        self.assertEqual(result.returncode == 0, ok, result.stdout.decode() + result.stderr.decode())
        return result

    def test_archive_and_source_targets_match_files_for_both_games(self):
        for game in ['1800', '117']:
            relative = 'data/base/config/export/assets.xml' if game == '117' else 'data/config/export/main/asset/assets.xml'
            for flags in [0, 1, 3, 7]:
                with self.subTest(game=game, flags=flags):
                    original = b'<Assets><Asset><Values><Standard><GUID>42</GUID><Name>Before</Name></Standard></Values></Asset></Assets>'
                    source = self.root / 'game'
                    rda = source / 'maindata' / ('config.rda' if game == '117' else 'data0.rda')
                    archive(rda, {relative: original}, flags, legacy=game == '1800')
                    target = self.root / 'original.xml'; target.write_bytes(original)
                    patch = self.root / 'patch.xml'
                    content = b'<ModOps><ModOp Type="replace" GUID="42" Path="/Values/Standard/Name"><Name>After</Name></ModOp></ModOps>'
                    patch.write_bytes(b'<ModOps/>')
                    extracted = self.root / 'extracted'
                    member = extracted / relative; member.parent.mkdir(parents=True, exist_ok=True); member.write_bytes(original)
                    for args in [[target], [str(rda) + ':' + relative], [relative, '--source', source], [relative, '--source', extracted],
                                 [relative, '--rda', source], [relative, '--rda', extracted]]:
                        output = self.root / 'patched.xml'
                        self.cli('patch', game, *args, patch, '-m', self.root, '-i', 'patch.xml', '-o', output, input=content)
                        self.assertIn(b'<Name>After</Name>', output.read_bytes())
                        self.cli('patch', game, *args, patch, '-m', self.root, '--stdin', '-s', input=content)
                        result = self.cli('diff', game, *args, patch, '-m', self.root, '--stdin', input=content)
                        file_result = self.cli('diff', game, target, patch, '-m', self.root, '--stdin', input=content)
                        self.assertEqual(result.stdout.split(b'##annodiff##')[1:], file_result.stdout.split(b'##annodiff##')[1:])
                        self.assertIn(b'<Name>Before</Name>', self.cli('show', game, *args, '42').stdout)
                    self.assertEqual(target.read_bytes(), original)

    def test_source_aliases_cannot_be_combined(self):
        for command in ('patch', 'diff', 'show'):
            result = self.cli(command, '117', 'data/test.xml', '42',
                              '--rda', self.root, '--source', self.root, ok=False)
            self.assertIn(b'Duplicate', result.stderr)

    def test_game_source_uses_patch_precedence_and_generic_diff_prerequisites(self):
        for game in ['1800', '117']:
            with self.subTest(game=game):
                source = self.root / game
                relative = 'data/config/engine/camera.xml'
                archive(source / 'maindata/data0.rda', {relative: b'<Camera><Zoom>1</Zoom></Camera>'})
                winning = source / 'maindata/data20.rda'
                archive(winning, {relative: b'<Camera><Zoom>2</Zoom></Camera>'})
                mod = self.root / 'mod'; patch = mod / relative
                patch.parent.mkdir(parents=True, exist_ok=True)
                patch.write_text('<ModOps><ModOp Type="replace" Path="/Camera/Shared"><Shared>main</Shared></ModOp></ModOps>')
                dependency = self.root / 'dependency'
                dep = dependency / relative; dep.parent.mkdir(parents=True, exist_ok=True)
                dep.write_text('<ModOps><ModOp Type="add" Path="/Camera"><Shared>dependency</Shared></ModOp></ModOps>')
                result = self.cli('diff', game, relative, patch, '--source', source, '-m', mod, '-p', dependency)
                _, after, before = result.stdout.split(b'##annodiff##')
                self.assertIn(b'<Zoom>2</Zoom>', before)
                self.assertIn(b'<Shared>dependency</Shared>', before)
                self.assertIn(b'<Shared>main</Shared>', after)
                for output in [winning, source / 'maindata/data0.rda', self.root / 'archive-alias.rda']:
                    if output.name == 'archive-alias.rda':
                        output.unlink(missing_ok=True); output.hardlink_to(winning)
                    self.cli('patch', game, relative, patch, '--source', source, '-m', mod, '-o', output, ok=False)
                self.assertIn(relative, self.cli('list', '--source', winning, '--json').stdout.decode())

    def test_missing_invalid_and_conflicting_targets_preserve_outputs(self):
        rda = self.root / 'game.RDA'; relative = 'data/assets.xml'
        archive(rda, {relative: b'<Assets/>'})
        patch = self.root / 'patch.xml'; patch.write_text('<ModOps/>')
        output = self.root / 'output.xml'; output.write_text('keep')
        for target, options in [(str(rda) + ':missing.xml', []), (str(rda) + ':../escape.xml', []),
                                (str(rda) + ':', []), (str(rda) + ':' + relative, ['--source', rda]),
                                ('C:\\game\\data.RDA:' + relative, [])]:
            self.cli('patch', '117', target, patch, *options, '-o', output, ok=False)
            self.assertEqual(output.read_text(), 'keep')
        self.cli('show', '117', str(rda) + ':' + relative, '42', '-o', rda, ok=False)
        self.assertEqual(json.loads(self.cli('list', '--source', rda, '--json').stdout)[0]['path'], relative)

    def test_infotip_member_uses_its_logical_filename(self):
        source = self.root / 'infotips.xml'
        source.write_text('<InfoTips><InfoTipData><Guid>123</Guid><InfoElement Type="26"><Icon/></InfoElement></InfoTipData></InfoTips>')
        patch = self.root / 'export.bin.xml'; patch.write_text('<ModOps/>')
        binary = self.root / 'export.bin'
        self.cli('patch', '117', source, patch, '-o', binary)
        relative = 'data/infotips/export.bin'
        rda = self.root / 'infotips.rda'; archive(rda, {relative: binary.read_bytes()}, 7)
        result = self.cli('show', '117', str(rda) + ':' + relative, '123')
        self.assertIn(b'<Guid>123</Guid>', result.stdout)
        self.cli('diff', '117', str(rda) + ':' + relative, patch)

    def test_fc_member_uses_its_logical_extension(self):
        fixture = Path(__file__).parent / 'data/legacy.fc'
        relative = 'data/graphics/test.fc'
        rda = self.root / 'models.rda'; archive(rda, {relative: fixture.read_bytes()}, 7)
        patch = self.root / 'test.fc.xml'; patch.write_text('<ModOps/>')
        for game in ['1800', '117']:
            output = self.root / 'patched.fc'
            self.cli('patch', game, str(rda) + ':' + relative, patch, '-o', output)
            plain = self.root / 'plain.fc'
            self.cli('patch', game, fixture, patch, '-o', plain)
            self.assertEqual(output.read_bytes(), plain.read_bytes())


if __name__ == '__main__':
    unittest.main()
