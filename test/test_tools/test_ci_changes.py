"""Which `.github/` paths turn which Verification classes on (tools/ci_changes.py)."""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import ci_changes  # noqa: E402

ALL = set(ci_changes.CLASSES)


def classes(path):
    return set(ci_changes.classify(path)[0])


class GithubPathClasses(unittest.TestCase):
    def test_what_defines_the_jobs_runs_everything(self):
        self.assertEqual(classes(".github/workflows/verification.yml"), ALL)
        self.assertEqual(classes(".github/actions/setup/action.yml"), ALL)

    def test_another_workflow_runs_only_the_tooling_tests(self):
        # test_release_workflows.py reads release, auto-release and version-sync.
        for name in ("claude-review.yml", "release.yml", "auto-release.yml",
                     "version-sync.yml", "dependency-review.yml"):
            self.assertEqual(classes(f".github/workflows/{name}"), {"tools"}, name)

    def test_repository_configuration_runs_nothing(self):
        for path in (".github/dependabot.yml", ".github/labels.yml",
                     ".github/actionlint.yaml", ".github/zizmor.yml",
                     ".github/ISSUE_TEMPLATE/bug.yml"):
            self.assertEqual(classes(path), set(), path)

    def test_an_unnamed_path_still_fails_closed(self):
        self.assertEqual(classes("somewhere/new.txt"), ALL)
        self.assertEqual(classes(".github/scripts/decide.sh"), ALL)
        self.assertEqual(classes(".github/CODEOWNERS"), ALL)


if __name__ == "__main__":
    unittest.main()
