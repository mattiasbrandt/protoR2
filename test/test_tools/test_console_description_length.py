"""Every registry description must fit the Console help reader's buffer.

`help <op>` clamps a row's description into `char description[N]` in
consoleEmitHelpForOperation() (src/console/console_module.cpp) and answers
`description_truncated` past N - 1 bytes. #603 lengthened one row to 284 bytes
and only the native suite noticed, which does not run per slice (#464), so
tools/check_console_catalog_drift.py - which the gate runs - checks it too.

The first test is the one that matters: it checks the registry as shipped.
"""

import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "tools"))

import check_console_catalog_drift as check  # noqa: E402
import generate_console_catalog as gen  # noqa: E402


def entry(description):
    return {"name": "a.action.row", "description": description}


class ShippedDescriptionsFitTheHelpReader(unittest.TestCase):
    def test_every_registry_description_fits(self):
        size = check.description_buffer_size(
            check.HELP_READER_PATH.read_text(encoding="utf-8"))
        self.assertIsNotNone(size, "the help reader's description buffer did not parse")
        errors = []
        check.check_description_lengths(gen.load_registry(gen.REGISTRY_PATH), size, errors)
        self.assertEqual([], errors)


class DescriptionLengthCheck(unittest.TestCase):
    def lengths(self, description, size=16):
        errors = []
        check.check_description_lengths([entry(description)], size, errors)
        return errors

    def test_a_description_filling_the_buffer_but_its_nul_passes(self):
        self.assertEqual([], self.lengths("x" * 15))

    def test_one_byte_more_is_reported_by_name(self):
        errors = self.lengths("x" * 16)
        self.assertEqual(1, len(errors))
        self.assertIn("a.action.row", errors[0])

    def test_length_is_utf8_bytes_not_characters(self):
        # Five em dashes: five characters, fifteen bytes, plus one.
        self.assertEqual(1, len(self.lengths("—" * 5 + "x")))

    def test_length_is_the_escaped_field_the_reader_copies(self):
        # Eight pipes are sixteen bytes once escaped for the help file.
        self.assertEqual(1, len(self.lengths("|" * 8)))


class BufferSizeIsReadFromTheSource(unittest.TestCase):
    def test_one_declaration_gives_its_size(self):
        self.assertEqual(256, check.description_buffer_size("char description[256] = {};"))

    def test_none_or_two_declarations_give_none(self):
        self.assertIsNone(check.description_buffer_size("char executor[64] = {};"))
        self.assertIsNone(check.description_buffer_size(
            "char description[256];\nchar description[128];"))


if __name__ == "__main__":
    unittest.main()
