"""Native CFG YAML variants and raw/simplified RDP build integration."""
import json
import struct
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET

BINARY = str(Path(sys.argv.pop(1)).resolve())


class BuildConverters(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.mod = self.root / 'source'
        self.mod.mkdir()
        self.out = self.root / 'out'
        self.metadata([{'action': 'cfgyaml', 'pattern': 'data/**/*.cfg.yaml'}])

    def metadata(self, converters):
        (self.mod / 'modinfo.json').write_text(json.dumps({
            'Anno': 7, 'ModID': 'converter_fixture', 'Version': '1.0.0',
            'Category': {'English': 'Test'}, 'ModName': {'English': 'Converter'},
            'converter': [*converters, {'action': 'modinfo'}],
        }))

    def write(self, relative, text):
        path = self.mod / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
        return path

    def run_cli(self, *arguments):
        return subprocess.run([BINARY, *map(str, arguments)], cwd=self.root,
                              capture_output=True, text=True, timeout=60)

    def build(self, succeeds=True, extra=()):
        result = self.run_cli('build', self.mod, '--output', self.out, *extra)
        if succeeds:
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        else:
            self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        return result

    def output(self, name):
        matches = list(self.out.rglob(name))
        self.assertEqual(len(matches), 1, matches)
        return matches[0]

    def decode(self, command, source):
        target = self.root / (source.name + '.decoded.xml')
        result = self.run_cli(command, '--decode', source, '-o', target, '--overwrite')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return target.read_text()

    def test_generated_xml_uses_crlf_and_preserves_fc_payloads_and_static_files(self):
        mixed = '<Config>\n<Value>base</Value>\r<Empty/>\r\n</Config>\n'
        self.write('data/base.cfg', '').write_bytes(mixed.encode())
        self.write('data/base.ifo', '').write_bytes(mixed.encode())
        cf7 = b'<DummyRoot>\n<Payload>CDATA[12 10 13 2573]</Payload>\r</DummyRoot>\r\n'
        self.write('data/base.cf7', '').write_bytes(cf7)
        self.write('data/variant.cfg.yaml', 'variant: {source: base.cfg}')
        self.write('data/copied.xml', '').write_bytes(mixed.encode())
        self.write('data/copied.fc', '').write_bytes(b'unchanged\n\r\r\n\x00')
        self.metadata([{'action': 'cfgyaml', 'pattern': 'data/*.cfg.yaml'},
                       {'action': 'cf7', 'pattern': 'data/base.cf7'},
                       {'action': 'static', 'pattern': 'data/copied.*'}])
        self.build()
        payload = b'CDATA[' + struct.pack('<4i', 12, 10, 13, 2573) + b']'
        for name in ('variant.cfg', 'variant.ifo', 'variant.fc', 'base.fc'):
            with self.subTest(name=name):
                data = self.output(name).read_bytes()
                if name.endswith('.fc'):
                    self.assertEqual(data.count(payload), 1)
                    data = data.replace(payload, b'payload')
                self.assertIn(b'\r\n', data)
                text = data.replace(b'\r\n', b'')
                self.assertNotIn(b'\r', text)
                self.assertNotIn(b'\n', text)
        for name in ('copied.xml', 'copied.fc'):
            self.assertEqual(self.output(name).read_bytes(), (self.mod / 'data' / name).read_bytes())

    def test_default_tree_copy_keeps_finished_files_and_conversions_override_existing_outputs(self):
        info = json.loads((self.mod / 'modinfo.json').read_text())
        info.pop('converter')
        (self.mod / 'modinfo.json').write_text(json.dumps(info))
        for prefix in ('', 'nested-folder/'):
            if prefix:
                nested = dict(info, ModID='nested', ModName={'English': 'Nested'},
                              converter=[{'action': 'texture', 'pattern': '**/*.png'}])
                self.write(prefix + 'modinfo.json', json.dumps(nested))
            self.write(prefix + 'data/base.cfg', '<Config><Value>original</Value></Config>')
            self.write(prefix + 'data/variant.cfg.yaml',
                       'variant: {source: base.cfg, modifications: [{xpath: //Config, Value: converted}]}')
            self.write(prefix + 'data/variant.cfg', '<Config><Value>stale</Value></Config>')
            self.write(prefix + 'data/base.cf7', '<DummyRoot><Value>converted</Value></DummyRoot>')
            self.write(prefix + 'data/base.fc', 'stale binary')
            self.write(prefix + 'data/finished.dds', 'finished texture')
            self.write(prefix + 'extra/resource.dat', 'keep me')
        self.build()
        target = self.out / '[Test] Converter'
        self.assertEqual(ET.parse(target / 'data/variant.cfg').findtext('Value'), 'converted')
        self.assertIn('<Value>converted</Value>', self.decode('fc', target / 'data/base.fc'))
        for name in ('data/finished.dds', 'extra/resource.dat'):
            self.assertEqual((target / name).read_bytes(), (self.mod / name).read_bytes())
        for name in ('data/variant.cfg.yaml', 'data/base.cf7'):
            self.assertFalse((target / name).exists())
        for source in (self.mod / 'nested-folder').rglob('*'):
            if source.is_file():
                self.assertEqual((target / source.relative_to(self.mod)).read_bytes(), source.read_bytes())

    def test_custom_parent_converters_cannot_process_nested_mod_files(self):
        self.metadata([{'action': 'cf7', 'pattern': '**/*.cf7'}])
        self.write('data/parent.cf7', '<DummyRoot><Value>converted</Value></DummyRoot>')
        nested = {'Anno': 7, 'ModID': 'nested', 'Version': '1.0.0',
                  'Category': {'English': 'Test'}, 'ModName': {'English': 'Nested'},
                  'converter': [{'action': 'cf7', 'pattern': '**/*.cf7'}]}
        self.write('data/nested/modinfo.json', json.dumps(nested))
        self.write('data/nested/broken.cf7', 'not XML; must not be converted')
        self.build()
        target = self.out / '[Test] Converter'
        self.assertIn('<Value>converted</Value>', self.decode('fc', target / 'data/parent.fc'))
        self.assertEqual((target / 'data/nested/broken.cf7').read_bytes(), (self.mod / 'data/nested/broken.cf7').read_bytes())
        self.assertEqual((target / 'data/nested/modinfo.json').read_bytes(), (self.mod / 'data/nested/modinfo.json').read_bytes())
        self.assertFalse((target / 'data/nested/broken.fc').exists())

    def test_flow_yaml_anchors_set_all_add_first_remove_first_and_fragments(self):
        self.write('data/base.cfg', '<Config><Groups><Config><Name>roof</Name><Value>old</Value><Drop>x</Drop></Config><Config><Name>roof</Name><Value>old</Value><Drop>y</Drop></Config></Groups></Config><Other>keep</Other>')
        self.write('data/variant.cfg.yaml', '''defaults: &values {Value: 0.60, Literal: !!str 01}
variant:
  source: base.cfg
  modifications:
    - xpath: //Config/Groups/Config[Name='roof']
      <<: *values
      Under_score: "& safe"
      NumberLarge: 1.0e+20
      NumberSmall: 1.0e-6
      NumberTiny: 1.0e-7
    - xpath-add: //Config/Groups/Config
      Added: {Child: 2}
    - xpath-remove: //Config/Groups/Config/Drop
''')
        self.build()
        root = ET.fromstring('<root>' + self.output('variant.cfg').read_text() + '</root>')
        groups = root.findall('./Config/Groups/Config')
        self.assertEqual([node.findtext('Value') for node in groups], ['0.6', '0.6'])
        self.assertEqual([node.findtext('Literal') for node in groups], ['01', '01'])
        self.assertEqual([node.findtext('Under_score') for node in groups], ['& safe', '& safe'])
        self.assertEqual(groups[0].findtext('NumberLarge'), '100000000000000000000')
        self.assertEqual(groups[0].findtext('NumberSmall'), '0.000001')
        self.assertEqual(groups[0].findtext('NumberTiny'), '1e-7')
        self.assertEqual(groups[0].findtext('./Added/Child'), '2')
        self.assertIsNone(groups[1].find('Added'))
        self.assertIsNone(groups[0].find('Drop'))
        self.assertEqual(groups[1].findtext('Drop'), 'y')
        self.assertEqual(root.findtext('Other'), 'keep')

    def test_selector_is_rooted_and_array_values_replace_parent_children(self):
        self.write('data/base.cfg', '<Config><Items><Keep>discarded</Keep><Item>old</Item></Items><Group/><Group><Drop>keep</Drop></Group><Value>unchanged</Value></Config>')
        self.write('data/variant.cfg.yaml', '''variant:
  source: base.cfg
  modifications:
    - {xpath: //Config/Items, Item: [one, two]}
    - {xpath: //Value, Value: ignored}
    - {xpath-remove: //Config/Group/Drop}
''')
        self.build()
        root = ET.parse(self.output('variant.cfg')).getroot()
        self.assertEqual([item.text for item in root.findall('./Items/Item')], ['one', 'two'])
        self.assertIsNone(root.find('./Items/Keep'))
        self.assertEqual(root.findtext('Value'), 'unchanged')
        self.assertEqual(root.findall('Group')[1].findtext('Drop'), 'keep')

    def test_inherits_and_modifies_ifo_and_prefers_cf7_to_fc(self):
        self.write('data/base.cfg', '<Config><Value>base</Value></Config>')
        self.write('data/base.ifo', '<Info><Value>old</Value></Info>')
        self.write('data/base.cf7', '<DummyRoot><Value>old</Value></DummyRoot><IdCounter>4</IdCounter>')
        self.write('data/base.fc', 'not the selected companion')
        self.write('data/variant.cfg.yaml', '''variant:
  source: base.cfg
  ifo: [{xpath: //Info, Value: modified}]
  cf7: [{xpath: //DummyRoot, Value: modified}]
''')
        self.build()
        self.assertEqual(ET.parse(self.output('variant.ifo')).findtext('Value'), 'modified')
        decoded = self.decode('fc', self.output('variant.fc'))
        self.assertEqual(ET.fromstring('<root>' + decoded + '</root>').findtext('./DummyRoot/Value'), 'modified')
        self.assertFalse(list(self.out.rglob('variant.cf7')))

    def test_explicit_companions_suppress_inheritance(self):
        self.write('data/base.cfg', '<Config/>')
        self.write('data/base.ifo', '<Info><Value>inherited</Value></Info>')
        self.write('data/base.cf7', '<DummyRoot/>')
        self.write('data/variant.ifo', '<Info><Value>explicit</Value></Info>')
        self.write('data/variant.fc', 'explicit binary')
        self.write('data/variant.cfg.yaml', 'variant: {source: base.cfg}')
        self.metadata([{'action': 'cfgyaml', 'pattern': 'data/**/*.cfg.yaml'},
                       {'action': 'static', 'pattern': 'data/variant.{ifo,fc}'}])
        self.build()
        self.assertEqual(ET.parse(self.output('variant.ifo')).findtext('Value'), 'explicit')
        self.assertEqual(self.output('variant.fc').read_text(), 'explicit binary')

    def test_vanilla_sources_and_referenced_source_changes_invalidate_cache(self):
        vanilla = self.write('.vanilla/data/base.cfg', '<Config><Value>first</Value></Config>')
        self.write('data/variant.cfg.yaml', 'variant: {source: "${annoRda}/data/base.cfg"}')
        self.build()
        self.assertEqual(ET.parse(self.output('variant.cfg')).findtext('Value'), 'first')
        vanilla.write_text('<Config><Value>second</Value></Config>')
        self.build()
        self.assertEqual(ET.parse(self.output('variant.cfg')).findtext('Value'), 'second')

    def test_new_and_removed_external_companions_invalidate_cache(self):
        game = self.root / 'game data'
        (game / 'data').mkdir(parents=True)
        (game / 'data/base.cfg').write_text('<Config><Value>base</Value></Config>')
        self.write('data/variant.cfg.yaml', 'variant: {source: "${annoRda}/data/base.cfg"}')
        options = ('--anno-rda', game)
        self.build(extra=options)
        self.assertFalse(list(self.out.rglob('variant.ifo')))
        self.assertFalse(list(self.out.rglob('variant.fc')))
        (game / 'data/base.ifo').write_text('<Info><Value>new</Value></Info>')
        self.build(extra=options)
        self.assertEqual(ET.parse(self.output('variant.ifo')).findtext('Value'), 'new')
        (game / 'data/base.cf7').write_text('<DummyRoot><Value>new</Value></DummyRoot>')
        self.build(extra=options)
        self.assertIn('<Value>new</Value>', self.decode('fc', self.output('variant.fc')))
        (game / 'data/base.ifo').unlink()
        self.build(extra=options)
        self.assertFalse(list(self.out.rglob('variant.ifo')))
        # The refreshed snapshot must reproduce the same result offline.
        self.build()
        self.assertFalse(list(self.out.rglob('variant.ifo')))
        self.assertIn('<Value>new</Value>', self.decode('fc', self.output('variant.fc')))

    def test_bad_yaml_and_missing_source_fail_without_replacing_good_output(self):
        self.write('data/base.cfg', '<Config><Value>good</Value></Config>')
        config = self.write('data/variant.cfg.yaml', 'variant: {source: base.cfg}')
        self.build()
        destination = self.output('variant.cfg')
        original = destination.read_bytes()
        for invalid in ('variant: [unterminated', 'variant: {source: missing.cfg}',
                        'variant: {source: base.cfg, source: missing.cfg}',
                        '---\nvariant: {source: base.cfg}\n---\nvariant: {}'):
            with self.subTest(invalid=invalid):
                config.write_text(invalid)
                self.build(succeeds=False)
                self.assertEqual(destination.read_bytes(), original)

    def test_rdp_single_particle_tick_rounding_clamping_and_colors(self):
        self.metadata([{'action': 'rdpxml', 'pattern': 'data/**/*.rdp.xml'}])
        self.write('data/effect.rdp.xml', '''<Content><FrameCount>4</FrameCount><FrameTime>50</FrameTime><Metadata>keep</Metadata><Particles><Particle><Material>7</Material><StartFrame>3</StartFrame><Ticks><Tick><PositionXYZ>-2 0.5 2</PositionXYZ><RotationXYZ>-90 180 360</RotationXYZ><ScaleXYZ>-1 0.5 2</ScaleXYZ><ColorARGB>255 10 20 30</ColorARGB></Tick></Ticks></Particle></Particles></Content>''')
        self.build()
        decoded = ET.fromstring(self.decode('rdp', self.output('effect.rdp')))
        expected = {'Looped': '0', 'ParticleCount': '1', 'TotalTickCount': '1',
                    'P_Starts': 'CDATA[3]', 'P_Ends': 'CDATA[3]', 'P_Materials': 'CDATA[7]',
                    'T_Positions': 'CDATA[-32767 16384 32767]',
                    'T_Rotations': 'CDATA[0 128 255]', 'T_Scales': 'CDATA[0 128 255]',
                    'T_Colors': 'CDATA[30 20 10 255]', 'Metadata': 'keep'}
        for name, value in expected.items():
            self.assertEqual(decoded.findtext(name), value)
        self.assertIsNone(decoded.find('Particles'))

    def test_rdp_wraparound_multiple_particles_and_raw_arrays(self):
        self.metadata([{'action': 'rdpxml', 'pattern': 'data/**/*.rdp.xml'}])
        tick = '<Tick><PositionXYZ>0 0 0</PositionXYZ><RotationXYZ>0 0 0</RotationXYZ><ScaleXYZ>1 1 1</ScaleXYZ><ColorARGB>255 0 0 0</ColorARGB></Tick>'
        self.write('data/effect.rdp.xml', '<Content><FrameCount>4</FrameCount><FrameTime>50</FrameTime><Looped>1</Looped><Particles><Particle><Material>0</Material><StartFrame>3</StartFrame><Ticks>' + tick * 2 + '</Ticks></Particle><Particle><Material>1</Material><StartFrame>0</StartFrame><Ticks>' + tick + '</Ticks></Particle></Particles></Content>')
        self.write('data/raw.rdp.xml', '<Content><P_Starts>CDATA[0 2]</P_Starts><T_Positions>CDATA[-32768 32767]</T_Positions></Content>')
        self.build()
        decoded = ET.fromstring(self.decode('rdp', self.output('effect.rdp')))
        self.assertEqual(decoded.findtext('P_Ends'), 'CDATA[0 0]')
        self.assertEqual(decoded.findtext('ParticleCount'), '2')
        self.assertEqual(decoded.findtext('TotalTickCount'), '3')
        raw = ET.fromstring(self.decode('rdp', self.output('raw.rdp')))
        self.assertEqual(raw.findtext('P_Starts'), 'CDATA[0 2]')
        self.assertEqual(raw.findtext('T_Positions'), 'CDATA[-32768 32767]')

    def test_invalid_simplified_rdp_is_a_build_failure(self):
        self.metadata([{'action': 'rdpxml', 'pattern': 'data/**/*.rdp.xml'}])
        self.write('data/effect.rdp.xml', '<Content><FrameCount>0</FrameCount><Particles><Particle><StartFrame>0</StartFrame><Material>0</Material><Ticks/></Particle></Particles></Content>')
        self.build(succeeds=False)
        self.assertFalse(list(self.out.rglob('effect.rdp')))


if __name__ == '__main__': unittest.main()
