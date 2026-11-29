"""RDP interoperability, typed arrays and failure/output guarantees."""
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET

BINARY = str(Path(sys.argv.pop(1)).resolve())
DATA = Path(__file__).parent / 'data'


class RdpTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='annomod RDP 日本語 ')
        self.root = Path(self.temp.name)
        self.addCleanup(self.temp.cleanup)

    def run_codec(self, *args, success=True):
        result = subprocess.run([BINARY, 'rdp', *map(str, args)], capture_output=True)
        self.assertEqual(result.returncode == 0, success, result.stderr.decode())
        return result

    def test_legacy_filedbreader_interoperability_and_binary_identity(self):
        decoded, encoded = self.root/'decoded.xml', self.root/'encoded.rdp'
        self.run_codec('-r', DATA/'legacy.rdp', '-o', decoded)
        actual, expected = ET.parse(decoded).getroot(), ET.parse(DATA/'legacy.rdp.xml').getroot()
        self.assertEqual([(n.tag, (n.text or "").strip()) for n in actual.iter()], [(n.tag, (n.text or "").strip()) for n in expected.iter()])
        self.run_codec('-w', decoded, '-o', encoded)
        self.assertEqual(encoded.read_bytes(), (DATA/'legacy.rdp').read_bytes())

    def test_shipped_short_closing_tags_and_embedded_markup_bytes(self):
        binary = (DATA/'legacy.rdp').read_bytes()
        binary = re.sub(rb'</[A-Za-z_]+>', b'</>', binary)
        source, output = self.root/'short.rdp', self.root/'out.xml'
        source.write_bytes(binary)
        self.run_codec('-r', source, '-o', output)
        doc = ET.parse(output).getroot()
        self.assertEqual(doc.findtext('T_Rotations'), 'CDATA[0 60 93 255 128 1]')
        self.assertEqual(doc.findtext('T_Positions'), 'CDATA[-32768 -32767 -1 0 1 32767]')

    def test_default_names_overwrite_and_source_protection(self):
        source = self.root/'sparks.effect.rdp.xml'
        source.write_bytes((DATA/'legacy.rdp.xml').read_bytes())
        self.run_codec('--encode', source)
        binary = self.root/'sparks.effect.rdp'
        self.assertTrue(binary.exists())
        before = binary.read_bytes()
        self.run_codec('--decode', binary, success=False)
        self.run_codec('--decode', binary, '--overwrite')
        self.assertEqual(ET.parse(source).findtext('FrameTime'), '33.333336')
        self.run_codec('-r', binary, '-o', binary, '-y', success=False)
        self.assertEqual(binary.read_bytes(), before)

    def test_empty_arrays_and_markup_literals_remain_valid(self):
        source = self.root/'input.xml'; binary = self.root/'out.rdp'; output = self.root/'out.xml'
        source.write_text('<?xml version="1.0"?><Content><!-- CDATA[not an array] -->'
                          '<P_Materials>CDATA[]</P_Materials><Note value="CDATA[literal]">'
                          '<![CDATA[CDATA[literal]]]></Note></Content>')
        self.run_codec('-w', source, '-o', binary)
        self.run_codec('-r', binary, '-o', output)
        self.assertEqual(ET.parse(output).findtext('P_Materials'), 'CDATA[]')
        self.assertIn('CDATA[not an array]', output.read_text())

    def test_invalid_inputs_never_replace_outputs(self):
        bad_xml = ['<Content><P_Starts>CDATA[-1]</P_Starts></Content>',
                   '<Content><P_Starts>CDATA[65536]</P_Starts></Content>',
                   '<Content><T_Positions>CDATA[-32769]</T_Positions></Content>',
                   '<Content><T_Colors>CDATA[256]</T_Colors></Content>',
                   '<Content><T_Colors>CDATA[+ -1]</T_Colors></Content>',
                   '<Content><Unknown>CDATA[1]</Unknown></Content>',
                   '<Content><T_Colors>CDATA[1 2</T_Colors></Content>', '<Content>',
                   '<!DOCTYPE Content><Content><FrameCount>1</FrameCount></Content>']
        bad_binary = [b'<T_Positions>CDATA[' + struct.pack('<I', n) + body
                      for n, body in [(1, b'x]</T_Positions>'), (4, b'xx'), (0xffffffff, b']')]]
        bad_binary += [b'<FrameCount>1</Other>', b'<FrameCount>1', b'']
        for encode, samples in [(True, [s.encode() for s in bad_xml]), (False, bad_binary)]:
            for sample in samples:
                with self.subTest(sample=sample):
                    source, output = self.root/'input', self.root/'output'
                    source.write_bytes(sample); output.write_bytes(b'keep existing output')
                    self.run_codec('-w' if encode else '-r', source, '-o', output, '-y', success=False)
                    self.assertEqual(output.read_bytes(), b'keep existing output')
                    self.assertEqual(source.read_bytes(), sample)

    def test_capabilities(self):
        caps = json.loads(subprocess.check_output([BINARY, '--capabilities']))
        self.assertEqual(caps['rdpVersion'], 1)
        self.assertIn('rdp', caps['commands'])


if __name__ == '__main__':
    unittest.main()
