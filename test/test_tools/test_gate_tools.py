"""Pinned behavior for the verification tooling itself.

The slice gate and the mutation verifier are load-bearing evidence producers;
these tests pin the pure decision logic so a regression in either shows up as
a red check instead of as silently wrong evidence. Run via `make test-tools`
or `python3 -m unittest discover -s test/test_tools`; the slice gate runs this
suite as its first check.
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import mutation_verify  # noqa: E402
import slice_verify  # noqa: E402
import suite_pause  # noqa: E402


class SuitePause(unittest.TestCase):
    """#464: the per-slice product suites stay off locally; the override runs them."""

    def setUp(self):
        self._saved = os.environ.pop("PROTOR2_SUITES", None)

    def tearDown(self):
        os.environ.pop("PROTOR2_SUITES", None)
        if self._saved is not None:
            os.environ["PROTOR2_SUITES"] = self._saved

    def test_suites_are_skipped_with_no_end_date(self):
        self.assertTrue(suite_pause.paused())

    def test_override_runs_the_suites(self):
        os.environ["PROTOR2_SUITES"] = "1"
        self.assertFalse(suite_pause.paused())


class TapCountParsing(unittest.TestCase):
    def test_full_summary(self):
        out = "# tests 202\n# suites 0\n# pass 200\n# fail 1\n# cancelled 1\n"
        self.assertEqual(
            slice_verify.parse_tap_counts(out),
            {"tests": 202, "pass": 200, "fail": 1, "cancelled": 1},
        )

    def test_missing_tests_line_is_unparseable(self):
        self.assertIsNone(slice_verify.parse_tap_counts("# pass 5\n# fail 0\n"))

    def test_indented_lines_do_not_match(self):
        # Subtest summaries are indented; only the top-level summary counts.
        self.assertIsNone(slice_verify.parse_tap_counts("  # tests 3\n"))


class NativeSummaryParsing(unittest.TestCase):
    def test_succeeded_form(self):
        out = "1614 test cases: 1614 succeeded"
        self.assertEqual(slice_verify.parse_native_summary(out), (1614, 1614))

    def test_failed_form(self):
        out = "10 test cases: 3 failed"
        self.assertEqual(slice_verify.parse_native_summary(out), (10, 7))

    def test_unparseable(self):
        self.assertIsNone(slice_verify.parse_native_summary("no summary here"))


class StackChainNotes(unittest.TestCase):
    """A passing stack walk's drift note reaches the gate's summary (#592)."""

    def test_a_passing_command_keeps_its_note_lines_as_advisories(self):
        out = ("  WebEvents  3056  within X=3072\n\n"
               "  note: DriveTask: walked 2120 B against the recorded X = 2104 B (+16 B)\n")
        result = slice_verify.check_command_exit(
            "task stack chains", [sys.executable, "-c", f"print({out!r}, end='')"],
            advisory_re=slice_verify.STACK_NOTE_RE)
        self.assertTrue(result.passed)
        self.assertEqual(result.notes, [])
        self.assertEqual(result.advisories,
                         ["DriveTask: walked 2120 B against the recorded X = 2104 B (+16 B)"])

    def test_a_row_without_the_pattern_collects_nothing(self):
        result = slice_verify.check_command_exit(
            "drift", [sys.executable, "-c", "print('  note: not asked for')"])
        self.assertEqual(result.advisories, [])


class VersionJsonPattern(unittest.TestCase):
    def test_matches_stamp_files(self):
        for path in ("data/fw-version.json", "data/fs-version.json"):
            self.assertIsNotNone(slice_verify.VERSION_JSON_RE.match(path))

    def test_ignores_other_files(self):
        for path in ("data/web_api.js", "test/version.json", "src/version.json"):
            self.assertIsNone(slice_verify.VERSION_JSON_RE.match(path))


class PorcelainDirtyPaths(unittest.TestCase):
    def test_version_stamps_are_not_dirty(self):
        text = " M data/fw-version.json\n M data/fs-version.json\n"
        self.assertEqual(slice_verify.porcelain_nonversion_paths(text), [])

    def test_tracked_and_untracked_changes_are_dirty(self):
        text = " M src/main.cpp\n?? tools/new_tool.py\n"
        self.assertEqual(
            slice_verify.porcelain_nonversion_paths(text),
            ["src/main.cpp", "tools/new_tool.py"],
        )

    def test_rename_uses_destination_path(self):
        text = "R  data/old.js -> data/fw-version.json\n"
        self.assertEqual(slice_verify.porcelain_nonversion_paths(text), [])


