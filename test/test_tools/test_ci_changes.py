"""Which `.github/` paths turn which Verification classes on (tools/ci_changes.py)."""

import sys
import unittest
from unittest import mock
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


class ToolsTheBoardBuildReaches(unittest.TestCase):
    def test_build_scripts_and_what_they_import_build_the_boards(self):
        for path in ("tools/gzip_fsdata.py", "tools/extract_version.py",
                     "tools/check_build_budgets.py", "tools/littlefs_builder.py"):
            self.assertEqual(classes(path), {"boards", "tools"}, path)

    def test_a_script_no_build_reaches_runs_only_the_tooling_tests(self):
        for path in ("tools/factory.py", "tools/factory_dryrun.py", "tools/bench_auto.py"):
            self.assertEqual(classes(path), {"tools"}, path)

    def test_unreadable_roots_fail_closed(self):
        import tempfile
        self.assertIsNone(ci_changes.build_reach(Path(tempfile.mkdtemp())))

    def test_a_new_import_is_followed(self):
        import tempfile
        root = Path(tempfile.mkdtemp())
        (root / "tools").mkdir()
        (root / ".github/workflows").mkdir(parents=True)
        (root / "platformio.ini").write_text("extra_scripts = pre:tools/a.py\n")
        (root / ".github/workflows/verification.yml").write_text("\n  artoo:\n  x\n  checks:\n")
        (root / "tools/a.py").write_text("import b\n")
        (root / "tools/b.py").write_text("run('c.py')\n")
        (root / "tools/c.py").write_text("")
        (root / "tools/d.py").write_text("")
        self.assertEqual(ci_changes.build_reach(root), {"tools/a.py", "tools/b.py", "tools/c.py"})


class Switches(unittest.TestCase):
    def run_main(self, paths, *argv):
        import io, contextlib, tempfile
        out, md = io.StringIO(), Path(tempfile.mkdtemp()) / "r.md"
        with mock.patch("sys.stdin", io.StringIO("\n".join(paths) + "\n")), contextlib.redirect_stdout(out):
            ci_changes.main([*argv, "--explain", str(md)])
        verdict = dict(line.split("=") for line in out.getvalue().split())
        return {k for k, v in verdict.items() if v == "true"}, md.read_text()

    def test_draft_holds_only_the_boards(self):
        on, md = self.run_main(["src/main.cpp"], "--draft")
        self.assertEqual(on, {"native", "analysis", "tools"})
        self.assertIn("draft", md)

    def test_covered_turns_classes_off_never_on(self):
        on, md = self.run_main(["data/index.html"], "--covered", "boards,native", "--covered-by", "#9")
        self.assertEqual(on, {"web", "tools"})
        self.assertIn("already passed on this exact tree by #9", md)

    def test_a_run_of_everything_says_why(self):
        _, md = self.run_main([".github/workflows/verification.yml"])
        self.assertTrue(md.startswith("**Full run:** `.github/workflows/verification.yml`"))


if __name__ == "__main__":
    unittest.main()
