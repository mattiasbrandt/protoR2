"""Pinned behavior for tools/herdr_capped_agent.py that needs no live Herdr.

Starting an agent is not driven here (it needs a Herdr session and spends an
agent run). What is pinned: the cap the agent is started under, and that it
refuses rather than start an agent where it cannot cap or place it.
"""

import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import herdr_capped_agent  # noqa: E402

FIXTURES = Path(__file__).resolve().parent / "fixtures"


def _env_without_herdr():
    return {k: v for k, v in os.environ.items() if k not in ("HERDR_ENV", "HC_TERMINAL_ID")}


class Cap(unittest.TestCase):
    def test_the_app_agent_is_born_inside_the_capped_scope(self):
        argv = herdr_capped_agent.capped_argv("pa-agent-w-1.scope", "10G", ["claude", "--resume", "x"])
        self.assertEqual(argv[:5], ["systemd-run", "--user", "--scope", "--quiet",
                                    "--unit=pa-agent-w-1.scope"])
        for prop in ("MemoryMax=10G", "MemorySwapMax=0", "OOMPolicy=continue"):
            self.assertIn(prop, argv)
        self.assertEqual(argv[-3:], ["claude", "--resume", "x"])

    def test_sizes_compare_in_bytes_as_systemd_reports_them(self):
        self.assertEqual(herdr_capped_agent.to_bytes("10G"), 10737418240)
        self.assertEqual(herdr_capped_agent.to_bytes("512M"), 536870912)


class Refusals(unittest.TestCase):
    def test_outside_either_herdr_it_refuses(self):
        with mock.patch.dict("os.environ", _env_without_herdr(), clear=True):
            with self.assertRaises(SystemExit) as raised:
                herdr_capped_agent.main(["--name", "w"])
        self.assertIn("not inside Herdr", str(raised.exception))

    def test_the_tui_needs_a_pane(self):
        env = dict(_env_without_herdr(), HERDR_ENV="1")
        with mock.patch.dict("os.environ", env, clear=True):
            with self.assertRaises(SystemExit) as raised:
                herdr_capped_agent.main(["--name", "w"])
        self.assertIn("--pane is required", str(raised.exception))


class NewTab(unittest.TestCase):
    def test_the_tab_goes_in_the_callers_workspace_by_id(self):
        calls = []

        def fake_run(cmd):
            calls.append(cmd)
            if cmd[:3] == ["herdr", "pane", "get"]:
                return json.dumps({"result": {"pane": {"pane_id": "wD:p87", "workspace_id": "wD"}}})
            return json.dumps({"result": {"root_pane": {"pane_id": "wD:p88"},
                                          "tab": {"tab_id": "wD:t1F"}}})
        with mock.patch.object(herdr_capped_agent, "run", fake_run), \
                mock.patch.dict("os.environ", {"HERDR_PANE_ID": "wD:p87"}), \
                mock.patch("sys.stdout"):
            pane = herdr_capped_agent.create_tab("/tmp/wt-1", "w1")
        self.assertEqual(pane, "wD:p88")
        self.assertEqual(calls[0], ["herdr", "pane", "get", "wD:p87"])
        self.assertEqual(calls[1], ["herdr", "tab", "create", "--workspace", "wD", "--cwd", "/tmp/wt-1",
                                    "--label", "w1", "--no-focus"])