class ProductionSplit(unittest.TestCase):
    def test_trees_map_to_their_suites(self):
        names = [
            "data/page_bootstrap.js",
            "data/index.html",
            "src/main.cpp",
            "include/config.h",
            "tools/slice_verify.py",
            "test/test_web/test_footer.js",
        ]
        split = slice_verify.production_changes(names)
        self.assertEqual(split["web"], ["data/page_bootstrap.js", "data/index.html"])
        self.assertEqual(split["native"], ["src/main.cpp", "include/config.h"])

    def test_version_stamps_are_not_production(self):
        split = slice_verify.production_changes(
            ["data/fw-version.json", "data/fs-version.json"]
        )
        self.assertEqual(split["web"], [])


class ZeroDeltaGate(unittest.TestCase):
    def test_flat_delta_with_production_changes_fails(self):
        ok, notes = slice_verify.zero_delta_ok(0, ["data/app.js"], False, "web")
        self.assertFalse(ok)
        self.assertTrue(notes)

    def test_flat_delta_without_production_changes_passes(self):
        self.assertEqual(slice_verify.zero_delta_ok(0, [], False, "web"), (True, []))

    def test_growing_delta_passes(self):
        self.assertEqual(
            slice_verify.zero_delta_ok(3, ["data/app.js"], False, "web"), (True, [])
        )

    def test_waiver_passes_with_visible_ack(self):
        ok, notes = slice_verify.zero_delta_ok(0, ["src/main.cpp"], True, "native")
        self.assertTrue(ok)
        self.assertIn("--expect-no-new-tests", notes[0])

    def test_shrinking_delta_is_not_this_checks_business(self):
        # delta < 0 is shrink_ok's business; zero_delta_ok stays out.
        self.assertEqual(
            slice_verify.zero_delta_ok(-2, ["data/app.js"], False, "web"), (True, [])
        )


class TestShrinkWaiver(unittest.TestCase):
    def test_shrinking_total_fails_without_the_waiver(self):
        ok, notes = slice_verify.shrink_ok(-4, False, "web")
        self.assertFalse(ok)
        self.assertIn("--expect-test-shrink", notes[0])

    def test_waiver_passes_with_the_count_in_the_ack(self):
        ok, notes = slice_verify.shrink_ok(-4, True, "web")
        self.assertTrue(ok)
        self.assertIn("shrank by 4", notes[0])
        self.assertIn("ACK (--expect-test-shrink)", notes[0])

    def test_flat_or_growing_total_needs_no_ack(self):
        self.assertEqual(slice_verify.shrink_ok(0, True, "web"), (True, []))
        self.assertEqual(slice_verify.shrink_ok(2, False, "native"), (True, []))

    def test_deleted_file_fails_without_the_waiver(self):
        result = slice_verify.deleted_tests_result(["test/test_web/test_a.js"], False)
        self.assertFalse(result.passed)

    def test_waived_deletion_names_every_file_in_the_ack(self):
        result = slice_verify.deleted_tests_result(
            ["test/test_web/test_a.js", "test/test_web/test_b.js"], True
        )
        self.assertTrue(result.passed)
        self.assertEqual(result.detail, "2")
        self.assertIn("deleted: test/test_web/test_b.js", result.notes)
        self.assertIn("ACK (--expect-test-shrink)", result.notes[-1])

    def test_waiver_with_nothing_deleted_prints_no_ack(self):
        result = slice_verify.deleted_tests_result([], True)
        self.assertTrue(result.passed)
        self.assertEqual(result.notes, [])


class MutationRequirement(unittest.TestCase):
    def test_no_production_js_means_not_required(self):
        result = slice_verify.check_mutations(["data/index.html"], [], False)
        self.assertTrue(result.passed)
        self.assertEqual(result.detail, "not required")

    def test_production_js_without_patches_fails(self):
        result = slice_verify.check_mutations(["data/app.js"], [], False)
        self.assertFalse(result.passed)
        self.assertIn("data/app.js", " ".join(result.notes))

    def test_waiver_passes_with_visible_ack(self):
        result = slice_verify.check_mutations(["data/app.js"], [], True)
        self.assertTrue(result.passed)
        self.assertEqual(result.detail, "ACK (expect-no-mutations)")

    def test_deleted_file_needs_no_patch(self):
        result = slice_verify.check_mutations(
            ["data/wiring_outputs.js"], [], False, frozenset({"data/wiring_outputs.js"})
        )
        self.assertTrue(result.passed)
        self.assertEqual(result.detail, "not required")

    def test_deletion_does_not_excuse_a_changed_file(self):
        result = slice_verify.check_mutations(
            ["data/app.js", "data/gone.js"], [], False, frozenset({"data/gone.js"})
        )
        self.assertFalse(result.passed)
        self.assertIn("data/app.js", " ".join(result.notes))
        self.assertNotIn("data/gone.js", " ".join(result.notes))

    def test_uncovered_files_are_named(self):
        uncovered = slice_verify.uncovered_production_files(
            ["data/app.js", "data/footer.js"],
            {"m1.patch": ["data/app.js"], "m2.patch": []},
        )
        self.assertEqual(uncovered, ["data/footer.js"])

    def test_full_coverage_leaves_nothing_uncovered(self):
        self.assertEqual(
            slice_verify.uncovered_production_files(
                ["data/app.js"], {"m1.patch": ["data/app.js", "data/other.js"]}
            ),
            [],
        )


