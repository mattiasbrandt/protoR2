"""Compiler proof for the chip-target-sized shared constants (#256).

Several numbers in shared code were sized against artoo-esp32's heap and flash
and the ESP32-P4 inherited them verbatim. They are now per chip target. Native
Unity tests (test/test_native/) always build PA_BOARD_ARTOO_ESP32 (platformio.ini
env:native), so a single binary can only ever pin one board's values -- and the
defect is by definition a cross-board fact. It is proven the way
test_board_uart_allocation.py proves the UART allocation: compile the real
headers once under each PA_BOARD value and compare what each actually produces.

Three things are asserted, and the third is the one that matters:

1. Each board's values, written here independently of the headers so a
   copy-paste that converged the two boards cannot also update the expectation.
   The task stacks are the exception: their one home is
   tools/task_stack_recipes.json (ADR 0040, amended 2026-09-27), so the probe
   compares what each board compiles against that, never against a copy here.
2. That the ESP32-P4 arm satisfies the ceilings its derivations claim.
3. That artoo-esp32 and the ESP32-P4 do NOT converge, and that artoo-esp32's
   values are exactly the pre-#256 numbers. Both boards passing their own
   expectation in isolation would still hold if a later edit moved artoo-esp32
   too, which is the failure this ticket is most exposed to.
"""

import json
import os
import sys
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path


REPO_ROOT = Path(__file__).resolve().parents[2]
INCLUDE_DIR = REPO_ROOT / "include"

sys.path.insert(0, str(REPO_ROOT / "tools"))
from check_task_stack_chains import rule_stack  # noqa: E402

# Everything the probed headers pull in, staged into the probe's include path.
# config.h drags the three manifest .inc files and the FireBeetle pin inventory,
# and the role-free chip target and log level headers it includes.
PROBE_HEADER_SET = (
    "config.h",
    "board_capabilities.inc",
    "board_lanes.inc",
    "build_flags.inc",
    "chip_target.h",
    "firebeetle_required_pins.inc",
    "log_buffer.h",
    "log_levels.h",
    "protocol_check.h",
    "seq_tempo.h",
    "seq_store_index.h",
    "seq_store_util.h",
    "sequence_engine.h",
    "sequence_run_evidence.h",
    "task_stack_figures.h",
)

# What each board must produce. Order matches the printf in _probe_source().
EXPECTED_BY_BOARD = {
    # Pre-#256 values, unchanged. Every one was sized against this board's heap,
    # and every one must stay exactly where it is.
    "PA_BOARD_ARTOO_ESP32": {
        # The one entry here that is NOT a pre-#256 value: the operator set the
        # artoo-esp32's Learned Sequence cap to five on 2026-09-25 (ADR 0065
        # amendment, #426), so the filesystem image and the saved sequences fit
        # one 160-block partition. The first refused count is what the real
        # seqStoreCapacityCheck() answers when compiled for this board.
        "seq_store_cap": 5,
        "seq_first_refused_count": 5,
        "seq_index_capacity": 10,
        "seq_file_max_bytes": 12 * 1024,
        "seq_fs_free_floor": 24 * 1024,
        "evid_cmd_len": 48,
        "evid_tx_cap": 32,
        "evid_cleanup_cap": 12,
        "evid_record_bytes": 2204,
        "log_line_max": 128,
        "log_ladder": (16, 20, 24, 48),
        "log_ring_max_lines": 48,
    },
    # Re-derived from the sequence model's own ceilings. See the derivations in
    # include/seq_store_util.h and include/sequence_run_evidence.h.
    "PA_BOARD_FIREBEETLE2": {
        # Ten, unchanged (ADR 0065 amendment): this board's filesystem is
        # 9.88 MB and the web image never competes with the sequences.
        "seq_store_cap": 10,
        "seq_first_refused_count": 10,
        "seq_index_capacity": 10,
        "seq_file_max_bytes": 24 * 1024,
        "seq_fs_free_floor": 48 * 1024,
        "evid_cmd_len": 64,
        "evid_tx_cap": 112,
        "evid_cleanup_cap": 16,
        "evid_record_bytes": 8284,
        # LOG_LINE_MAX is deliberately shared -- its rationale was never a heap
        # argument. Only the depth ladder is per chip.
        "log_line_max": 128,
        "log_ladder": (32, 64, 96, 112),
        "log_ring_max_lines": 112,
    },
}

