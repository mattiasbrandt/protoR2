"""The factory's deterministic gates and guards (tools/factory.py)."""

import io
import json
import os
import sys
import tempfile
import unittest
from unittest import mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import factory as f  # noqa: E402

OP = "mattiasbrandt"
REPO = {"full_name": "o/r"}


def c(user, body, at, id_=1, assoc=None):
    if assoc is None:
        assoc = "OWNER" if user == OP else "NONE"
    return {"user": {"login": user}, "body": body, "created_at": at,
            "id": id_, "html_url": f"https://x/{id_}", "author_association": assoc}


def pr(ref="fix/x", repo=REPO):
    return {"head": {"ref": ref, "repo": repo}, "base": {"repo": REPO}}


REVIEW = c(f.BOT, f"{f.REVIEW_MARK}\n1. a\n2. b", "2026-11-30T10:00:00Z", 7)


class Rework(unittest.TestCase):
    def test_proceeds_on_a_reviewed_pr(self):
        d = f.decide_rework(pr(), [REVIEW])
        self.assertTrue(d["proceed"])
        self.assertEqual((d["run"], d["review_id"], d["skip"]), (1, 7, []))

    def test_refuses_an_epic_branch(self):
        d = f.decide_rework(pr("epic/foo"), [REVIEW])
        self.assertFalse(d["proceed"])
        self.assertIn("epic/", d["reason"])

    def test_refuses_a_fork(self):
        self.assertFalse(f.decide_rework(pr(repo={"full_name": "x/r"}), [REVIEW])["proceed"])
        self.assertFalse(f.decide_rework(pr(repo=None), [REVIEW])["proceed"])

    def test_refuses_without_a_review(self):
        mine = [c(OP, "looks fine", "2026-11-30T09:00:00Z"),
                c(f.BOT, f"{f.REWORK_MARK} done", "2026-11-30T09:30:00Z"),
                c(f.BOT, "@claude review", "2026-11-30T09:31:00Z")]
        d = f.decide_rework(pr(), mine)
        self.assertFalse(d["proceed"])
        self.assertIn("no Claude review", d["reason"])

    def test_an_unmarked_older_review_counts(self):
        self.assertTrue(f.decide_rework(pr(), [c(f.BOT, "## Review\n1. x", "2026-11-29T00:00:00Z")])["proceed"])
        # After the marker shipped, an unmarked comment is not a review.
        self.assertFalse(f.decide_rework(pr(), [c(f.BOT, "## Review\n1. x", "2026-12-02T00:00:00Z")])["proceed"])

    def test_third_run_is_refused(self):
        runs = [c(f.BOT, f"{f.REWORK_MARK} run", f"2026-11-30T1{i}:00:00Z") for i in (1, 2)]
        self.assertTrue(f.decide_rework(pr(), [runs[0], {**REVIEW, "created_at": "2026-11-30T11:30:00Z"}])["proceed"])
        d = f.decide_rework(pr(), [REVIEW, *runs])
        self.assertFalse(d["proceed"])
        self.assertIn("cap is 2", d["reason"])
        self.assertTrue(d["handoff"])

    def test_a_run_that_died_before_its_summary_still_counts(self):
        gate = "github-actions[bot]"
        tries = [c(gate, f"{f.ATTEMPT_MARK} run {i}", f"2026-11-30T1{i}:00:00Z") for i in (1, 2)]
        self.assertTrue(f.decide_rework(pr(), [tries[0], {**REVIEW, "created_at": "2026-11-30T11:30:00Z"}])["proceed"])
        self.assertFalse(f.decide_rework(pr(), [REVIEW, *tries])["proceed"])
        # Attempt and summary of one run are one run, not two.
        one = [tries[0], c(f.BOT, f"{f.REWORK_MARK} done", "2026-11-30T11:30:00Z"),
               c(f.BOT, f"{f.REVIEW_MARK}\n1. y", "2026-11-30T11:40:00Z", 8)]
        self.assertEqual(f.decide_rework(pr(), [REVIEW, *one])["run"], 2)

    def test_a_quoted_marker_is_not_a_marker(self):
        quoting = [c(f.BOT, f"{f.REVIEW_MARK}\n1. `{f.REWORK_MARK}` is matched loosely",
                     f"2026-11-30T1{i}:00:00Z", i) for i in (1, 2)]
        d = f.decide_rework(pr(), quoting)
        self.assertTrue(d["proceed"])
        self.assertEqual(d["run"], 1)
        summary = c(f.BOT, f"{f.REWORK_MARK}\nquoting `{f.REVIEW_MARK}`", "2026-11-30T13:00:00Z", 9)
        self.assertFalse(f.is_review(summary))

    def test_refuses_when_no_review_since_the_last_run(self):
        run1 = c("github-actions[bot]", f"{f.ATTEMPT_MARK} run 1", "2026-11-30T11:00:00Z")
        d = f.decide_rework(pr(), [REVIEW, run1])
        self.assertFalse(d["proceed"])
        self.assertIn("no review since", d["reason"])
        fresh = c(f.BOT, f"{f.REVIEW_MARK}\n1. x", "2026-11-30T12:00:00Z", 8)
        self.assertEqual(f.decide_rework(pr(), [REVIEW, run1, fresh])["review_id"], 8)

    def test_refusals_do_not_count_as_runs(self):
        refused = c("github-actions[bot]", f"{f.REFUSED_MARK} no", "2026-11-30T11:00:00Z")
        self.assertEqual(f.decide_rework(pr(), [REVIEW, refused, refused])["run"], 1)

    def test_skip_takes_operator_strikes_after_the_latest_review_only(self):
        comments = [
            c(OP, "skip 9", "2026-11-30T09:00:00Z"),            # before the review
            REVIEW,
            c(OP, "Skip 2, 3", "2026-11-30T10:05:00Z"),
            c("stranger", "skip 1", "2026-11-30T10:06:00Z"),   # not an operator
            c(OP, "ok\nskip 5\n", "2026-11-30T10:07:00Z"),
            c(OP, "don't skip 4", "2026-11-30T10:08:00Z"),     # not at line start
            c(OP, "skip 7\n\n10 minutes later", "2026-11-30T10:09:00Z"),  # one line only
            c(OP, "Skip: #8, findings 9-10", "2026-11-30T10:10:00Z"),
            c(OP, "skip findings 12", "2026-11-30T10:11:00Z"),
        ]
        self.assertEqual(f.decide_rework(pr(), comments)["skip"], [2, 3, 5, 7, 8, 12])


