"""Release tags identify builds without introducing a tool-version sequence."""
import unittest
from package import validate_release_tag


class ReleaseTags(unittest.TestCase):
    commit = 'abcdef0123456789abcdef0123456789abcdef01'

    def test_accepts_dated_releases_and_same_day_commit_suffix(self):
        for tag in ('annomod-2026-11-29', 'annomod-2026-11-29-abcdef0'):
            validate_release_tag(tag, self.commit)

    def test_rejects_invalid_dates_versions_and_unrelated_commits(self):
        for tag in ('annomod-v1.0.0', 'v11.3', 'annomod-2026-02-30',
                    'annomod-2026-11-29-extra', 'annomod-2026-11-29-1234567'):
            with self.subTest(tag=tag), self.assertRaises(ValueError):
                validate_release_tag(tag, self.commit)


if __name__ == '__main__': unittest.main()
