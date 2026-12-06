"""Build file selection through the public CLI, including legacy converter globs."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

BINARY = str(Path(sys.argv.pop(1)).resolve())


class BuildGlobs(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.source = self.root / 'mod'
        self.source.mkdir()
        self.output = self.root / 'out'

    def write(self, name, text='fixture'):
        path = self.source / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
        return path

    def build(self, pattern, files, jsonc=False):
        for name in files:
            self.write(name, name)
        config = {'ModID': 'glob-test', 'Version': '1.0.0', 'Category': {'English': 'Test'},
                  'ModName': {'English': 'Glob'}, 'converter': [
                      {'action': 'static', 'pattern': pattern}, {'action': 'modinfo'}]}
        text = json.dumps(config)
        if jsonc:
            text = '// Comment with commas, braces {}, and slashes //\n' + text[:-1] + ',\n}'
        metadata = self.write('modinfo.jsonc' if jsonc else 'modinfo.json', text)
        result = subprocess.run([BINARY, 'build', str(metadata), '--output', str(self.output)],
                                cwd=self.root, capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        target = self.output / '[Test] Glob'
        selected = {p.relative_to(target).as_posix() for p in target.rglob('*') if p.is_file()}
        selected.discard('modinfo.json')
        for name in selected:
            self.assertEqual((target / name).read_text(), name)
        return selected

    def test_globstar_matches_zero_or_multiple_directories(self):
        files = ['data/a.xml', 'data/one/a.xml', 'data/one/two/a.xml',
                 'data/a.txt', 'other/a.xml', 'data/.hidden/a.xml']
        self.assertEqual(self.build('data/**/*.xml', files), set(files[:3]))

    def test_nested_brace_alternatives_and_jsonc_preserve_pattern_commas(self):
        files = ['data/a.txt', 'products/a.txt', 'shared/nested/a.xml', 'elsewhere/a.txt']
        self.assertEqual(self.build('{data,{products,shared/nested}}/*.{txt,xml}', files, jsonc=True),
                         set(files[:3]))

    def test_model_negation_excludes_propsonly_prefix(self):
        files = ['data/model.gltf', 'data/a/model.gltf', 'data/propsonly.gltf',
                 'data/a/propsonly_test.gltf', 'shared/a/xpropsonly.gltf',
                 'products/a/model.gltf', 'other/model.gltf']
        self.assertEqual(self.build('{data,products,shared}/**/!(propsonly)*.gltf', files),
                         {files[i] for i in (0, 1, 4, 5)})

    def test_default_static_pattern(self):
        pattern = ('{banner.*,content*.txt,!(imya)*.md,data/config/**/*,**/*.include.xml,'
                   'data/infotips/*,data/**/*.fc.xml,data/**/*.cfg.xml,**/icon*.png,**/*.lua}')
        wanted = ['banner.jpg', 'content_en.txt', 'README.md', 'data/config/a.xml',
                  'data/config/nested/a.xml', 'other/a.include.xml', 'data/infotips/a.xml',
                  'data/a.fc.xml', 'data/nested/a.cfg.xml', 'data/icon1.png', 'data/a.lua']
        excluded = ['imya.md', 'imya-readme.md', 'data/model.gltf', 'elsewhere/a.xml',
                    'data/infotips/nested/a.xml', '.hidden.md']
        self.assertEqual(self.build(pattern, wanted + excluded), set(wanted))

    def test_texture_names_include_plus_literal_and_case_is_sensitive(self):
        pattern = '{data,products,shared}/**/*_{diff,norm,height,metal,mask,rga,r_a,r_a+b}.png'
        wanted = ['data/a_diff.png', 'products/a/a_norm.png', 'shared/a_r_a+b.png']
        self.assertEqual(self.build(pattern, wanted + ['data/upper_DIFF.png', 'data/a_r_ab.png']), set(wanted))

    def test_question_and_negated_character_class(self):
        wanted = ['data/d1.txt', 'data/z9.txt']
        self.assertEqual(self.build('data/[!a-c]?.txt', wanted + ['data/a1.txt', 'data/dd1.txt']), set(wanted))

    def test_positive_and_nested_negative_extglobs(self):
        wanted = ['data/foo.txt', 'data/baz.txt', 'data/barred.txt']
        self.assertEqual(self.build('data/@(foo|!(bar)).txt', wanted + ['data/bar.txt']), set(wanted))

    def test_hidden_paths_require_explicit_dot_segments(self):
        wanted = ['data/.hidden/a.xml', 'data/deep/.hidden/b.xml']
        self.assertEqual(self.build('data/**/.hidden/*.xml', wanted + ['data/a.xml', 'data/.hidden/.a.xml']),
                         set(wanted))

    def test_generated_and_hidden_directories_are_not_walked_implicitly(self):
        self.assertEqual(self.build('**/*.txt', ['data/a.txt', 'out/a.txt', '.modcache/a.txt', '.git/a.txt']),
                         {'data/a.txt'})

    def test_explicit_output_directory_is_selectable(self):
        self.assertEqual(self.build('out/*.txt', ['out/a.txt', 'data/a.txt']), {'out/a.txt'})

    def test_literal_parentheses_are_preserved(self):
        self.assertEqual(self.build('data/model (Jakob).txt', ['data/model (Jakob).txt', 'data/model.txt']),
                         {'data/model (Jakob).txt'})

    def test_input_discovery_supports_json_and_jsonc_and_excludes_generated_mods(self):
        for folder, extension in [('first', 'json'), ('second', 'jsonc'),
                                  ('.git/hidden', 'json'), ('out/generated', 'json')]:
            location = self.root / 'mods' / folder
            location.mkdir(parents=True)
            (location / ('modinfo.' + extension)).write_text(json.dumps({
                'ModID': folder, 'Version': '1.0.0', 'Category': {'English': 'Test'}, 'ModName': {'English': folder},
                'converter': [{'action': 'modinfo'}]}))
        result = subprocess.run([BINARY, 'build', 'mods/**/modinfo.{json,jsonc}', '--output', str(self.output)],
                                cwd=self.root, capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual({p.parent.name for p in self.output.rglob('modinfo.json')},
                         {'[Test] first', '[Test] second'})

    def test_invalid_globs_fail_without_publishing_output(self):
        for pattern in ('data/[abc', 'data/{a,b', 'data/!(abc', 'data/[z-a].txt'):
            with self.subTest(pattern=pattern):
                metadata = self.write('modinfo.json', json.dumps({
                    'ModID': 'glob-test', 'Version': '1.0.0', 'Category': {'English': 'Test'}, 'ModName': {'English': 'Glob'},
                    'converter': [{'action': 'static', 'pattern': pattern}]}))
                result = subprocess.run([BINARY, 'build', str(metadata), '--output', str(self.output)],
                                        cwd=self.root, capture_output=True, text=True, timeout=30)
                self.assertNotEqual(result.returncode, 0, result.stdout)
                self.assertIn('glob', result.stderr.lower())
                self.assertFalse((self.output / '[Test] Glob').exists())

    def test_glob_discovery_selects_parent_roots_and_explicit_children_are_still_selectable(self):
        for folder in ('parent', 'parent/child', 'parent/child/grandchild', 'other'):
            directory = self.root / folder
            directory.mkdir(parents=True, exist_ok=True)
            (directory / 'modinfo.json').write_text('{}')
        def discover(*inputs):
            result = subprocess.run([BINARY, 'build', '--list-inputs', *inputs],
                                    cwd=self.root, capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            return {Path(path).relative_to(self.root.resolve()).as_posix() for path in json.loads(result.stdout)}
        self.assertEqual(discover('**/modinfo.json'), {'parent/modinfo.json', 'other/modinfo.json'})
        self.assertEqual(discover('parent/child'), {'parent/child/modinfo.json'})
        self.assertEqual(discover('**/modinfo.json', 'parent/child'),
                         {'parent/modinfo.json', 'parent/child/modinfo.json', 'other/modinfo.json'})

    def test_input_glob_rejects_files_that_are_not_modinfo(self):
        self.write('modinfo.json', '{}')
        self.write('notes.txt', 'not modinfo')
        result = subprocess.run([BINARY, 'build', '--list-inputs', 'mod/*.txt'],
                                cwd=self.root, capture_output=True, text=True, timeout=30)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('Expected a mod folder or modinfo', result.stderr)


if __name__ == '__main__':
    unittest.main()