class ReviewMarker(unittest.TestCase):
    SHA = "a" * 40

    def test_reads_sha_and_findings(self):
        r = c(f.BOT, f"<!-- factory:review sha={self.SHA} findings=3 -->\n1. x", "2026-12-01T00:00:00Z")
        self.assertEqual(f.review_meta(r), (self.SHA, 3))
        self.assertTrue(f.is_review(r))
        self.assertEqual(f.review_meta(c(f.BOT, "<!-- factory:review -->\n", "t")), (None, None))

    def test_a_review_with_nothing_found_is_not_reworked(self):
        r = c(f.BOT, f"<!-- factory:review sha={self.SHA} findings=0 -->\nnone", "2026-12-01T00:00:00Z")
        d = f.decide_rework(pr(), [r])
        self.assertFalse(d["proceed"])
        self.assertIn("found nothing", d["reason"])
        self.assertNotIn("handoff", d)

    def test_unreviewed_note(self):
        commits = ["1" * 40, self.SHA, "2" * 40, "3" * 40]
        self.assertEqual(f.unreviewed(self.SHA, commits), "2 commits since the latest Claude review.")
        self.assertEqual(f.unreviewed(self.SHA[:7], commits[:3]), "1 commit since the latest Claude review.")
        self.assertIsNone(f.unreviewed(self.SHA, commits[:2]))
        self.assertIsNone(f.unreviewed(None, commits))
        self.assertIn("no longer on this branch", f.unreviewed("b" * 40, commits))