# Task stacks and their chains, read from the recipe table rather than
# restated. The EXPECTED_BY_BOARD values above are deliberately written out by
# hand, so that a copy-paste converging the two boards cannot also update the
# expectation. The stack figures are the opposite case: they have one home,
# tools/task_stack_recipes.json, which include/task_stack_figures.h is
# generated from, and every hand-written copy of them went stale at the next
# re-derivation (ADR 0040, amended 2026-09-27).
_RECIPES = json.loads(
    (REPO_ROOT / "tools" / "task_stack_recipes.json").read_text(encoding="utf-8")
)
_TASK_BY_KEY = {
    "rc_input_stack": "RCInputTask",
    "audio_stack": "AudioTask",
    "web_events_stack": "WebEvents",
    "console_stack": "Console",
}
STACK_KEYS = tuple(_TASK_BY_KEY)


def _figures_for(chip, field):
    by_task = {entry["task"]: entry for entry in _RECIPES["tasks"]}
    return {
        key: by_task[task]["chips"][chip][field]
        for key, task in _TASK_BY_KEY.items()
    }


P4_STACK_CHAINS = _figures_for("esp32p4", "chain_bytes")
ESP32_STACK_CHAINS = _figures_for("esp32", "chain_bytes")
RECORDED_STACKS = {
    "PA_BOARD_ARTOO_ESP32": _figures_for("esp32", "stack_bytes"),
    "PA_BOARD_FIREBEETLE2": _figures_for("esp32p4", "stack_bytes"),
}

# Boot-path log sites per level, measured from the call closure of setup() plus
# the web bring-up entered from the WiFi event callback, with the task entry
# points excluded. The ESP32-P4 ladder is this count rounded up to the next
# multiple of 16 (include/log_buffer.h carries the table and the method).
BOOT_PATH_LOG_SITES = (20, 55, 96, 104)

# The largest JSON the Learned Sequence format can produce: PC_MAX_STEPS (96)
# steps in each of the two branches, every step a dome command at PC_CMD_MAX
# (63). Measured against ArduinoJson 7.4.3 with the format's own serializer
# shape; see the table in include/seq_store_util.h.
FORMAT_MAX_SEQUENCE_JSON_BYTES = 18843

# The model ceilings the ESP32-P4 run-evidence derivation is taken from, restated
# here so a change to protocol_check.h or sequence_engine.h that invalidates the
# derivation fails the assertion that depends on it instead of silently rebasing
# onto the new value.
PC_MAX_STEPS = 96          # protocol_check.h
PC_CMD_MAX = 63            # protocol_check.h
ENGINE_FINAL_QUEUE = 16    # SeqEngineState::finalQ, sequence_engine.h


