"""Exercise the editor session protocol against real binary archive fixtures."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from rda_fixture import archive, file_database

BINARY = str(Path(sys.argv.pop(1)).resolve())


class ServeTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        self.process = subprocess.Popen([BINARY, 'serve', '--stdio', '--source', str(self.root)],
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.addCleanup(self.stop)
        self.sequence = 0

    def stop(self):
        if self.process.poll() is None:
            self.process.stdin.close()
            try:
                self.process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait(timeout=5)
        if not self.process.stdin.closed:
            self.process.stdin.close()
        for stream in (self.process.stdout, self.process.stderr):
            stream.close()

    def request(self, method='read', **values):
        self.sequence += 1
        request = json.dumps(dict(id=self.sequence, method=method, **values)).encode()
        # Split header and payload writes so framing cannot assume a single read.
        packet = struct.pack('<I', len(request)) + request
        for part in (packet[:2], packet[2:7], packet[7:]):
            self.process.stdin.write(part)
            self.process.stdin.flush()
        prefix = self.process.stdout.read(4)
        self.assertEqual(len(prefix), 4, 'session ended before response')
        length, = struct.unpack('<I', prefix)
        self.assertLessEqual(length, 65536)
        header = json.loads(self.process.stdout.read(length))
        self.assertEqual(header['id'], self.sequence)
        data = self.process.stdout.read(header['byteLength'])
        self.assertEqual(len(data), header['byteLength'])
        return header, data

    def test_binary_empty_missing_and_errors_keep_session_alive(self):
        payload = bytes(range(256)) * 1000 + b'\x00\r\n\xff'
        archive(self.root / 'data1.rda', {'data/模型.dds': payload, 'data/empty': b''}, flags=7)
        hello, _ = self.request('hello')
        self.assertEqual(hello['protocolVersion'], 1)
        first, data = self.request(path='data/模型.dds')
        self.assertEqual(data, payload)
        self.assertGreaterEqual(first['timings']['indexMs'], 0)
        self.assertGreaterEqual(first['timings']['readMs'], first['timings']['indexMs'])
        for name in ('data/missing', 'data/also-missing.png'):
            missing, data = self.request(path=name)
            self.assertFalse(missing['ok'])
            self.assertEqual(missing['error']['code'], 'not_found')
            self.assertEqual(data, b'')
            self.assertGreaterEqual(missing['timings']['totalMs'], missing['timings']['readMs'])
        empty, data = self.request(path='data/empty')
        self.assertTrue(empty['ok'])
        self.assertEqual(data, b'')
        bad, _ = self.request(path='../outside')
        self.assertFalse(bad['ok'])
        unknown, _ = self.request('not-a-method')
        self.assertFalse(unknown['ok'])
        last, data = self.request(path='data/模型.dds')
        self.assertEqual(last['generation'], first['generation'])
        self.assertEqual(data, payload)
        self.assertIsNone(self.process.poll())

    def test_browse_merged_directories_and_stat_without_decompression(self):
        archive(self.root / 'data2.rda', {'data/Folder/old': b'base', 'data/shared': b'old', 'data/sibling/a': b'a'})
        archive(self.root / 'data10.rda', {'data/Folder/added': b'new', 'DATA/shared': b'newest', 'data/empty': b''})
        hello, _ = self.request('hello')
        self.assertIn('readDirectory', hello['methods'])
        header, payload = self.request('readDirectory', path='')
        self.assertTrue(header['ok'])
        self.assertEqual(json.loads(payload), [dict(name='data', type='directory', size=0)])
        _, payload = self.request('readDirectory', path='DATA/')
        entries = {item['name'].lower(): item for item in json.loads(payload)}
        self.assertEqual(set(entries), {'folder', 'shared', 'sibling', 'empty'})
        self.assertEqual(entries['shared']['size'], 6)
        _, payload = self.request('readDirectory', path='data/folder')
        self.assertEqual([item['name'] for item in json.loads(payload)], ['added', 'old'])
        _, payload = self.request('stat', path='data/SHARED')
        self.assertEqual(json.loads(payload)['size'], 6)
        _, payload = self.request('stat', path='data/folder')
        self.assertEqual(json.loads(payload)['type'], 'directory')
        header, _ = self.request('readDirectory', path='data/shared')
        self.assertEqual(header['error']['code'], 'not_directory')
        header, _ = self.request('stat', path='data/missing')
        self.assertEqual(header['error']['code'], 'not_found')
        for path in ('../outside', '/absolute', 'data/./folder', 'data//folder'):
            header, _ = self.request('readDirectory', path=path)
            self.assertFalse(header['ok'], path)
        _, payload = self.request(path='data/shared')
        self.assertEqual(payload, b'newest')

    def test_browse_refreshes_after_archive_added(self):
        archive(self.root / 'data1.rda', {'data/old/a': b'old'})
        first, _ = self.request('readDirectory', path='data')
        archive(self.root / 'data2.rda', {'data/new/b': b'new'})
        second, payload = self.request('readDirectory', path='data')
        self.assertGreater(second['generation'], first['generation'])
        self.assertEqual([item['name'] for item in json.loads(payload)], ['new', 'old'])

    def test_stat_names_match_directory_entries(self):
        archive(self.root / 'data1.rda', {'data/Folder/MixedCase': b'content'})
        for parent, path in [('data', 'DATA/folder'), ('data/folder', 'data/FOLDER/mixedcase')]:
            _, payload = self.request('readDirectory', path=parent)
            entry, = json.loads(payload)
            header, payload = self.request('stat', path=path)
            self.assertTrue(header['ok'])
            self.assertEqual(json.loads(payload), entry)

    def test_long_unicode_errors_keep_session_alive(self):
        archive(self.root / 'data1.rda', {'data/file': b'content'})
        # The error-message limit falls inside a multibyte character.
        padding = 4095 - len('Game data does not contain data/')
        header, payload = self.request(path='data/' + 'a' * padding + '模型')
        self.assertFalse(header['ok'])
        self.assertEqual(header['error']['code'], 'not_found')
        self.assertEqual(payload, b'')
        self.assertLessEqual(len(header['error']['message'].encode()), 4096)
        header, payload = self.request(path='data/file')
        self.assertTrue(header['ok'])
        self.assertEqual(payload, b'content')

    def test_oversized_files_are_rejected_before_payload_decoding(self):
        file = self.root / 'data1.rda'
        archive(file, {'data/large': b'content', 'data/small': b'ok'}, flags=1)
        data = bytearray(file.read_bytes())
        # Leave the directory readable but make the large file's payload invalid.
        data[792] ^= 0xff
        file.write_bytes(data)
        # A sparse extracted file exercises the same bound without allocating it.
        extracted = self.root / 'extracted' / 'data'
        extracted.mkdir(parents=True)
        with (extracted / 'large').open('wb') as stream:
            stream.truncate(128 * 1024 * 1024 + 1)
        # Rewrite the compressed directory's declared size independently below.
        import zlib
        offset, = struct.unpack_from('<Q', data, 784)
        packed, size = struct.unpack_from('<QQ', data, offset + 8)
        directory = bytearray(zlib.decompress(data[offset - packed:offset]))
        struct.pack_into('<Q', directory, 520 + 16, 128 * 1024 * 1024 + 1)
        packed_directory = zlib.compress(directory)
        header = data[offset:]
        struct.pack_into('<Q', header, 8, len(packed_directory))
        rewritten = data[:offset - packed] + packed_directory + header
        struct.pack_into('<Q', rewritten, 784, offset - packed + len(packed_directory))
        file.write_bytes(rewritten)
        header, payload = self.request(path='data/large')
        self.assertFalse(header['ok'])
        self.assertIn('exceeds', header['error']['message'])
        self.assertNotIn('compressed', header['error']['message'])
        self.assertEqual(payload, b'')
        header, payload = self.request(path='data/small')
        self.assertTrue(header['ok'])
        self.assertEqual(payload, b'ok')

        self.stop()
        self.process = subprocess.Popen([BINARY, 'serve', '--stdio', '--source', str(extracted.parent)],
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        header, payload = self.request(path='data/large')
        self.assertFalse(header['ok'])
        self.assertIn('exceeds', header['error']['message'])
        self.assertEqual(payload, b'')

    @unittest.skipIf(os.name == 'nt', 'symlinks require Windows developer privileges')
    def test_extracted_reads_cannot_follow_symlinks_outside_source(self):
        outside = self.root / 'outside'
        outside.write_bytes(b'outside source')
        source = self.root / 'extracted'
        (source / 'data').mkdir(parents=True)
        (source / 'data' / 'link').symlink_to(outside)
        (source / 'data' / 'folder').symlink_to(self.root, target_is_directory=True)
        (source / 'data' / 'inside').write_bytes(b'inside source')
        (source / 'data' / 'alias').symlink_to(source / 'data' / 'inside')
        self.stop()
        self.process = subprocess.Popen([BINARY, 'serve', '--stdio', '--source', str(source)],
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        for path in ('data/link', 'data/folder/outside', './data//link', './data/./folder//outside'):
            header, payload = self.request(path=path)
            self.assertFalse(header['ok'])
            self.assertEqual(payload, b'')
        header, payload = self.request(path='DATA/ALIAS')
        self.assertTrue(header['ok'])
        self.assertEqual(payload, b'inside source')

    def test_browse_extracted_directories_and_case_insensitive_stat(self):
        (self.root / 'data' / 'Folder').mkdir(parents=True)
        file = self.root / 'data' / 'Folder' / 'File'; file.write_bytes(b'old')
        (self.root / 'unrelated.txt').write_text('hidden')
        _, payload = self.request('readDirectory', path='')
        self.assertEqual([item['name'] for item in json.loads(payload)], ['data'])
        _, payload = self.request('readDirectory', path='DATA/FOLDER')
        self.assertEqual(json.loads(payload), [dict(name='File', type='file', size=3)])
        file.write_bytes(b'updated')
        _, payload = self.request('stat', path='data/folder/file')
        self.assertEqual(json.loads(payload)['size'], 7)
        (file.parent / 'added').write_bytes(b'')
        _, payload = self.request('readDirectory', path='data/folder')
        self.assertEqual({item['name'] for item in json.loads(payload)}, {'File', 'added'})
        if os.name != 'nt':
            (self.root / 'data' / 'escape').symlink_to(self.root.parent, target_is_directory=True)
            header, _ = self.request('readDirectory', path='data/escape')
            self.assertFalse(header['ok'])

    def test_extracted_paths_normalize_dots_and_repeated_separators(self):
        folder = self.root / 'data' / 'Folder'
        folder.mkdir(parents=True)
        (folder / 'File').write_bytes(b'content')
        _, payload = self.request('stat', path='data/folder/file')
        metadata = json.loads(payload)
        for path in ('./data/Folder/File', 'data//Folder///File',
                     './DATA//./FOLDER/./file', '.\\data\\\\Folder\\.\\File'):
            with self.subTest(path=path):
                header, payload = self.request(path=path)
                self.assertTrue(header['ok'])
                self.assertEqual(payload, b'content')
                header, payload = self.request('stat', path=path)
                self.assertTrue(header['ok'])
                self.assertEqual(json.loads(payload), metadata)
        for path in ('./data/Folder', 'data//Folder///', './DATA//./FOLDER/.'):
            header, payload = self.request('readDirectory', path=path)
            self.assertTrue(header['ok'])
            self.assertEqual(json.loads(payload), [dict(name='File', type='file', size=7)])
        header, payload = self.request('readDirectory', path='././/')
        self.assertTrue(header['ok'])
        self.assertEqual(json.loads(payload), [dict(name='data', type='directory', size=0)])
        for path in ('./data//../outside', './data/Folder/../../outside', '/data//Folder/File'):
            for method in ('read', 'stat', 'readDirectory'):
                header, _ = self.request(method, path=path)
                self.assertFalse(header['ok'], (method, path))

    def test_reloads_changed_added_and_removed_archives(self):
        file = self.root / 'data1.rda'
        archive(file, {'data/file': b'initial'})
        first, data = self.request(path='data/file')
        self.assertEqual(data, b'initial')
        archive(file, {'data/file': b'updated content'})
        second, data = self.request(path='data/file')
        self.assertEqual(data, b'updated content')
        self.assertGreater(second['generation'], first['generation'])
        archive(self.root / 'data2.rda', {'data/file': b'new archive wins'})
        third, data = self.request(path='data/file')
        self.assertEqual(data, b'new archive wins')
        self.assertGreater(third['generation'], second['generation'])
        # Close session-held handles by changing source generation before removal
        # where the OS does not permit deleting an open archive.
        if os.name != 'nt':
            (self.root / 'data2.rda').unlink()
            fourth, data = self.request(path='data/file')
            self.assertEqual(data, b'updated content')
            self.assertGreater(fourth['generation'], third['generation'])

    def test_extracted_files_are_read_fresh(self):
        folder = self.root / 'data'; folder.mkdir()
        file = folder / 'file'; file.write_bytes(b'old')
        _, data = self.request(path='data/file')
        self.assertEqual(data, b'old')
        file.write_bytes(b'new')
        _, data = self.request(path='data/file')
        self.assertEqual(data, b'new')
        nested = folder / 'nested'; nested.mkdir()
        (nested / 'MixedCase').write_bytes(b'added')
        _, data = self.request(path='data/nested/mixedcase')
        self.assertEqual(data, b'added')

    def test_hash_index_resolves_patch_priority_unicode_and_distinct_misses(self):
        archive(self.root / 'data2.rda', {'data/shared': b'old', 'data/base-only': b'base', 'data/模型': b'unicode'}, flags=7)
        archive(self.root / 'data10.rda', {'data/shared': b'new', 'data/empty': b''}, flags=1)
        # A first hit populates the high-priority part of the namespace. Hits
        # in earlier archives, normalized paths and unrelated misses stay valid.
        first, data = self.request(path='data/shared')
        self.assertEqual(data, b'new')
        for path, expected in [('DATA\\BASE-ONLY', b'base'), ('data/模型', b'unicode'), ('data/empty', b'')]:
            header, data = self.request(path=path)
            self.assertTrue(header['ok'])
            self.assertEqual(header['generation'], first['generation'])
            self.assertEqual(data, expected)
        for path in ('data/missing-a', 'data/missing-b', 'data/../outside'):
            header, data = self.request(path=path)
            self.assertFalse(header['ok'])
            self.assertEqual(data, b'')
        archive(self.root / 'data11.rda', {'data/missing-b': b'now present'})
        header, data = self.request(path='data/missing-b')
        self.assertEqual(data, b'now present')
        self.assertGreater(header['generation'], first['generation'])

    def test_index_retains_payload_decoding_for_all_archive_flags_and_versions(self):
        for legacy in (False, True):
            for flags in range(8):
                path = f'data/file-{legacy}-{flags}'
                payload = path.encode() + bytes(range(256)) * 20
                archive(self.root / f'flags-{legacy}-{flags}.rda', {path: payload}, flags, legacy)
        for legacy in (False, True):
            for flags in range(8):
                with self.subTest(legacy=legacy, flags=flags):
                    path = f'data/file-{legacy}-{flags}'
                    header, data = self.request(path=path)
                    self.assertTrue(header['ok'])
                    self.assertEqual(data, path.encode() + bytes(range(256)) * 20)

    def test_case_insensitive_index_reuses_paths_without_changing_patch_priority(self):
        archive(self.root / 'data1.rda', {'DATA/SHARED': b'base', 'DATA/ONLY-BASE': b'base-only', 'data/Mixed': b'first', 'DATA/mIXED': b'last'})
        archive(self.root / 'data2.rda', {'Data/Shared': b'patch'})
        for path, expected in [('data/shared', b'patch'), ('DATA/SHARED', b'patch'),
                               ('data/only-base', b'base-only'), ('data/mixed', b'last')]:
            header, data = self.request(path=path)
            self.assertTrue(header['ok'])
            self.assertEqual(data, expected)
        missing, _ = self.request(path='DATA/not-present')
        self.assertEqual(missing['error']['code'], 'not_found')
        _, data = self.request(path='DATA/MIXED')
        self.assertEqual(data, b'last')

    def test_index_respects_config_namespace_database_priority_and_deletions(self):
        path = 'data/base/config/export/assets.xml'
        archive(self.root / 'config.rda', {path: b'config', 'DATA/REMOVED': b'old', 'data/shared': b'config'})
        archive(self.root / 'data1.rda', {path.upper(): b'ineligible', 'data/shared': b'data1'})
        file_database(self.root / 'file.db', ['data1.rda', 'config.rda'], {'data/removed': (1, 8)})
        _, data = self.request(path=path)
        self.assertEqual(data, b'config')
        _, data = self.request(path='data/shared')
        self.assertEqual(data, b'config')
        header, _ = self.request(path='data/removed')
        self.assertEqual(header['error']['code'], 'not_found')
        _, listing = self.request('readDirectory', path='data')
        self.assertNotIn('removed', {entry['name'].lower() for entry in json.loads(listing)})
        _, metadata = self.request('stat', path=path)
        self.assertEqual(json.loads(metadata)['size'], len(b'config'))
        # A database change must rebuild the index, including negative results.
        file_database(self.root / 'file.db', ['config.rda', 'data1.rda'], {})
        _, data = self.request(path='data/shared')
        self.assertEqual(data, b'data1')
        _, data = self.request(path='data/removed')
        self.assertEqual(data, b'old')

    def test_eof_ends_the_session(self):
        hello, _ = self.request('hello')
        self.assertTrue(hello['ok'])
        self.process.stdin.close()
        self.assertEqual(self.process.wait(timeout=5), 0)

    def test_oversized_frame_exits_without_payload_allocation(self):
        self.process.stdin.write(struct.pack('<I', 65537)); self.process.stdin.flush()
        self.assertNotEqual(self.process.wait(timeout=5), 0)
        self.assertIn(b'frame length', self.process.stderr.read())


if __name__ == '__main__':
    unittest.main()
