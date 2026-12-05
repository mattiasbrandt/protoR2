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


class WaitWorker(unittest.TestCase):
    def verdict(self, body):
        spec = importlib.util.spec_from_file_location("wait_worker", WAIT)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        return mod._verdict_from_text(body)

    def test_with_both_signals_ok_needs_both_and_blocked_needs_either(self):
        spec = importlib.util.spec_from_file_location("wait_worker", WAIT)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        # The mid-slice gate run: the file says ok, the comment is not done yet.
        self.assertIsNone(mod._combined([None, "ok"]))
        self.assertEqual(mod._combined(["ok", "ok"]), "ok")
        self.assertEqual(mod._combined(["blocked", None]), "blocked")
        self.assertEqual(mod._combined([None, "blocked"]), "blocked")
        self.assertEqual(mod._combined(["ok"]), "ok")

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
        self.assertEqual(mod.main([*args, "--since", "2026-10-08T15:00:00Z"]), 1)
        self.assertEqual(mod.main([*args, "--since", "2026-10-08T14:59:59Z"]), 0)
        self.assertEqual(mod.main(args), 0)

    def _mod(self):
        spec = importlib.util.spec_from_file_location("wait_worker", WAIT)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        return mod

    def _wait(self, mod, args):
        """main()'s exit and the line it printed: a timeout prints nothing to stdout."""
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
            self.assertEqual(self._wait(mod, args), (1, ""))
            new = commit()
            calls.clear()
            # HEAD moved, but the file is still the old head's run.
            self.assertEqual(self._wait(mod, args), (1, ""))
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
        self.assertEqual(len(reads), 3)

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
            self.assertEqual(self._wait(mod, [*args, "--since", "2023-11-14T22:13:20Z"]), (1, ""))
            self.assertEqual(self._wait(mod, [*args, "--since", "2023-11-14T22:13:19Z"]),
                             (1, "WORKER_DONE: blocked"))

    def test_without_the_flags_an_existing_red_gate_file_still_ends_the_wait(self):
        mod = self._mod()
        with tempfile.TemporaryDirectory() as tmp:
            gate = Path(tmp) / "gate.json"
            self._gate(gate, False, "abc")
            self.assertEqual(self._wait(mod, ["--file", str(gate)]), (1, "WORKER_DONE: blocked"))

if __name__ == "__main__":
    unittest.main()