class MutationEntryExpansion(unittest.TestCase):
    def test_directory_expands_to_sorted_patches(self):
        with tempfile.TemporaryDirectory() as tmp:
            for name in ("b.patch", "a.patch", "notes.md"):
                (Path(tmp) / name).write_text("")
            expanded = slice_verify.expand_mutation_entries([tmp, "single.patch"])
            self.assertEqual(
                expanded,
                [str(Path(tmp) / "a.patch"), str(Path(tmp) / "b.patch"), "single.patch"],
            )


class TimeoutRunner(unittest.TestCase):
    def test_timeout_returns_124_with_note(self):
        proc = slice_verify.run(["sleep", "5"], timeout=1)
        self.assertEqual(proc.returncode, 124)
        self.assertIn("timed out", proc.stderr)


class MutationVerdicts(unittest.TestCase):
    GREEN = {"tests": 202, "pass": 202, "fail": 0, "cancelled": 0}

    def test_green_suite_means_survived(self):
        self.assertEqual(
            mutation_verify.verdict_for(0, self.GREEN, False, False), "SURVIVED"
        )

    def test_assertion_kill(self):
        counts = {"tests": 202, "pass": 197, "fail": 5, "cancelled": 0}
        self.assertEqual(
            mutation_verify.verdict_for(1, counts, True, False), "KILLED"
        )

    def test_cancelled_test_is_a_hang_kill(self):
        counts = {"tests": 202, "pass": 201, "fail": 0, "cancelled": 1}
        self.assertEqual(
            mutation_verify.verdict_for(1, counts, True, False), "KILLED-BY-HANG"
        )

    def test_suite_timeout_is_a_hang_kill(self):
        self.assertEqual(
            mutation_verify.verdict_for(124, {}, False, False), "KILLED-BY-HANG"
        )

    def test_per_test_timeout_failure_is_a_hang_kill(self):
        # node --test-timeout converts a hang into a counted failure whose TAP
        # diagnostic says testTimeoutFailure; that is still not an assertion.
        counts = {"tests": 202, "pass": 201, "fail": 1, "cancelled": 0}
        self.assertEqual(
            mutation_verify.verdict_for(1, counts, True, True), "KILLED-BY-HANG"
        )


class PerFileOutcome(unittest.TestCase):
    """The per-file runner's definition of a kill (#405): unchanged from the
    suite-level one, applied to one file's process instead of the suite's."""

    KILLED_COUNTS = {"tests": 12, "pass": 11, "fail": 1, "cancelled": 0}

    def test_clean_assertion_kill(self):
        self.assertEqual(
            mutation_verify.file_outcome(1, self.KILLED_COUNTS, True, False),
            mutation_verify.KILL,
        )

    def test_cancelled_test_is_a_hang(self):
        counts = {"tests": 12, "pass": 11, "fail": 0, "cancelled": 1}
        self.assertEqual(
            mutation_verify.file_outcome(1, counts, True, False), mutation_verify.HANG
        )

    def test_per_test_timeout_failure_is_a_hang(self):
        self.assertEqual(
            mutation_verify.file_outcome(1, self.KILLED_COUNTS, True, True),
            mutation_verify.HANG,
        )

    def test_runner_timeout_is_a_hang_even_with_a_not_ok(self):
        self.assertEqual(
            mutation_verify.file_outcome(124, self.KILLED_COUNTS, True, False),
            mutation_verify.HANG,
        )

    def test_nonzero_exit_without_a_not_ok_is_not_a_kill(self):
        self.assertEqual(
            mutation_verify.file_outcome(1, {}, False, False), mutation_verify.HANG
        )

    def test_exit_zero_is_green(self):
        counts = {"tests": 12, "pass": 12, "fail": 0, "cancelled": 0}
        self.assertEqual(
            mutation_verify.file_outcome(0, counts, False, False), mutation_verify.GREEN
        )


