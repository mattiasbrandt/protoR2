"""The small navigation tools from #465: CSS lookup and bench-sheet check."""

import contextlib
import io
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import importlib.util

ROOT = Path(__file__).resolve().parents[2]
CSS = ROOT / "tools" / "css_where.py"
CONSOLE = ROOT / "tools" / "console_client.py"
WAIT = ROOT / "tools" / "wait_worker.py"


def _run(args, **kwargs):
    return subprocess.run(
        [sys.executable, *args],
        cwd=ROOT, capture_output=True, text=True, **kwargs,
    )


class CssWhere(unittest.TestCase):
    def test_btn_is_found_and_does_not_mean_btn_sm(self):
        r = _run([str(CSS), ".btn"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(".btn", r.stdout)
        # The .btn-sm rule is a different selector. A line that is only .btn-sm
        # must not be the only hit; .btn itself has its own lines.
        self.assertGreater(r.stdout.count(".btn"), 0)
        sm = _run([str(CSS), ".btn-sm"])
        self.assertEqual(sm.returncode, 0, sm.stderr)
        self.assertIn(".btn-sm", sm.stdout)

    def test_missing_selector_exits_nonzero(self):
        r = _run([str(CSS), ".no-such-class-465"])
        self.assertEqual(r.returncode, 1)
        self.assertIn("(no line)", r.stdout)


class CheckSheet(unittest.TestCase):
    def test_unique_labels_pass_and_a_duplicate_or_unknown_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            ok = Path(tmp) / "ok.txt"
            ok.write_text("@row 1 alpha\nsend status\n@row 1 beta\nhttp GET /api/status\n")
            good = _run([str(CONSOLE), "--check-sheet", str(ok)])
            self.assertEqual(good.returncode, 0, good.stderr)
            self.assertIn("ok ", good.stdout)

            dup = Path(tmp) / "dup.txt"
            dup.write_text("@row 1 alpha\nsend status\n@row 2 alpha\nsend status\n")
            bad = _run([str(CONSOLE), "--check-sheet", str(dup)])
            self.assertEqual(bad.returncode, 1)
            self.assertIn("alpha", bad.stderr)

            missing = Path(tmp) / "missing.txt"
            missing.write_text("@row 1\nsend status\n")
            bare = _run([str(CONSOLE), "--check-sheet", str(missing)])
            self.assertEqual(bare.returncode, 1)
            self.assertIn("no label", bare.stderr)

            unknown = Path(tmp) / "unknown.txt"
            unknown.write_text("@row 1 alpha\nexpect 1\n")
            nope = _run([str(CONSOLE), "--check-sheet", str(unknown)])
            self.assertEqual(nope.returncode, 1)
            self.assertIn("unknown directive", nope.stderr)


# What a wait that saw nothing prints, with --timeout 0.
TIMEOUT = (3, "TIMEOUT: nothing fired in 0s")


class WaitWorker(unittest.TestCase):
    def verdict(self, body):
        spec = importlib.util.spec_from_file_location("wait_worker", WAIT)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        return mod._verdict_from_text(body)

    def test_the_comment_decides_and_the_file_can_only_veto_an_ok(self):
        spec = importlib.util.spec_from_file_location("wait_worker", WAIT)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        # The mid-slice gate run: the file says ok or blocked, the comment is
        # not done yet, so the wait goes on (#581 fired on a red file).
        self.assertIsNone(mod._combined(None, "ok"))
        self.assertIsNone(mod._combined(None, "blocked"))
        self.assertEqual(mod._combined("ok", "ok"), "ok")
        self.assertIsNone(mod._combined("ok", None))
        self.assertEqual(mod._combined("ok", "blocked"), "blocked")
        self.assertEqual(mod._combined("blocked", None), "blocked")
        self.assertEqual(mod._combined("blocked", "ok"), "blocked")

    def test_a_red_gate_file_does_not_end_a_wait_on_a_comment_still_open(self):
        mod = self._mod()
        marker = "<!-- worker-status-1-s -->"
        mod._comment_bodies = lambda issue: [(f"{marker}\nfixing the slice\n", "2026-12-07T12:00:00Z", 1)]
        with tempfile.TemporaryDirectory() as tmp:
            gate = Path(tmp) / "gate.json"
            self._gate(gate, False, "abc")
            args = ["--issue", "1", "--marker", marker, "--file", str(gate)]
            self.assertEqual(self._wait(mod, args), TIMEOUT)
            mod._comment_bodies = lambda issue: [(f"{marker}\nWORKER_DONE: blocked\n", "2026-12-07T12:00:00Z", 1)]
            self.assertEqual(self._wait(mod, args), (1, "WORKER_DONE: blocked"))
            mod._comment_bodies = lambda issue: [(f"{marker}\nWORKER_DONE: ok\n", "2026-12-07T12:00:00Z", 1)]
            self.assertEqual(self._wait(mod, args), (1, "WORKER_DONE: blocked"))  # the veto
            self._gate(gate, True, "abc")
            self.assertEqual(self._wait(mod, args), (0, "WORKER_DONE: ok"))

    def _wait_with_stderr(self, mod, args):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = mod.main([*args, "--timeout", "0", "--interval", "0"])
        return code, out.getvalue().strip(), err.getvalue()

    def test_a_blocked_exit_prints_the_blocker_the_operator_section_and_failed_gate_rows(self):
        mod = self._mod()
        marker = "<!-- worker-status-1-s -->"
        body = (f"{marker}\nSlice 1 done.\n\n### Blocked because\nthe board is not on the bench\n\n"
                "### For the operator\nPick A or B.\n\nWORKER_DONE: blocked\n//sig\n")
        mod._comment_bodies = lambda issue: [(body, "2026-12-07T12:00:00Z", 1)]
        with tempfile.TemporaryDirectory() as tmp:
            gate = Path(tmp) / "gate.json"
            gate.write_text(json.dumps({"ok": False, "gate": {"head": "abc"}, "checks": [
                {"label": "build", "detail": "ok", "passed": True, "skipped": False, "notes": []},
                {"label": "native tests", "detail": "3/4", "passed": False, "skipped": False,
                 "notes": ["delta +0"]},
                {"label": "web tests", "detail": "", "passed": False, "skipped": True, "notes": []},
            ]}))
            code, out, err = self._wait_with_stderr(
                mod, ["--issue", "1", "--marker", marker, "--file", str(gate)])
        self.assertEqual((code, out), (1, "WORKER_DONE: blocked"))
        self.assertIn("the board is not on the bench", err)
        self.assertNotIn("Slice 1 done", err)
        self.assertIn("Pick A or B.", err)
        self.assertIn("native tests: 3/4", err)
        self.assertIn("delta +0", err)
        self.assertNotIn("build: ok", err)
        self.assertNotIn("web tests", err)

    def test_a_blocked_exit_does_not_print_rows_from_a_gate_file_older_than_the_wait(self):
        # A rework: the comment blocks, and the file is the previous run's.
        mod = self._mod()
        marker = "<!-- m -->"
        body = f"{marker}\n### Blocked because\nneeds a decision\n\nWORKER_DONE: blocked\n"
        mod._comment_bodies = lambda issue: [(body, "2026-12-07T12:00:00Z", 1)]
        with tempfile.TemporaryDirectory() as tmp:
            gate = Path(tmp) / "gate.json"
            gate.write_text(json.dumps({"ok": False, "gate": {"head": "abc"}, "checks": [
                {"label": "native tests", "detail": "3/4", "passed": False, "skipped": False,
                 "notes": []}]}))
            os.utime(gate, (1_700_000_000, 1_700_000_000))  # 2023, before --since
            code, out, err = self._wait_with_stderr(
                mod, ["--issue", "1", "--marker", marker, "--file", str(gate),
                      "--since", "2026-12-07T11:00:00Z"])
        self.assertEqual((code, out), (1, "WORKER_DONE: blocked"))
        self.assertIn("needs a decision", err)
        self.assertIn("(gate file is not fresh for this wait: modified at or before --since)", err)
        self.assertNotIn("native tests", err)

    def test_a_blocked_exit_with_no_gate_file_says_there_is_none(self):
        # Not "not fresh": there is no file at the path at all.
        mod = self._mod()
        marker = "<!-- m -->"
        body = f"{marker}\n### Blocked because\nneeds a decision\n\nWORKER_DONE: blocked\n"
        mod._comment_bodies = lambda issue: [(body, "2026-12-07T12:00:00Z", 1)]
        with tempfile.TemporaryDirectory() as tmp:
            gate = Path(tmp) / "gate.json"
            code, out, err = self._wait_with_stderr(
                mod, ["--issue", "1", "--marker", marker, "--file", str(gate),
                      "--since", "2026-12-07T11:00:00Z"])
        self.assertEqual((code, out), (1, "WORKER_DONE: blocked"))
        self.assertIn(f"(no gate file at {gate})", err)
        self.assertNotIn("not fresh", err)

    def test_a_blocked_exit_with_an_unreadable_gate_file_says_one_is_there(self):
        # A file is there, half-written or not a gate run: never "no gate file".
        mod = self._mod()
        marker = "<!-- m -->"
        body = f"{marker}\n### Blocked because\nneeds a decision\n\nWORKER_DONE: blocked\n"
        mod._comment_bodies = lambda issue: [(body, "2026-12-07T12:00:00Z", 1)]
        with tempfile.TemporaryDirectory() as tmp:
            gate = Path(tmp) / "gate.json"
            for content in (b"{not json", json.dumps({"ok": "yes"}).encode(), b"\xff\xfe"):
                with self.subTest(content=content):
                    gate.write_bytes(content)
                    code, out, err = self._wait_with_stderr(
                        mod, ["--issue", "1", "--marker", marker, "--file", str(gate),
                              "--since", "2026-12-07T11:00:00Z"])
                    self.assertEqual((code, out), (1, "WORKER_DONE: blocked"))
                    self.assertIn(f"(gate file at {gate} does not read as a gate run)", err)
                    self.assertNotIn("not fresh", err)
                    self.assertNotIn("no gate file", err)

    def test_a_gate_file_rewritten_after_the_verdict_reports_the_deciding_runs_rows(self):
        # One read decides and reports: the rows printed are the run that gave
        # the verdict, not a rewrite of the file between the verdict and the report.
        mod = self._mod()
        with tempfile.TemporaryDirectory() as tmp:
            commit = self._repo(tmp)
            start = commit()
            head = commit()
            gate = Path(tmp) / "gate.json"

            def run(label):
                return json.dumps({"ok": False, "gate": {"head": head}, "checks": [
                    {"label": label, "detail": "3/4", "passed": False, "skipped": False,
                     "notes": []}]})
            report = mod._report

            def rewrite_then_report(*a, **kw):
                gate.write_text(run("web tests"))
                return report(*a, **kw)
            mod._report = rewrite_then_report
            real_head = mod._head
            for args in (["--file", str(gate)], ["--gate", f"{tmp}={gate}"]):
                with self.subTest(args=args):
                    gate.write_text(run("native tests"))
                    starts = [start]  # --gate's start sample, before the commits
                    mod._head = lambda wt: starts.pop() if starts else real_head(wt)
                    code, _out, err = self._wait_with_stderr(mod, args)
                    self.assertEqual(code, 1)
                    self.assertIn("native tests: 3/4", err)
                    self.assertNotIn("web tests", err)

    def test_a_blocked_exit_names_a_gate_file_from_another_head_as_not_fresh(self):
        mod = self._mod()
        marker = "<!-- m -->"
        body = f"{marker}\n### Blocked because\nneeds a decision\n\nWORKER_DONE: blocked\n"
        mod._comment_bodies = lambda issue: [(body, "2026-12-07T12:00:00Z", 1)]
        with tempfile.TemporaryDirectory() as tmp:
            commit = self._repo(tmp)
            old = commit()
            gate = Path(tmp) / "gate.json"
            gate.write_text(json.dumps({"ok": False, "gate": {"head": old}, "checks": [
                {"label": "native tests", "detail": "3/4", "passed": False, "skipped": False,
                 "notes": []}]}))
            calls = []

            def head(wt, real=mod._head):
                calls.append(1)
                return old if len(calls) == 1 else real(wt)
            mod._head = head
            new = commit()
            code, out, err = self._wait_with_stderr(
                mod, ["--issue", "1", "--marker", marker, "--file", str(gate), "--new-head", tmp])
        self.assertEqual((code, out), (1, "WORKER_DONE: blocked"))
        self.assertIn(f"(gate file is not fresh for this wait: a run on another HEAD than "
                      f"{new[:8]})", err)
        self.assertNotIn("native tests", err)
        self.assertNotIn("retrying", err)

    def test_a_blocked_exit_names_a_gate_file_with_no_head_as_naming_none(self):
        # No gate.head at all is not "another HEAD" (review r593c, N2).
        mod = self._mod()
        marker = "<!-- m -->"
        body = f"{marker}\n### Blocked because\nneeds a decision\n\nWORKER_DONE: blocked\n"
        mod._comment_bodies = lambda issue: [(body, "2026-12-07T12:00:00Z", 1)]
        with tempfile.TemporaryDirectory() as tmp:
            commit = self._repo(tmp)
            old = commit()
            gate = Path(tmp) / "gate.json"
            gate.write_text(json.dumps({"ok": True}))
            calls = []

            def head(wt, real=mod._head):
                calls.append(1)
                return old if len(calls) == 1 else real(wt)
            mod._head = head
            commit()
            code, out, err = self._wait_with_stderr(
                mod, ["--issue", "1", "--marker", marker, "--file", str(gate), "--new-head", tmp])
        self.assertEqual((code, out), (1, "WORKER_DONE: blocked"))
        self.assertIn("(gate file is not fresh for this wait: a run that names no HEAD)", err)
        self.assertNotIn("another HEAD", err)

    def test_a_vetoed_ok_that_quotes_an_earlier_blocked_line_names_the_veto(self):
        # The last line is the token that counts; a quoted earlier one is not
        # what the worker said, so this is a veto, not a blocker.
        mod = self._mod()
        marker = "<!-- m -->"
        body = (f"{marker}\nRework 1 ended with\nWORKER_DONE: blocked\n\nfixed since.\n\n"
                "WORKER_DONE: ok\n")
        mod._comment_bodies = lambda issue: [(body, "2026-12-07T12:00:00Z", 1)]
        with tempfile.TemporaryDirectory() as tmp:
            gate = Path(tmp) / "gate.json"
            self._gate(gate, False, "abc")
            code, out, err = self._wait_with_stderr(
                mod, ["--issue", "1", "--marker", marker, "--file", str(gate)])
        self.assertEqual((code, out), (1, "WORKER_DONE: blocked"))
        self.assertIn(f"Worker said ok; gate file {gate} says ok:false", err)
        self.assertNotIn("Blocked because", err)

    def test_a_blocked_comment_without_the_section_says_so(self):
        mod = self._mod()
        marker = "<!-- m -->"
        mod._comment_bodies = lambda issue: [(f"{marker}\nWORKER_DONE: blocked\n", "2026-12-07T12:00:00Z", 1)]
        code, out, err = self._wait_with_stderr(mod, ["--issue", "1", "--marker", marker])
        self.assertEqual((code, out), (1, "WORKER_DONE: blocked"))
        self.assertIn("no `### Blocked because` section", err)

    def test_an_ok_exit_prints_the_operator_section_but_no_blocker(self):
        mod = self._mod()
        marker = "<!-- m -->"
        body = f"{marker}\n### For the operator\nDecide X.\n\nWORKER_DONE: ok\n"
        mod._comment_bodies = lambda issue: [(body, "2026-12-07T12:00:00Z", 1)]
        code, out, err = self._wait_with_stderr(mod, ["--issue", "1", "--marker", marker])
        self.assertEqual((code, out), (0, "WORKER_DONE: ok"))
        self.assertIn("Decide X.", err)
        self.assertNotIn("Blocked because", err)

    def test_clear_done_alone_clears_and_exits_without_waiting(self):
        mod = self._mod()
        marker = "<!-- m -->"
        store = {"body": f"{marker}\nreport\nWORKER_DONE: ok\n"}
        mod._comment_bodies = lambda issue: [(store["body"], "2026-12-07T12:00:00Z", 5)]

        def patch(comment_id, body):
            store["body"] = body
        mod._patch_comment = patch
        # No --timeout 0 here: a wait would loop; --no-wait must return at once.
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = mod.main(["--issue", "1", "--marker", marker, "--clear-done", "--no-wait"])
        self.assertEqual((code, out.getvalue()), (0, ""))
        self.assertEqual(store["body"], f"{marker}\nreport\n")
        self.assertIn("cleared", err.getvalue())

    def test_clear_done_alone_reports_a_failed_edit_as_exit_2(self):
        mod = self._mod()
        marker = "<!-- m -->"
        mod._comment_bodies = lambda issue: [(f"{marker}\nWORKER_DONE: ok\n", "2026-12-07T12:00:00Z", 1)]

        def refused(comment_id, body):
            raise subprocess.CalledProcessError(1, ["gh"], stderr="HTTP 403")
        mod._patch_comment = refused
        code, _out, _err = self._wait_with_stderr(
            mod, ["--issue", "1", "--marker", marker, "--clear-done", "--no-wait"])
        self.assertEqual(code, 2)

    def test_no_wait_without_clear_done_is_refused(self):
        mod = self._mod()
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as raised:
            mod.main(["--issue", "1", "--marker", "<!-- m -->", "--no-wait"])
        self.assertEqual(raised.exception.code, 2)

    def test_exit_2_is_a_failed_clear_or_a_refusal_told_apart_by_stderr(self):
        # Both exit 2, as the docstring says; the first stderr line tells
        # which. Run as a process, as a coordinator's shell sees it.
        refused = _run([str(WAIT), "--issue", "1", "--marker", "<!-- m -->", "--no-wait"])
        self.assertEqual(refused.returncode, 2)
        self.assertTrue(refused.stderr.startswith("usage:"), refused.stderr)
        mod = self._mod()
        mod._comment_bodies = lambda issue: [("<!-- m -->\nWORKER_DONE: ok\n", "2026-12-07T12:00:00Z", 1)]

        def denied(comment_id, body):
            raise subprocess.CalledProcessError(1, ["gh"], stderr="HTTP 403")
        mod._patch_comment = denied
        code, _out, err = self._wait_with_stderr(
            mod, ["--issue", "1", "--marker", "<!-- m -->", "--clear-done", "--no-wait"])
        self.assertEqual(code, 2)
        self.assertTrue(err.startswith("wait_worker: --clear-done failed"), err)

    def test_token_is_the_last_line_and_a_signature_does_not_count(self):
        self.assertEqual(self.verdict("WORKER_DONE: ok\n//Grok Build Grok 4.7\n"), "ok")
        self.assertEqual(self.verdict("WORKER_DONE: blocked\n"), "blocked")
        self.assertIsNone(self.verdict("WORKER_DONE: ok\n\nGate restarted; still running.\n"))
        self.assertIsNone(self.verdict("WORKER_DONE: ok\nGate restarted; still running.\n//sig\n"))

    def test_since_ignores_a_comment_last_updated_before_the_rework(self):
        spec = importlib.util.spec_from_file_location("wait_worker", WAIT)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        marker = "<!-- worker-status-1-s -->"
        updated = "2026-10-08T15:00:00Z"
        mod._comment_bodies = lambda issue: [(f"{marker}\nWORKER_DONE: ok\n", updated, 7)]
        args = ["--issue", "1", "--marker", marker, "--timeout", "0", "--interval", "0"]
        self.assertEqual(mod.main([*args, "--since", "2026-10-08T15:00:00Z"]), 3)
        self.assertEqual(mod.main([*args, "--since", "2026-10-08T14:59:59Z"]), 0)
        self.assertEqual(mod.main(args), 0)

    def _mod(self):
        spec = importlib.util.spec_from_file_location("wait_worker", WAIT)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        return mod

    def _wait(self, mod, args):
        """main()'s exit and the one line it printed."""
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(io.StringIO()):
            code = mod.main([*args, "--timeout", "0", "--interval", "0"])
        return code, out.getvalue().strip()

    def _repo(self, tmp):
        def commit():
            subprocess.run(["git", "-C", tmp, "-c", "user.name=t", "-c", "user.email=t@t",
                            "commit", "-q", "--allow-empty", "-m", "c"], check=True)
            return subprocess.run(["git", "-C", tmp, "rev-parse", "HEAD"],
                                  check=True, capture_output=True, text=True).stdout.strip()
        subprocess.run(["git", "-C", tmp, "init", "-q"], check=True)
        return commit

    @staticmethod
    def _gate(path, ok, head):
        path.write_text(json.dumps({"gate": {"head": head}, "ok": ok}))

    def test_new_head_ignores_a_stale_red_gate_file_until_a_fresh_run_on_the_new_head(self):
        # The rework after a red gate (#540, #541, 2026-12-05): the previous
        # run's ok:false file is still there and the worker has not committed.
        mod = self._mod()
        with tempfile.TemporaryDirectory() as tmp:
            commit = self._repo(tmp)
            old = commit()
            gate = Path(tmp) / "gate.json"
            self._gate(gate, False, old)
            args = ["--file", str(gate), "--new-head", tmp]
            # main() samples the start head itself, so a _head that answers
            # the waiter's start first and the live HEAD after stands in for
            # a waiter started before the worker's commits.
            calls = []

            def head(wt, real=mod._head):
                calls.append(1)
                return old if len(calls) == 1 else real(wt)
            mod._head = head
            self.assertEqual(self._wait(mod, args), TIMEOUT)
            new = commit()
            calls.clear()
            # HEAD moved, but the file is still the old head's run.
            self.assertEqual(self._wait(mod, args), TIMEOUT)
            self._gate(gate, False, new)
            calls.clear()
            self.assertEqual(self._wait(mod, args), (1, "WORKER_DONE: blocked"))
            self._gate(gate, True, new)
            calls.clear()
            self.assertEqual(self._wait(mod, args), (0, "WORKER_DONE: ok"))

    def test_clear_done_drops_the_token_and_a_signature_after_it(self):
        mod = self._mod()
        stale = "<!-- m -->\nRework 1 notes.\n\nWORKER_DONE: blocked\n\n//Claude Code Opus 5.5 medium\n"
        self.assertEqual(mod._cleared_body(stale), "<!-- m -->\nRework 1 notes.\n")
        self.assertIsNone(mod._cleared_body("<!-- m -->\nWORKER_DONE: ok\nGate restarted.\n"))
        self.assertIsNone(mod._cleared_body("<!-- m -->\nstill working\n//sig\n"))

    def test_clear_done_then_a_fresh_blocked_without_a_commit_ends_the_wait(self):
        # The rework that blocks before its first commit is seen at once,
        # while the old token it replaces never counted.
        mod = self._mod()
        marker = "<!-- worker-status-1-s -->"
        store = {"body": f"{marker}\nold report\nWORKER_DONE: blocked\n//sig\n"}
        reads, patches = [], []

        def bodies(issue):
            reads.append(store["body"])
            if len(reads) == 3:  # the worker writes its new verdict
                store["body"] += "new report\nWORKER_DONE: blocked\n"
            return [(store["body"], "2026-12-05T12:00:00Z", 42)]

        def patch(comment_id, body):
            patches.append((comment_id, body))
            store["body"] = body
        mod._comment_bodies, mod._patch_comment = bodies, patch
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(io.StringIO()):
            code = mod.main(["--issue", "1", "--marker", marker, "--clear-done",
                             "--timeout", "5", "--interval", "0"])
        self.assertEqual(patches, [(42, f"{marker}\nold report\n")])
        self.assertEqual(reads[1], f"{marker}\nold report\n")  # first round: no verdict
        self.assertEqual((code, out.getvalue().strip()), (1, "WORKER_DONE: blocked"))
        self.assertEqual(len(reads), 4)  # the blocked report reads the comment once more

    def test_a_failed_clear_stops_before_waiting(self):
        mod = self._mod()
        marker = "<!-- m -->"
        mod._comment_bodies = lambda issue: [(f"{marker}\nWORKER_DONE: ok\n", "2026-12-05T12:00:00Z", 1)]

        def refused(comment_id, body):
            raise subprocess.CalledProcessError(1, ["gh"], stderr="HTTP 403")
        mod._patch_comment = refused
        self.assertEqual(self._wait(mod, ["--issue", "1", "--marker", marker, "--clear-done"]), (2, ""))

    def test_since_ignores_a_gate_file_written_before_it(self):
        mod = self._mod()
        with tempfile.TemporaryDirectory() as tmp:
            gate = Path(tmp) / "gate.json"
            self._gate(gate, False, "abc")
            os.utime(gate, (1_700_000_000, 1_700_000_000))  # 2023-11-14T22:13:20Z
            args = ["--file", str(gate)]
            self.assertEqual(self._wait(mod, [*args, "--since", "2023-11-14T22:13:20Z"]), TIMEOUT)
            self.assertEqual(self._wait(mod, [*args, "--since", "2023-11-14T22:13:19Z"]),
                             (1, "WORKER_DONE: blocked"))

    def test_without_the_flags_an_existing_red_gate_file_still_ends_the_wait(self):
        mod = self._mod()
        with tempfile.TemporaryDirectory() as tmp:
            gate = Path(tmp) / "gate.json"
            self._gate(gate, False, "abc")
            self.assertEqual(self._wait(mod, ["--file", str(gate)]), (1, "WORKER_DONE: blocked"))

    def test_a_red_gate_replaced_by_a_green_one_before_the_ok_token_gives_ok(self):
        # The worker reruns the gate green, then posts ok: the red run read
        # before the comment must not veto the ok that follows it.
        mod = self._mod()
        marker = "<!-- worker-status-1-s -->"
        with tempfile.TemporaryDirectory() as tmp:
            gate = Path(tmp) / "gate.json"
            self._gate(gate, False, "abc")

            def bodies(issue):
                self._gate(gate, True, "abc")
                return [(f"{marker}\nWORKER_DONE: ok\n", "2026-12-08T12:00:00Z", 1)]
            mod._comment_bodies = bodies
            args = ["--issue", "1", "--marker", marker, "--file", str(gate)]
            self.assertEqual(self._wait(mod, args), (0, "WORKER_DONE: ok"))

    def test_a_gate_file_replaced_mid_read_is_not_judged_fresh_on_its_old_contents(self):
        mod = self._mod()
        since = mod._instant("2023-11-14T22:13:20Z")
        with tempfile.TemporaryDirectory() as tmp:
            gate = Path(tmp) / "gate.json"
            self._gate(gate, False, "abc")
            os.utime(gate, (1_700_000_000, 1_700_000_000))  # at --since: not fresh
            replaced = []

            def replace_after(read):
                def wrapper(path, *a, **kw):
                    old = read(path, *a, **kw)
                    if path == gate and not replaced:
                        replaced.append(path)
                        new = Path(tmp) / "new.json"
                        self._gate(new, True, "abc")
                        os.replace(new, gate)
                    return old
                return wrapper
            with mock.patch.object(Path, "read_bytes", replace_after(Path.read_bytes)), \
                    mock.patch.object(Path, "read_text", replace_after(Path.read_text)):
                verdict, _why_not, _data = mod._gate_file_state(gate, since, None)
            self.assertTrue(replaced)
            self.assertIsNone(verdict)
            self.assertEqual(mod._gate_file_state(gate, since, None)[:2], ("ok", None))

class WaitWorkerEvents(unittest.TestCase):
    """--gate and --review: the coordinator's other waits, first to fire wins."""

    def setUp(self):
        spec = importlib.util.spec_from_file_location("wait_worker", WAIT)
        self.mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.mod)
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = Path(self._tmp.name)

    def tearDown(self):
        self._tmp.cleanup()

    def repo(self, name):
        path = self.tmp / name
        path.mkdir()
        subprocess.run(["git", "-C", str(path), "init", "-q"], check=True)
        self.commit(path)
        return path

    @staticmethod
    def commit(path):
        subprocess.run(["git", "-C", str(path), "-c", "user.name=t", "-c", "user.email=t@t",
                        "commit", "-q", "--allow-empty", "-m", "c"], check=True)
        return subprocess.run(["git", "-C", str(path), "rev-parse", "HEAD"],
                              check=True, capture_output=True, text=True).stdout.strip()

    def wait(self, args, starts=None):
        """One round of main(). starts: {worktree: head} answered for main()'s
        start sample, standing in for a waiter started before the commits."""
        if starts:
            real, pending = self.mod._head, dict(starts)
            self.mod._head = lambda wt: pending.pop(wt) if wt in pending else real(wt)
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(io.StringIO()):
            code = self.mod.main([*args, "--timeout", "0", "--interval", "0"])
        return code, out.getvalue().strip()

    @staticmethod
    def gate(path, ok, head):
        path.write_text(json.dumps({"gate": {"head": head}, "ok": ok}))

    def test_a_gate_fires_only_for_a_run_on_the_moved_head(self):
        wt = self.repo("wt")
        old = self.commit(wt)
        gate = self.tmp / "slice.json"
        self.gate(gate, True, old)
        args = ["--gate", f"{wt}={gate}"]
        # HEAD has not moved: the previous run's file does not count.
        self.assertEqual(self.wait(args), TIMEOUT)
        new = self.commit(wt)
        # Moved, but the file is still the old head's run.
        self.assertEqual(self.wait(args, {wt: old}), TIMEOUT)
        self.gate(gate, False, new)
        self.assertEqual(self.wait(args, {wt: old}), (1, f"GATE_DONE: blocked {wt}={gate}"))
        self.gate(gate, True, new)
        self.assertEqual(self.wait(args, {wt: old}), (0, f"GATE_DONE: ok {wt}={gate}"))

    def test_of_two_gates_the_one_that_fired_is_named(self):
        a, b = self.repo("wt-a"), self.repo("wt-b")
        a_start, b_start = self.commit(a), self.commit(b)
        gate_a, gate_b = self.tmp / "a.json", self.tmp / "b.json"
        self.gate(gate_a, True, a_start)
        self.gate(gate_b, True, self.commit(b))
        code, line = self.wait(["--gate", f"{a}={gate_a}", "--gate", f"{b}={gate_b}"],
                               {a: a_start, b: b_start})
        self.assertEqual((code, line), (0, f"GATE_DONE: ok {b}={gate_b}"))

    def test_a_review_is_done_only_on_an_exact_last_line(self):
        review = self.tmp / "review-1.md"
        args = ["--review", str(review)]
        self.assertEqual(self.wait(args), TIMEOUT)  # not written yet
        review.write_text("Verdict: APPROVE\n\nREVIEW_DONE soon\n")
        self.assertEqual(self.wait(args), TIMEOUT)
        review.write_text("REVIEW_DONE\nstill writing the findings\n")
        self.assertEqual(self.wait(args), TIMEOUT)
        review.write_text("Verdict: REJECT\n\n  REVIEW_DONE  \n\n")
        self.assertEqual(self.wait(args), (0, f"REVIEW_DONE: {review}"))

    def test_since_waits_for_a_rewrite_of_a_finished_review(self):
        # The re-review of #542 wrote /tmp/review-542.md over the first one.
        review = self.tmp / "review-542.md"
        review.write_text("REVIEW_DONE\n")
        os.utime(review, (1_700_000_000, 1_700_000_000))  # 2023-11-14T22:13:20Z
        args = ["--review", str(review), "--since", "2023-11-14T22:13:20Z"]
        self.assertEqual(self.wait(args), TIMEOUT)
        os.utime(review, (1_700_000_001, 1_700_000_001))
        self.assertEqual(self.wait(args), (0, f"REVIEW_DONE: {review}"))

    def test_a_review_or_a_gate_whichever_fires(self):
        wt = self.repo("wt")
        start = self.commit(wt)
        gate, review = self.tmp / "slice.json", self.tmp / "review.md"
        self.gate(gate, True, start)
        review.write_text("REVIEW_DONE\n")
        args = ["--gate", f"{wt}={gate}", "--review", str(review)]
        self.assertEqual(self.wait(args), (0, f"REVIEW_DONE: {review}"))

    def test_a_gate_needs_worktree_equals_json(self):
        for bad in ("../wt-1", "=/tmp/s.json", "../wt-1="):
            with self.subTest(bad=bad), contextlib.redirect_stderr(io.StringIO()), \
                    self.assertRaises(SystemExit) as raised:
                self.mod.main(["--gate", bad, "--timeout", "0"])
            self.assertEqual(raised.exception.code, 2)

    def test_nothing_to_wait_for_is_refused(self):
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as raised:
            self.mod.main(["--timeout", "0"])
        self.assertEqual(raised.exception.code, 2)


if __name__ == "__main__":
    unittest.main()
