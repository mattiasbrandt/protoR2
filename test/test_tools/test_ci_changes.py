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

    def test_the_claude_hooks_run_the_tooling_tests(self):
        # `make test-tools` runs tests/hooks/, which runs these hooks; the
        # rest of .claude/ stays inert (#605 review of PR #608, 6).
        for path in (".claude/hooks/pin_map_commit_guard.py", ".claude/settings.json"):
            self.assertEqual(classes(path), {"tools"}, path)
        self.assertEqual(classes(".claude/agents/code-reviewer.md"), set())

    def test_an_unnamed_path_still_fails_closed(self):
        self.assertEqual(classes("somewhere/new.txt"), ALL)
        self.assertEqual(classes(".github/scripts/decide.sh"), ALL)
        self.assertEqual(classes(".github/CODEOWNERS"), ALL)


class DomeFirmwareClasses(unittest.TestCase):
    def test_a_dome_change_builds_and_tests_the_dome(self):
        for path in ("astropixels/src/main.cpp", "astropixels/src/web/routes.cpp",
                     "astropixels/web/index.html", "astropixels/web/shared/dome_words.js"):
            self.assertEqual(classes(path), {"boards", "native", "tools"}, path)

    def test_the_dome_build_scripts_build_the_boards(self):
        for path in ("tools/embed_dome_pages.py", "tools/web_text_stage.py"):
            self.assertEqual(classes(path), {"boards", "tools"}, path)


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


class VerificationEditedJobByJob(unittest.TestCase):
    WF = ("name: V\non:\n  push:\njobs:\n  changes:\n    steps: [a]\n"
          "  artoo:\n    steps: [b]\n  checks:\n    steps: [c]\n")

    def edit(self, new):
        return ci_changes.workflow_edit(self.WF, new)

    def test_only_the_changes_job_runs_the_tooling_tests(self):
        classes_, why = self.edit(self.WF.replace("[a]", "[a2]"))
        self.assertEqual(classes_, ("tools",))
        self.assertIn("changes", why)

    def test_a_board_or_checks_job_runs_everything(self):
        self.assertEqual(self.edit(self.WF.replace("[b]", "[b2]"))[0], ci_changes.ALL)
        self.assertEqual(self.edit(self.WF.replace("[c]", "[c2]"))[0], ci_changes.ALL)

    def test_the_top_of_the_file_runs_everything(self):
        classes_, why = self.edit(self.WF.replace("  push:", "  pull_request:"))
        self.assertEqual(classes_, ci_changes.ALL)
        self.assertIn("top of the file", why)

    def test_a_new_job_runs_everything(self):
        self.assertEqual(self.edit(self.WF + "  web:\n    steps: [d]\n")[0], ci_changes.ALL)

    def test_no_base_copy_runs_everything(self):
        self.assertEqual(ci_changes.workflow_edit(None, self.WF)[0], ci_changes.ALL)
        self.assertEqual(classes(".github/workflows/verification.yml"), ALL)

    def test_the_real_file_splits_into_its_jobs(self):
        text = (Path(__file__).resolve().parents[2] / ".github/workflows/verification.yml").read_text()
        parts = ci_changes.workflow_parts(text)
        self.assertLessEqual({"changes", "artoo", "firebeetle2", "checks", "verification"}, set(parts))
        self.assertEqual("".join(parts.values()), text)


