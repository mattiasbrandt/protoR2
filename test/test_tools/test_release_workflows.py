"""Pin the release workflows' loop safety and tier wiring (issue #285).

A merge to `main` now tags itself, and a deploy-key push DOES trigger
workflows. That makes a release loop a live possibility rather than a
theoretical one, and a self-sustaining loop here would be public: tags,
releases and notifications, on a repeat. The ticket asked for that safety to
be demonstrated rather than argued, so the guards are asserted here instead of
being left to a reading of the YAML.

The three properties that together close the loop:

1. `auto-release.yml` triggers on a push to `main` and on a completed
   Verification of `main` (the minor/major tag gate, #473), so the tag it
   pushes cannot re-enter it -- a tag is not a branch.
2. Its job skips any commit authored by github-actions[bot], which is both
   `version-sync.yml`'s version-JSON commit and `auto-release.yml`'s own
   CHANGELOG promotion. All three workflows must spell that bot identically,
   so the address is compared across the files rather than trusted.
3. `release.yml` triggers only on a tag (and a manual dry run, which never
   publishes) and pushes nothing back to `main`.

The tier wiring is asserted for the same reason: `build` is skipped for a
patch tag, and in GitHub Actions a skipped dependency skips its dependants
unless the dependant says otherwise. Losing that `if` would silently stop
publishing patch releases.
"""

import re
import unittest
from pathlib import Path

import yaml

ROOT = Path(__file__).parents[2]
WORKFLOWS = ROOT / ".github" / "workflows"

BOT_EMAIL = "41898282+github-actions[bot]@users.noreply.github.com"


def _load(name):
    return yaml.safe_load((WORKFLOWS / name).read_text())


def _triggers(workflow):
    """The `on:` block. YAML 1.1 reads a bare `on` as the boolean True, which
    is why this is not simply workflow["on"]."""
    return workflow.get("on", workflow.get(True))


class AutoReleaseTriggerTest(unittest.TestCase):
    def setUp(self):
        self.workflow = _load("auto-release.yml")
        self.triggers = _triggers(self.workflow)

    def test_triggers_on_main_and_its_verification(self):
        """A push to main, and a completed Verification of main: the run
        that may cut a minor or major tag (#473)."""
        self.assertEqual(sorted(self.triggers), ["push", "workflow_run"])
        self.assertEqual(self.triggers["push"]["branches"], ["main"])
        run = self.triggers["workflow_run"]
        self.assertEqual(run["workflows"], ["Verification"])
        self.assertEqual(run["types"], ["completed"])
        self.assertEqual(run["branches"], ["main"])
        guard = self.workflow["jobs"]["release"]["if"]
        for term in [
            "github.event.workflow_run.conclusion == 'success'",
            "github.event.workflow_run.head_branch == 'main'",
            "github.event.workflow_run.head_repository.full_name == github.repository",
        ]:
            with self.subTest(term=term):
                self.assertIn(term, guard)

    def test_does_not_trigger_on_a_tag(self):
        """The tag this workflow pushes must not re-enter it."""
        self.assertNotIn("tags", self.triggers["push"])

    def test_has_no_path_filter(self):
        """A docs-only merge must still run and decide "no release".

        Filtering it out would look equivalent, but the range is computed from
        the last release tag, and a skipped run is one that never reports.
        """
        self.assertNotIn("paths", self.triggers["push"])
        self.assertNotIn("paths-ignore", self.triggers["push"])

    def test_serialises_and_never_cancels(self):
        """The release decision serialises on its own group and is never
        cancelled."""
        release = self.workflow["jobs"]["release"]["concurrency"]
        self.assertEqual(release["group"], "auto-release-main")
        self.assertFalse(release["cancel-in-progress"])

    def test_the_job_skips_bot_authored_commits(self):
        job = self.workflow["jobs"]["release"]
        self.assertIn(BOT_EMAIL, job["if"])
        self.assertIn("head_commit.author.email", job["if"])
        self.assertIn("!=", job["if"])

    def test_promotion_and_tag_wait_for_the_gate(self):
        """Neither writes to main nor tags unless the Verification gate said go."""
        steps = {step.get("name"): step for step in self.workflow["jobs"]["release"]["steps"]}
        for name in ["📝 Promote the Unreleased CHANGELOG section", "🏷️ Tag the release"]:
            with self.subTest(step=name):
                self.assertIn("steps.gate.outputs.go == 'true'", steps[name]["if"])


class BotIdentityTest(unittest.TestCase):
    """Every guard must name the same bot, or one of them stops guarding."""

    def test_version_sync_and_auto_release_agree(self):
        auto = _load("auto-release.yml")["jobs"]["release"]["if"]
        sync = _load("version-sync.yml")["jobs"]["sync-version"]["if"]
        self.assertIn(BOT_EMAIL, auto)
        self.assertIn(BOT_EMAIL, sync)

    def test_verification_agrees(self):
        guard = _load("verification.yml")["jobs"]["verification"]["if"]
        self.assertIn(BOT_EMAIL, guard)

    def test_auto_release_commits_as_that_same_bot(self):
        """The commit it makes must be the commit its own guard skips."""
        text = (WORKFLOWS / "auto-release.yml").read_text()
        self.assertIn(f'git config user.email "{BOT_EMAIL}"', text)

    def test_release_plan_agrees(self):
        """The notes filter names the same bot as the workflow guards."""
        import sys
        sys.path.insert(0, str(ROOT / "tools"))
        import release_plan

        self.assertEqual(release_plan.VERSION_SYNC_BOT_EMAIL, BOT_EMAIL)


