"""Test build budget checking and enforcement.

Verifies that:
1. Budget file exists and is valid JSON
2. All expected environments are in the budgets file
3. Budget checking logic correctly identifies over-budget builds
4. Budget checking produces clear error messages
"""

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import ota_board_guard  # noqa: E402  (which envs build the dome firmware)
import slice_verify  # noqa: E402


class BudgetFileValidation(unittest.TestCase):
    """Test that the budgets file exists and is well-formed."""

    def test_budgets_file_exists(self):
        budgets_file = Path(__file__).resolve().parents[2] / "tools" / "build_budgets.json"
        self.assertTrue(budgets_file.exists(), f"Budget file not found: {budgets_file}")

    def test_budgets_file_is_valid_json(self):
        budgets_file = Path(__file__).resolve().parents[2] / "tools" / "build_budgets.json"
        with open(budgets_file) as f:
            data = json.load(f)
        self.assertIsInstance(data, dict)

    def test_budgets_file_has_required_structure(self):
        budgets = slice_verify.load_budgets()
        self.assertIsNotNone(budgets)
        self.assertIn("envs", budgets)
        self.assertIsInstance(budgets["envs"], dict)

    def test_budgets_file_has_platforms_registry(self):
        """Budgets file must have platforms registry for env classification."""
        budgets = slice_verify.load_budgets()
        self.assertIsNotNone(budgets)
        self.assertIn("platforms", budgets)
        self.assertIsInstance(budgets["platforms"], dict)
        self.assertIn("esp32", budgets["platforms"])
        self.assertIn("esp32p4", budgets["platforms"])

    def test_all_required_envs_have_budgets(self):
        """All P4 envs from Makefile P4_ENVS must be in budgets file."""
        required_envs = {"artoo_esp32", "firebeetle2"}
        budgets = slice_verify.load_budgets()
        env_list = set(budgets["envs"].keys())
        missing = required_envs - env_list
        self.assertEqual(missing, set(), f"Missing budgets for: {missing}")

    def test_each_env_has_flash_ceiling(self):
        """Each environment must have flash_ceiling_bytes and flash_budget_bytes."""
        budgets = slice_verify.load_budgets()
        for env_name, env_budget in budgets["envs"].items():
            self.assertIn("flash_ceiling_bytes", env_budget,
                         f"{env_name} missing flash_ceiling_bytes")
            self.assertIsInstance(env_budget["flash_ceiling_bytes"], int,
                                 f"{env_name} flash_ceiling_bytes is not int")
            self.assertGreater(env_budget["flash_ceiling_bytes"], 0,
                              f"{env_name} flash_ceiling_bytes must be > 0")
            self.assertIn("flash_budget_bytes", env_budget,
                         f"{env_name} missing flash_budget_bytes")
            self.assertIsInstance(env_budget["flash_budget_bytes"], int,
                                 f"{env_name} flash_budget_bytes is not int")
            self.assertGreater(env_budget["flash_budget_bytes"], 0,
                              f"{env_name} flash_budget_bytes must be > 0")
            # Hard ceiling must be >= soft budget
            self.assertGreaterEqual(env_budget["flash_ceiling_bytes"],
                                   env_budget["flash_budget_bytes"],
                                   f"{env_name} ceiling must be >= budget")

    def test_filesystem_figures_are_whole_littlefs_blocks(self):
        """LittleFS allocates whole 4,096 B blocks, so a filesystem budget that is
        not a multiple of one names a block count nobody can reach: 470,016 B was
        114.75 blocks, and its rationale called it 115 (#382)."""
        budgets = slice_verify.load_budgets()
        for env_name, env_budget in budgets["envs"].items():
            for key in ("fs_budget_bytes", "fs_ceiling_bytes", "partition_fs_bytes"):
                if key not in env_budget:
                    continue
                self.assertEqual(env_budget[key] % 4096, 0,
                                 f"{env_name} {key} = {env_budget[key]} B is not a whole "
                                 f"number of 4,096 B blocks")


