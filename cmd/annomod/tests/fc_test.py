"""FC compatibility, malformed input, and frozen-engine interoperability."""
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

BINARY = str(Path(sys.argv.pop(1)).resolve())
TAGS = ['GuidVariationList', 'm_SequenceIds', 'DummyGroup', 'ValidSequenceIDs', 'ApproximationMapping', 'i']


class FcTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.source = self.root / 'input.cf7'
        self.binary = self.root / 'output.fc'
        self.decoded = self.root / 'decoded.cf7'

    def cli(self, *args):
        return subprocess.run([BINARY, *map(str, args)], cwd=self.root, capture_output=True, timeout=10)

    def succeeds(self, *args):
        result = self.cli(*args)
        self.assertEqual(result.returncode, 0, result.stderr.decode())
        return result

    def test_legacy_converter_fixture(self):
        folder = Path(__file__).parent / 'data'
        legacy = (folder / 'legacy.fc').read_bytes()
        self.binary.write_bytes(legacy)
        self.succeeds('fc', '-r', self.binary, '-o', self.decoded)
        expected = (folder / 'legacy.cf7').read_bytes().rstrip(b'\r\n')
        self.assertEqual(self.decoded.read_bytes(), expected)
        self.succeeds('fc', '-w', self.decoded, '-o', self.binary, '-y')
        self.assertEqual(self.binary.read_bytes(), legacy)

    def test_known_binary_layout_and_lossless_surrounding_text(self):
        # Independent wire-format oracle: count followed by signed little-endian int32s.
        prefix = b'\xef\xbb\xbf<?xml version="1.0"?><DummyRoot><Name> A B \xc3\xa4 </Name>'
        text, binary = prefix, prefix
        for tag in TAGS:
            start = ('<' + tag + '>CDATA[').encode()
            end = (']</' + tag + '>').encode()
            text += start + b'16 -2147483648 -1 0 2147483647' + end
            binary += start + struct.pack('<5i', 16, -2147483648, -1, 0, 2147483647) + end
        # Markup content must never be interpreted as binary notation.
        suffix = b'<!-- CDATA[4 7] --><Text a="CDATA[4 7] >"><![CDATA[CDATA[4 7]]]></Text></DummyRoot>\n<IdCounter>21</IdCounter>\n'
        self.source.write_bytes(text + suffix)
        self.succeeds('fc', '-w', self.source, '-o', self.binary)
        self.assertEqual(self.binary.read_bytes(), binary + suffix)
        self.succeeds('fc', '-r', self.binary, '-o', self.decoded)
        self.assertEqual(self.decoded.read_bytes(), text + suffix)
        self.assertEqual(self.source.read_bytes(), text + suffix)

    def test_zero_count_whitespace_and_id_preservation(self):
        self.source.write_text('<Root><Id>$auto(1)</Id><List>CDATA[ \n +8\t-1  +2 \r\n]</List><Empty>CDATA[0]</Empty></Root>')
        self.succeeds('fc', '--encode', self.source, '-o', self.binary)
        self.succeeds('fc', '--decode', self.binary, '-o', self.decoded)
        self.assertIn('CDATA[8 -1 2]', self.decoded.read_text())
        self.assertIn('CDATA[0]', self.decoded.read_text())
        self.assertIn('<Id>$auto(1)</Id>', self.decoded.read_text())

    def test_invalid_text_preserves_existing_output(self):
        for payload in ['CDATA[]', 'CDATA[-4]', 'CDATA[3 1]', 'CDATA[8 1]', 'CDATA[0 1]',
                        'CDATA[4 2147483648]', 'CDATA[4 -2147483649]', 'CDATA[4 nope]',
                        'CDATA[4 1.0]', 'CDATA[4 +-1]', 'CDATA[4 1', 'CDATA[2147483644]']:
            with self.subTest(payload=payload):
                self.source.write_text('<Root>' + payload + '</Root>')
                self.binary.write_bytes(b'previous')
                result = self.cli('fc', '-w', self.source, '-o', self.binary, '-y')
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(self.binary.read_bytes(), b'previous')
                self.assertFalse(list(self.root.glob('.annomod-output-*')))
        for invalid in [b'<Root>', b'<Root/>\x00junk', b'<!DOCTYPE Root><Root/>', b'', b'<Root><Broken></Root>']:
            self.source.write_bytes(invalid)
            self.assertNotEqual(self.cli('fc', '-w', self.source, '-o', self.binary, '-y').returncode, 0)

    def test_invalid_binary_lengths_and_truncation(self):
        for payload in [b'\x00', struct.pack('<i', -4), struct.pack('<i', 3),
                        struct.pack('<i', 8) + struct.pack('<i', 1),
                        struct.pack('<2i', 4, 1) + b'X', struct.pack('<i', 2147483644)]:
            with self.subTest(payload=payload):
                self.binary.write_bytes(b'<Root>CDATA[' + payload + b']</Root>')
                self.decoded.write_bytes(b'previous')
                result = self.cli('fc', '-r', self.binary, '-o', self.decoded, '-y')
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(self.decoded.read_bytes(), b'previous')

    def test_frozen_engines_read_generated_fc(self):
        self.source.write_text('<DummyRoot><GuidVariationList>CDATA[8 -1 42]</GuidVariationList></DummyRoot><IdCounter>21</IdCounter>')
        self.succeeds('fc', '-w', self.source, '-o', self.binary)
        patch = self.root / 'test.fc.xml'
        patch.write_text('<ModOps><ModOp Type="add" Path="/DummyRoot"><Marker>ok</Marker></ModOp></ModOps>')
        for game in ['1800', '117']:
            output = self.root / (game + '.xml')
            self.succeeds('patch', game, self.binary, patch, '-o', output)
            # The frozen reader's format deliberately omits the byte count.
            self.assertIn('CDATA[ -1 42]', output.read_text())
            self.assertIn('<Marker>ok</Marker>', output.read_text())

    def test_cli_defaults_overwrite_aliases_and_capabilities(self):
        caps = json.loads(self.succeeds('--capabilities').stdout)
        self.assertEqual(caps['fcVersion'], 1)
        self.assertIn('fc', caps['commands'])
        self.succeeds('fc', '--help')
        self.source.write_text('<Root/>')
        self.succeeds('fc', '-w', self.source)
        generated = self.source.with_suffix('.fc')
        self.assertEqual(generated.read_bytes(), b'<Root/>')
        self.assertNotEqual(self.cli('fc', '-w', self.source).returncode, 0)
        self.succeeds('fc', '-w', self.source, '-y')
        alias = self.root / 'alias.cf7'
        alias.hardlink_to(self.source)
        for target in [self.source, alias]:
            self.assertNotEqual(self.cli('fc', '-w', self.source, '-o', target, '-y').returncode, 0)
            self.assertEqual(self.source.read_text(), '<Root/>')
        for args in [[], ['-w'], ['-w', '-r', self.source], ['-x', self.source],
                     ['-w', self.source, 'extra'], ['-w', self.source, '-o'],
                     ['-w', self.source, '-o', self.binary, '-o', self.decoded]]:
            self.assertNotEqual(self.cli('fc', *args).returncode, 0)


if __name__ == '__main__': unittest.main()
