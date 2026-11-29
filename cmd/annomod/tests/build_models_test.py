"""Exercise native build converters with real rdm4/annotex, without Node.

Usage: python build_models_test.py ANNOMOD RDM4 ANNOTEX
The release bundle smoke test should supply its extracted tool paths.
"""
import base64
import copy
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib


ANNOMOD, RDM4, ANNOTEX = [str(Path(argument).resolve()) for argument in sys.argv[1:4]]
del sys.argv[1:4]


def floats(values):
    return struct.pack('<' + 'f' * len(values), *values)


def accessor(document, data, kind, component_type, count, **extra):
    buffer = len(document['buffers'])
    document['buffers'].append({'uri': 'data:application/octet-stream;base64,' + base64.b64encode(data).decode(),
                                'byteLength': len(data)})
    view = len(document['bufferViews'])
    document['bufferViews'].append({'buffer': buffer, 'byteLength': len(data)})
    index = len(document['accessors'])
    document['accessors'].append({'bufferView': view, 'componentType': component_type,
                                  'type': kind, 'count': count, **extra})
    return index


def model_document():
    document = {'asset': {'version': '2.0'}, 'scene': 0, 'scenes': [{'nodes': [0]}],
                'nodes': [{'mesh': 0}], 'meshes': [], 'buffers': [], 'bufferViews': [], 'accessors': []}
    attributes = {
        'POSITION': accessor(document, floats([0, 0, 0, 1, 0, 0, 0, 1, 0]), 'VEC3', 5126, 3, min=[0, 0, 0], max=[1, 1, 0]),
        'NORMAL': accessor(document, floats([0, 0, 1] * 3), 'VEC3', 5126, 3),
        'TANGENT': accessor(document, floats([1, 0, 0, 1] * 3), 'VEC4', 5126, 3),
        'TEXCOORD_0': accessor(document, floats([0, 0, 1, 0, 0, 1]), 'VEC2', 5126, 3),
        'COLOR_0': accessor(document, bytes([255, 0, 0, 255, 0, 255, 0, 128, 0, 0, 255, 64]), 'VEC4', 5121, 3, normalized=True),
        'COLOR_1': accessor(document, bytes([16, 32, 48, 64, 80, 96, 112, 128, 144, 160, 176, 192]), 'VEC4', 5121, 3, normalized=True),
    }
    document['meshes'] = [{'primitives': [{'attributes': attributes,
                                          'indices': accessor(document, struct.pack('<HHH', 0, 1, 2), 'SCALAR', 5123, 3)}]}]
    return document


def animated_document():
    document = model_document()
    attributes = document['meshes'][0]['primitives'][0]['attributes']
    attributes['JOINTS_0'] = accessor(document, bytes([0, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0]), 'VEC4', 5121, 3)
    attributes['WEIGHTS_0'] = accessor(document, floats([1, 0, 0, 0] * 3), 'VEC4', 5126, 3)
    identity = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]
    document['skins'] = [{'joints': [2, 3, 4],
                          'inverseBindMatrices': accessor(document, floats(identity * 3), 'MAT4', 5126, 3)}]
    document['nodes'] = [{'name': 'Animated mesh', 'mesh': 0, 'skin': 0}, {'name': 'Armature', 'children': [2]},
                         {'name': 'Root', 'children': [3, 4]}, {'name': 'Left'}, {'name': 'Right'}]
    document['scenes'] = [{'nodes': [0, 1]}]
    document['animations'] = [{'name': 'move', 'channels': [{'sampler': 0, 'target': {'node': 2, 'path': 'translation'}}],
                               'samplers': [{'input': accessor(document, floats([0, .5, 1]), 'SCALAR', 5126, 3, min=[0], max=[1]),
                                             'output': accessor(document, floats([0, 0, 0, 0, .5, 0, 0, 1, 0]), 'VEC3', 5126, 3),
                                             'interpolation': 'LINEAR'}]}]
    return document


def png(width=16, height=8):
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 6, 0, 0, 0))
            + chunk(b'IDAT', zlib.compress((b'\0' + bytes([80, 120, 200, 160]) * width) * height)) + chunk(b'IEND', b''))


def mesh_data(path):
    data = path.read_bytes()
    if data[:4] != b'RDM\x01':
        raise AssertionError('Not an RDM model')
    header = struct.unpack_from('<I', data, 16)[0]
    metadata = struct.unpack_from('<I', data, header + 4)[0]
    vertex = struct.unpack_from('<I', data, metadata + 12)[0]
    count, stride = struct.unpack_from('<II', data, vertex - 8)
    return data, vertex, count, stride