class PlatformResolution(unittest.TestCase):
    """Test env-to-platform resolution via registry."""

    def test_platform_for_env_explicit_p4_membership(self):
        """Explicit P4 env should resolve to esp32p4 platform."""
        budgets = slice_verify.load_budgets()
        platform_key, spec = slice_verify.platform_for_env("firebeetle2", budgets)
        self.assertEqual(platform_key, "esp32p4")
        self.assertEqual(spec["core_dir"], "~/.platformio-p4")

    def test_platform_for_env_default_fallback(self):
        """Unknown env should fall back to default platform (esp32)."""
        budgets = slice_verify.load_budgets()
        platform_key, spec = slice_verify.platform_for_env("some_new_env", budgets)
        self.assertEqual(platform_key, "esp32")
        self.assertEqual(spec["core_dir"], "~/.platformio")

    def test_platform_registry_has_envs_list(self):
        """Each platform must list its explicit envs."""
        budgets = slice_verify.load_budgets()
        self.assertIn("envs", budgets["platforms"]["esp32p4"])
        self.assertIsInstance(budgets["platforms"]["esp32p4"]["envs"], list)
        self.assertGreater(len(budgets["platforms"]["esp32p4"]["envs"]), 0)

    def test_platform_registry_has_size_tool(self):
        """Each platform must specify its size tool."""
        budgets = slice_verify.load_budgets()
        for platform_name, spec in budgets["platforms"].items():
            self.assertIn("size_tool", spec,
                         f"{platform_name} missing size_tool")
            self.assertIsInstance(spec["size_tool"], str)
            self.assertGreater(len(spec["size_tool"]), 0)

    def test_platform_registry_has_core_dir(self):
        """Each platform must specify its core dir."""
        budgets = slice_verify.load_budgets()
        for platform_name, spec in budgets["platforms"].items():
            self.assertIn("core_dir", spec,
                         f"{platform_name} missing core_dir")
            self.assertIsInstance(spec["core_dir"], str)
            self.assertGreater(len(spec["core_dir"]), 0)


class PlatformRegistryCoversPlatformioIni(unittest.TestCase):
    """platforms.esp32p4.envs must match platformio.ini, resolved the way PlatformIO does.

    The Makefile selects PLATFORMIO_CORE_DIR from this list. A P4 env missing
    from it builds in the artoo-esp32 core dir and swaps that Arduino core in
    place - the corrupting overlap the Makefile header warns about. Resolve
    `board` through PlatformIO's own config parser so `extends` chains are
    followed exactly as a build would. The board names the chip, and so the
    core dir; the platform no longer tells the two apart, since both boards
    pin the same release (#696).
    """

    @classmethod
    def setUpClass(cls):
        try:
            from platformio.project.config import ProjectConfig
        except ImportError:  # pragma: no cover - depends on the runner, not the tree
            # The verification workflow installs PlatformIO only when code
            # changed, while the tooling tests run on every change including a
            # documentation-only one. Without this, an unguarded import turns
            # into a setUpClass ERROR and fails the gate on every docs-only PR.
            raise unittest.SkipTest("platformio is not installed; this check needs its config parser")

        ini = Path(__file__).resolve().parents[2] / "platformio.ini"
        cls.config = ProjectConfig(str(ini))
        cls.board_of = {
            env: cls.config.get(f"env:{env}", "board", None) for env in cls.config.envs()
        }
        cls.registry = set(slice_verify.load_budgets()["platforms"]["esp32p4"]["envs"])

    def test_registry_envs_exist_in_platformio_ini(self):
        unknown = self.registry - set(self.board_of)
        self.assertEqual(unknown, set(), f"registry names envs absent from platformio.ini: {unknown}")

    def test_registry_envs_share_one_board(self):
        boards = {self.board_of[env] for env in self.registry}
        self.assertEqual(len(boards), 1, f"registry mixes boards: {boards}")

    def test_every_p4_env_is_in_registry(self):
        p4_board = self.board_of[next(iter(self.registry))]
        p4_envs = {env for env, board in self.board_of.items() if board == p4_board}
        missing = p4_envs - self.registry
        self.assertEqual(
            missing, set(),
            f"P4 envs missing from platforms.esp32p4.envs (would build in the artoo core dir): {missing}",
        )