class FollowUp(unittest.TestCase):
    def tui(self):
        return mock.patch.dict("os.environ", dict(_env_without_herdr(), HERDR_ENV="1"), clear=True)

    def test_a_file_is_sent_as_a_pointer_and_text_as_itself(self):
        with tempfile.NamedTemporaryFile("w", suffix=".md") as f:
            f.write("Rework: merge the base.\n")
            f.flush()
            self.assertEqual(herdr_capped_agent.follow_up_text(file=f.name),
                             f"Read {f.name} in full, then carry it out end to end.")
            # --prompt is text even when it names a file that exists.
            self.assertEqual(herdr_capped_agent.follow_up_text(text=f.name), f.name)
        for text in ("Merge the base and re-run the gate.",
                     "https://github.com/mattiasbrandt/protoR2/pull/551", "/compact"):
            self.assertEqual(herdr_capped_agent.follow_up_text(text=text), text)

    def test_a_missing_or_empty_file_is_refused_not_sent(self):
        with self.assertRaises(SystemExit) as raised:
            herdr_capped_agent.follow_up_text(file="/tmp/no-such-rework-411.md")
        self.assertIn("no file at", str(raised.exception))
        with tempfile.NamedTemporaryFile("w", suffix=".md") as f, self.assertRaises(SystemExit) as raised:
            herdr_capped_agent.follow_up_text(file=f.name)
        self.assertIn("is empty", str(raised.exception))

    def test_prompt_file_goes_through_main(self):
        sent = []
        with tempfile.NamedTemporaryFile("w", suffix=".md") as f, self.tui(), \
                mock.patch.object(herdr_capped_agent, "submit_prompt",
                                  lambda name, text, ms: sent.append(text) or 0):
            f.write("x\n")
            f.flush()
            rc = herdr_capped_agent.main(["--name", "w545", "--prompt-file", f.name])
        self.assertEqual((rc, sent), (0, [f"Read {f.name} in full, then carry it out end to end."]))
        with self.tui(), mock.patch("sys.stderr"), self.assertRaises(SystemExit) as raised:
            herdr_capped_agent.main(["--name", "w", "--prompt", "x", "--prompt-file", "y"])
        self.assertEqual(raised.exception.code, 2)

    def test_prompt_waits_for_working_and_starts_nothing(self):
        sent = []
        with self.tui(), mock.patch.object(herdr_capped_agent, "submit_prompt",
                                           lambda name, text, ms: sent.append((name, text, ms)) or 0):
            rc = herdr_capped_agent.main(["--name", "w545", "--prompt", "Re-run the gate."])
        self.assertEqual((rc, sent), (0, [("w545", "Re-run the gate.", 60000)]))

    def test_the_wait_is_until_working_and_a_stall_shows_the_screen_without_resending(self):
        calls = []

        def fake_subprocess_run(cmd, **kw):
            calls.append(cmd)
            return subprocess.CompletedProcess(cmd, 1, "", '{"error":{"code":"agent_prompt_stalled"}}')
        with mock.patch.object(herdr_capped_agent.subprocess, "run", fake_subprocess_run), \
                mock.patch.object(herdr_capped_agent, "run", lambda cmd: calls.append(cmd) or "screen\n"), \
                mock.patch("sys.stderr"):
            rc = herdr_capped_agent.submit_prompt("w545", "Re-run the gate.", 60000)
        self.assertEqual(rc, 1)
        self.assertEqual(calls[0][:7], ["herdr", "agent", "prompt", "w545", "Re-run the gate.",
                                        "--wait", "--until"])
        self.assertIn("working", calls[0])
        self.assertEqual([c[:3] for c in calls[1:]], [["herdr", "agent", "read"]])  # no second prompt

    def test_prompt_refuses_start_arguments_and_the_app(self):
        with self.tui(), mock.patch("sys.stderr"), self.assertRaises(SystemExit) as raised:
            herdr_capped_agent.main(["--name", "w", "--prompt", "x", "--pane", "wD:p1"])
        self.assertEqual(raised.exception.code, 2)
        env = dict(_env_without_herdr(), HC_TERMINAL_ID="t1")
        with mock.patch.dict("os.environ", env, clear=True), self.assertRaises(SystemExit) as raised:
            herdr_capped_agent.main(["--name", "w", "--prompt", "x"])
        self.assertIn("need the Herdr TUI", str(raised.exception))