class AfterReview(unittest.TestCase):
    SHA = "a" * 40

    def review(self, findings, fix=None):
        tail = f" fix={fix}" if fix is not None else ""
        return c(f.BOT, f"<!-- factory:review sha={self.SHA} findings={findings}{tail} -->\n1. x",
                 "2026-12-01T01:00:00Z", 11)

    def test_fix_findings_start_rework(self):
        self.assertEqual(f.after_review(pr(), self.review(2, 1)), "rework")
        self.assertEqual(f.after_review(pr(), self.review(2)), "rework")  # count not given

    def test_only_decisions_go_to_the_operator(self):
        self.assertEqual(f.after_review(pr(), self.review(2, 0)), "human")
        d = f.decide_rework(pr(), [self.review(2, 0)])
        self.assertFalse(d["proceed"])
        self.assertTrue(d["handoff"])

    def test_nothing_found_or_untouchable_stops(self):
        self.assertEqual(f.after_review(pr(), self.review(0, 0)), "done")
        self.assertEqual(f.after_review(pr(), None), "done")
        self.assertEqual(f.after_review(pr("epic/x"), self.review(2, 2)), "done")
        self.assertEqual(f.after_review(pr(repo={"full_name": "x/r"}), self.review(2, 2)), "done")

    def test_rework_output_is_checked(self):
        self.assertEqual(f.check_rework_output('{"left": [2], "pushed": true}')["left"], [2])
        for bad in ("", "[]", '{"left": "2", "pushed": true}', '{"left": [], "pushed": "yes"}',
                    '{"left": ["2"], "pushed": false}'):
            with self.assertRaises(ValueError, msg=bad):
                f.check_rework_output(bad)


class TriageToAgent(unittest.TestCase):
    OUT = {"label": "ready-for-agent", "comment": "x", "touches_firmware": False, "needs_hardware": False}
    BODY = "Goal\n\n- [ ] it works\n"

    def test_granted_only_when_every_condition_holds(self):
        self.assertEqual(f.triage_verdict(self.OUT, True, self.BODY), ("ready-for-agent", ""))

    def test_each_missing_condition_downgrades_to_human(self):
        cases = [
            (self.OUT, False, self.BODY, "without write access"),
            ({**self.OUT, "touches_firmware": True}, True, self.BODY, "firmware"),
            ({**self.OUT, "needs_hardware": None}, True, self.BODY, "hardware"),
            (self.OUT, True, "no criteria here", "acceptance criteria"),
        ]
        for out, writer, body, why in cases:
            label, note = f.triage_verdict(out, writer, body)
            self.assertEqual(label, "ready-for-human", why)
            self.assertIn(why, note)

    def test_the_flags_survive_the_output_check(self):
        # Dry run on #528: the model said no firmware, no hardware, and the
        # check dropped both, so the verdict became ready-for-human.
        out = f.check_triage_output(json.dumps(self.OUT))
        self.assertEqual(f.triage_verdict(out, True, self.BODY), ("ready-for-agent", ""))
        out = f.check_triage_output(json.dumps({**self.OUT, "touches_firmware": "no"}))
        self.assertEqual(f.triage_verdict(out, True, self.BODY)[0], "ready-for-human")

    def test_other_labels_pass_through(self):
        self.assertEqual(f.triage_verdict({**self.OUT, "label": "needs-info"}, False, ""), ("needs-info", ""))

    def test_built_locally_is_never_sent_to_the_implementer(self):
        # `triage` added while `built-locally` is still on: decide_implement
        # would refuse it, so "Sent to the cloud implementer" would be false.
        label, note = f.triage_verdict(self.OUT, True, self.BODY, ["built-locally"])
        self.assertEqual(label, "ready-for-human")
        self.assertIn("remove `built-locally`", note)
        self.assertEqual(f.triage_verdict({**self.OUT, "label": "needs-info"}, True, self.BODY,
                                          ["built-locally"]), ("needs-info", ""))


