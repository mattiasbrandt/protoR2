"""The Dome Controller's task list must name every task the dome creates (#640).

GET /api/health/detail reports the free stack of each task in
`kDomeTaskNames[]` (astropixels/src/health/tasks.cpp), and the stacks signal
judges the least of them. A task missing from the list is never read, so its
stack could run low with the signal green: the same silent gap the body's
profiler list had (#250, test_profiler_task_list.py). So every xTaskCreate* in
astropixels/src/ must have a row, and every row must name a task something
creates.
"""

import re
import unittest
from pathlib import Path

from task_create_sites import (
    DOME_EXTERNALLY_CREATED,
    created_dome_task_sites,
    created_task_names,
)


REPO_ROOT = Path(__file__).resolve().parents[2]
TASKS_CPP = REPO_ROOT / "astropixels" / "src" / "health" / "tasks.cpp"
TASKS_H = REPO_ROOT / "astropixels" / "src" / "health" / "tasks.h"

LIST_RE = re.compile(r"kDomeTaskNames\s*\[\s*kDomeTaskCount\s*\]\s*=\s*\{(.*?)\};", re.DOTALL)
ROW_NAME_RE = re.compile(r"\{\s*\"([^\"]+)\"\s*,")
COUNT_RE = re.compile(r"constexpr\s+size_t\s+kDomeTaskCount\s*=\s*(\d+)\s*;")


def listed_dome_task_names() -> list:
    block = LIST_RE.search(TASKS_CPP.read_text(encoding="utf-8"))
    assert block, "kDomeTaskNames[kDomeTaskCount] not found in astropixels/src/health/tasks.cpp"
    return ROW_NAME_RE.findall(block.group(1))


class DomeTaskListTest(unittest.TestCase):
    def test_every_task_the_dome_creates_is_listed(self):
        created = created_dome_task_sites()
        listed = set(listed_dome_task_names())
        missing = sorted(set(created) - listed)
        self.assertEqual(
            missing,
            [],
            f"astropixels/src/ creates {missing} ({[created[n] for n in missing]}) but "
            "kDomeTaskNames[] does not list them, so their free stack is never read. "
            "Add a row and raise kDomeTaskCount.",
        )

    def test_every_listed_task_is_created(self):
        created = set(created_dome_task_sites()) | DOME_EXTERNALLY_CREATED
        phantom = sorted(set(listed_dome_task_names()) - created)
        self.assertEqual(phantom, [], f"kDomeTaskNames[] lists {phantom}, which nothing creates")

    def test_each_task_is_listed_once(self):
        names = listed_dome_task_names()
        self.assertEqual(len(names), len(set(names)), f"a task is listed twice: {names}")

    def test_the_count_matches_the_list(self):
        declared = COUNT_RE.findall(TASKS_H.read_text(encoding="utf-8"))
        self.assertEqual(len(declared), 1, "kDomeTaskCount must be declared once in tasks.h")
        self.assertEqual(int(declared[0]), len(listed_dome_task_names()))

    def test_the_scan_reaches_the_dome_tree(self):
        """Guard the guard: a scan that found nothing would pass the checks above."""
        self.assertEqual(
            sorted(created_dome_task_sites()),
            ["ArduinoOTA", "DomeLink", "DomeNet", "WebEvents"],
            "the dome's xTaskCreate scan changed; if a task was added or moved, "
            "update this expectation deliberately",
        )

    def test_the_dome_tasks_stay_out_of_the_body_inventory(self):
        """The body's profiler and recipe checks scan src/ only."""
        self.assertNotIn("DomeNet", created_task_names())
        self.assertNotIn("DomeLink", created_task_names())


if __name__ == "__main__":
    unittest.main()