class NativeBuildConverters(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix='annomod models with spaces ')
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()
        self.source = self.root / 'source mod'
        self.source.mkdir()
        self.output = self.root / 'output mods'

    def write(self, name, document):
        file = self.source / name
        file.parent.mkdir(parents=True, exist_ok=True)
        if isinstance(document, dict):
            file.write_text(json.dumps(document))
        else:
            file.write_bytes(document)

    def build(self, action, **options):
        self.write('modinfo.json', {'Anno': 7, 'ModID': 'models-test', 'Version': '1.0',
                                    'Category': {'English': 'Test'}, 'ModName': {'English': 'Models'},
                                    'converter': [{'action': action, 'pattern': '**/*.' + ('gltf' if action == 'gltf' else 'png'), **options},
                                                  {'action': 'modinfo'}]})
        result = subprocess.run([ANNOMOD, 'build', str(self.source / 'modinfo.json'), '--output', str(self.output),
                                 '--rdm4', RDM4, '--annotex', ANNOTEX], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result

    def output_file(self, name):
        files = list(self.output.rglob(name))
        self.assertEqual(len(files), 1, f'Expected one {name}: {files}')
        return files[0]

    def test_external_buffers_missing_images_and_material_groups(self):
        document = model_document()
        data = base64.b64decode(document['buffers'][0]['uri'].split(',')[1])
        self.write('models/mesh data.bin', data)
        document['buffers'][0]['uri'] = 'mesh%20data.bin'
        document['images'] = [{'uri': 'missing.png'}]
        document['materials'] = [{}, {}]
        primitive = document['meshes'][0]['primitives'][0]
        document['meshes'][0]['primitives'] = [dict(primitive, material=0), dict(primitive, material=1)]
        self.write('models/ordinary model.gltf', document)
        self.build('gltf', lods=0)
        model = self.output_file('ordinary model.rdm')
        self.assertEqual(mesh_data(model)[3], 24)
        glb = self.root / 'roundtrip.glb'
        subprocess.run([RDM4, '-i', str(model), '-o', str(glb)], check=True, capture_output=True)
        data = glb.read_bytes()
        document = json.loads(data[20:20 + struct.unpack_from('<I', data, 12)[0]])
        self.assertEqual([p['material'] for p in document['meshes'][0]['primitives']], [0, 1])

    def test_plants_preserve_both_color_channels(self):
        self.write('plant.gltf', model_document())
        self.build('gltf', lods=0, plantPattern='plant')
        data, vertex, count, stride = mesh_data(self.output_file('plant.rdm'))
        self.assertEqual((count, stride), (3, 32))
        expected = [[255, 0, 0, 255, 16, 32, 48, 64], [0, 255, 0, 128, 80, 96, 112, 128],
                    [0, 0, 255, 64, 144, 160, 176, 192]]
        for index, colors in enumerate(expected):
            self.assertEqual(list(data[vertex + index * stride + 24:vertex + (index + 1) * stride]), colors)

    def test_lods_skip_missing_levels(self):
        document = model_document()
        document['meshes'] = [dict(document['meshes'][0], name='tree_lod0'), dict(document['meshes'][0], name='tree_lod1')]
        document['nodes'] = [{'mesh': 0}, {'mesh': 1}]
        document['scenes'] = [{'nodes': [0, 1]}]
        self.write('lod model.gltf', document)
        self.build('gltf', lods=3, changePath='rdm')
        self.assertEqual(self.output_file('lod model_lod1.rdm').parent.name, 'rdm')
        self.assertFalse(list(self.output.rglob('lod model_lod2.rdm')))

    def test_named_variants_keep_distinct_filenames(self):
        document = model_document()
        primitive = copy.deepcopy(document['meshes'][0])
        document['meshes'] = [dict(primitive, name=name) for name in ('red_lod0', 'red_lod1', 'blue_lod0', 'blue_lod1')]
        document['nodes'] = [{'mesh': index} for index in range(4)]
        document['scenes'] = [{'nodes': [0, 1, 2, 3]}]
        self.write('variant.gltf', document)
        self.build('gltf', lods=2)
        for name in ('variantred_lod0.rdm', 'variantred_lod1.rdm', 'variantblue_lod0.rdm', 'variantblue_lod1.rdm'):
            self.output_file(name)

    def test_animated_model_and_named_animation_roundtrip(self):
        self.write('animated model.gltf', animated_document())
        self.build('gltf', lods=0, animPath='animations')
        model = self.output_file('animated model.rdm')
        animation = self.output_file('Armature.rdm')
        self.assertEqual(mesh_data(model)[3], 28)
        self.assertEqual(animation.parent.name, 'animations')
        glb = self.root / 'animated roundtrip.glb'
        subprocess.run([RDM4, '-i', str(model), '-o', str(glb), '-s', '-a', '-m', str(animation)], check=True, capture_output=True)
        data = glb.read_bytes()
        document = json.loads(data[20:20 + struct.unpack_from('<I', data, 12)[0]])
        names = [document['nodes'][index]['name'] for index in document['skins'][0]['joints']]
        for name in ('Root', 'Left', 'Right'):
            self.assertIn(name, names)
        self.assertTrue(document['animations'])

    def test_texture_channels_lods_and_maps_folder(self):
        for input_name in ('test_rga', 'test_r_a', 'other_r_a+b'):
            self.write('models/maps/' + input_name + '.png', png())
        self.build('texture', lods=3, changePath='maps')
        for basename in ('test_norm', 'test_metal', 'other_metal'):
            for lod in range(3):
                file = self.output_file(f'{basename}_{lod}.dds')
                self.assertEqual(file.parent.name, 'maps')
                self.assertNotEqual(file.parent.parent.name, 'maps')
                data = file.read_bytes()
                self.assertEqual(data[:4], b'DDS ')
                height, width = struct.unpack_from('<II', data, 12)
                self.assertEqual((width, height), (16 >> lod, 8 >> lod))
                self.assertEqual(data[84:88], b'DX10')

    def test_icons_copy_lod_zero_but_ui_icons_are_resized(self):
        self.write('data/ui/icon-ui.png', png())
        self.write('models/icon-local.png', png())
        self.build('texture', lods=3, icon=True)
        self.assertEqual(self.output_file('icon-local_0.dds').read_bytes(), self.output_file('icon-local_2.dds').read_bytes())
        data = self.output_file('icon-ui_2.dds').read_bytes()
        self.assertEqual(struct.unpack_from('<II', data, 12), (2, 4))

    def test_disabled_texture_lods_keep_filename(self):
        self.write('test_mask.png', png())
        self.build('texture', lods=0)
        data = self.output_file('test_mask.dds').read_bytes()
        self.assertEqual(data[84:88], b'DXT1')
        self.assertFalse(list(self.output.rglob('test_mask_0.dds')))


if __name__ == '__main__':
    unittest.main()
