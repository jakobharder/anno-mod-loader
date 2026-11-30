"""Reject Linux binaries requiring runtimes newer than Ubuntu 22.04."""
from pathlib import Path
import re
import subprocess
import sys

LIMITS = {'GLIBC': (2, 35), 'GLIBCXX': (3, 4, 30)}


def verify_versions(text):
    for runtime, version in re.findall(r'\b(GLIBCXX|GLIBC)_(\d+(?:\.\d+)+)', text):
        if tuple(map(int, version.split('.'))) > LIMITS[runtime]:
            raise ValueError(f'Requires {runtime}_{version}, newer than the Ubuntu 22.04 baseline')


def main():
    if len(sys.argv) < 2:
        raise SystemExit('Specify Linux executables to verify')
    for name in sys.argv[1:]:
        result = subprocess.run(['readelf', '--version-info', str(Path(name))],
                                check=True, capture_output=True, text=True)
        verify_versions(result.stdout)
        print(f'{name}: Ubuntu 22.04 runtime baseline verified')


if __name__ == '__main__':
    main()