class Implement(unittest.TestCase):
    def issue(self, labels=("ready-for-agent",), assoc="OWNER", parent=None, state="open"):
        return {"number": 42, "title": "Add a thing: with (parens)!", "state": state,
                "labels": [{"name": n} for n in labels], "author_association": assoc, "parent": parent}

    def test_proceeds_and_names_the_branch(self):
        d = f.decide_implement(self.issue(), [], [])
        self.assertTrue(d["proceed"])
        self.assertEqual(d["branch"], "agent/42-add-a-thing-with-parens")
        self.assertEqual(d["attempt"], 1)

    def test_refusals(self):
        for issue, prs, why in (
                (self.issue(parent=175), [], "sub-issue"),
                (self.issue(labels=()), [], "ready-for-agent"),
                (self.issue(assoc="NONE"), [], "write access"),
                (self.issue(state="closed"), [], "open issue"),
                (self.issue(), ["#9"], "already open")):
            d = f.decide_implement(issue, [], prs)
            self.assertFalse(d["proceed"], why)
            self.assertIn(why, d["reason"])

    def test_a_failure_issue_needs_no_label_or_writer(self):
        self.assertTrue(f.decide_implement(self.issue(labels=("factory-failure",), assoc="NONE"), [], [])["proceed"])

    def test_third_attempt_hands_off(self):
        tries = [c("github-actions[bot]", f"{f.IMPLEMENT_MARK} n", "t") for _ in range(2)]
        d = f.decide_implement(self.issue(), tries, [])
        self.assertFalse(d["proceed"])
        self.assertTrue(d["handoff"])

    def test_built_locally_is_refused_whatever_else_it_carries(self):
        for labels in (("built-locally", "ready-for-agent"), ("built-locally", "factory-failure")):
            d = f.decide_implement(self.issue(labels=labels), [], [])
            self.assertFalse(d["proceed"], labels)
            self.assertIn("built-locally", d["reason"])
            self.assertNotIn("handoff", d, "a built-locally refusal is silent")

    def test_without_built_locally_implement_is_unchanged(self):
        for labels in (("ready-for-agent", "in-progress"), ("factory-failure",)):
            self.assertTrue(f.decide_implement(self.issue(labels=labels), [], [])["proceed"], labels)

    def test_firmware_paths(self):
        self.assertEqual(f.firmware_touched(["src/a.cpp", "platformio.ini", "tools/x.py",
                                             "test/test_native/t.cpp", "docs/a.md"]),
                         ["src/a.cpp", "platformio.ini", "test/test_native/t.cpp"])

    def test_fixes_never_chain(self):
        self.assertTrue(f.should_dispatch_fix({"name": "Claude Review"}))
        self.assertFalse(f.should_dispatch_fix({"name": "Claude Implement"}))


