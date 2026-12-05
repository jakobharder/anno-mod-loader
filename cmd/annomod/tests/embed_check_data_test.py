"""Embedded metadata must preserve JSON while respecting MSVC literal limits."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

GENERATOR = Path(sys.argv.pop(1)).resolve()


class EmbedCheckDataTests(unittest.TestCase):
    def test_large_escaped_and_unicode_data_round_trips_in_portable_literals(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            expected = {
                'registry': {'text': ('日本語 "\\\n)checkdata" ' * 4000), 'ranges': list(range(10000))},
                'schema': {'description': 'Another input', 'properties': {}},
            }
            inputs = []
            for name, value in expected.items():
                path = root/(name + '.json')
                path.write_text(json.dumps(value, ensure_ascii=False), encoding='utf-8')
                inputs.append(str(path))
            output = root/'generated/check_data.h'
            command = [sys.executable, str(GENERATOR)] if GENERATOR.suffix == '.py' else [str(GENERATOR)]
            subprocess.run([*command, str(output), *inputs], check=True, capture_output=True)
            header = output.read_text(encoding='ascii')
            declaration = header.split('=\n', 1)[1].removesuffix(';\n')
            literals = declaration.splitlines()
            self.assertGreater(len(literals), 1)
            for literal in literals:
                self.assertLessEqual(len(literal.encode('ascii')), 16380)
            restored = ''.join(json.loads(literal) for literal in literals)
            self.assertEqual(json.loads(restored), expected)


if __name__ == '__main__':
    unittest.main()
