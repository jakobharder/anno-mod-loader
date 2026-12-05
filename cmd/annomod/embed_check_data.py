"""Embed validation schemas, GUID registry snapshots and rule provenance."""
import json
from pathlib import Path
import sys

output = Path(sys.argv[1])
data = {Path(path).stem: json.loads(Path(path).read_text(encoding='utf-8')) for path in sys.argv[2:]}
output.parent.mkdir(parents=True, exist_ok=True)
output.write_text('#pragma once\nconstexpr char checkDataJson[] = R"checkdata(' +
                  json.dumps(data, ensure_ascii=True, separators=(',', ':')) + ')checkdata";\n', encoding='utf-8')