class Triage(unittest.TestCase):
    def issue(self, user="someone", parent=None):
        return {"user": {"login": user}, "parent": parent}

    def test_runs_on_an_outsiders_issue(self):
        self.assertTrue(f.decide_triage(self.issue(), OP, "opened", [])[0])

    def test_skips_operator_subissue_triaged_and_prs(self):
        self.assertTrue(f.decide_triage(self.issue(OP), OP, "opened", [])[0])  # operator's too now
        self.assertFalse(f.decide_triage(self.issue("dependabot[bot]"), OP, "opened", [])[0])
        self.assertFalse(f.decide_triage(self.issue(parent=175), OP, "opened", [])[0])
        done = [c("github-actions[bot]", f"{f.TRIAGE_MARK} x", "t")]
        self.assertFalse(f.decide_triage(self.issue(), OP, "opened", done)[0])
        self.assertFalse(f.decide_triage({**self.issue(), "pull_request": {}}, OP, "opened", [])[0])

    def test_the_triage_label_always_runs(self):
        done = [c("github-actions[bot]", f"{f.TRIAGE_MARK} x", "t")]
        self.assertTrue(f.decide_triage(self.issue(OP, 175), OP, "labeled", done)[0])

    def test_built_locally_skips_on_opened_and_runs_on_the_triage_label(self):
        local = {**self.issue(OP), "labels": [{"name": "built-locally"}]}
        self.assertEqual(f.decide_triage(local, OP, "opened", []), (False, "labelled built-locally"))
        self.assertEqual(f.decide_triage(local, OP, "labeled", []), (True, ""))

    def test_without_built_locally_triage_is_unchanged(self):
        other = {**self.issue(OP), "labels": [{"name": "ready-for-agent"}]}
        self.assertEqual(f.decide_triage(other, OP, "opened", []), (True, ""))

    def test_output_label_is_allowlisted(self):
        ok = f.check_triage_output(json.dumps({"label": "needs-info", "comment": "why"}))
        self.assertEqual(ok["label"], "needs-info")
        self.assertEqual(f.check_triage_output('{"label": "wontfix", "comment": "cc @x"}')["comment"],
                         "cc @\u200bx")
        for bad in ('{"label": "maybe", "comment": "x"}',
                    '{"label": "needs-info", "comment": "  "}', "", "not json", "[1]",
                    '{"label": "needs-info", "comment": 5}',
                    json.dumps({"label": "needs-info", "comment": "x" * 2001}),
                    json.dumps({"label": "needs-info", "comment": "token ghs_abcdefghijklmnop"})):
            with self.assertRaises(ValueError, msg=bad):
                f.check_triage_output(bad)


class Retro(unittest.TestCase):
    SINCE = "2026-11-30T06:00:00Z"
    PR = {"number": 9}

    def test_instruction_paths_only(self):
        self.assertEqual(f.retro_paths_ok(["AGENTS.md", ".claude/skills/a/SKILL.md",
                                           ".claude/agents/code-reviewer.md"]), [])
        self.assertEqual(f.retro_paths_ok(["AGENTS.md.bak", "src/main.cpp", ".claude/settings.json"]),
                         ["AGENTS.md.bak", "src/main.cpp", ".claude/settings.json"])

    def test_opened_pr_is_checked(self):
        new = "2026-11-30T06:05:00Z"
        self.assertEqual(f.check_retro({"outcome": "opened"}, self.PR, ["AGENTS.md"], self.SINCE, new), [])
        self.assertTrue(f.check_retro({"outcome": "opened"}, None, [], self.SINCE, None))
        self.assertTrue(f.check_retro({"outcome": "updated"}, self.PR, ["AGENTS.md"], self.SINCE,
                                      "2026-11-20T00:00:00Z"))
        self.assertTrue(f.check_retro({"outcome": "opened"}, self.PR, ["Makefile"], self.SINCE, new))

    def test_the_open_pr_is_checked_whatever_the_model_says(self):
        new = "2026-11-30T06:05:00Z"
        self.assertTrue(f.check_retro({"outcome": "nothing", "reason": "x"}, self.PR, ["src/main.cpp"],
                                      self.SINCE, "2026-11-20T00:00:00Z"))
        self.assertTrue(f.check_retro({"outcome": "nothing", "reason": "x"}, self.PR, ["AGENTS.md"],
                                      self.SINCE, new))
        self.assertEqual(f.check_retro({"outcome": "nothing", "reason": "x"}, self.PR, ["AGENTS.md"],
                                       self.SINCE, "2026-11-20T00:00:00Z"), [])

    def test_nothing_needs_a_reason(self):
        self.assertEqual(f.check_retro({"outcome": "nothing", "reason": "no repeats"}, None, [], self.SINCE, None), [])
        self.assertTrue(f.check_retro({"outcome": "nothing"}, None, [], self.SINCE, None))
        self.assertTrue(f.check_retro({"outcome": "merged"}, None, [], self.SINCE, None))