class PatchVerdictFromFiles(unittest.TestCase):
    def test_every_file_green_survives(self):
        green = mutation_verify.GREEN
        self.assertEqual(mutation_verify.patch_verdict([green, green]), "SURVIVED")

    def test_hang_without_a_kill_is_a_hang_kill(self):
        outcomes = [mutation_verify.GREEN, mutation_verify.HANG]
        self.assertEqual(mutation_verify.patch_verdict(outcomes), "KILLED-BY-HANG")

    def test_assertion_kill_after_a_hang_is_killed(self):
        # The documented loosening: stopping early at a kill never sees a hang
        # in a later file, so a hang elsewhere no longer rejects the patch.
        outcomes = [mutation_verify.HANG, mutation_verify.KILL]
        self.assertEqual(mutation_verify.patch_verdict(outcomes), "KILLED")

    def test_runner_stops_at_the_first_clean_kill(self):
        calls = []

        def fake_run_node(files, timeout):
            calls.append(files[0])
            if files[0] == "b.js":
                return 1, "not ok 1 - b\n# tests 1\n# fail 1\n# cancelled 0\n"
            return 0, "ok 1 - a\n# tests 1\n# pass 1\n# fail 0\n# cancelled 0\n"

        class NoCache:
            def record_duration(self, path, wall_ms):
                pass

        original = mutation_verify.run_node
        mutation_verify.run_node = fake_run_node
        try:
            runs, verdict = mutation_verify.run_likely_set(["a.js", "b.js", "c.js"], NoCache())
        finally:
            mutation_verify.run_node = original
        self.assertEqual(verdict, "KILLED")
        self.assertEqual(calls, ["a.js", "b.js"])
        self.assertEqual(len(runs), 2)


class LikelySet(unittest.TestCase):
    ALL = [
        "test/test_web/test_a.js",
        "test/test_web/test_b.js",
        "test/test_web/test_c.js",
    ]
    MAP = {
        "test/test_web/test_a.js": ["data/page_bootstrap.js", "data/shell.js"],
        "test/test_web/test_b.js": ["data/wiring.js"],
        "test/test_web/test_c.js": [],
    }

    def test_narrows_to_the_files_that_opened_the_patched_file(self):
        selected, widened = mutation_verify.likely_set(["data/wiring.js"], self.MAP, self.ALL)
        self.assertEqual(selected, ["test/test_web/test_b.js"])
        self.assertIsNone(widened)

    def test_union_across_patched_files(self):
        selected, _ = mutation_verify.likely_set(
            ["data/wiring.js", "data/shell.js"], self.MAP, self.ALL
        )
        self.assertEqual(selected, ["test/test_web/test_a.js", "test/test_web/test_b.js"])

    def test_a_file_no_test_opens_widens_to_the_whole_suite(self):
        # A data file no web test opens (diagnostics.js was one until #466
        # merged it away). The empty likely-set is an unknown, and unknowns
        # widen.
        selected, widened = mutation_verify.likely_set(["data/diagnostics.js"], self.MAP, self.ALL)
        self.assertEqual(selected, self.ALL)
        self.assertIsNotNone(widened)

    def test_one_unmapped_file_widens_even_beside_a_mapped_one(self):
        selected, _ = mutation_verify.likely_set(
            ["data/wiring.js", "data/diagnostics.js"], self.MAP, self.ALL
        )
        self.assertEqual(selected, self.ALL)

    def test_a_patched_file_the_tracer_cannot_see_widens(self):
        selected, _ = mutation_verify.likely_set(["data/index.html"], self.MAP, self.ALL)
        self.assertEqual(selected, self.ALL)

    def test_no_map_widens(self):
        selected, _ = mutation_verify.likely_set(["data/wiring.js"], None, self.ALL)
        self.assertEqual(selected, self.ALL)

    def test_a_map_that_missed_a_test_file_widens(self):
        partial = {k: v for k, v in self.MAP.items() if not k.endswith("test_c.js")}
        selected, _ = mutation_verify.likely_set(["data/wiring.js"], partial, self.ALL)
        self.assertEqual(selected, self.ALL)


