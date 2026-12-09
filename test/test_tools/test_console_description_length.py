"""Every registry help field must fit the Console help reader's buffer for it.

`help <op>` clamps a row's display name, description and executor into
`char displayName[N]`, `char description[N]` and `char executor[N]` in
consoleEmitHelpForOperation() (src/console/console_module.cpp) and answers
`<field>_truncated` past N - 1 bytes. #603 lengthened one description to 284
bytes and only the native suite noticed, which does not run per slice (#464),
so tools/check_console_catalog_drift.py - which the gate runs - checks all
three (#605 fix 8).

The first test is the one that matters: it checks the registry as shipped.
"""

import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "tools"))

import check_console_catalog_drift as check  # noqa: E402
import generate_console_catalog as gen  # noqa: E402


def entry(**fields):
    return {"name": "a.action.row", **fields}


class ShippedHelpFieldsFitTheHelpReader(unittest.TestCase):
    def test_every_registry_help_field_fits(self):
        sizes = check.help_buffer_sizes(check.HELP_READER_PATH.read_text(encoding="utf-8"))
        self.assertEqual({"display_name", "description", "executor"}, set(sizes))
        self.assertNotIn(None, sizes.values(), "a help reader buffer did not parse")
        errors = []
        check.check_help_field_lengths(gen.load_registry(gen.REGISTRY_PATH), sizes, errors)
        self.assertEqual([], errors)


class HelpFieldLengthCheck(unittest.TestCase):
    def lengths(self, size=16, **fields):
        errors = []
        sizes = {"display_name": size, "description": size, "executor": size}
        check.check_help_field_lengths([entry(**fields)], sizes, errors)
        return errors

    def test_a_field_filling_the_buffer_but_its_nul_passes(self):
        self.assertEqual([], self.lengths(display_name="x" * 15, description="x" * 15,
                                          executor="x" * 15))

    def test_one_byte_more_is_reported_by_row_and_field(self):
        for field, buffer in (("display_name", "displayName"), ("description", "description"),
                              ("executor", "executor")):
            with self.subTest(field=field):
                errors = self.lengths(**{field: "x" * 16})
                self.assertEqual(1, len(errors))
                self.assertIn("a.action.row", errors[0])
                self.assertIn(f"char {buffer}[16]", errors[0])

    def test_a_row_without_a_display_name_is_measured_by_its_name(self):
        # The generator writes the row's name when it has no display_name.
        self.assertEqual(1, len(self.lengths(size=12)))
        self.assertEqual([], self.lengths(size=13))

    def test_length_is_utf8_bytes_not_characters(self):
        # Five em dashes: five characters, fifteen bytes, plus one.
        self.assertEqual(1, len(self.lengths(description="—" * 5 + "x")))

    def test_length_is_the_escaped_field_the_reader_copies(self):
        # Eight pipes are sixteen bytes once escaped for the help file.
        self.assertEqual(1, len(self.lengths(description="|" * 8)))
        self.assertEqual(1, len(self.lengths(display_name="|" * 8)))


class BufferSizesAreReadFromTheSource(unittest.TestCase):
    SOURCE = ("char displayName[64] = {};\nchar description[256] = {};\n"
              "char executor[64] = {};\n")

    def test_each_declaration_gives_its_size(self):
        self.assertEqual({"display_name": 64, "description": 256, "executor": 64},
                         check.help_buffer_sizes(self.SOURCE))

    def test_a_missing_or_doubled_declaration_gives_none_for_that_field(self):
        sizes = check.help_buffer_sizes("char description[256];\nchar description[128];\n"
                                         "char executor[64];\n")
        self.assertEqual({"display_name": None, "description": None, "executor": 64}, sizes)


if __name__ == "__main__":
    unittest.main()