class PinnedTools(unittest.TestCase):
    def test_reads_the_pins_verification_uses(self):
        text = (Path(__file__).resolve().parents[2] / ".github/workflows/verification.yml").read_text()
        self.assertEqual(set(f.pinned_tools(text)), set(f.PINNED_TOOLS))

    def test_behind_only_past_the_cooldown(self):
        pins = {"ZIZMOR_VERSION": "1.31.1", "ACTIONLINT_VERSION": "1.7.12"}
        now = "2026-11-30T00:00:00Z"
        latest = {"ZIZMOR_VERSION": ("v1.33.1", "2026-11-22T00:00:00Z"),
                  "ACTIONLINT_VERSION": ("v1.7.12", "2026-03-30T00:00:00Z")}
        out = f.tools_behind(pins, latest, now)
        self.assertEqual(len(out), 1)
        self.assertIn("pinned 1.31.1, latest 1.33.1", out[0])
        fresh = {"ZIZMOR_VERSION": ("v1.33.1", "2026-11-28T00:00:00Z")}
        self.assertEqual(f.tools_behind(pins, fresh, now), [])
        # 1.10 is newer than 1.9: compared as numbers, not text.
        self.assertTrue(f.tools_behind({"ZIZMOR_VERSION": "1.9.0"},
                                       {"ZIZMOR_VERSION": ("v1.10.0", "2026-01-01T00:00:00Z")}, now))


class Guard(unittest.TestCase):
    def test_review_guard_requires_completed_review(self):
        since = "2026-12-06T14:33:56Z"
        # The known #555 failure posted a blocker and passed the old guard.
        for header, expected in (
                ("findings=1 fix=0", 1),
                ("findings=1 fix=0 complete=0", 1),
                ("findings=1 fix=0 complete=1", 0)):
            review = c(f.BOT, f"<!-- factory:review sha=abcdef0 {header} -->\n"
                       "1. [decide] Review result.", "2026-12-06T14:34:27Z")
            with self.subTest(header=header), \
                    mock.patch.object(f, "comments_of", return_value=[review]), \
                    mock.patch.object(sys, "stdout", io.StringIO()):
                self.assertEqual(f.main(["--repo", "o/r", "guard", "--number", "555",
                                         "--since", since, "--mark", f.REVIEW_MARK,
                                         "--require-findings", "--what", "completed review"]), expected)

    def test_unfinished_body_cannot_claim_completion(self):
        review = c(f.BOT, "<!-- factory:review sha=abcdef0 findings=1 fix=0 complete=1 -->\n"
                   "Review not finished. This is not a clean review.\n"
                   "1. [decide] Whole PR: no review was completed.", "2026-12-06T14:34:27Z")
        self.assertFalse(f.review_complete(review))

    def test_counts_marked_comments_since_start(self):
        since = "2026-11-30T10:00:00Z"
        cs = [c(f.BOT, f"{f.REVIEW_MARK} old", "2026-11-30T09:00:00Z"),
              c(f.BOT, "@claude review", "2026-11-30T10:01:00Z"),
              c(f.BOT, f"{f.REWORK_MARK} done", "2026-11-30T10:02:00Z"),
              c(f.BOT, f"quoting {f.REWORK_MARK}", "2026-11-30T10:03:00Z")]
        self.assertEqual(f.marked_since(cs, f.BOT, f.REVIEW_MARK, since), 0)
        self.assertEqual(f.marked_since(cs, f.BOT, f.REWORK_MARK, since), 1)
        self.assertEqual(f.marked_since(cs, f.BOT, "", since), 3)