class ShortestFirst(unittest.TestCase):
    SLOW = "test/test_web/test_status_plate.js"

    def test_unknown_duration_runs_before_the_seeded_slow_file(self):
        # Named to sort after the slow file, so only the seed can put it first.
        ordered = mutation_verify.shortest_first(
            [self.SLOW, "test/test_web/test_zz_new.js"], {}
        )
        self.assertEqual(ordered, ["test/test_web/test_zz_new.js", self.SLOW])

    def test_cached_durations_order_the_rest(self):
        ordered = mutation_verify.shortest_first(
            ["test/test_web/test_b.js", "test/test_web/test_a.js"],
            {"test/test_web/test_b.js": 40, "test/test_web/test_a.js": 900},
        )
        self.assertEqual(ordered, ["test/test_web/test_b.js", "test/test_web/test_a.js"])

    def test_a_measured_time_replaces_the_seed(self):
        ordered = mutation_verify.shortest_first(
            [self.SLOW, "test/test_web/test_a.js"],
            {self.SLOW: 10, "test/test_web/test_a.js": 900},
        )
        self.assertEqual(ordered[0], self.SLOW)


class WebOnlyAllowList(unittest.TestCase):
    def test_a_data_js_only_diff_is_web_only(self):
        self.assertTrue(slice_verify.is_web_only(["data/app.js"]))

    def test_web_tests_docs_css_and_html_stay_web_only(self):
        self.assertTrue(slice_verify.is_web_only([
            "data/app.js", "data/style.css", "data/index.html",
            "test/test_web/test_app.js", "test/test_web/helpers/mini_dom.js",
            "docs/agents/slice-gate.md",
        ]))

    def test_a_diff_that_also_has_src_is_not(self):
        self.assertFalse(slice_verify.is_web_only(["data/app.js", "src/x.cpp"]))

    def test_console_help_is_not_web_only(self):
        # A native test reads data/console_help.txt.
        self.assertFalse(slice_verify.is_web_only(["data/console_help.txt"]))

    def test_data_subdirectories_are_not_web_only(self):
        self.assertFalse(slice_verify.is_web_only(["data/asset-sets/r2/set.json"]))

    def test_an_empty_diff_is_not_web_only(self):
        self.assertFalse(slice_verify.is_web_only([]))


class MutationTableInTheBlock(unittest.TestCase):
    def test_table_keeps_rows_and_drops_the_runner_summary(self):
        stdout = "runner: per file\nmutation  ran  verdict\nm01.patch  3/21  KILLED\n\nmutation gate: PASS\n"
        self.assertEqual(
            slice_verify.mutation_table(stdout),
            ["runner: per file", "mutation  ran  verdict", "m01.patch  3/21  KILLED"],
        )

    def test_the_tracer_is_a_fenced_verifier(self):
        self.assertIn("tools/web_load_trace.cjs", slice_verify.VERIFIER_SCRIPTS)


class SeparateLocks(unittest.TestCase):
    def test_the_web_lock_never_reads_as_holding_the_pio_lock(self):
        pio_lock = sys.modules["pio_lock"]
        self.assertEqual(pio_lock.held_env_for(pio_lock.lock_path()), pio_lock.HELD_ENV)
        self.assertNotEqual(
            pio_lock.held_env_for(slice_verify.WEBTEST_LOCK_PATH), pio_lock.HELD_ENV
        )


class LoadTraceCanary(unittest.TestCase):
    """Pins the Node behaviour the load map rests on.

    tools/web_load_trace.cjs sees a data/ file only because both require() and
    import() read it with fs.readFileSync (Node 26.8.1). If a Node upgrade
    changes that, this goes red here instead of every likely-set silently
    widening - or worse, narrowing.
    """

    TRACER = Path(__file__).resolve().parents[2] / "tools" / "web_load_trace.cjs"

    def test_require_and_import_are_both_recorded(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "data").mkdir()
            (root / "test" / "test_web").mkdir(parents=True)
            (root / "data" / "required.js").write_text("module.exports = 1;\n")
            (root / "data" / "imported.js").write_text("module.exports = 2;\n")
            (root / "data" / "unopened.js").write_text("module.exports = 3;\n")
            (root / "test" / "test_web" / "test_canary.js").write_text(
                'const test = require("node:test");\n'
                'require("../../data/required.js");\n'
                'test("imports", async () => { await import("../../data/imported.js"); });\n'
            )
            (root / "test" / "test_web" / "test_quiet.js").write_text(
                'require("node:test")("opens nothing", () => {});\n'
            )
            out = root / "map.json"
            env = {**os.environ, slice_verify.LOAD_TRACE_ENV: str(out)}
            proc = subprocess.run(
                ["node", "--require", str(self.TRACER), *slice_verify.WEB_TEST_FLAGS,
                 "test/test_web/test_canary.js", "test/test_web/test_quiet.js"],
                cwd=root, env=env, capture_output=True, text=True, timeout=60,
            )
            self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
            self.assertEqual(slice_verify.parse_tap_counts(proc.stdout)["tests"], 2)
            self.assertEqual(json.loads(out.read_text()), {
                "test/test_web/test_canary.js": ["data/imported.js", "data/required.js"],
                "test/test_web/test_quiet.js": [],
            })
            self.assertFalse((root / "map.json.parts").exists())