class ReleaseWorkflowTest(unittest.TestCase):
    def setUp(self):
        self.workflow = _load("release.yml")
        self.jobs = self.workflow["jobs"]

    def test_triggers_on_a_tag_or_a_dry_run(self):
        """A tag, or the manual dry run (#473); never a branch push."""
        triggers = _triggers(self.workflow)
        self.assertEqual(sorted(triggers), ["push", "workflow_dispatch"])
        self.assertIn("tags", triggers["push"])
        self.assertNotIn("branches", triggers["push"])

    def test_pushes_nothing(self):
        """Closing the loop: a release must not write back to main."""
        text = (WORKFLOWS / "release.yml").read_text()
        self.assertIsNone(re.search(r"^\s*git push", text, re.MULTILINE), text)

    def test_builds_run_for_a_full_release_only(self):
        self.assertEqual(self.jobs["build"]["needs"], "classify")
        self.assertIn("tier == 'full'", self.jobs["build"]["if"])

    def test_publish_survives_a_skipped_build(self):
        """A patch tag skips `build` and `stage`, and a skipped need skips its
        dependants by default -- so publish has to state the condition itself.
        Only a tag publishes: the dispatch is a dry run (#473)."""
        publish = self.jobs["publish"]
        self.assertEqual(publish["needs"], ["classify", "stage"])
        self.assertEqual(self.jobs["stage"]["needs"], "build")
        self.assertIn("always()", publish["if"])
        self.assertIn("github.event_name == 'push'", publish["if"])
        self.assertIn("needs.classify.outputs.tier == 'patch'", publish["if"])
        self.assertIn("needs.classify.result == 'success'", publish["if"])

    def test_publish_does_not_run_on_a_failed_build(self):
        """A failed full-tier build skips `stage`; that skip must not pass."""
        publish_if = self.jobs["publish"]["if"]
        self.assertNotIn("needs.stage.result == 'skipped'", publish_if)
        self.assertNotIn("needs.build.result", publish_if)
        self.assertIn("needs.stage.result == 'success'", publish_if)

    def test_each_tier_takes_its_own_notes_path(self):
        steps = {step.get("name"): step for step in self.jobs["publish"]["steps"]}
        curated = steps["📝 Extract CHANGELOG section for this tag"]
        generated = steps["📝 Generate notes for this patch tag"]
        self.assertIn("tier == 'full'", curated["if"])
        self.assertIn("tier == 'patch'", generated["if"])
        self.assertIn("extract_changelog_section.py", curated["run"])
        self.assertIn("release_plan.py notes", generated["run"])

    def test_images_and_checksums_are_full_tier_only(self):
        """Checksums are written in `stage`, which runs only after the
        full-tier builds; publish fetches the staged set for a full tier only."""
        steps = {step.get("name"): step for step in self.jobs["publish"]["steps"]}
        self.assertIn("tier == 'full'", steps["⬇️ Download the staged release assets"]["if"])
        stage_steps = {step.get("name"): step for step in self.jobs["stage"]["steps"]}
        self.assertIn("SHA256SUMS.txt", stage_steps["🔏 Generate SHA256 checksums"]["run"])

    def test_publish_checks_out_full_history(self):
        """Generated patch notes read a commit range; a shallow clone has none."""
        steps = self.jobs["publish"]["steps"]
        checkout = next(s for s in steps if str(s.get("uses", "")).startswith("actions/checkout"))
        self.assertEqual(checkout["with"]["fetch-depth"], 0)


class ChangelogJobGatesVerificationTest(unittest.TestCase):
    """The `changelog` job (#605) only protects main while the required
    `verification` gate needs it and fails on it; removing either passed
    every other suite (review F7)."""

    def setUp(self):
        self.jobs = _load("verification.yml")["jobs"]
        steps = self.jobs["verification"]["steps"]
        self.gate = next(step for step in steps if step.get("name", "").startswith("🚦 Gate"))

    def gate_exit(self, changelog, event):
        import os
        import subprocess
        env = dict(os.environ, CHANGES_RESULT="success", CHECKS_RESULT="success",
                   ARTOO_RESULT="success", FIREBEETLE2_RESULT="success", BOARDS="true",
                   CHANGELOG_RESULT=changelog, EVENT=event)
        return subprocess.run(["bash", "-e", "-c", self.gate["run"]], env=env,
                              capture_output=True, text=True).returncode

    def test_the_gate_needs_the_job(self):
        self.assertIn("changelog", self.jobs["verification"]["needs"])
        self.assertEqual(self.gate["env"]["CHANGELOG_RESULT"], "${{ needs.changelog.result }}")

    def test_the_gate_fails_a_skipped_or_failed_job_on_a_pull_request_only(self):
        self.assertEqual(self.gate_exit("success", "pull_request"), 0)
        for result in ("skipped", "failure", "cancelled"):
            with self.subTest(result=result):
                self.assertEqual(self.gate_exit(result, "pull_request"), 1)
        self.assertEqual(self.gate_exit("skipped", "push"), 0)
        self.assertEqual(self.gate_exit("failure", "push"), 1)

    def test_the_title_reaches_the_check_through_env(self):
        step = next(s for s in self.jobs["changelog"]["steps"] if "release_plan.py" in s.get("run", ""))
        self.assertEqual(step["env"]["TITLE"], "${{ github.event.pull_request.title }}")
        self.assertIn('--title="$TITLE"', step["run"])
        self.assertNotIn("${{", step["run"])


