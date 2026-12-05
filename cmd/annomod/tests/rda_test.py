"""Native RDA CLI contract tests. No installed game or third-party Python modules needed."""
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from rda_fixture import archive

BINARY = str(Path(sys.argv.pop(1)).resolve())
GAME = sys.argv.pop(1)
BASE = 'data/base/config/export' if GAME == '117' else 'data/config/export/main/asset'







def definitions():
    return {
        BASE+'/assets.xml': b'<Assets><Asset><Template>Building</Template><Values><Standard><GUID>1</GUID><Name>A &amp; B</Name></Standard><Object/></Values></Asset><Asset><BaseAssetGUID>1</BaseAssetGUID><Values><Standard><GUID>2</GUID></Standard></Values></Asset></Assets>',
        BASE+'/templates.xml': b'<Templates><Template><Name>Building</Name><Properties><Standard/><Object/></Properties></Template></Templates>',
        BASE+('/properties-meta.xml' if GAME == '117' else '/properties-toolone.xml'): b'<Properties><Property><Name>Object</Name><ValueDefinition><Name>Count</Name><DataType>Int</DataType><Min>0</Min><AllowEmpty>1</AllowEmpty><AllowedTemplates>Building; Ship</AllowedTemplates></ValueDefinition></Property></Properties>',
        BASE+'/properties.xml': b'<Properties><DefaultValues><Object><Count>3</Count><Extra><Child>yes</Child></Extra></Object></DefaultValues></Properties>',
        ('data/base/config/game/datasets.xml' if GAME == '117' else BASE+'/datasets.xml'): b'<DataSets><DataSet><Name>Choice</Name><Items><Item><Name>One</Name></Item></Items></DataSet></DataSets>',
    }


