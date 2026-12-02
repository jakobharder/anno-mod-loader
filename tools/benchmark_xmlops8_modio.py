"""Benchmark xmlops8 against an installed Anno 1800 Mod.io asset patch set."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import time


ASSETS_PATCH = Path("data/config/export/main/asset/assets.xml")


def metadata(root):
    files = [path for path in root.iterdir()
             if path.is_file() and path.name.lower() in {"modinfo.json", "modinfo.jsonc"}]
    if not files:
        return {"ModID": root.name, "Version": "0", "ModName": {"English": root.name}}
    text = files[0].read_text(encoding="utf-8-sig")
    try:
        return json.loads(text)
    except json.JSONDecodeError:
        text = re.sub(r"^\s*//[^\n]*|/\*.*?\*/", "", text,
                      flags=re.DOTALL | re.MULTILINE)
        try:
            return json.loads(text)
        except json.JSONDecodeError:
            return {"ModID": root.name, "Version": "0", "ModName": {"English": root.name}}


def version(value):
    return tuple(int(part) if part.isdigit() else 0
                 for part in re.split(r"[.\-+]", str(value)))


def mod_roots(mods):
    candidates = []
    for patch in mods.rglob("assets.xml"):
        if not patch.as_posix().lower().endswith(ASSETS_PATCH.as_posix()):
            continue
        root = patch
        for _ in ASSETS_PATCH.parts:
            root = root.parent
        candidates.append(root)

    selected = {}
    for root in set(candidates):
        info = metadata(root)
        mod_id = info.get("ModID") or root.name
        current = selected.get(mod_id)
        if current is None or version(info.get("Version", "0")) >= version(current[1].get("Version", "0")):
            selected[mod_id] = (root, info)

    def name(item):
        value = item[1].get("ModName", item[0].name)
        return str(value.get("English", item[0].name) if isinstance(value, dict) else value).lower()

    pending = dict(selected)
    ordered = []
    while pending:
        progressed = False
        for mod_id, item in sorted(pending.items(), key=lambda entry: name(entry[1])):
            info = item[1]
            dependencies = []
            for value in (info.get("ModDependencies"), info.get("LoadAfterIds")):
                if isinstance(value, dict):
                    value = value.get("LoadAfter", [])
                if value:
                    dependencies.extend(value)
            if all(dependency not in pending for dependency in dependencies if dependency != "*"):
                ordered.append(item[0])
                del pending[mod_id]
                progressed = True
        if not progressed:
            ordered.extend(item[0] for _, item in sorted(pending.items(), key=lambda entry: name(entry[1])))
            break
    return ordered


def command(binary, assets, roots, output):
    if not roots:
        raise ValueError(f"no {ASSETS_PATCH} patches found")
    main = roots[-1]
    args = [str(binary), "patch", "117", str(assets),
            str(main / ASSETS_PATCH)]
    for root in roots[:-1]:
        args.extend(("--prepatch", str(root)))
    args.extend(("--mod", str(main)))
    if output:
        args.extend(("--output", str(output)))
    else:
        args.append("--no-output")
    return args


def run(binary, assets, roots, output=None):
    started = time.perf_counter()
    result = subprocess.run(command(binary, assets, roots, output),
                            capture_output=True, text=True)
    elapsed = time.perf_counter() - started
    errors = sum("[error]" in line for line in result.stdout.splitlines())
    warnings = sum("[warning]" in line for line in result.stdout.splitlines())
    return {"seconds": elapsed, "exit": result.returncode,
            "errors": errors, "warnings": warnings,
            "stdout_tail": result.stdout.splitlines()[-10:]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--assets", type=Path, required=True)
    parser.add_argument("--mods", type=Path, required=True)
    parser.add_argument("--iterations", type=int, default=3)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()

    roots = mod_roots(args.mods)
    print(json.dumps({"mod_roots": len(roots), "assets_bytes": args.assets.stat().st_size}))
    for index in range(args.iterations):
        result = run(args.binary, args.assets, roots,
                     args.output if index == args.iterations - 1 else None)
        result["iteration"] = index + 1
        print(json.dumps(result))
    if args.output and args.output.exists():
        digest = hashlib.sha256()
        with args.output.open("rb") as output_file:
            for block in iter(lambda: output_file.read(1024 * 1024), b""):
                digest.update(block)
        print(json.dumps({"output_bytes": args.output.stat().st_size,
                          "output_sha256": digest.hexdigest()}))


if __name__ == "__main__":
    main()