class GeneratedDataExclusion(unittest.TestCase):
    """data/ holds two unrelated things and the web suite can only answer for one.

    The suite's model is vm.runInNewContext(readFileSync("data/<module>.js"))
    plus tests that read .html; data/console_help.txt is generated text the
    FIRMWARE reads from LittleFS, which no JS-behaviour test can turn red on.
    Before this exclusion, regenerating the help file produced a FAIL that no
    honest test could clear, and #221 had to be waived for it.
    """

    def test_generated_help_text_is_not_web_production(self):
        out = slice_verify.production_changes(["data/console_help.txt"])
        self.assertEqual(out["web"], [])

    def test_browser_js_is_still_web_production(self):
        out = slice_verify.production_changes(["data/app.js"])
        self.assertEqual(out["web"], ["data/app.js"])

    def test_html_is_still_web_production(self):
        # The web suite does read .html - narrowing this rule to *.js would
        # have dropped a real coverage requirement to fix a nuisance.
        out = slice_verify.production_changes(["data/index.html"])
        self.assertEqual(out["web"], ["data/index.html"])

    def test_version_stamps_stay_excluded(self):
        out = slice_verify.production_changes(["data/fw-version.json"])
        self.assertEqual(out["web"], [])


class WaiverIsVisibleInTheBlock(unittest.TestCase):
    """A consumed waiver must leave a note the renderer prints.

    AGENTS.md: an unsanctioned waiver ACK in a worker's block is an automatic
    reject. That rule needs something to detect. zero_delta_ok() has always
    produced the ACK note, but the renderer printed notes only for FAILING
    checks, so a waived run rendered identically to one that never needed a
    waiver.
    """

    def test_waived_zero_delta_passes_with_an_ack_note(self):
        ok, notes = slice_verify.zero_delta_ok(0, ["data/app.js"], True, "web")
        self.assertTrue(ok)
        self.assertTrue(notes, "a consumed waiver must carry an ACK note")
        self.assertIn("ACK", notes[0])

    def test_unwaived_zero_delta_fails(self):
        ok, notes = slice_verify.zero_delta_ok(0, ["data/app.js"], False, "web")
        self.assertFalse(ok)
        self.assertTrue(notes)

    def test_no_production_change_needs_no_waiver_and_no_note(self):
        ok, notes = slice_verify.zero_delta_ok(0, [], False, "web")
        self.assertTrue(ok)
        self.assertEqual(notes, [])


class ExternCheckReadsCode(unittest.TestCase):
    """The "new extern in .cpp" check asks about code, not a comment (#459)."""

    def fails(self, line):
        return slice_verify.code_matches(slice_verify.EXTERN_RE, line)

    def test_extern_in_a_line_comment_passes(self):
        self.assertFalse(self.fails("int x = 0;  // the seam is an extern in a header"))

    def test_extern_in_a_block_comment_line_passes(self):
        self.assertFalse(self.fails(" * the seam is an extern in a header"))

    def test_extern_declaration_fails(self):
        self.assertTrue(self.fails("extern int g_x;"))

    def test_extern_c_passes(self):
        self.assertFalse(self.fails('extern "C" void f();'))


class OldGlossaryNameCheckReadsProse(unittest.TestCase):
    """The glossary's pre-50c74203 name fails wherever it is added, comments too."""

    # Spelled in pieces so this file never carries the name the CI grep refuses.
    OLD = "CONTEXT" + ".md"
    OLD_MAP = "CONTEXT" + "-MAP"

    def fails(self, line):
        return slice_verify.text_matches(slice_verify.OLD_GLOSSARY_RE, line)

    def test_old_name_in_prose_fails(self):
        self.assertTrue(self.fails(f'the term is in {self.OLD} "Wiring"'))

    def test_old_name_in_a_comment_fails(self):
        self.assertTrue(self.fails(f'// ({self.OLD} "Dome Bearing")'))

    def test_old_map_name_fails(self):
        self.assertTrue(self.fails(f"see {self.OLD_MAP}.md"))

    def test_new_name_passes(self):
        self.assertFalse(self.fails('the term is in GLOSSARY.md "Wiring"'))

    def test_unrelated_context_identifier_passes(self):
        self.assertFalse(self.fails("CONTEXT_HANDOFF_RE = re.compile("))