class NodePackages(unittest.TestCase):
    ROOT = Path(__file__).resolve().parents[2]

    def head(self):
        return {n: (self.ROOT / n).read_text() for n in ci_changes.PACKAGE_FILES}

    def bumped(self, fn):
        import json
        files = self.head()
        pkg, lock = json.loads(files["package.json"]), json.loads(files["package-lock.json"])
        fn(pkg, lock)
        return {"package.json": json.dumps(pkg), "package-lock.json": json.dumps(lock)}

    def test_a_bump_that_leaves_esbuild_alone_builds_no_board(self):
        def playwright(pkg, lock):
            pkg["devDependencies"]["playwright"] = "^0.0.1"
            lock["packages"]["node_modules/playwright"]["version"] = "0.0.1"
        classes_, why = ci_changes.packages_edit(self.bumped(playwright), self.ROOT)
        self.assertEqual(classes_, ("web", "tools"))
        self.assertIn("esbuild did not", why)

    def test_an_esbuild_bump_builds_the_boards(self):
        def esbuild(pkg, lock):
            pkg["devDependencies"]["esbuild"] = "0.0.1"
            lock["packages"]["node_modules/esbuild"]["version"] = "0.0.1"
        self.assertIn("boards", ci_changes.packages_edit(self.bumped(esbuild), self.ROOT)[0])

    def test_a_platform_package_alone_builds_the_boards(self):
        def platform(pkg, lock):
            lock["packages"]["node_modules/@esbuild/linux-x64"]["integrity"] = "sha512-other"
        self.assertIn("boards", ci_changes.packages_edit(self.bumped(platform), self.ROOT)[0])

    def test_a_nested_esbuild_builds_the_boards(self):
        def nested(pkg, lock):
            lock["packages"]["node_modules/some-tool/node_modules/esbuild"] = {"version": "0.1.0"}
        self.assertIn("boards", ci_changes.packages_edit(self.bumped(nested), self.ROOT)[0])

    def test_no_or_broken_base_builds_the_boards(self):
        self.assertIn("boards", ci_changes.packages_edit(None, self.ROOT)[0])
        broken = {"package.json": "{", "package-lock.json": "{}"}
        self.assertIn("boards", ci_changes.packages_edit(broken, self.ROOT)[0])
        self.assertIn("boards", classes("package-lock.json"))


class MergeCoverage(unittest.TestCase):
    """merge_coverage against GitHub's recorded answers for three real merges."""
    import json as _json
    FX = _json.loads((Path(__file__).resolve().parent / "fixtures/ci_changes_merges.json").read_text())
    REPO = "mattiasbrandt/protoR2"

    def api(self, drop=()):
        responses = self.FX["responses"]
        def answer(path, raw=False):
            if any(d in path for d in drop) or path not in responses:
                return None
            return self._json.dumps(responses[path])
        return answer

    def cover(self, merge, **kw):
        m = self.FX["merges"][merge]
        return ci_changes.merge_coverage(self.REPO, m["sha"], m["before"], self.api(**kw))

    def test_an_up_to_date_pr_holds_every_class_it_passed(self):
        for merge, pr in (("f8a0490d", "#524"), ("bd22be30", "#521")):
            classes_, by = self.cover(merge)
            self.assertEqual(classes_, set(ci_changes.CLASSES), merge)
            self.assertTrue(by.startswith(f"{pr}'s run"), by)

    def test_a_pr_behind_main_holds_nothing(self):
        # #525's head did not contain main's tip when it merged.
        self.assertIsNone(self.cover("fde81950"))

    def test_any_failed_lookup_holds_nothing(self):
        for drop in ("/pulls", "/git/commits/", "/runs?", "/compare/", "/jobs"):
            self.assertIsNone(self.cover("f8a0490d", drop=(drop,)), drop)
        m = self.FX["merges"]["f8a0490d"]
        self.assertIsNone(ci_changes.merge_coverage(self.REPO, m["sha"], "0" * 40, self.api()))

    def test_run_classes_needs_both_boards(self):
        jobs = {"jobs": [{"name": "artoo", "conclusion": "success"},
                         {"name": "firebeetle2", "conclusion": "failure"},
                         {"name": "checks", "conclusion": "success",
                          "steps": [{"name": "🧪 Native tests", "conclusion": "success"},
                                    {"name": "🌐 Web logic tests", "conclusion": "skipped"}]}]}
        self.assertEqual(ci_changes.run_classes(jobs), {"native"})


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