class ReviewStop(unittest.TestCase):
    SINCE = "2026-12-05T22:03:41Z"

    def run_hook(self, comments=(), active=False):
        with mock.patch.object(sys, "stdin", io.StringIO(json.dumps({"stop_hook_active": active}))), \
                mock.patch.object(sys, "stdout", io.StringIO()) as out, \
                mock.patch.object(f, "comments_of", return_value=comments) as read:
            rc = f.main(["--repo", "o/r", "review-stop", "--number", "548", "--since", self.SINCE])
        self.assertEqual(rc, 0)
        return json.loads(out.getvalue()), read

    def test_silent_review_gets_one_chance_to_post(self):
        decision, read = self.run_hook()
        self.assertEqual(decision["decision"], "block")
        self.assertIn("gh pr comment 548", decision["reason"])
        read.assert_called_once_with("o/r", 548)
        decision, read = self.run_hook(active=True)
        self.assertNotIn("decision", decision)
        read.assert_not_called()

    def test_completed_review_can_stop(self):
        review = c(f.BOT, "<!-- factory:review sha=abcdef0 findings=0 fix=0 complete=1 -->\nNo findings.",
                   "2026-12-05T22:04:00Z")
        decision, _ = self.run_hook([review])
        self.assertNotIn("decision", decision)

    def test_unfinished_review_gets_completion_reminder(self):
        review = c(f.BOT, "<!-- factory:review sha=abcdef0 findings=1 fix=0 complete=0 -->\n"
                   "Review not finished.\n1. [decide] Reviewer still running.",
                   "2026-12-05T22:04:00Z")
        decision, _ = self.run_hook([review])
        self.assertEqual(decision["decision"], "block")

    def test_only_a_fresh_bot_review_with_findings_counts(self):
        for review in (
                c(f.BOT, "<!-- factory:review findings=0 -->", "2026-12-05T22:03:00Z"),
                c(OP, "<!-- factory:review findings=0 -->", "2026-12-05T22:04:00Z"),
                c(f.BOT, "<!-- factory:review -->", "2026-12-05T22:04:00Z")):
            with self.subTest(review=review):
                decision, _ = self.run_hook([review])
                self.assertEqual(decision["decision"], "block")

    def test_each_firing_is_traced_for_the_guard(self):
        # #552: the action hides the session; the trace shows the hook ran.
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "review-stop.log")
            with mock.patch.dict(os.environ, {"FACTORY_REVIEW_TRACE": path}):
                self.run_hook()
                self.run_hook(active=True)
            with open(path, encoding="utf-8") as fh:
                lines = fh.read().splitlines()
        self.assertEqual(len(lines), 4)
        self.assertIn("stop_hook_active=False outcome=entered", lines[0])
        self.assertIn("stop_hook_active=False outcome=block", lines[1])
        self.assertIn("stop_hook_active=True outcome=entered", lines[2])
        self.assertIn("stop_hook_active=True outcome=allow", lines[3])

    def test_a_hung_lookup_still_leaves_the_entry_line(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "review-stop.log")
            with mock.patch.dict(os.environ, {"FACTORY_REVIEW_TRACE": path}), \
                    mock.patch.object(sys, "stdin", io.StringIO('{"stop_hook_active": false}')), \
                    mock.patch.object(f, "comments_of", side_effect=KeyboardInterrupt):
                with self.assertRaises(KeyboardInterrupt):
                    f.main(["--repo", "o/r", "review-stop", "--number", "548", "--since", self.SINCE])
            with open(path, encoding="utf-8") as fh:
                self.assertIn("outcome=entered", fh.read())

    def test_github_failure_is_reported_to_the_continuation(self):
        # Exercise the real gh() failure path, which raises SystemExit.
        with mock.patch.object(sys, "stdin", io.StringIO('{"stop_hook_active": false}')), \
                mock.patch.object(sys, "stdout", io.StringIO()) as out, \
                mock.patch.object(sys, "stderr", io.StringIO()) as err, \
                mock.patch.object(f.subprocess, "run", return_value=mock.Mock(
                    returncode=1, stdout="", stderr="network failure")):
            self.assertEqual(f.main(["--repo", "o/r", "review-stop", "--number", "548",
                                     "--since", self.SINCE]), 0)
        decision = json.loads(out.getvalue())
        self.assertEqual(decision["decision"], "block")
        self.assertIn("GitHub", decision["reason"])
        self.assertIn("network failure", err.getvalue())