@unittest.skipUnless(shutil.which("node"), "the load smoke runs node")
class LoadSmoke(unittest.TestCase):
    """Check 15: every data/*.js module loads in the web suites' harness,
    suites paused or not. A copy of data/ and the harness, broken one way."""

    ROOT = Path(__file__).resolve().parents[2]

    def copy(self):
        tmp = Path(self.enterContext(tempfile.TemporaryDirectory()))
        shutil.copytree(self.ROOT / "data", tmp / "data")
        shutil.copytree(self.ROOT / "test" / "test_web" / "helpers", tmp / "test" / "test_web" / "helpers")
        return tmp

    def test_the_shipped_modules_all_load(self):
        result = slice_verify.check_load_smoke(self.ROOT)
        self.assertTrue(result.passed, result.notes)
        self.assertRegex(result.detail, r"^\d+ on \d+ pages$")

    def test_a_module_that_throws_at_load_fails_and_is_named(self):
        root = self.copy()
        drive = root / "data" / "drive.js"
        drive.write_text('throw new Error("deliberate break");\n' + drive.read_text())
        result = slice_verify.check_load_smoke(root)
        self.assertFalse(result.passed)
        self.assertEqual(result.detail, "1 throw at load")
        self.assertIn("drive.js (drive.html): Error: deliberate break at drive.js:1", result.notes[0])

    def test_a_missing_stand_in_fails_where_the_module_reaches_for_it(self):
        # #545: a page called a PAApi lookup the stand-in did not pass through.
        root = self.copy()
        words = root / "test" / "test_web" / "helpers" / "shipped_words.cjs"
        words.write_text(words.read_text().replace(
            "return { labelOf, unsetOf,", "return { unsetOf,"))
        result = slice_verify.check_load_smoke(root)
        self.assertFalse(result.passed)
        self.assertTrue(any("labelOf" in note for note in result.notes), result.notes)

    def test_a_module_on_no_page_fails(self):
        root = self.copy()
        (root / "data" / "orphan.js").write_text("window.PAOrphan = {};\n")
        result = slice_verify.check_load_smoke(root)
        self.assertFalse(result.passed)
        self.assertIn("orphan.js (-): on no page's data-scripts", result.notes[0])

    def test_a_clean_report_from_a_failed_run_fails(self):
        # The report line prints, then node exits 1 on a throw at teardown.
        root = self.copy()
        env = root / "test" / "test_web" / "helpers" / "page_module_env.js"
        env.write_text(env.read_text() + '\nprocess.once("beforeExit", () => { throw new Error("harness cleanup failure"); });\n')
        result = slice_verify.check_load_smoke(root)
        self.assertFalse(result.passed)
        self.assertEqual(result.detail, "node exit 1")
        self.assertTrue(any("harness cleanup failure" in note for note in result.notes), result.notes)

    def test_no_report_is_a_failure_not_a_pass(self):
        root = self.copy()
        shutil.rmtree(root / "test")
        result = slice_verify.check_load_smoke(root)
        self.assertFalse(result.passed)
        self.assertTrue(result.detail.startswith("no report (exit "), result.detail)


