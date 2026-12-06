"""Native mod builds: metadata, caching, bundles, publication and patch fixtures."""
import base64
import functools
import http.server
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import zipfile

BINARY = str(Path(sys.argv.pop(1)).resolve())


class BuildTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix='annomod build ')
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.source = self.root / 'mod'
        self.output = self.root / 'out'
        self.target = self.output / '[Test] Example'

    def write(self, relative, value, source=None):
        path = (source or self.source) / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(value if isinstance(value, bytes) else value.encode('utf-8'))
        return path

    def mod(self, source=None, **options):
        metadata = {'Anno': 7, 'ModID': 'example', 'Version': '1.2.3',
                    'Category': {'English': 'Test'}, 'ModName': {'English': 'Example'},
                    'converter': [{'action': 'static', 'pattern': 'data/**/*'}, {'action': 'modinfo'}]}
        metadata.update(options)
        if metadata['Anno'] == 8:
            metadata.setdefault('Difficulty', 'unchanged')
        self.write('README.md', '# Mod\n\n## ' + metadata['Version'] + '\n\nRelease notes.\n', source)
        return self.write('modinfo.json', json.dumps(metadata), source)

    def run_cli(self, *arguments):
        return subprocess.run([BINARY, *map(str, arguments)], cwd=self.root,
                              capture_output=True, text=True, timeout=60)

    def build(self, *arguments, source=None, succeeds=True):
        result = self.run_cli('build', source or self.source, '--output', self.output, *arguments)
        if succeeds:
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        else:
            self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        return result

    def built_metadata(self, target=None):
        return json.loads(((target or self.target) / 'modinfo.json').read_text())

    def serve(self):
        directory = self.root / 'http'
        directory.mkdir(exist_ok=True)
        requested = []

        class Handler(http.server.SimpleHTTPRequestHandler):
            def do_GET(self):
                requested.append(self.path)
                super().do_GET()

            def log_message(self, *_):
                pass

        server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), functools.partial(Handler, directory=str(directory)))
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()

        def cleanup():
            server.shutdown()
            server.server_close()
            thread.join(timeout=5)

        self.addCleanup(cleanup)
        return directory, f'http://127.0.0.1:{server.server_port}', requested

    def zip_bytes(self, files, compression=zipfile.ZIP_DEFLATED):
        output = io.BytesIO()
        with zipfile.ZipFile(output, 'w', compression=compression) as archive:
            for name, content in files.items():
                archive.writestr(name, content)
        return output.getvalue()

    def test_long_paths_in_staging_and_packages(self):
        self.source = self.root / ('source-' + 'a' * 65) / ('nested-' + 'b' * 65)
        self.mod()
        relative = 'data/' + 'assets/' * 8 + 'payload.bin'
        self.write(relative, b'long path content')
        self.build('--package', '{name}-{version}.zip')
        cache = self.source / '.modcache/native-v1'
        self.assertTrue(cache.is_dir())
        self.assertGreater(len(str(cache / ('0' * 20) / 'stage-000000000000-0/output' / relative)), 260)
        self.assertEqual((self.target / relative).read_bytes(), b'long path content')
        with zipfile.ZipFile(next(self.output.glob('*.zip'))) as archive:
            self.assertEqual(archive.read('[Test] Example/' + relative), b'long path content')

    def test_defaults_copy_game_files_generate_metadata_and_leave_sources_unchanged(self):
        self.mod()
        metadata = json.loads((self.source / 'modinfo.json').read_text())
        del metadata['converter']
        self.write('modinfo.json', json.dumps(metadata))
        original = (self.source / 'modinfo.json').read_bytes()
        wanted = {'README.md': b'## 1.2.3\nDocumentation', 'banner.jpg': b'preview',
                  'data/config/test.xml': b'<Root/>', 'data/model.cfg': b'<Config/>',
                  'data/model.rdm': b'model bytes', 'data/maps/model_0.dds': b'texture bytes'}
        for name, content in wanted.items():
            self.write(name, content)
        self.write('draft.txt', 'preserved')
        self.build()
        for name, content in wanted.items():
            self.assertEqual((self.target / name).read_bytes(), content)
            self.assertEqual((self.source / name).read_bytes(), content)
        self.assertEqual((self.target / 'draft.txt').read_text(), 'preserved')
        deployed = self.built_metadata()
        self.assertEqual(deployed['Description']['English'], 'file::README.md')
        self.assertEqual(deployed['ModName']['German'], 'Example')
        self.assertEqual((self.source / 'modinfo.json').read_bytes(), original)

    def test_default_build_packages_finished_nested_tree_once_and_keeps_folder_names(self):
        self.mod()
        parent = json.loads((self.source / 'modinfo.json').read_text())
        parent.pop('converter')
        self.write('modinfo.json', json.dumps(parent))
        child = self.source / 'nested-folder'
        grandchild = child / 'another-folder'
        for root, modid in ((child, 'different-child-id'), (grandchild, 'grandchild-id')):
            self.mod(source=root, ModID=modid, ModName={'English': modid})
            metadata = json.loads((root / 'modinfo.json').read_text())
            metadata.pop('converter')
            self.write('modinfo.json', json.dumps(metadata), root)
            (root / 'README.md').unlink()  # Nested mods need no separate release notes.
        files = {'logo.png': b'logo', 'LICENSE.txt': b'license', 'extra/resource.bin': b'\x00\xff\r\n',
                 'nested-folder/data/config/test.xml': b'<ModOps/>',
                 'nested-folder/data/maps/finished.dds': b'finished DDS',
                 'nested-folder/another-folder/arbitrary/resource.dat': b'nested payload'}
        for name, content in files.items():
            self.write(name, content)
        for name in ('.git/config', '.modcache/stale', '.vanilla/secret.txt', 'out/old.zip', 'tests/input.txt'):
            self.write(name, b'excluded')
        result = self.run_cli('build', '**/modinfo.json', '--output', self.output, '--package', '{id}.zip')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual([p.name for p in self.output.glob('*.zip')], ['example.zip'])
        self.assertEqual(self.built_metadata(self.target / 'nested-folder')['ModID'], 'different-child-id')
        for name, content in files.items():
            self.assertEqual((self.target / name).read_bytes(), content)
        with zipfile.ZipFile(self.output / 'example.zip') as archive:
            for name, content in files.items():
                self.assertEqual(archive.read('[Test] Example/' + name), content)
            self.assertFalse(any('excluded' == archive.read(name).decode(errors='replace') for name in archive.namelist()))
        self.assertIn('no update required', self.build('--package', '{id}.zip').stdout)
        self.write('nested-folder/extra.txt', 'updated')
        self.build('--package', '{id}.zip')
        self.assertEqual((self.target / 'nested-folder/extra.txt').read_text(), 'updated')

    def test_default_nested_mods_coexist_with_declared_bundles(self):
        self.mod(Development={'Bundle': ['../external', './declared-child']})
        parent = json.loads((self.source / 'modinfo.json').read_text())
        parent.pop('converter')
        self.write('modinfo.json', json.dumps(parent))
        for source, modid in ((self.root / 'external', 'external-id'),
                              (self.source / 'declared-child', 'declared-id'),
                              (self.source / 'kept-name', 'nested-id')):
            self.mod(source=source, ModID=modid)
            self.write('data/payload.txt', modid, source)
        self.build()
        for folder, modid in (('external-id', 'external-id'), ('declared-child', 'declared-id'), ('kept-name', 'nested-id')):
            self.assertEqual((self.target / folder / 'data/payload.txt').read_text(), modid)
        for folder in ('declared-child', 'kept-name'):
            self.assertEqual((self.target / folder / 'modinfo.json').read_bytes(),
                             (self.source / folder / 'modinfo.json').read_bytes())

    def test_default_117_tree_includes_jsonc_nested_mods(self):
        for root, modid in ((self.source, 'example'), (self.source / 'nested', 'child')):
            self.mod(source=root, Anno=8, ModID=modid)
            metadata = json.loads((root / 'modinfo.json').read_text())
            metadata.pop('converter')
            self.write('modinfo.jsonc', '// Source metadata\n' + json.dumps(metadata), root)
            (root / 'modinfo.json').unlink()
            self.write('data/base/config/gui/texts_english.xml', '<ModOps/>', root)
        self.build('--package', '{id}.zip')
        self.assertEqual((self.target / 'nested/modinfo.jsonc').read_bytes(), (self.source / 'nested/modinfo.jsonc').read_bytes())
        self.assertFalse((self.target / 'nested/modinfo.json').exists())
        self.assertEqual((self.target / 'nested/data/base/config/gui/texts_english.xml').read_text(), '<ModOps/>')

    def test_missing_readme_or_version_chapter_fails_before_publication(self):
        self.mod()
        readme = self.source / 'README.md'
        for content in (None, '# Mod\nDescription only.', '## 1.2.2\nOld notes.',
                        '## 1.2.30\nWrong version.', '## 1.2.3\n\n## Credits\nThanks.',
                        '```markdown\n## 1.2.3\nExample only.\n```'):
            with self.subTest(content=content):
                if content is None:
                    readme.unlink()
                else:
                    readme.write_text(content)
                result = self.build('--package', '{id}.zip', succeeds=False)
                self.assertEqual(result.returncode, 1)
                self.assertIn('README.md', result.stderr)
                if content is not None:
                    self.assertIn('1.2.3', result.stderr)
                self.assertFalse(self.target.exists())
                self.assertFalse((self.source / '.modcache').exists())

    def test_readme_version_heading_forms_and_nested_sections(self):
        self.mod()
        for heading in ('## 1.2.3', '### v1.2.3', '## [1.2.3] - 2026-11-29',
                        '### 1.2.3 ###'):
            with self.subTest(heading=heading):
                self.write('README.md', '\ufeff# Mod\r\n## Changes\r\n' + heading +
                           '\r\nFixed.\r\n#### Details\r\nMore.\r\n## Credits\r\nThanks.')
                self.build('--package', '{id}.zip')

    def test_readme_validation_runs_before_cache_reuse_and_preserves_output(self):
        self.mod()
        self.write('data/file.txt', 'Original')
        self.build('--package', '{id}.zip')
        original_zip = (self.output / 'example.zip').read_bytes()
        for content in (None, '## 1.2.2\nOld notes.'):
            with self.subTest(content=content):
                readme = self.source / 'README.md'
                if content is None:
                    readme.unlink()
                else:
                    readme.write_text(content)
                self.assertEqual(self.build('--package', '{id}.zip', succeeds=False).returncode, 1)
                self.assertEqual((self.target / 'data/file.txt').read_text(), 'Original')
                self.assertEqual((self.output / 'example.zip').read_bytes(), original_zip)

    def test_all_selected_readmes_are_checked_before_any_mod_is_built(self):
        self.mod()
        self.write('data/file.txt', 'Original')
        self.build()
        self.write('data/file.txt', 'Pending')
        second = self.root / 'z-second'
        self.mod(source=second, ModID='second', ModName={'English': 'Second'})
        (second / 'README.md').unlink()
        result = self.run_cli('build', self.source, second, '--output', self.output, '--package', '{id}.zip')
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn('README.md', result.stderr)
        self.assertEqual((self.target / 'data/file.txt').read_text(), 'Original')
        self.assertFalse((second / '.modcache').exists())

    def test_normal_build_does_not_require_readme_or_current_version_notes(self):
        self.mod()
        readme = self.source / 'README.md'
        readme.unlink()
        self.build()
        self.write('README.md', '## 1.2.2\nPrevious release notes.')
        self.build()
        values = json.loads((self.source / 'modinfo.json').read_text())
        del values['Version']
        self.write('modinfo.json', json.dumps(values))
        self.build(succeeds=False)
        self.build('--no-checks')
        self.assertFalse(list(self.output.glob('*.zip')))

    def test_release_metadata_strips_build_settings_fills_languages_and_embeds_image(self):
        image = b'\xff\xd8\x00example jpeg\xff\xd9'
        self.write('base64.jpg', image)
        self.mod(Description={'English': 'first\r\nsecond', 'German': 'Deutsch\r'},
                 Development={}, bundle=[], out='${annoMods}/${modName}',
                 converter=[{'action': 'modinfo', 'content_en': True}])
        original = (self.source / 'modinfo.json').read_bytes()
        self.build()
        metadata = self.built_metadata()
        for field in ('Development', 'bundle', 'converter', 'out', 'src'):
            self.assertNotIn(field, metadata)
        self.assertEqual(metadata['Description']['English'], 'first\nsecond')
        self.assertEqual(metadata['Description']['French'], 'first\nsecond')
        self.assertEqual(metadata['Description']['German'], 'Deutsch')
        self.assertEqual(metadata['Image'], 'data:image/jpeg;base64,' + base64.b64encode(image).decode())
        self.assertEqual((self.target / 'content_en.txt').read_bytes(), b'first\r\nsecond')
        self.assertEqual((self.source / 'modinfo.json').read_bytes(), original)

    def test_custom_converter_order_and_automatic_assets_override(self):
        self.mod(converter=[{'action': 'static', 'pattern': 'data/**/*.xml'}, {'action': 'modinfo'}])
        assets = 'data/config/export/main/asset/'
        self.write(assets + 'assets.xml', '<old/>')
        self.write(assets + 'assets_.xml', '<new/>')
        self.build()
        self.assertEqual((self.target / assets / 'assets.xml').read_text(), '<new/>')
        self.assertFalse((self.target / assets / 'assets_.xml').exists())

    def test_invalid_metadata_and_converter_failures_never_publish(self):
        invalid = ['null', '[]', '42', '{', '{,}', '{"converter":[,]}',
                   json.dumps({'src': None}), json.dumps({'src': []}),
                   json.dumps({'Development': None}), json.dumps({'converter': None}),
                   json.dumps({'converter': [{'action': 'unknown'}]}),
                   json.dumps({'ModID': '../escape'}), json.dumps({'Anno': 2205})]
        for text in invalid:
            with self.subTest(metadata=text):
                self.write('modinfo.json', text)
                self.build(succeeds=False)
                self.assertFalse(any(self.output.rglob('*')))

    def test_empty_or_missing_input_and_invalid_options_fail(self):
        for arguments in [[], ['missing/modinfo.json'], ['mods/**/modinfo.json'],
                          ['--output'], ['--output', 'a', '-o', 'b'], ['--unknown']]:
            with self.subTest(arguments=arguments):
                result = self.run_cli('build', *arguments)
                self.assertNotEqual(result.returncode, 0, result.stdout)
                self.assertFalse(self.output.exists())

    def test_allow_empty_globs_are_successful_noops_with_or_without_packaging(self):
        for folder in ('mods', 'shared'):
            for extra in ([], ['--package', '{id}.zip']):
                with self.subTest(folder=folder, extra=extra):
                    result = self.run_cli('build', f'{folder}/**/modinfo.json',
                                          '--output', self.output, '--allow-empty', *extra)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    self.assertIn('skipping', result.stdout)
                    self.assertFalse(self.output.exists())
        self.mod()
        self.build()
        previous = (self.target / 'modinfo.json').read_bytes()
        (self.root / 'shared').mkdir()  # An existing but empty group is a no-op too.
        result = self.run_cli('build', 'shared/**/modinfo.json', '--output', self.output,
                              '--allow-empty', '--package', '{id}.zip')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((self.target / 'modinfo.json').read_bytes(), previous)

    def test_allow_empty_does_not_hide_missing_literals_or_invalid_globs(self):
        for input in ('missing/modinfo.json', 'mods/[bad/modinfo.json'):
            with self.subTest(input=input):
                result = self.run_cli('build', input, '--allow-empty')
                self.assertEqual(result.returncode, 1, result.stdout + result.stderr)

    def test_list_inputs_uses_native_discovery_without_building(self):
        first = self.mod(source=self.root / 'mods/first')
        second = self.mod(source=self.root / 'mods/second', ModID='second')
        jsonc = second.with_suffix('.jsonc')
        second.rename(jsonc)
        result = self.run_cli('build', 'mods/**/modinfo.{json,jsonc}', '--list-inputs')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(json.loads(result.stdout), sorted([str(first.resolve()), str(jsonc.resolve())]))
        self.assertFalse(self.output.exists())
        self.assertFalse(list(self.root.rglob('.modcache')))
        result = self.run_cli('build', 'shared/**/modinfo.json', '--allow-empty', '--list-inputs')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(json.loads(result.stdout), [])

    def test_development_path_takes_precedence_over_legacy_out(self):
        self.mod(out='legacy/${modName}', Development={'DeployPath': 'preferred/${modName}'})
        self.build()
        self.assertTrue((self.source / 'preferred/[Test] Example/modinfo.json').exists())
        self.assertFalse((self.source / 'legacy').exists())
        self.assertFalse(self.target.exists())

    def test_legacy_out_and_default_cli_output(self):
        self.mod(out='${annoMods}/legacy')
        result = self.run_cli('build', self.source)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertTrue((self.output / 'legacy/modinfo.json').exists())

    def test_cache_reuses_build_and_recovers_missing_or_modified_outputs(self):
        self.mod()
        self.write('data/a.txt', 'original')
        self.build()
        self.assertIn('no update required', self.build().stdout)
        output = self.target / 'data/a.txt'
        output.write_text('tampered')
        self.assertNotIn('no update required', self.build().stdout)
        self.assertEqual(output.read_text(), 'original')
        output.unlink()
        self.build()
        self.assertEqual(output.read_text(), 'original')
        self.write('data/a.txt', 'changed source')
        self.build()
        self.assertEqual(output.read_text(), 'changed source')

    def test_cache_force_options_and_corruption_trigger_rebuild(self):
        self.mod()
        self.build()
        self.assertIn('no update required', self.build().stdout)
        self.assertNotIn('no update required', self.build('--force').stdout)
        self.assertNotIn('no update required', self.build('--rdm4', self.root / 'unused-tool').stdout)
        self.assertIn('no update required', self.build('--rdm4', self.root / 'unused-tool').stdout)
        for state in (self.source / '.modcache/native-v1').rglob('state.json'):
            state.write_text('{truncated')
        self.assertNotIn('no update required', self.build().stdout)

    def test_cache_isolated_by_destination(self):
        self.mod()
        self.write('data/a.txt', 'source')
        self.build()
        other = self.root / 'another output'
        result = self.run_cli('build', self.source, '--output', other)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertNotIn('no update required', result.stdout)
        self.assertEqual((other / '[Test] Example/data/a.txt').read_text(), 'source')
        self.assertIn('no update required', self.build().stdout)

    def test_cache_rechecks_identity_when_switching_native_executables(self):
        self.mod()
        self.build()
        self.assertIn('no update required', self.build().stdout)
        alternate = self.root / 'different tools' / Path(BINARY).name
        alternate.parent.mkdir()
        shutil.copy2(BINARY, alternate)
        arguments = [str(alternate), 'build', str(self.source), '--output', str(self.output)]
        result = subprocess.run(arguments, capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertNotIn('no update required', result.stdout)
        result = subprocess.run(arguments, capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('no update required', result.stdout)

    def test_stale_owned_files_removed_but_local_edits_and_unmanaged_files_survive(self):
        self.mod()
        self.write('data/stale.txt', 'owned')
        self.write('data/edited.txt', 'owned')
        self.build()
        (self.target / 'data/edited.txt').write_text('user edit')
        (self.target / 'user.txt').write_text('unmanaged')
        (self.source / 'data/stale.txt').unlink()
        (self.source / 'data/edited.txt').unlink()
        self.build()
        self.assertFalse((self.target / 'data/stale.txt').exists())
        self.assertEqual((self.target / 'data/edited.txt').read_text(), 'user edit')
        self.assertEqual((self.target / 'user.txt').read_text(), 'unmanaged')

    def test_destination_cannot_equal_or_contain_source(self):
        for destination in ('.', '..'):
            with self.subTest(destination=destination):
                self.mod(Development={'DeployPath': destination})
                before = (self.source / 'modinfo.json').read_bytes()
                self.build(succeeds=False)
                self.assertEqual((self.source / 'modinfo.json').read_bytes(), before)
                self.assertFalse(self.output.exists())

    def test_owned_files_can_become_directories_and_back_without_deleting_unmanaged_content(self):
        self.mod()
        self.write('data/item', 'original file')
        self.build()
        (self.source / 'data/item').unlink()
        self.write('data/item/nested.txt', 'nested file')
        self.build()
        self.assertEqual((self.target / 'data/item/nested.txt').read_text(), 'nested file')
        (self.target / 'data/item/unmanaged.txt').write_text('keep me')
        (self.source / 'data/item/nested.txt').unlink()
        (self.source / 'data/item').rmdir()
        self.write('data/item', 'new file')
        self.build(succeeds=False)
        self.assertEqual((self.target / 'data/item/unmanaged.txt').read_text(), 'keep me')
        self.assertEqual((self.target / 'data/item/nested.txt').read_text(), 'nested file')
        (self.target / 'data/item/unmanaged.txt').unlink()
        self.build()
        self.assertEqual((self.target / 'data/item').read_text(), 'new file')

    def test_destination_cannot_overwrite_another_selected_source_mod(self):
        second = self.root / 'second'
        self.mod(source=second, ModID='second', ModName={'English': 'Second'})
        self.mod(Development={'DeployPath': '../second'})
        original = (second / 'modinfo.json').read_bytes()
        result = self.run_cli('build', self.source, second, '--output', self.output)
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((second / 'modinfo.json').read_bytes(), original)
        self.assertFalse(self.output.exists())

    def test_local_bundles_build_recursively_deduplicate_and_normalize_dependency(self):
        child = self.root / 'child'
        self.mod(source=child, ModID='child', ModName={'English': 'Child'})
        self.write('data/child.txt', 'child content', child)
        self.mod(ModDependencies=['../child', 'installed-mod'], Development={'Bundle': ['../child', '../child']})
        before = (self.source / 'modinfo.json').read_bytes()
        self.build()
        self.assertEqual(self.built_metadata()['ModDependencies'], ['child', 'installed-mod'])
        self.assertEqual((self.target / 'child/data/child.txt').read_text(), 'child content')
        self.assertEqual(self.built_metadata(self.target / 'child')['ModID'], 'child')
        self.assertEqual((self.source / 'modinfo.json').read_bytes(), before)

    def test_local_bundle_cycles_fail_without_replacing_previous_output(self):
        self.mod()
        self.build()
        previous = (self.target / 'modinfo.json').read_bytes()
        self.mod(Development={'Bundle': ['../child']})
        self.mod(source=self.root / 'child', Development={'Bundle': ['../mod']})
        result = self.build(succeeds=False)
        self.assertIn('cycle', result.stderr.lower())
        self.assertEqual((self.target / 'modinfo.json').read_bytes(), previous)
        self.assertFalse((self.target / 'child').exists())

    @unittest.skipUnless(shutil.which('curl'), 'HTTP bundles require curl')
    def test_http_bundle_extraction_deduplication_and_dependency_normalization_both_games(self):
        directory, origin, requests = self.serve()
        archive = self.zip_bytes({'Downloaded Name/modinfo.json': json.dumps({'ModID': 'shared', 'Version': '1.0.0', 'Category': {'English': 'Shared'}, 'ModName': {'English': 'Shared'}}),
                                  'Downloaded Name/data/value.txt': 'bundle payload'})
        (directory / 'shared.zip').write_bytes(archive)
        url = origin + '/shared.zip'
        for game in (7, 8):
            with self.subTest(game=game):
                source = self.root / f'game{game}'
                required = {'ModDependencies': [url, 'installed']} if game == 7 else {'Dependencies': {'Require': [url, 'installed']}}
                self.mod(source=source, Anno=game, ModName={'English': f'Game {game}'},
                         Development={'Bundle': [url]}, **required)
                original = (source / 'modinfo.json').read_bytes()
                self.build(source=source)
                target = self.output / f'[Test] Game {game}'
                deployed = self.built_metadata(target)
                normalized = deployed['ModDependencies'] if game == 7 else deployed['Dependencies']['Require']
                self.assertEqual(normalized, ['shared', 'installed'])
                self.assertEqual((target / 'shared/data/value.txt').read_text(), 'bundle payload')
                self.assertEqual((source / 'modinfo.json').read_bytes(), original)
                self.assertIn('no update required', self.build(source=source).stdout)
        self.assertEqual(requests, ['/shared.zip', '/shared.zip'])

    @unittest.skipUnless(shutil.which('curl'), 'HTTP bundles require curl')
    def test_unsafe_or_corrupt_archives_and_http_errors_preserve_previous_output(self):
        directory, origin, _ = self.serve()
        self.mod()
        self.build()
        previous = (self.target / 'modinfo.json').read_bytes()
        archives = {
            'traversal.zip': self.zip_bytes({'../escaped.txt': 'bad'}),
            'absolute.zip': self.zip_bytes({'/escaped.txt': 'bad'}),
            'drive.zip': self.zip_bytes({'C:/escaped.txt': 'bad'}),
            'invalid.zip': b'not a zip archive',
        }
        content = b'UNIQUE BUNDLE PAYLOAD'
        corrupt = bytearray(self.zip_bytes({'bundle/value.txt': content}, zipfile.ZIP_STORED))
        corrupt[corrupt.index(content)] ^= 1
        archives['crc.zip'] = bytes(corrupt)
        for name, archive in archives.items():
            (directory / name).write_bytes(archive)
        for name in [*archives, 'missing.zip']:
            with self.subTest(archive=name):
                self.mod(Development={'Bundle': [origin + '/' + name]})
                self.build(succeeds=False)
                self.assertEqual((self.target / 'modinfo.json').read_bytes(), previous)
                self.assertEqual({p.relative_to(self.target).as_posix() for p in self.target.rglob('*') if p.is_file()},
                                 {'modinfo.json'})
                self.assertFalse((self.root / 'escaped.txt').exists())
                self.assertFalse(any(self.source.glob('.modcache/native-v1/*/stage-*')))

    def fixtures(self, game, expectation='<Root>\n<Value>after</Value>\n</Root>\n'):
        self.mod(Anno=game)
        asset = 'data/base/config/export/assets.xml' if game == 8 else 'data/config/export/main/asset/assets.xml'
        self.write(asset, '<ModOps><ModOp Type="replace" Path="/Root/Value"><Value>after</Value></ModOp></ModOps>')
        self.write('tests/nested/simple-input.xml', '<Root><Value>before</Value></Root>')
        self.write('tests/nested/simple-expectation.xml', expectation)

    def test_build_runs_patch_fixtures_with_both_embedded_engines(self):
        for game in (7, 8):
            with self.subTest(game=game):
                self.fixtures(game)
                result = self.build('--force')
                self.assertIn('simple-input.xml OK', result.stdout)

    def test_failed_or_missing_expectation_prevents_publication(self):
        self.fixtures(7)
        self.write('data/version.txt', 'original')
        self.build()
        previous = (self.target / 'modinfo.json').read_bytes()
        self.mod(Version='2.0.0')
        self.write('data/version.txt', 'pending update')
        self.write('tests/nested/simple-expectation.xml', '<Root><Value>wrong')
        self.build(succeeds=False)
        self.assertEqual((self.target / 'modinfo.json').read_bytes(), previous)
        self.assertEqual((self.target / 'data/version.txt').read_text(), 'original')
        (self.source / 'tests/nested/simple-expectation.xml').unlink()
        self.build(succeeds=False)
        self.assertEqual((self.target / 'modinfo.json').read_bytes(), previous)
        self.assertEqual((self.target / 'data/version.txt').read_text(), 'original')

    def test_assets_reproducible_by_default_with_explicit_refresh_available(self):
        self.mod()
        asset = 'data/config/export/main/asset/assets_.xml'
        self.write(asset, '<ModOps/>')
        self.build()
        output = self.target / asset.replace('assets_.xml', 'assets.xml')
        self.assertEqual(output.read_text(), '<ModOps/>')
        self.build('--force')
        self.assertEqual(output.read_text(), '<ModOps/>')
        self.build('--refresh-assets')
        self.assertIn('force cache refresh:', output.read_text())
        self.build()
        self.assertEqual(output.read_text(), '<ModOps/>')

    def test_cached_deploy_refreshes_assets_without_rewriting_other_files_including_bundles(self):
        child = self.root / 'child'
        self.mod(source=child, ModID='different-child-id', ModName={'English': 'Child'})
        self.mod(Development={'Bundle': ['../child']})
        asset = 'data/config/export/main/asset/assets_.xml'
        self.write(asset, '<ModOps/>')
        self.write(asset, '<ModOps/>', child)
        self.write('data/model.rdm', 'model bytes')
        self.build('--refresh-assets')
        model = self.target / 'data/model.rdm'
        main = self.target / asset.replace('assets_.xml', 'assets.xml')
        nested = self.target / 'different-child-id' / asset.replace('assets_.xml', 'assets.xml')
        before = (model.stat().st_mtime_ns, main.read_bytes(), nested.read_bytes())
        result = self.build('--refresh-assets')
        self.assertIn('conversion cache reused', result.stdout)
        self.assertEqual(model.stat().st_mtime_ns, before[0])
        self.assertNotEqual(main.read_bytes(), before[1])
        self.assertNotEqual(nested.read_bytes(), before[2])
        self.assertEqual(main.read_bytes().count(b'force cache refresh:'), 1)
        self.assertEqual(nested.read_bytes().count(b'force cache refresh:'), 1)

    def test_pre_cancelled_build_does_not_create_output_or_cache(self):
        self.mod()
        marker = self.root / 'cancel build'
        marker.write_text('cancel')
        result = self.build('--cancel-file', marker, succeeds=False)
        self.assertIn('cancelled', result.stderr.lower())
        self.assertFalse(self.output.exists())
        self.assertFalse((self.source / '.modcache').exists())

    def test_cancellation_marker_path_is_not_part_of_conversion_cache_identity(self):
        self.mod()
        self.build('--cancel-file', self.root / 'first marker')
        result = self.build('--cancel-file', self.root / 'second marker')
        self.assertIn('no update required', result.stdout)

    def test_cancelling_running_converter_stops_its_children_and_preserves_deployment(self):
        self.mod()
        self.write('data/original.txt', 'installed content')
        self.build()
        previous = (self.target / 'modinfo.json').read_bytes()
        script = self.source / 'data/slow_diff.png'
        started, descendant, finished = (self.root / name for name in ('converter started', 'descendant started', 'descendant finished'))
        child_code = ("from pathlib import Path; import os,time; "
                      f"Path({str(descendant)!r}).write_text(str(os.getpid())); "
                      f"time.sleep(30); Path({str(finished)!r}).write_text('completed')")
        self.write('data/slow_diff.png',
                   'from pathlib import Path\nimport os,subprocess,sys,time\n'
                   f'Path({str(started)!r}).write_text(str(os.getpid()))\n'
                   f'subprocess.Popen([sys.executable, "-c", {child_code!r}])\n'
                   'time.sleep(30)\n')
        self.mod(Version='2.0.0', converter=[{'action': 'texture', 'pattern': 'data/*_diff.png', 'lods': 0},
                                            {'action': 'modinfo'}])
        marker = self.root / 'cancel build'
        command = [BINARY, 'build', str(self.source), '--output', str(self.output),
                   '--annotex', sys.executable, '--cancel-file', str(marker)]
        process = subprocess.Popen(command, cwd=self.root, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            deadline = time.monotonic() + 10
            while not (started.exists() and descendant.exists()) and process.poll() is None and time.monotonic() < deadline:
                time.sleep(0.01)
            self.assertTrue(started.exists() and descendant.exists(), 'Converter and descendant did not start')
            marker.write_text('cancel')
            stdout, stderr = process.communicate(timeout=10)
            self.assertNotEqual(process.returncode, 0, stdout + stderr)
            self.assertIn('cancelled', stderr.lower())
            self.assertEqual((self.target / 'modinfo.json').read_bytes(), previous)
            self.assertEqual((self.target / 'data/original.txt').read_text(), 'installed content')
            self.assertFalse((self.target / 'data/slow_diff.dds').exists())
            self.assertFalse(finished.exists())
            self.assertFalse(any(self.source.glob('.modcache/native-v1/*/stage-*')))
        finally:
            if process.poll() is None:
                # Failure cleanup only; on success the native job/process-group
                # cancellation must already have terminated the whole subtree.
                for path in (started, descendant):
                    if path.exists():
                        pid = int(path.read_text())
                        if os.name == 'nt':
                            subprocess.run(['taskkill', '/pid', str(pid), '/t', '/f'], capture_output=True)
                        else:
                            try:
                                os.kill(pid, 9)
                            except ProcessLookupError:
                                pass
                process.kill()
                process.communicate(timeout=10)

    def test_cancellation_after_publication_starts_finishes_the_entire_commit(self):
        self.mod()
        files = [f'data/{index:04}.txt' for index in range(512)]
        for path in files:
            self.write(path, 'old content\n' * 300)
        self.build()
        self.mod(Version='2.0.0')
        for path in files:
            self.write(path, 'new content\n' * 300)
        marker = self.root / 'late cancel'
        command = [BINARY, 'build', str(self.source), '--output', str(self.output), '--cancel-file', str(marker)]
        process = subprocess.Popen(command, cwd=self.root, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            first = self.target / files[0]
            deadline = time.monotonic() + 20
            while first.read_text().startswith('old') and process.poll() is None and time.monotonic() < deadline:
                time.sleep(0.001)
            self.assertTrue(first.read_text().startswith('new'), 'Publication did not start')
            marker.write_text('cancel')
            stdout, stderr = process.communicate(timeout=20)
            self.assertEqual(process.returncode, 0, stdout + stderr)
            self.assertEqual(self.built_metadata()['Version'], '2.0.0')
            for path in files:
                self.assertEqual((self.target / path).read_text(), 'new content\n' * 300)
            self.assertFalse(any(self.source.glob('.modcache/native-v1/*/stage-*')))
            self.assertIn('no update required', self.build().stdout)
        finally:
            if process.poll() is None:
                process.kill()
                process.communicate(timeout=10)


if __name__ == '__main__':
    unittest.main()