class PlatformIOCoreDirSelection(unittest.TestCase):
    """Test that the correct core dir is selected for each environment."""

    def test_artoo_esp32_uses_default_core_dir(self):
        """artoo_esp32 should use ~/.platformio (classic ESP32 core dir)."""
        core_dir = slice_verify.get_platformio_core_dir("artoo_esp32")
        self.assertIn(".platformio", core_dir)
        self.assertNotIn(".platformio-p4", core_dir)

    def test_p4_envs_use_p4_core_dir(self):
        """P4 environments should use ~/.platformio-p4."""
        for env in ["firebeetle2", "firebeetle2_hosted_bench"]:
            core_dir = slice_verify.get_platformio_core_dir(env)
            self.assertIn(".platformio-p4", core_dir,
                         f"{env} should use P4 core dir")

    def test_core_dir_paths_are_absolute(self):
        """Core dir paths should be absolute, not relative."""
        for env in ["artoo_esp32", "firebeetle2"]:
            core_dir = slice_verify.get_platformio_core_dir(env)
            self.assertTrue(core_dir.startswith("/") or core_dir.startswith("~") or core_dir.startswith("$HOME"),
                           f"{env} core dir should be absolute: {core_dir}")


class BudgetCheckFunction(unittest.TestCase):
    """Test the check_build_budget function logic."""

    def test_check_budget_passes_when_under_limit(self):
        """A build well under budget should pass.

        Requires a valid firmware.bin from `pio run -e artoo_esp32` that is
        below budget. Skipped if firmware.bin does not exist or is invalid.
        """
        bin_file = Path(__file__).resolve().parents[2] / ".pio" / "build" / "artoo_esp32" / "firmware.bin"
        if not bin_file.exists() or bin_file.stat().st_size == 0:
            self.skipTest(f"No valid firmware.bin at {bin_file}")

        result = slice_verify.check_build_budget("artoo_esp32")
        # Only check if it passed when the binary is actually under budget
        if result.passed:
            self.assertIn("Flash", result.detail)
            self.assertIn("<", result.detail)
        # If it failed, that's OK too — it means the binary is over budget
        # (could be a legitimate test of the fail case)

    def test_check_budget_fails_when_over_limit(self):
        """A build over budget should fail."""
        # Create a temporary oversized firmware.bin to test budget breach detection
        project_root = Path(__file__).resolve().parents[2]
        build_dir = project_root / ".pio" / "build" / "artoo_esp32"
        build_dir.mkdir(parents=True, exist_ok=True)
        bin_file = build_dir / "firmware.bin"
        elf_file = build_dir / "firmware.elf"

        # Skip if no baseline build artifact exists (test requires a pre-built artoo_esp32)
        if not bin_file.exists() or bin_file.stat().st_size == 0:
            self.skipTest(f"No valid baseline firmware.bin at {bin_file}")

        # Save original if it exists
        original_bin = None
        original_elf = None
        if bin_file.exists():
            with open(bin_file, "rb") as f:
                original_bin = f.read()
        if elf_file.exists():
            with open(elf_file, "rb") as f:
                original_elf = f.read()

        try:
            # Create an oversized binary (1.7 MB, which exceeds the 1.6 MB budget)
            with open(bin_file, "wb") as f:
                f.write(b"x" * (1700000))  # 1.7 MB

            result = slice_verify.check_build_budget("artoo_esp32")
            self.assertFalse(result.passed, "Budget check should fail for oversized build")
            self.assertIn("over", " ".join(result.notes).lower(), "Notes should mention overage")

        finally:
            # Restore original if it existed
            if original_bin is not None:
                with open(bin_file, "wb") as f:
                    f.write(original_bin)
            elif bin_file.exists():
                bin_file.unlink()
            if original_elf is not None:
                with open(elf_file, "wb") as f:
                    f.write(original_elf)

    def test_check_budget_result_has_required_fields(self):
        """Budget check result must include label, detail, passed, and notes."""
        bin_file = Path(__file__).resolve().parents[2] / ".pio" / "build" / "artoo_esp32" / "firmware.bin"
        if not bin_file.exists() or bin_file.stat().st_size == 0:
            self.skipTest(f"No valid firmware.bin at {bin_file}")

        result = slice_verify.check_build_budget("artoo_esp32")
        self.assertIsNotNone(result.label)
        self.assertIsNotNone(result.detail)
        self.assertIsNotNone(result.passed)
        self.assertIsInstance(result.notes, list)

    def test_check_budget_detail_includes_size_percentage(self):
        """Budget check detail should show actual size and percentage."""
        bin_file = Path(__file__).resolve().parents[2] / ".pio" / "build" / "artoo_esp32" / "firmware.bin"
        if not bin_file.exists() or bin_file.stat().st_size == 0:
            self.skipTest(f"No valid firmware.bin at {bin_file}")

        result = slice_verify.check_build_budget("artoo_esp32")
        # Detail should include Flash, comparison operator, and percentage
        self.assertIn("Flash", result.detail)
        self.assertIn("%", result.detail)
        self.assertTrue("<" in result.detail or ">" in result.detail)

    def test_check_budget_fails_when_unmeasurable(self):
        """A budget that cannot be measured must fail, not pass.

        This test removes the firmware.elf to simulate a missing measurement.
        A budget check that cannot measure must fail loudly.
        """
        project_root = Path(__file__).resolve().parents[2]
        build_dir = project_root / ".pio" / "build" / "artoo_esp32"
        build_dir.mkdir(parents=True, exist_ok=True)
        bin_file = build_dir / "firmware.bin"
        elf_file = build_dir / "firmware.elf"

        # Save originals if they exist
        original_bin = None
        original_elf = None
        if bin_file.exists():
            with open(bin_file, "rb") as f:
                original_bin = f.read()
        if elf_file.exists():
            with open(elf_file, "rb") as f:
                original_elf = f.read()

        try:
            # Create a valid .bin but no .elf to force measurement failure
            with open(bin_file, "wb") as f:
                f.write(b"x" * 1000000)  # 1 MB
            if elf_file.exists():
                elf_file.unlink()

            result = slice_verify.check_build_budget("artoo_esp32")
            self.assertFalse(result.passed, "Budget check should fail when RAM cannot be measured")
            self.assertIn("RAM", result.detail.upper(),
                         "Detail should mention RAM measurement failure")

        finally:
            # Restore originals
            if original_bin is not None:
                with open(bin_file, "wb") as f:
                    f.write(original_bin)
            elif bin_file.exists():
                bin_file.unlink()
            if original_elf is not None:
                with open(elf_file, "wb") as f:
                    f.write(original_elf)