class OneLiveAgentPerDispatch(unittest.TestCase):
    """--brief refuses a second live agent for the brief's dispatch (#605
    fix 4); --replaces overrides it for the named live agent and logs it."""

    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        tmp = Path(self._tmp.name)
        self.record = tmp / "agents.json"
        self.brief = tmp / "brief-tools.md"
        self.brief.write_text("You are implementing sub-issue #605.\n"
                              "<!-- coordinator-pin-tools -->\n<!-- worker-status-605-tools -->\n")
        self.started = []
        self.live = None  # None: every recorded agent is open; else the open names

    def tearDown(self):
        self._tmp.cleanup()

    def seed(self, name, issue, slug="tools", role="worker"):
        self.record.write_text(json.dumps({"agents": [
            {"name": name, "issue": issue, "slug": slug, "role": role, "herdr": "tui",
             "address": "wD:p1", "brief": "/tmp/old.md", "started": "2026-12-09T10:00:00Z"}],
            "handovers": []}))

    def fake_run(self, cmd):
        if cmd[:3] == ["herdr", "agent", "start"]:
            self.started.append(cmd[3])
            return json.dumps({"result": {"agent": {"agent_status": "idle"}}})
        if cmd[:3] == ["herdr", "agent", "list"]:
            # The real listing's shape (fixtures/herdr_agent_list.json): an
            # unnamed agent beside the named ones the record holds.
            names = self.live
            if names is None:
                names = {a["name"] for a in json.loads(self.record.read_text())["agents"]}
            agents = [{"agent": "claude", "pane_id": "wD:p1"}]
            agents += [{"agent": "claude", "name": n, "pane_id": "wD:p2"} for n in sorted(names)]
            return json.dumps({"id": "cli:agent:list", "result": {"agents": agents}})
        return ""

    def start(self, *extra, name="w605t2"):
        env = dict(_env_without_herdr(), HERDR_ENV="1")
        with mock.patch.dict("os.environ", env, clear=True), \
                mock.patch.object(herdr_capped_agent, "AGENT_RECORD", self.record), \
                mock.patch.object(herdr_capped_agent, "AGENT_RECORD_LOCK",
                                  self.record.with_suffix(".lock")), \
                mock.patch.object(herdr_capped_agent, "run", self.fake_run), \
                mock.patch.object(herdr_capped_agent, "wait_for_prompt", lambda pane, t: None), \
                mock.patch.object(herdr_capped_agent, "scope_ok",
                                  lambda unit, mem: {"MemoryMax": "1", "MemorySwapMax": "0"}), \
                mock.patch.object(herdr_capped_agent.time, "sleep", lambda s: None), \
                mock.patch.object(herdr_capped_agent, "submit_prompt", lambda n, t, ms: 0), \
                mock.patch("sys.stdout"):
            return herdr_capped_agent.main(["--pane", "wD:p9", "--name", name,
                                            "--brief", str(self.brief), *extra])

    def test_a_second_agent_for_the_same_dispatch_is_refused(self):
        self.seed("w605t", 605)
        with self.assertRaises(SystemExit) as raised:
            self.start()
        message = str(raised.exception)
        self.assertIn("w605t", message)
        self.assertIn("--name w605t --prompt-file", message)
        self.assertIn("--replaces w605t", message)
        self.assertEqual(self.started, [])

    def test_replaces_starts_it_and_logs_the_hand_over(self):
        self.seed("w605t", 605)
        self.assertEqual(self.start("--replaces", "w605t"), 0)
        self.assertEqual(self.started, ["w605t2"])
        record = json.loads(self.record.read_text())
        self.assertEqual([a["name"] for a in record["agents"]], ["w605t2"])
        handover = record["handovers"][-1]
        self.assertEqual((handover["old"], handover["new"], handover["issue"], handover["slug"]),
                         ("w605t", "w605t2", 605, "tools"))

    def test_a_restart_under_the_same_name_can_still_be_replaced(self):
        # w605t closed (a crash, a usage-cap stall) and was started again
        # under its own name; then it is replaced. Its closed record must not
        # survive beside the new one and refuse --replaces (review N1).
        self.seed("w605t", 605)
        self.live = set()
        self.assertEqual(self.start(name="w605t"), 0)
        self.assertEqual([a["name"] for a in json.loads(self.record.read_text())["agents"]],
                         ["w605t"])
        self.live = {"w605t"}
        self.assertEqual(self.start("--replaces", "w605t"), 0)
        self.assertEqual(self.started, ["w605t", "w605t2"])
        self.assertEqual([a["name"] for a in json.loads(self.record.read_text())["agents"]],
                         ["w605t2"])

    def test_a_reused_name_drops_its_record_in_any_dispatch(self):
        # w605t2 once worked #604 and closed; the name now starts on #605.
        # Its #604 record would read as open while the new agent lives (L1).
        self.seed("w605t2", 604)
        self.live = set()
        self.assertEqual(self.start(), 0)
        agents = json.loads(self.record.read_text())["agents"]
        self.assertEqual([(a["name"], a["issue"]) for a in agents], [("w605t2", 605)])

    def test_an_agent_for_a_different_issue_does_not_block_a_start(self):
        self.seed("w604t", 604)
        self.assertEqual(self.start(), 0)
        self.assertEqual(self.started, ["w605t2"])
        record = json.loads(self.record.read_text())
        self.assertEqual(sorted(a["name"] for a in record["agents"]), ["w604t", "w605t2"])

    def test_another_slice_of_the_same_issue_does_not_block_a_start(self):
        # #605 itself runs two workers in parallel, slices `skill` and `tools`.
        self.seed("w605s", 605, slug="skill")
        self.assertEqual(self.start(), 0)
        self.assertEqual(self.started, ["w605t2"])
        record = json.loads(self.record.read_text())
        self.assertEqual(sorted(a["name"] for a in record["agents"]), ["w605s", "w605t2"])

    def real_brief(self, slug, review):
        """A brief as tools/make_brief.py renders it: the reviewer's through the
        CLI (--review --focus); the worker's through the same render() on the
        real template, since the worker CLI reads the pin from GitHub."""
        import make_brief
        out = Path(self._tmp.name) / f"brief-{'review-' if review else ''}{slug}.md"
        if review:
            focus = Path(self._tmp.name) / "focus.md"
            focus.write_text("## What the slice does\nx\n\n## Check specifically\ny\n")
            subprocess.run([sys.executable, str(Path(make_brief.__file__)), "--review",
                            "--issue", "605", "--slug", slug, "--worktree", self._tmp.name,
                            "--base", "chore/605-retro-process", "--focus", str(focus),
                            "--out", str(out)], check=True, capture_output=True)
        else:
            out.write_text(make_brief.render(make_brief.TEMPLATE.read_text(encoding="utf-8"),
                                             issue=605, slug=slug, worktree=self._tmp.name,
                                             base="chore/605-retro-process"))
        return out

    def test_real_briefs_of_a_two_slice_issue_get_their_slice_and_role(self):
        for slug in ("skill", "tools"):
            for review, role in ((False, "worker"), (True, "reviewer")):
                with self.subTest(slug=slug, role=role):
                    text = self.real_brief(slug, review).read_text()
                    self.assertEqual(herdr_capped_agent.brief_dispatch(text),
                                     herdr_capped_agent.Dispatch(605, slug, role))

    def test_the_reviewer_of_a_slice_whose_worker_is_open_starts(self):
        # The worker stays open for the ticket's life (fix 3), and the other
        # slice's reviewer is open too: neither blocks this reviewer.
        self.seed("w605t", 605)
        record = json.loads(self.record.read_text())
        record["agents"].append(dict(record["agents"][0], name="r605s", slug="skill",
                                     role="reviewer"))
        self.record.write_text(json.dumps(record))
        self.brief = self.real_brief("tools", review=True)
        self.assertEqual(self.start(), 0)
        self.assertEqual(self.started, ["w605t2"])
        roles = {a["name"]: (a["slug"], a["role"])
                 for a in json.loads(self.record.read_text())["agents"]}
        self.assertEqual(roles, {"w605t": ("tools", "worker"), "r605s": ("skill", "reviewer"),
                                 "w605t2": ("tools", "reviewer")})



