"""tools/pw_fixture.py: which scripts of a folder run, and which are skipped."""

import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import pw_fixture  # noqa: E402


class PartitionTest(unittest.TestCase):
    def test_a_script_without_a_fixture_line_is_skipped_and_named(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            (folder / "a-fixture.js").write_text("// bench-auto: fixture configuration.html\n")
            (folder / "b-droid.js").write_text("// needs a droid\n")
            (folder / "c-not-html.js").write_text("// bench-auto: fixture configuration\n")
            (folder / "notes.txt").write_text("// bench-auto: fixture configuration.html\n")
            run, skipped = pw_fixture._partition(folder)
        self.assertEqual([(s.name, page) for s, page in run], [("a-fixture.js", "configuration.html")])
        self.assertEqual([s.name for s in skipped], ["b-droid.js", "c-not-html.js"])

    def test_every_script_of_the_configuration_folder_is_run_or_skipped(self):
        folder = ROOT / "test" / "playwright" / "configuration"
        run, skipped = pw_fixture._partition(folder)
        self.assertEqual(len(run) + len(skipped), len(list(folder.glob("*.js"))))
        self.assertTrue(run)


if __name__ == "__main__":
    unittest.main()
