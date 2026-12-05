"""Embed validation schemas, GUID registry snapshots and rule provenance."""
import json
from pathlib import Path
import sys

output = Path(sys.argv[1])
data = {Path(path).stem: json.loads(Path(path).read_text(encoding='utf-8')) for path in sys.argv[2:]}
output.parent.mkdir(parents=True, exist_ok=True)
encoded = json.dumps(data, ensure_ascii=True, separators=(',', ':'))
# MSVC limits each literal to 16380 bytes before concatenation. Escaping a
# 4096-byte ASCII chunk can at most double its source length.
literals = [json.dumps(encoded[start:start + 4096]) for start in range(0, len(encoded), 4096)]
output.write_text('#pragma once\nconstexpr char checkDataJson[] =\n' +
                  '\n'.join(literals) + ';\n', encoding='utf-8')