class HerdrListings(unittest.TestCase):
    """The one-agent guard reads which agents are open from Herdr's own
    listings; a listing it cannot read refuses the start rather than read as
    "none open" and let a second agent in (#605 review of PR #608, finding 2)."""

    def test_the_tui_listing_names_only_its_named_agents(self):
        out = (FIXTURES / "herdr_agent_list.json").read_text()
        self.assertEqual(herdr_capped_agent.tui_agent_names(out), {"w605p"})

    def test_the_app_listing_gives_its_live_terminals(self):
        out = (FIXTURES / "hc_ls.json").read_text()
        self.assertEqual(herdr_capped_agent.app_live_addresses(out), {"t1", "t2", "t3r"})

    def test_a_tui_listing_of_another_shape_refuses(self):
        for out in ("not json", "[]", "{}", '{"result": []}', '{"result": {}}',
                    '{"result": {"agents": {}}}', '{"result": {"agents": ["w605p"]}}'):
            with self.subTest(out=out), self.assertRaises(SystemExit) as raised:
                herdr_capped_agent.tui_agent_names(out)
            self.assertIn(out[:20], str(raised.exception))

    def test_an_app_listing_of_another_shape_refuses(self):
        for out in ("not json", "[]", "{}", '{"terminals": {}}', '{"terminals": ["t1"]}',
                    '{"agents": []}'):
            with self.subTest(out=out), self.assertRaises(SystemExit) as raised:
                herdr_capped_agent.app_live_addresses(out)
            self.assertIn(out[:20], str(raised.exception))


if __name__ == "__main__":
    unittest.main()