class RdaCommands(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name).resolve()
    def tearDown(self):
        self.temp.cleanup()
    def call(self, command, source, *args, ok=True):
        result = subprocess.run([BINARY, command, *([GAME] if command == 'index' else []), str(source), *map(str, args)], capture_output=True)
        if ok:
            self.assertEqual(result.returncode, 0, result.stderr.decode())
        else:
            self.assertNotEqual(result.returncode, 0)
        return result
    def test_payloads_all_flags_and_versions(self):
        content = 'binary\0 <&> 日本語\r\n'.encode()
        for legacy in (False, True):
            for flags in range(8):
                with self.subTest(legacy=legacy, flags=flags):
                    file = self.root/'test.rda'
                    archive(file, {'nested/日本.txt': content, 'other.txt': b'other'}, flags, legacy)
                    listed = json.loads(self.call('list', file, '--json').stdout)
                    self.assertEqual(len(listed), 2)
                    self.assertEqual(self.call('read', file, 'nested/日本.txt').stdout, content)
                    self.assertEqual(self.call('read', file, 'OTHER.TXT').stdout, b'other')
                    out = self.root/'extracted'
                    self.call('extract', file, '--filter', '**/*.txt', '-o', out)
                    self.assertEqual((out/'nested/日本.txt').read_bytes(), content)
    def test_source_option_aliases_for_all_data_commands(self):
        file = self.root/'config.rda'
        archive(file, definitions())
        relative = BASE+'/assets.xml'
        for option in ('--source', '--rda'):
            for command, args in [('list', ['--json']), ('read', [relative]),
                                  ('index', ['-o', '-'])]:
                with self.subTest(option=option, command=command):
                    prefix = [BINARY, command, *([GAME] if command == 'index' else [])]
                    result = subprocess.run([*prefix, option, str(file), *args], capture_output=True)
                    self.assertEqual(result.returncode, 0, result.stderr.decode())
                    self.assertEqual(result.stdout, self.call(command, file, *args).stdout)
            out = self.root/option
            result = subprocess.run([BINARY, 'extract', option, str(file), '-o', str(out)], capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr.decode())
            self.assertEqual((out/relative).read_bytes(), definitions()[relative])
        for options in [('--rda', '--source'), ('--source', '--rda'), ('--rda', '--rda')]:
            result = subprocess.run([BINARY, 'extract', options[0], str(file),
                                     options[1], str(file), '-o', str(out)], capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(b'Duplicate', result.stderr)

    def test_source_and_member_argument_counts(self):
        file = self.root/'test.rda'
        archive(file, {'data/file.txt': b'content'})
        for command in ('extract', 'list', 'read', 'index'):
            prefix = [BINARY, command, *([GAME] if command == 'index' else [])]
            options = ['-o', str(self.root/'out')] if command in ('extract', 'index') else []
            invalid = [[], [''], [str(file), 'extra', 'extra']]
            if command == 'read':
                invalid.append([str(file)])
            else:
                invalid += [[str(file), str(file)], ['--source', str(file), str(file)]]
            for args in invalid:
                with self.subTest(command=command, args=args):
                    result = subprocess.run([*prefix, *args, *options], capture_output=True)
                    self.assertNotEqual(result.returncode, 0)
        self.assertFalse((self.root/'out').exists())

    def test_options_before_source_and_literal_source(self):
        file = self.root/'--archive.rda'
        archive(file, {'data/file.txt': b'content'})
        result = subprocess.run([BINARY, 'list', '--json', '--', file.name],
                                cwd=self.root, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr.decode())
        self.assertEqual(json.loads(result.stdout)[0]['path'], 'data/file.txt')
        result = subprocess.run([BINARY, 'read', '--', file.name, 'data/file.txt'],
                                cwd=self.root, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr.decode())
        self.assertEqual(result.stdout, b'content')

    def test_directory_only_does_not_inflate_payload(self):
        file = self.root/'broken-payload.rda'
        archive(file, {'x.txt': b'hello'}, 1)
        data = bytearray(file.read_bytes()); data[792:796] = b'xxxx'; file.write_bytes(data)
        self.assertEqual(json.loads(self.call('list', file, '--json').stdout)[0]['path'], 'x.txt')
        self.call('read', file, 'x.txt', ok=False)
    def test_2070_empty_compressed_block_before_content(self):
        file = self.root / 'patch8.rda'
        archive(file, {'data/config/game/assets.xml': b'<Assets/>'}, 3, legacy=True)
        data = bytearray(file.read_bytes())
        previous = struct.unpack_from('<I', data, 1044)[0]
        struct.pack_into('<I', data, 1044, len(data))
        data.extend(struct.pack('<5I', 3, 0, 0, 0, previous))
        file.write_bytes(data)
        self.assertEqual(self.call('read', file, 'data/config/game/assets.xml').stdout, b'<Assets/>')
        (self.root / 'checksums.rda').write_bytes(b'not an archive')
        (self.root / 'addon_checksums.rda').write_bytes(b'not an archive')
        self.assertEqual(len(json.loads(self.call('list', self.root, '--json').stdout)), 1)

    def test_precedence_and_filters(self):
        archive(self.root/'data0002.rda', {'data/a.txt': b'old', 'data/root.txt': b'root'})
        archive(self.root/'data10.rda', {'DATA/a.txt': b'new'})
        (self.root/'data/unrelated').mkdir(parents=True)
        self.assertEqual(self.call('read', self.root, 'data/a.txt').stdout, b'new')
        self.assertEqual(len(json.loads(self.call('list', self.root, '--filter', '**/a.txt', '--json').stdout)), 1)
        self.call('extract', self.root, '--filter', 'missing/**', '-o', self.root/'out', ok=False)
    def test_generic_config_paths_do_not_disappear_when_an_archive_is_added(self):
        relative = 'data/base/config/export/assets.xml'
        archive(self.root/'custom.rda', {relative: b'original'})
        self.assertEqual(self.call('read', self.root, relative).stdout, b'original')
        archive(self.root/'unrelated.rda', {'data/other.txt': b'other'})
        listed = json.loads(self.call('list', self.root, '--json').stdout)
        self.assertEqual(len(listed), 2)
        for entry in listed:
            self.assertEqual(self.call('read', self.root, entry['path']).stdout,
                self.call('read', entry['archive'], entry['path']).stdout)
        out = self.root/'out'; self.call('extract', self.root, '-o', out)
        self.assertEqual((out/relative).read_bytes(), b'original')
        archive(self.root/'update10.rda', {relative: b'updated'})
        self.assertEqual(self.call('read', self.root, relative).stdout, b'updated')

    def test_117_namespace_policy_agrees_for_list_read_extract_and_index(self):
        relative = 'data/base/config/export/assets.xml'
        for installation in (False, True):
            root = self.root/str(installation)
            folder = root/'maindata' if installation else root
            archive(folder/'config.rda', {relative: b'base', 'data/base/config/base.xml': b'base only'})
            archive(folder/'zz_patchfiles_2.rda', {relative: b'patch 2'})
            archive(folder/'zz_patchfiles_10.rda', {relative: b'patch 10'})
            archive(folder/'zz_patchfiles_invalid.rda', {relative: b'not a config patch', 'data/graphics/test.bin': b'graphics'})
            listed = json.loads(self.call('list', root, '--json').stdout)
            selected = next(entry for entry in listed if entry['path'] == relative)
            self.assertEqual(Path(selected['archive']).name, 'zz_patchfiles_10.rda')
            self.assertEqual(self.call('read', root, relative).stdout, b'patch 10')
            self.assertEqual(self.call('read', folder/'zz_patchfiles_invalid.rda', relative).stdout, b'not a config patch')
            out = root/'out'; self.call('extract', root, '-o', out)
            self.assertEqual((out/relative).read_bytes(), b'patch 10')
            self.assertEqual((out/'data/graphics/test.bin').read_bytes(), b'graphics')
            self.assertEqual((out/'data/base/config/base.xml').read_bytes(), b'base only')
        # The database command reads through the exact same policy.
        if GAME == '117':
            root = self.root/'index'
            archive(root/'config.rda', definitions())
            archive(root/'zz_patchfiles_10.rda', {BASE+'/assets.xml': definitions()[BASE+'/assets.xml'].replace(b'A &amp; B', b'Patched')})
            archive(root/'zz_patchfiles_invalid.rda', {BASE+'/assets.xml': b'not XML'})
            database = json.loads(self.call('index', root, '-o', '-').stdout)
            self.assertEqual(database['assets'][0]['name'], 'Patched')

    def test_paths_and_malformed_archives(self):
        file = self.root/'unsafe.rda'
        archive(file, {'../escaped.txt': b'no'})
        self.call('extract', file, '-o', self.root/'out', ok=False)
        self.assertFalse((self.root/'escaped.txt').exists())
        file.write_bytes(b'broken')
        self.call('list', file, ok=False)
        archive(file, {'safe.txt': b'hello'})
        data = bytearray(file.read_bytes()); offset = int.from_bytes(data[784:792], 'little')
        data[offset+24:offset+32] = offset.to_bytes(8, 'little'); file.write_bytes(data)
        self.call('list', file, ok=False)
        self.call('read', file, '../safe.txt', ok=False)
    def test_symlink_output(self):
        file = self.root/'test.rda'; archive(file, {'nested/file.txt': b'hello'})
        out = self.root/'out'; out.mkdir(); elsewhere = self.root/'elsewhere'; elsewhere.mkdir()
        (out/'nested').symlink_to(elsewhere, target_is_directory=True)
        self.call('extract', file, '-o', out, ok=False)
        self.assertFalse((elsewhere/'file.txt').exists())
    def test_index_cache_extracted_and_inheritance(self):
        file = self.root/'config.rda'; files = definitions(); archive(file, files, 3)
        def index(source):
            return json.loads(self.call('index', source, '-o', '-', '--cache', self.root/'cache').stdout)
        database = index(file)
        self.assertEqual(database, index(file))
        self.assertEqual(database['formatVersion'], 2)
        self.assertEqual(database['assets'][0]['name'], 'A & B')
        self.assertTrue(database['templatesResolved'])
        self.assertEqual(database['assets'][1]['template'], 'Building')
        self.assertNotIn('resolvedTemplates', database)
        metadata = database['metadata']; fields = dict(metadata['properties'])['Object']['fields']
        self.assertEqual(fields[0]['defaultValue'], '3')
        self.assertEqual(fields[0]['allowedTemplates'], ['Building', 'Ship'])
        self.assertEqual(fields[1]['children'][0]['defaultValue'], 'yes')
        self.assertFalse(fields[1]['childrenComplete'])
        files[BASE+'/assets.xml'] = files[BASE+'/assets.xml'].replace(b'A &amp; B', b'Changed')
        archive(file, files, 3)
        self.assertEqual(index(file)['assets'][0]['name'], 'Changed')
        for cache in (self.root/'cache').glob('*.json'): cache.write_text('broken')
        self.assertEqual(index(file)['assets'][0]['name'], 'Changed')
        extracted = self.root/'source'
        self.call('extract', file, '-o', extracted)
        self.assertEqual(index(file), index(extracted))
        texts = 'data/base/config/gui/texts_english.xml' if GAME == '117' else 'data/config/gui/texts_english.xml'
        target = extracted/texts; target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text('<TextExport><Texts><Text><GUID>42</GUID><Text>Hello &amp; World</Text></Text></Texts></TextExport>')
        localized = json.loads(self.call('index', extracted, '-o', '-').stdout)
        self.assertEqual(localized['texts'], {'42': 'Hello & World'})
    def test_resolves_forward_chains_cycles_and_missing_bases(self):
        files = definitions()
        files[BASE+'/assets.xml'] = b'<Assets><Asset><BaseAssetGUID>2</BaseAssetGUID><Values><Standard><GUID>3</GUID></Standard></Values></Asset><Asset><BaseAssetGUID>1</BaseAssetGUID><Values><Standard><GUID>2</GUID></Standard></Values></Asset><Asset><Template>Building</Template><BaseAssetGUID>2</BaseAssetGUID><Values><Standard><GUID>1</GUID></Standard></Values></Asset><Asset><BaseAssetGUID>5</BaseAssetGUID><Values><Standard><GUID>4</GUID></Standard></Values></Asset><Asset><BaseAssetGUID>4</BaseAssetGUID><Values><Standard><GUID>5</GUID></Standard></Values></Asset><Asset><BaseAssetGUID>999</BaseAssetGUID><Values><Standard><GUID>6</GUID></Standard></Values></Asset></Assets>'
        file = self.root/'config.rda'; archive(file, files, 3)
        database = json.loads(self.call('index', file, '-o', '-').stdout)
        assets = {asset['guid']: asset for asset in database['assets']}
        self.assertTrue(database['templatesResolved'])
        for guid in ['1', '2', '3']: self.assertEqual(assets[guid]['template'], 'Building')
        for guid in ['4', '5', '6']: self.assertNotIn('template', assets[guid])
        self.assertEqual(assets['3']['baseAsset'], '2')
        # Localization is fixed to English; unrelated language exports are never read.
        files['data/base/config/gui/texts_german.xml' if GAME == '117' else 'data/config/gui/texts_german.xml'] = b'not XML'
        archive(file, files, 3)
        self.assertEqual(json.loads(self.call('index', file, '-o', '-').stdout), database)
    def test_capabilities_and_invalid_arguments(self):
        result = subprocess.run([BINARY, '--capabilities'], capture_output=True, check=True)
        self.assertEqual(json.loads(result.stdout)['gameDataVersion'], 2)
        self.assertNotIn('indexProfiles', json.loads(result.stdout))
        file = self.root/'test.rda'; archive(file, {'x': b'x'})
        for args in [[], ['--filter'], ['--unknown'], ['--source', file], ['--filter', '*'], ['--json']]:
            self.call('read', file, *args, ok=False)
        self.call('index', file, '-o', '-', '--language', 'english', ok=False)
        self.call('index', file, '-o', '-', '--profile', 'editor', ok=False)


if __name__ == '__main__':
    unittest.main()