class BoardChipSizedConstants(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler_name = os.environ.get("CXX", "c++")
        cls.compiler = shutil.which(compiler_name)
        if cls.compiler is None:
            raise RuntimeError(f"C++ compiler not found: {compiler_name}")
        cls._cache = {}

    @staticmethod
    def _probe_source(board_macro):
        return "\n".join(
            [
                f"#define PA_BOARD {board_macro}",
                # config.h requires these per-env and #errors without them
                # (#244). A probe stands in for a build environment, so it
                # declares what any environment must.
                "#define PA_LOG_LEVEL 2",
                "#define PA_HEAP_PROFILE 0",
                '#include "seq_store_util.h"',
                '#include "sequence_run_evidence.h"',
                '#include "log_buffer.h"',
                '#include "config.h"',
                "#include <cstdio>",
                "int main() {",
                # The real refusal, not the constant: the first index count at
                # which seqStoreCapacityCheck() refuses a new name, with room
                # to spare on every other axis.
                "    unsigned firstRefused = 0;",
                "    while (firstRefused <= SEQ_INDEX_CAPACITY &&",
                "           seqStoreCapacityCheck(true, (uint8_t)firstRefused,",
                "                                 100, 1u << 20).ok) {",
                "        ++firstRefused;",
                "    }",
                '    std::printf("%u %u %u ", (unsigned)SEQ_STORE_CAP,',
                "        firstRefused, (unsigned)SEQ_INDEX_CAPACITY);",
                '    std::printf("%zu %zu %d %d %d %zu %zu %zu %zu %zu %zu %zu '
                '%u %u %u %u\\n",',
                "        (size_t)SEQ_FILE_MAX_BYTES, (size_t)SEQ_FS_FREE_FLOOR,",
                "        (int)SEQ_EVID_CMD_LEN, (int)SEQ_EVID_TX_CAP,",
                "        (int)SEQ_EVID_CLEANUP_CAP, sizeof(SeqRunEvidence),",
                "        LOG_LINE_MAX, LOG_RING_LINES_ERROR, LOG_RING_LINES_WARN,",
                "        LOG_RING_LINES_INFO, LOG_RING_LINES_DEBUG,",
                "        LOG_RING_MAX_LINES,",
                "        (unsigned)RC_INPUT_TASK_STACK_BYTES,",
                "        (unsigned)AUDIO_TASK_STACK_BYTES,",
                "        (unsigned)WEB_EVENTS_TASK_STACK_BYTES,",
                "        (unsigned)CONSOLE_TASK_STACK_BYTES);",
                "    return 0;",
                "}",
                "",
            ]
        )

    def _values(self, board_macro):
        cached = self._cache.get(board_macro)
        if cached is not None:
            return cached
        with tempfile.TemporaryDirectory() as tmp:
            staged = Path(tmp) / "include"
            staged.mkdir()
            for name in PROBE_HEADER_SET:
                shutil.copyfile(INCLUDE_DIR / name, staged / name)
            source_path = Path(tmp) / "chip_sized_constants_probe.cpp"
            source_path.write_text(self._probe_source(board_macro), encoding="utf-8")
            # The store's capacity decision is compiled in for real, once per
            # board, so the refusal is the production function's answer.
            store_util = Path(tmp) / "seq_store_util.cpp"
            shutil.copyfile(REPO_ROOT / "src" / "seq_store_util.cpp", store_util)
            output_path = Path(tmp) / "chip_sized_constants_probe"
            compile_result = subprocess.run(
                [self.compiler, "-std=c++17", "-I", str(staged),
                 f"-DPA_BOARD={board_macro}", "-DPA_LOG_LEVEL=2",
                 "-DPA_HEAP_PROFILE=0",
                 str(source_path), str(store_util), "-o", str(output_path)],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(compile_result.returncode, 0, compile_result.stderr)
            run_result = subprocess.run(
                [str(output_path)], capture_output=True, text=True,
                check=False, timeout=10,
            )
            self.assertEqual(run_result.returncode, 0, run_result.stderr)
        fields = [int(v) for v in run_result.stdout.split()]
        self.assertEqual(len(fields), 19, run_result.stdout)
        store, fields = fields[:3], fields[3:]
        values = {
            "seq_store_cap": store[0],
            "seq_first_refused_count": store[1],
            "seq_index_capacity": store[2],
            "seq_file_max_bytes": fields[0],
            "seq_fs_free_floor": fields[1],
            "evid_cmd_len": fields[2],
            "evid_tx_cap": fields[3],
            "evid_cleanup_cap": fields[4],
            # SeqRunEvidence is scalars and fixed arrays only -- no pointers --
            # so the host's word size does not change its layout and this figure
            # is the one the device pays, twice.
            "evid_record_bytes": fields[5],
            "log_line_max": fields[6],
            "log_ladder": tuple(fields[7:11]),
            "log_ring_max_lines": fields[11],
            "rc_input_stack": fields[12],
            "audio_stack": fields[13],
            "web_events_stack": fields[14],
            "console_stack": fields[15],
        }
        self._cache[board_macro] = values
        return values

    # -- 1. each board's declared values -------------------------------------

    def _declared(self, board_macro):
        """The probed values this file writes out by hand: all but the stacks."""
        return {k: v for k, v in self._values(board_macro).items() if k not in STACK_KEYS}

    def test_artoo_esp32_values_are_unchanged(self):
        self.assertEqual(
            self._declared("PA_BOARD_ARTOO_ESP32"),
            EXPECTED_BY_BOARD["PA_BOARD_ARTOO_ESP32"],
        )

    def test_firebeetle2_values_are_the_re_derived_ones(self):
        self.assertEqual(
            self._declared("PA_BOARD_FIREBEETLE2"),
            EXPECTED_BY_BOARD["PA_BOARD_FIREBEETLE2"],
        )

    def test_each_board_compiles_its_recorded_task_stacks(self):
        """The stacks the probe reads are the recipe's, board by board."""
        for board, stacks in RECORDED_STACKS.items():
            with self.subTest(board=board):
                probed = self._values(board)
                self.assertEqual({k: probed[k] for k in STACK_KEYS}, stacks)

    # -- 2. the ESP32-P4 arm satisfies the ceilings it claims -----------------

    def test_p4_file_cap_holds_the_formats_largest_sequence(self):
        v = self._values("PA_BOARD_FIREBEETLE2")
        self.assertGreaterEqual(
            v["seq_file_max_bytes"], FORMAT_MAX_SEQUENCE_JSON_BYTES,
            "the ESP32-P4 cap must reach the format's own 96+96-step ceiling; "
            "not reaching it is the artoo-esp32 constraint this ticket removes",
        )

    def test_artoo_file_cap_is_below_the_formats_largest_sequence(self):
        """The inherited constraint itself, asserted so it is not read as a bug.

        artoo-esp32 genuinely cannot save a 96+96-step sequence: the raw body,
        the parsed document and the SeqStep staging are live at once and do not
        fit its measured free heap. That is a recorded property of the small
        board, and it is why the cap had to become per chip rather than simply
        be raised for everyone.
        """
        v = self._values("PA_BOARD_ARTOO_ESP32")
        self.assertLess(v["seq_file_max_bytes"], FORMAT_MAX_SEQUENCE_JSON_BYTES)

    def test_p4_evidence_ring_covers_a_whole_non_looping_run(self):
        """96 authored steps less the STEP_END sentinel, plus the drain queue.

        One run executes one branch, so PC_MAX_STEPS - 1 is the most commands
        its authored steps can emit, followed by at most finalQ cleanup actions.
        A ring that holds both captures every non-looping run whole.
        """
        v = self._values("PA_BOARD_FIREBEETLE2")
        self.assertGreaterEqual(
            v["evid_tx_cap"], (PC_MAX_STEPS - 1) + ENGINE_FINAL_QUEUE)
        self.assertGreaterEqual(v["evid_cleanup_cap"], ENGINE_FINAL_QUEUE)

    def test_p4_evidence_entry_holds_the_longest_command_whole(self):
        v = self._values("PA_BOARD_FIREBEETLE2")
        self.assertGreaterEqual(v["evid_cmd_len"], PC_CMD_MAX + 1)

    def test_artoo_evidence_ring_still_truncates(self):
        """The inherited constraint itself, asserted so it is not read as a bug.

        artoo-esp32 holds the record twice in static DRAM and has none to give,
        so both dimensions stay below the model's ceilings and the record says
        so through txOmittedRecentCount / cleanupTruncated. That is the price
        this ticket removes only on the board that can afford to pay it.
        """
        v = self._values("PA_BOARD_ARTOO_ESP32")
        self.assertLess(v["evid_cmd_len"], PC_CMD_MAX + 1)
        self.assertLess(v["evid_tx_cap"], (PC_MAX_STEPS - 1) + ENGINE_FINAL_QUEUE)

    def test_free_floor_covers_a_second_full_size_file_on_both_boards(self):
        for board in EXPECTED_BY_BOARD:
            with self.subTest(board=board):
                v = self._values(board)
                self.assertGreaterEqual(
                    v["seq_fs_free_floor"], v["seq_file_max_bytes"],
                    "the outgoing copy coexists with .tmp.json until the rename",
                )

    def test_p4_log_ladder_retains_the_whole_boot_at_every_level(self):
        """Every rung holds at least the measured boot-path site count.

        That is the ESP32-P4 rule: a post-boot /api/logs fetch answers what
        happened at boot without a serial capture, which is the only channel a
        board still bringing up its network backend reliably has.
        """
        ladder = self._values("PA_BOARD_FIREBEETLE2")["log_ladder"]
        for level, (rung, sites) in enumerate(zip(ladder, BOOT_PATH_LOG_SITES), 1):
            with self.subTest(level=level):
                self.assertGreaterEqual(rung, sites)
                # Rounded up to the next multiple of 16, so no rung may exceed
                # the count by a whole step -- that would be slack, not margin.
                self.assertLess(rung, sites + 16)

    def test_artoo_log_ladder_cannot_retain_the_whole_boot(self):
        """The inherited constraint itself, asserted so it is not read as a bug.

        artoo-esp32's deepest rung is 48 lines against 104 boot-path sites at
        DEBUG, so its ring cannot hold a whole verbose boot. That is the price
        of 42692 B of free heap, and it is why the ladder had to become per chip
        rather than simply be deepened for everyone.
        """
        ladder = self._values("PA_BOARD_ARTOO_ESP32")["log_ladder"]
        self.assertLess(ladder[-1], BOOT_PATH_LOG_SITES[-1])

    def test_p4_deepest_rung_costs_no_more_heap_share_than_artoos(self):
        """Depth is bought with heap, and over-sizing is the dangerous direction.

        A rung costs 2 x depth x LOG_LINE_MAX: the ring plus the /api/logs body
        buffer allocated beside it. Hold the ESP32-P4's deepest rung to no larger
        a share of its measured internal free heap than artoo-esp32's deepest
        rung takes of its own.
        """
        artoo_free_heap = 42692            # config.h task-stack block
        p4_free_heap_after_this_ticket = 102000  # ~114 KB (#245) less 12160 B of
                                                 # static growth from the evidence ring
        artoo = self._values("PA_BOARD_ARTOO_ESP32")
        p4 = self._values("PA_BOARD_FIREBEETLE2")
        artoo_share = (2 * artoo["log_ring_max_lines"] * artoo["log_line_max"]
                       / artoo_free_heap)
        p4_share = (2 * p4["log_ring_max_lines"] * p4["log_line_max"]
                    / p4_free_heap_after_this_ticket)
        self.assertLessEqual(p4_share, artoo_share)
        # And it must still be a real increase in retained history, or the
        # per-chip split bought nothing.
        self.assertGreater(p4["log_ring_max_lines"], artoo["log_ring_max_lines"])

    def test_log_ladder_is_monotone_and_ends_at_the_ring_ceiling(self):
        for board in EXPECTED_BY_BOARD:
            with self.subTest(board=board):
                v = self._values(board)
                ladder = v["log_ladder"]
                self.assertEqual(sorted(ladder), list(ladder),
                                 "depth must not fall as verbosity rises")
                self.assertEqual(ladder[-1], v["log_ring_max_lines"],
                                 "LOG_RING_MAX_LINES bounds the sized ring and the"
                                 " native test storage, so it must equal the"
                                 " deepest rung")

    # -- 3. the regression: the two boards must not converge ------------------

    def test_p4_task_stacks_cover_the_measured_chains(self):
        """ESP32-P4 stacks are the #248 rule applied to the measured chain.

        Under-sizing is the dangerous direction. A constant below chain+25%
        rounded up to 512 is an overrun waiting for a path the HWM has not
        run yet.
        """
        v = self._values("PA_BOARD_FIREBEETLE2")
        for key, chain in P4_STACK_CHAINS.items():
            with self.subTest(key=key):
                self.assertGreaterEqual(v[key], rule_stack(chain))
                self.assertEqual(v[key] % 512, 0)

    def test_p4_webevents_stays_above_the_inherited_6144(self):
        """WebEvents was the overrun original #256 moved, and it still is.

        RCInputTask and AudioTask coincidentally re-derived to artoo's
        literals in 2026-09-01; the 2026-09-13 reopen walk raised both on
        P4, so equality across chips is no longer a property to pin. A later
        edit that "simplified" WebEvents back to 6144 on both chips is still
        the regression that ticket exists to catch.
        """
        artoo = self._values("PA_BOARD_ARTOO_ESP32")
        p4 = self._values("PA_BOARD_FIREBEETLE2")
        self.assertGreater(p4["web_events_stack"], artoo["web_events_stack"])
        self.assertGreater(p4["web_events_stack"], 6144)
        self.assertGreater(p4["rc_input_stack"], artoo["rc_input_stack"])
        self.assertGreater(p4["audio_stack"], artoo["audio_stack"])

    def test_artoo_task_stacks_are_not_below_the_measured_chains(self):
        """ESP32 stacks may stay above the rule; they must not drop below the chain.

        Xtensa chains are lower bounds (include/config.h). A value below the
        measured chain would be a proven overrun even on that weaker walk.
        """
        v = self._values("PA_BOARD_ARTOO_ESP32")
        for key, chain in ESP32_STACK_CHAINS.items():
            with self.subTest(key=key):
                self.assertGreaterEqual(v[key], chain)

    def test_the_two_boards_do_not_converge(self):
        artoo = self._values("PA_BOARD_ARTOO_ESP32")
        firebeetle = self._values("PA_BOARD_FIREBEETLE2")
        self.assertNotEqual(artoo, firebeetle)
        # console_stack is deliberately absent: see
        # test_console_stack_is_derived_per_chip_even_where_they_coincide.
        for key in ("seq_store_cap", "seq_file_max_bytes", "seq_fs_free_floor",
                    "evid_cmd_len", "evid_tx_cap", "evid_cleanup_cap",
                    "evid_record_bytes", "log_ring_max_lines",
                    "web_events_stack"):
            with self.subTest(key=key):
                self.assertGreater(
                    firebeetle[key], artoo[key],
                    f"{key}: the ESP32-P4 must not inherit artoo-esp32's sizing",
                )

    def test_console_stack_is_derived_per_chip_even_where_they_coincide(self):
        """The rule is what each arm must follow, not "P4 is the bigger one".

        The Console chains differ per chip (ESP32_STACK_CHAINS vs
        P4_STACK_CHAINS). Between #269 and #226 wave 10 they briefly rounded to
        the same 512-byte step, and a strictly-greater assertion would have read
        that coincidence as the P4 arm inheriting artoo's number - the opposite
        of what happened. So this asserts the thing that actually matters in
        either case: each arm is EXACTLY what the #248 rule gives for its OWN
        measured chain. An arm copied from the other chip fails here the moment
        the chains diverge, and a hand-edited value that clears its chain but
        not the rule fails immediately.
        """
        artoo = self._values("PA_BOARD_ARTOO_ESP32")
        firebeetle = self._values("PA_BOARD_FIREBEETLE2")
        self.assertEqual(
            rule_stack(ESP32_STACK_CHAINS["console_stack"]),
            artoo["console_stack"],
            "the artoo-esp32 Console stack does not follow the #248 rule for its chain",
        )
        self.assertEqual(
            rule_stack(P4_STACK_CHAINS["console_stack"]),
            firebeetle["console_stack"],
            "the ESP32-P4 Console stack does not follow the #248 rule for its chain",
        )
        self.assertNotEqual(
            ESP32_STACK_CHAINS["console_stack"],
            P4_STACK_CHAINS["console_stack"],
            "the two chains became identical - one of them was copied, not measured",
        )

    def test_every_chip_arm_declares_every_constant(self):
        """A third chip target cannot inherit one of these by omission.

        Each per-chip block ends in an #error rather than falling through, so a
        new chip target that forgets one fails at the declaration instead of at
        some unrelated consumer. Assert the #error arm exists rather than
        trusting that it was written.
        """
        for header, needle in (
            ("seq_store_util.h",
             "the Learned Sequence per-file cap has no value for this chip target"),
            ("seq_store_util.h",
             "the Learned Sequence store cap has no value for this board"),
            ("sequence_run_evidence.h",
             "sequence run-evidence ring dimensions have no value for this chip target"),
            ("log_buffer.h",
             "the log ring depth ladder has no value for this chip target"),
            ("task_stack_figures.h",
             "task stack sizes have no value for this chip target"),
        ):
            with self.subTest(header=header):
                text = (INCLUDE_DIR / header).read_text(encoding="utf-8")
                self.assertIn(f'#error "{needle}"', text)


if __name__ == "__main__":
    unittest.main()
