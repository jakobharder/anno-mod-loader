"""Guard published Linux binaries against incompatible runtime requirements."""
import sys
from pathlib import Path
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from verify_linux_runtime import verify_versions


class RuntimeBaseline(unittest.TestCase):
    def test_supported_runtime_versions(self):
        verify_versions('Name: GLIBC_2.2.5 Name: GLIBC_2.35 Name: GLIBCXX_3.4.30')

    def test_ubuntu_24_glibc_is_rejected(self):
        with self.assertRaisesRegex(ValueError, 'GLIBC_2.38'):
            verify_versions('Name: GLIBC_2.38')

    def test_new_compiler_runtime_is_rejected(self):
        with self.assertRaisesRegex(ValueError, 'GLIBCXX_3.4.31'):
            verify_versions('Name: GLIBCXX_3.4.31')

    def test_versions_use_numeric_order(self):
        verify_versions('GLIBC_2.9 GLIBCXX_3.4.9')


if __name__ == '__main__':
    unittest.main()