if __name__ == "__main__":
    unittest.main()


class DryRunCommand(unittest.TestCase):
    """The claude command a dry run builds (never run here)."""

    def test_default_setting_sources_exclude_user_scope(self):
        import factory_dryrun as d
        cmd = d.build_claude_cmd("p", [], ["--strict-mcp-config"])
        i = cmd.index("--setting-sources")
        self.assertEqual(cmd[i + 1], "project,local")
        self.assertEqual(cmd.count("--setting-sources"), 1)

    def test_workflow_setting_sources_win(self):
        import factory_dryrun as d
        for args in (["--setting-sources", "project"], ["--setting-sources=project"]):
            cmd = d.build_claude_cmd("p", [], args)
            self.assertNotIn("project,local", cmd)
            self.assertEqual(sum(x.startswith("--setting-sources") for x in cmd), 1)


class DryRunCapture(unittest.TestCase):
    """tools/factory_dryrun.py's shims: no write may reach GitHub."""

    def run_shim(self, *argv):
        import os, subprocess, tempfile
        import factory_dryrun as d
        from unittest import mock
        out = Path(tempfile.mkdtemp())
        with mock.patch.dict(os.environ, {"GH_REPO": "o/r"}):  # no gh call in tests
            env = d.shim_env(out)
        env["FACTORY_REAL_GH"] = env["FACTORY_REAL_GIT"] = "/bin/echo"  # a "real" call prints
        r = subprocess.run([str(out / "bin" / argv[0]), *argv[1:]], env=env,
                           capture_output=True, text=True, stdin=subprocess.DEVNULL)
        return r.stdout, (out / "posted.txt").read_text()

    def assert_captured(self, *argv):
        stdout, posted = self.run_shim(*argv)
        self.assertIn("===", posted, argv)
        self.assertNotIn(" ".join(argv[1:]), stdout, argv)  # never reached the real tool

    def assert_passed(self, *argv):
        stdout, posted = self.run_shim(*argv)
        self.assertEqual(posted, "", argv)

    def test_writes_in_every_flag_form_are_captured(self):
        for argv in (("gh", "api", "-X", "DELETE", "repos/o/r/x"),
                     ("gh", "api", "-XDELETE", "repos/o/r/x"),
                     ("gh", "api", "--method=DELETE", "repos/o/r/x"),
                     ("gh", "api", "repos/o/r/x", "-fbody=x"),
                     ("gh", "api", "repos/o/r/x", "--field=body=x"),
                     ("gh", "api", "repos/o/r/x", "--input=f.json"),
                     ("gh", "api", "graphql", "-f", "query=mutation { x }"),
                     ("gh", "issue", "edit", "1", "--add-label", "x"),
                     ("gh", "pr", "create"),
                     ("git", "push", "origin", "HEAD")):
            self.assert_captured(*argv)

    def test_a_capture_with_open_stdin_does_not_block(self):
        # The dispatch (`gh workflow run`) hung the #528 dry run: the shim
        # read an open stdin nobody wrote to.
        import os, subprocess, tempfile
        import factory_dryrun as d
        out = Path(tempfile.mkdtemp())
        with mock.patch.dict(os.environ, {"GH_REPO": "o/r"}):
            env = d.shim_env(out)
        r, w = os.pipe()  # never written, never closed: an open stdin
        try:
            p = subprocess.run([str(out / "bin" / "gh"), "workflow", "run", "x.yml"],
                               env=env, stdin=r, capture_output=True, timeout=10)
        finally:
            os.close(r); os.close(w)
        self.assertEqual(p.returncode, 0)
        self.assertIn("workflow run", (out / "posted.txt").read_text())

    def test_reads_pass(self):
        for argv in (("gh", "api", "repos/o/r/issues/1/comments"),
                     ("gh", "api", "graphql", "-f", "query=query { x }"),
                     ("gh", "pr", "view", "1"),
                     ("git", "status")):
            self.assert_passed(*argv)