class RedBaseSelfTests(unittest.TestCase):
    """A failing self-tests row names a red base (retro #531, 2026-12-05)."""

    # `python3 -m unittest discover -q -b` output, Python 3.14, captured.
    OUTPUT = """\
======================================================================
ERROR: test_broken (unittest.loader._FailedTest.test_broken)
----------------------------------------------------------------------
ImportError: Failed to import test module: test_broken

======================================================================
ERROR: test_b (test_m.C.test_b)
----------------------------------------------------------------------
RuntimeError: x

======================================================================
FAIL: test_a (test_m.C.test_a)
----------------------------------------------------------------------
AssertionError: 1 != 2

----------------------------------------------------------------------
Ran 3 tests in 0.000s

FAILED (failures=1, errors=2)
"""

    def test_failing_ids_are_read_in_a_form_that_reruns_them(self):
        self.assertEqual(slice_verify.failing_self_test_ids(self.OUTPUT),
                         ["test_broken", "test_m.C.test_b", "test_m.C.test_a"])

    def test_a_fixture_failure_reruns_its_class_or_module(self):
        out = ("ERROR: setUpClass (test_a.K)\n"
               "ERROR: tearDownClass (test_a.K)\n"
               "ERROR: setUpModule (test_b)\n")
        self.assertEqual(slice_verify.failing_self_test_ids(out), ["test_a.K", "test_b"])

    def test_a_node_failure_is_the_last_node_file_make_ran(self):
        out = "node test/test_tools/a.js\nnode test/test_tools/b.js\nnot ok 1\nmake: *** [Makefile:148] Error 1\n"
        self.assertEqual(slice_verify.failing_self_test_ids(out), ["test/test_tools/b.js"])

    def result(self):
        return slice_verify.CheckResult("gate self-tests", "exit 2", False, ["tail"])

    def test_every_id_failing_on_the_base_is_labelled_red_base_and_still_fails(self):
        r = slice_verify.red_base_result(self.result(), ["m.C.a", "m.C.b"], ["m.C.a", "m.C.b"], "a" * 40)
        self.assertEqual(r.detail, "RED BASE: m.C.a m.C.b fail on aaaaaaaaaaaa")
        self.assertFalse(r.passed)

    def test_some_ids_failing_on_the_base_is_a_plain_fail_with_a_note(self):
        r = slice_verify.red_base_result(self.result(), ["m.C.a", "m.C.b"], ["m.C.a"], "a" * 40)
        self.assertEqual(r.detail, "exit 2")
        self.assertIn("also failing on aaaaaaaaaaaa: m.C.a", r.notes)

    def test_none_failing_on_the_base_leaves_the_row_alone(self):
        r = slice_verify.red_base_result(self.result(), ["m.C.a"], [], "a" * 40)
        self.assertEqual((r.detail, r.notes), ("exit 2", ["tail"]))

    def make_fails(self):
        return subprocess.CompletedProcess(["make"], 2, self.OUTPUT, "")

    def test_a_failed_base_rerun_is_a_note_on_a_plain_fail(self):
        def broken(base_sha, test_ids, repo=None):
            raise RuntimeError("git worktree add failed: no space")
        with mock.patch.object(slice_verify, "run", return_value=self.make_fails()), \
                mock.patch.object(slice_verify, "red_base_ids", broken):
            r = slice_verify.check_self_tests("a" * 40)
        self.assertFalse(r.passed)
        self.assertEqual(r.detail, "exit 2")
        self.assertIn("base re-run failed: git worktree add failed: no space", r.notes)

    def test_a_base_rerun_that_times_out_counts_nothing(self):
        with tempfile.TemporaryDirectory() as tmp:
            tests = Path(tmp) / "test" / "test_tools"
            tests.mkdir(parents=True)
            (tests / "test_m.py").write_text("")
            timed_out = subprocess.CompletedProcess([], 124, "", "timed out")
            with mock.patch.object(slice_verify, "run", return_value=timed_out) as run:
                red, notes = slice_verify.red_ids_in(Path(tmp), ["test_m.C.test_a", "test_m.C.test_b"])
        self.assertEqual(red, [])
        self.assertIn("timed out", notes[0])
        # One process for the directory, not one per id.
        self.assertEqual(run.call_count, 1)

    def test_rerun_on_the_base_in_a_throwaway_worktree_against_real_git(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp) / "repo"
            tests = repo / "test" / "test_tools"
            tests.mkdir(parents=True)
            (tests / "test_red.py").write_text(
                "import unittest\n"
                "class C(unittest.TestCase):\n"
                "    def test_x(self):\n        self.fail('red on the base')\n"
                "    def test_y(self):\n        pass\n"
            )
            git = lambda *a: subprocess.run(  # noqa: E731
                ["git", "-c", "user.email=t@t", "-c", "user.name=t", *a],
                cwd=repo, check=True, capture_output=True, text=True).stdout.strip()
            git("init", "-q")
            git("add", ".")
            git("commit", "-qm", "base")
            base = git("rev-parse", "HEAD")
            # test_new exists only on the slice, and so does test_red's
            # test_added: the base cannot load either, which is not failing.
            ids = ["test_red.C.test_x", "test_red.C.test_y", "test_new.C.test_z",
                   "test_red.C.test_added"]
            self.assertEqual(slice_verify.red_base_ids(base, ids, repo), (["test_red.C.test_x"], []))
            self.assertEqual(len(git("worktree", "list").splitlines()), 1)
            self.assertEqual(slice_verify._BASE_WORKTREES, set())


if __name__ == "__main__":
    unittest.main()