class ChangelogStepJudgesTheMergeTest(unittest.TestCase):
    """The `changelog` step's own shell, run in a scratch repository whose
    checkout is a merge commit shaped like `refs/pull/<n>/merge` (first parent
    the base branch, second the pull request's head), with the env GitHub
    gives it. What main receives is the merge, so `[Unreleased]` is read from
    it and the range is the pull request's commits over current main (#605
    review of PR #608, finding 1)."""

    def setUp(self):
        import tempfile
        self._tmp = tempfile.TemporaryDirectory()
        self.repo = Path(self._tmp.name)
        self.git("init", "-q", "-b", "main")
        self.step = next(s for s in _load("verification.yml")["jobs"]["changelog"]["steps"]
                         if "release_plan.py" in s.get("run", ""))

    def tearDown(self):
        self._tmp.cleanup()

    def git(self, *args):
        import subprocess
        return subprocess.check_output(
            ["git", "-c", "user.email=t@example.invalid", "-c", "user.name=t", *args],
            cwd=self.repo, text=True, stderr=subprocess.STDOUT).strip()

    def commit(self, subject, unreleased=None):
        if unreleased is not None:
            (self.repo / "CHANGELOG.md").write_text(
                f"# Changelog\n\n## [Unreleased]\n{unreleased}\n## [1.2.0] - 2026-09-06\n\n- old\n")
            self.git("add", "CHANGELOG.md")
        self.git("commit", "-q", "--allow-empty", "-m", subject)
        return self.git("rev-parse", "HEAD")

    def pull_merge(self, base, head):
        """Check out the merge GitHub builds for the pull request, detached."""
        self.git("checkout", "-q", "--detach", base)
        self.git("merge", "-q", "--no-ff", "-m", f"Merge {head} into {base}", head)

    def run_step(self, base_sha, head_sha, title):
        import os
        import subprocess
        (self.repo / "tools").symlink_to(ROOT / "tools")
        output = self.repo / "github_output"
        output.write_text("")
        env = dict(os.environ, BASE=base_sha, HEAD=head_sha, TITLE=title,
                   GITHUB_OUTPUT=str(output))
        return subprocess.run(["bash", "-e", "-c", self.step["run"]], cwd=self.repo, env=env,
                              capture_output=True, text=True)

    def test_head_non_empty_merge_empty_fails(self):
        # The branch was cut while [Unreleased] still held the last release's
        # words; main has since released and emptied it. The head reads
        # non-empty, but the merge main receives takes main's empty section.
        self.commit("docs(plan): words for the next release", unreleased="\n- A drive.\n")
        cut = self.git("rev-parse", "HEAD")
        self.git("checkout", "-q", "-b", "feature")
        head = self.commit("feat(drive): a new drive")
        self.git("checkout", "-q", "main")
        main = self.commit("chore(release): v1.3.0", unreleased="")
        self.assertNotEqual(cut, main)
        self.pull_merge(main, head)
        proc = self.run_step(main, head, "feat(drive): a new drive (#700)")
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn("[Unreleased]", proc.stdout + proc.stderr)

    def test_stale_base_with_already_released_feat_commits_passes_a_fix_only_pr(self):
        # base.sha predates a feat main has since released; the branch merged
        # that main in, then added a fix. Only the fix is this PR's.
        stale = self.commit("docs(plan): open the section", unreleased="")
        self.git("checkout", "-q", "-b", "feature")
        self.git("checkout", "-q", "main")
        self.commit("feat(web): a released feature")
        main = self.commit("chore(release): v1.3.0", unreleased="")
        self.git("checkout", "-q", "feature")
        self.git("merge", "-q", "--no-ff", "-m", "Merge branch 'main' into feature", "main")
        head = self.commit("fix(web): stop the thing")
        self.pull_merge(main, head)
        proc = self.run_step(stale, head, "fix(web): stop the thing (#701)")
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)

    def test_a_title_starting_with_a_dash_parses(self):
        self.commit("docs(plan): open the section", unreleased="")
        main = self.git("rev-parse", "HEAD")
        self.git("checkout", "-q", "-b", "feature")
        head = self.commit("fix(web): stop the thing")
        self.pull_merge(main, head)
        proc = self.run_step(main, head, "-x")
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)


if __name__ == "__main__":
    unittest.main()