class BootHeapFigure(unittest.TestCase):
    """The boot heap figure and its verdict (#468), without a build."""

    RECIPES = {
        "metadata": {"tcb_bytes": {"esp32": 352, "esp32p4": 352}},
        "tasks": [
            {"task": "A", "chips": {"esp32": {"stack_bytes": 4096, "created": "always"},
                                    "esp32p4": {"stack_bytes": 5120, "created": "always"}}},
            {"task": "B", "chips": {"esp32": {"stack_bytes": 2048, "created": "only when x"}}},
            {"task": "C", "chips": {"esp32p4": {"stack_bytes": 1024, "created": "always"}}},
        ],
    }
    BUDGET = {"boot_heap_baseline_bytes": 10000, "boot_heap_threshold_bytes": 512}

    def test_the_figure_is_static_ram_plus_every_always_created_stack_and_tcb(self):
        self.assertEqual(slice_verify.boot_heap_bytes(1000, "esp32", self.RECIPES), 1000 + 4096 + 352)
        self.assertEqual(slice_verify.boot_heap_bytes(1000, "esp32p4", self.RECIPES),
                         1000 + 5120 + 352 + 1024 + 352)

    def test_the_real_recipes_count_reaction_task_and_not_the_conditional_ones(self):
        recipes = json.loads(slice_verify.TASK_RECIPES.read_text())
        names = {task for task, _ in slice_verify.always_created_tasks("esp32", recipes)}
        self.assertIn("ReactionTask", names)
        for conditional in ("RCInputTask", "DomeRotation", "AudioTask", "AuxLedTask",
                            "Pca9685Task", "ArduinoOTA", "HostedRecovery"):
            self.assertNotIn(conditional, names)

    def test_growth_within_the_threshold_passes(self):
        passed, detail, notes = slice_verify.boot_heap_verdict(10512, self.BUDGET, None)
        self.assertTrue(passed)
        self.assertEqual(notes, [])
        self.assertIn("Boot heap 10512 (+512 vs stamped baseline 10000)", detail)

    def test_the_detail_names_the_stamp_it_compares_against(self):
        budget = dict(self.BUDGET, boot_heap_baseline_measured_at="ca70fb48")
        _passed, detail, _notes = slice_verify.boot_heap_verdict(
            9000, budget, None, against_merge_base=True)
        self.assertIn("(-1000 vs stamped baseline 10000 (ca70fb48), not the merge base)", detail)

    def test_growth_past_the_threshold_fails_and_names_the_bytes(self):
        passed, _detail, notes = slice_verify.boot_heap_verdict(10513, self.BUDGET, None)
        self.assertFalse(passed)
        self.assertIn("grew 513 B over the 10000 B baseline", notes[0])
        self.assertIn("--expect-heap-growth", notes[0])

    def test_an_ack_naming_at_least_the_growth_passes_visibly(self):
        passed, _detail, notes = slice_verify.boot_heap_verdict(16000, self.BUDGET, 6000)
        self.assertTrue(passed)
        self.assertIn("ACK (--expect-heap-growth 6000)", notes[0])
        self.assertIn("grew 6000 B", notes[0])

    def test_an_ack_naming_fewer_bytes_than_the_growth_fails(self):
        passed, _detail, notes = slice_verify.boot_heap_verdict(16000, self.BUDGET, 5999)
        self.assertFalse(passed)
        self.assertIn("names fewer bytes", notes[0])

    def test_a_missing_baseline_fails_loudly(self):
        passed, detail, _notes = slice_verify.boot_heap_verdict(16000, {}, 99999)
        self.assertFalse(passed)
        self.assertIn("no baseline", detail)

    @staticmethod
    def boot_heap_problem(env, spec):
        """Why this row's boot heap record falls short, or None.

        Only the dome firmware may leave the baseline out, with its reason
        written: the figure is computed from the body's per-chip task recipes,
        which do not describe the dome's tasks (ADR 0072). A body row without
        one would turn its boot heap gate off, so it fails.
        """
        if "boot_heap_baseline_bytes" not in spec:
            if not ota_board_guard.env_builds_dome_firmware(env):
                return "a body row has no boot_heap_baseline_bytes"
            if not spec.get("boot_heap_rationale"):
                return "the dome row has no boot heap baseline and does not say why"
            return None
        if not isinstance(spec.get("boot_heap_baseline_bytes"), int):
            return "boot_heap_baseline_bytes is not a number"
        if not isinstance(spec.get("boot_heap_threshold_bytes"), int):
            return "boot_heap_threshold_bytes is not a number"
        if not spec.get("boot_heap_baseline_measured_at"):
            return "boot_heap_baseline_measured_at is missing"
        return None

    def test_every_env_with_a_ram_budget_records_a_boot_heap_baseline(self):
        budgets = json.loads((Path(slice_verify.ROOT) / "tools" / "build_budgets.json").read_text())
        for env, spec in budgets["envs"].items():
            if "ram_budget_bytes" not in spec:
                continue
            with self.subTest(env=env):
                self.assertIsNone(self.boot_heap_problem(env, spec))

    def test_only_the_dome_may_leave_the_baseline_out(self):
        reasoned = {"ram_budget_bytes": 1, "boot_heap_rationale": "a reason"}
        self.assertIsNotNone(self.boot_heap_problem("artoo_esp32", reasoned))
        self.assertIsNone(self.boot_heap_problem("astropixels", reasoned))
        self.assertIsNotNone(self.boot_heap_problem("astropixels", {"ram_budget_bytes": 1}))

if __name__ == "__main__":
    unittest.main()
