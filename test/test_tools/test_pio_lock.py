"""Pinned behavior for the machine-wide PlatformIO build lock.

tools/pio_lock.py is what makes "one build at a time" a mechanism instead of a
habit, so the two ways it can fail silently are worth pinning: joining the
queue behind a lock it already holds (the nested-flock deadlock, which hangs
forever and has no error to read), and suppressing the lock when it should
have taken it (two builds, one plausible wrong answer). Every test drives the
real script against a lock file in a temp dir — never /tmp/protor2-pio.lock,
which other agents are building under right now.
"""

import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import pio_lock  # noqa: E402

PIO_LOCK = str(Path(pio_lock.__file__).resolve())
HAS_FLOCK = shutil.which("flock") is not None


def child_env(lock: Path, **overrides: str) -> dict[str, str]:
    """A clean environment for a child: nothing the ambient session set.

    The gate itself may be run inside the escape hatch, and inheriting
    PROTOR2_PIO_LOCK_HELD would quietly turn these tests into no-ops.
    PLATFORMIO_CORE_DIR points at the lock's own temp dir, which has no penv,
    so the penv check passes vacuously instead of reading this machine's.
    """
    env = {
        key: value
        for key, value in os.environ.items()
        if not key.startswith(("PROTOR2_PIO_LOCK", "PROTOR2_LOCK_OWNER"))
    }
    env[pio_lock.LOCK_PATH_ENV] = str(lock)
    env["PLATFORMIO_CORE_DIR"] = str(lock.parent)
    env.update(overrides)
    return env


def fake_penv(core: Path, version: str, scons: str) -> None:
    """A penv with just the two files the check reads, as PlatformIO lays them out."""
    (core / "penv").mkdir(parents=True)
    (core / "penv" / "pyvenv.cfg").write_text("home = /usr/bin\nversion_info = 3.14.7\n")
    pkg = core / "penv" / "lib" / "python3.14" / "site-packages" / "platformio"
    pkg.mkdir(parents=True)
    (pkg / "__init__.py").write_text(f"VERSION = ({version})\n")
    (pkg / "dependencies.py").write_text(
        "def get_core_dependencies():\n    return {\n"
        f'        "tool-scons": {scons},\n    }}\n'
    )


def pio_stub(directory: Path, body: str = "") -> str:
    """An executable named `pio` that runs `body` as Python, and its path.

    pio_lock reads -e only from a command whose program is pio, so a test that
    needs an env read runs this instead of the real one.
    """
    stub = directory / "bin" / "pio"
    stub.parent.mkdir(parents=True, exist_ok=True)
    stub.write_text(f"#!{sys.executable}\n{body}\n")
    stub.chmod(0o755)
    return str(stub)


class LockPathHelpers(unittest.TestCase):
    def test_target_comes_from_the_pio_environment_flag(self):
        self.assertEqual(pio_lock.build_target(["pio", "run", "-e", "protoR2"]), "protoR2")
        self.assertEqual(pio_lock.build_target(["pio", "test", "--environment=native"]), "native")

    def test_target_without_an_env_flag_is_not_invented(self):
        # `pio run -t clean` names no env; BUILD_ENV is only set when exported.
        self.assertEqual(pio_lock.build_target(["pio", "run", "-t", "clean"]), "-")


class BuildLockBehavior(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="pio-lock-test-"))
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.lock = self.tmp / "pio.lock"

    def wait_for_record(self, timeout=10.0):
        """Block until the holder has stamped the lock file, or fail the test."""
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if self.lock.exists() and self.lock.read_text().strip():
                return
            time.sleep(0.02)
        self.fail(f"no ownership record appeared in {self.lock} within {timeout}s")

    def run_locked(self, command, env=None, timeout=30):
        return subprocess.run(
            [sys.executable, PIO_LOCK, *command],
            capture_output=True,
            text=True,
            timeout=timeout,
            env=env or child_env(self.lock),
        )

    def test_plain_run_takes_the_lock_and_records_the_holder(self):
        pio = pio_stub(self.tmp)
        proc = self.run_locked([pio, "run", "-e", "protoR2"])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        record = self.lock.read_text()
        self.assertIn("target: protoR2", record)
        self.assertIn(f"command: {pio} run -e protoR2", record)
        self.assertRegex(record, r"pid: \d+")
        self.assertRegex(record, r"worktree: /\S")
        self.assertRegex(record, r"branch: \S")

    def test_the_record_outlives_the_build_that_wrote_it(self):
        # The in-process form tools/slice_verify.py uses. The stale record is
        # the useful part - it is what tells the next agent which target last
        # touched the shared framework pools - so release must not clear it.
        with mock.patch.dict(os.environ, child_env(self.lock), clear=True):
            with pio_lock.build_lock(["pio", "run", "-e", "protoR2"]):
                self.assertIn("target: protoR2", self.lock.read_text())
        self.assertIn("target: protoR2", self.lock.read_text())

    @unittest.skipUnless(HAS_FLOCK, "flock(1) required to build the nested case")
    def test_nesting_under_an_outer_flock_fails_loudly_instead_of_hanging(self):
        # The old convention, typed verbatim: `flock <lockfile> make build`.
        # Without the guard the inner acquire blocks forever, so the subprocess
        # timeout below is itself part of the assertion.
        proc = subprocess.run(
            ["flock", str(self.lock), sys.executable, PIO_LOCK, "true"],
            capture_output=True,
            text=True,
            timeout=30,
            env=child_env(self.lock, PROTOR2_PIO_LOCK_WAIT="600"),
        )
        self.assertEqual(proc.returncode, pio_lock.EXIT_NESTED, proc.stderr)
        self.assertIn("refusing to nest", proc.stderr)
        self.assertIn(f"{pio_lock.HELD_ENV}=1", proc.stderr)

    @unittest.skipUnless(HAS_FLOCK, "flock(1) required to build the nested case")
    def test_the_escape_hatch_suppresses_the_inner_lock(self):
        proc = subprocess.run(
            ["flock", str(self.lock), sys.executable, PIO_LOCK, pio_stub(self.tmp),
             "run", "-e", "native"],
            capture_output=True,
            text=True,
            timeout=30,
            env=child_env(self.lock, PROTOR2_PIO_LOCK_HELD="1"),
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        # Suppressed, but still the holder as far as the next agent is
        # concerned: an outer flock(1) cannot write a record of its own.
        self.assertIn("target: native", self.lock.read_text())

    def test_a_waiter_is_told_who_it_waited_on_before_giving_up(self):
        holder = subprocess.Popen(
            [sys.executable, PIO_LOCK, sys.executable, "-c", "import time; time.sleep(3)"],
            stderr=subprocess.DEVNULL,
            env=child_env(self.lock, PROTOR2_LOCK_OWNER="the other worker"),
        )
        self.addCleanup(holder.wait)
        self.addCleanup(holder.terminate)
        self.wait_for_record()
        proc = self.run_locked(
            ["true"], env=child_env(self.lock, PROTOR2_PIO_LOCK_WAIT="1")
        )
        self.assertEqual(proc.returncode, pio_lock.EXIT_TIMEOUT, proc.stderr)
        self.assertIn("gave up waiting", proc.stderr)
        self.assertIn("owner: the other worker", proc.stderr)

    def test_two_builds_serialise_instead_of_overlapping(self):
        marker = self.tmp / "order.txt"
        script = (
            "import sys, time, pathlib\n"
            "p = pathlib.Path(sys.argv[1])\n"
            "with p.open('a') as fh: fh.write(sys.argv[2] + '-in\\n')\n"
            "time.sleep(0.4)\n"
            "with p.open('a') as fh: fh.write(sys.argv[2] + '-out\\n')\n"
        )
        procs = [
            subprocess.Popen(
                [sys.executable, PIO_LOCK, sys.executable, "-c", script, str(marker), name],
                stderr=subprocess.DEVNULL,
                env=child_env(self.lock),
            )
            for name in ("A", "B")
        ]
        for proc in procs:
            self.assertEqual(proc.wait(timeout=30), 0)
        order = " ".join(marker.read_text().split())
        # Whichever won, its window closes before the other one opens.
        self.assertIn(order, ("A-in A-out B-in B-out", "B-in B-out A-in A-out"))


class PenvPreflight(unittest.TestCase):
    """The penv on the wrong Core fails before the lock, with the fix printed."""

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="pio-lock-penv-"))
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.lock = self.tmp / "pio.lock"

    def run_locked(self):
        return subprocess.run(
            [sys.executable, PIO_LOCK, "true", "-e", "artoo_esp32"],
            capture_output=True, text=True, timeout=30, env=child_env(self.lock),
        )

    def test_a_self_upgraded_penv_is_refused_with_the_fix(self):
        fake_penv(self.tmp, "6, 2, 3", '"~4.41200.0"')
        proc = self.run_locked()
        self.assertEqual(proc.returncode, pio_lock.EXIT_PENV, proc.stderr)
        self.assertIn("holds PlatformIO Core 6.2.3", proc.stderr)
        self.assertIn(f"{self.tmp}/penv/bin/uv pip install --python {self.tmp}/penv/bin/python "
                      "--reinstall-package pioarduino pioarduino==6.2.2", proc.stderr)
        # Refused before the lock: the next agent's record is not ours.
        self.assertFalse(self.lock.exists() and self.lock.read_text().strip())

    def test_both_spellings_of_scons_4111_pass(self):
        for scons in ('"~4.41101.0"',
                      '(\n "https://github.com/pioarduino/scons/releases/"\n'
                      ' "download/4.11.1/scons-local-4.11.1.tar.gz"\n )'):
            with self.subTest(scons=scons):
                shutil.rmtree(self.tmp / "penv", ignore_errors=True)
                fake_penv(self.tmp, "6, 2, 2", scons)
                self.assertIsNone(pio_lock.penv_problem(self.tmp))

    def test_a_core_pinning_another_scons_is_refused(self):
        fake_penv(self.tmp, "6, 2, 2", '"~4.40801.0"')
        self.assertIn("pins tool-scons", pio_lock.penv_problem(self.tmp))

    def test_a_core_dir_with_no_penv_yet_is_not_a_fault(self):
        self.assertIsNone(pio_lock.penv_problem(self.tmp))

    def test_the_build_env_decides_the_core_dir_not_the_callers_shell(self):
        # slice_verify hands the core dir to the child only; a different one
        # exported in the caller's shell must not pick which penv is checked.
        fake_penv(self.tmp, "6, 2, 0", '"~4.41100.0"')
        healthy = self.tmp / "healthy"
        healthy.mkdir()
        with mock.patch.dict(os.environ, child_env(self.lock, PLATFORMIO_CORE_DIR=str(healthy)),
                             clear=True):
            with self.assertRaises(SystemExit) as raised:
                with pio_lock.build_lock(["pio", "run", "-e", "artoo_esp32"],
                                         env={"PLATFORMIO_CORE_DIR": str(self.tmp)}):
                    pass
        self.assertEqual(raised.exception.code, pio_lock.EXIT_PENV)

    def test_the_core_dir_follows_the_registry_when_nothing_is_exported(self):
        with mock.patch.dict(os.environ, {}, clear=True):
            p4 = pio_lock.core_dir_for("firebeetle2")
            artoo = pio_lock.core_dir_for("artoo_esp32")
        self.assertEqual(p4.name, ".platformio-p4")
        self.assertEqual(artoo.name, ".platformio")


class CliCoreDir(unittest.TestCase):
    """The CLI form hands the command the core dir its env builds in (#592).

    Proven on the child's environment only: never by running a P4 build on the
    artoo core. HOME points at a temp dir, so the registry's `~/.platformio-p4`
    resolves there - no penv, nothing of this machine's read.
    """

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="pio-lock-core-"))
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.lock = self.tmp / "pio.lock"

    def core_seen_by(self, target, attached=False, command=None, **overrides):
        # child_env() exports a core dir; this case is about the one left unset.
        env = child_env(self.lock, HOME=str(self.tmp))
        env.pop("PLATFORMIO_CORE_DIR")
        env.pop("BUILD_ENV", None)
        env.update(overrides)
        if command is None:
            probe = "import os; print(os.environ.get('PLATFORMIO_CORE_DIR', 'unset'))"
            command = [pio_stub(self.tmp, probe), "run"]
            for env_name in ([target] if isinstance(target, str) else target or []):
                command += [f"-e{env_name}"] if attached else ["-e", env_name]
        proc = subprocess.run(
            [sys.executable, PIO_LOCK, *command],
            capture_output=True, text=True, timeout=30, env=env,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        return proc.stdout.strip(), proc.stderr

    def test_a_p4_env_gets_the_p4_core(self):
        core, _ = self.core_seen_by("firebeetle2")
        self.assertEqual(core, str(self.tmp / ".platformio-p4"))

    def test_a_p4_env_given_attached_gets_the_p4_core(self):
        # pio reads `-efirebeetle2` as `-e firebeetle2`.
        core, _ = self.core_seen_by("firebeetle2", attached=True)
        self.assertEqual(core, str(self.tmp / ".platformio-p4"))

    def test_an_artoo_env_gets_the_artoo_core(self):
        core, _ = self.core_seen_by("artoo_esp32")
        self.assertEqual(core, str(self.tmp / ".platformio"))

    def test_an_exported_core_dir_is_kept(self):
        mine = self.tmp / "mine"
        core, _ = self.core_seen_by("firebeetle2", PLATFORMIO_CORE_DIR=str(mine))
        self.assertEqual(core, str(mine))

    def test_a_command_with_no_env_is_left_alone(self):
        core, _ = self.core_seen_by(None)
        self.assertEqual(core, "unset")

    def test_a_command_with_no_env_ignores_build_env(self):
        # pio never reads BUILD_ENV and platformio.ini has no default_envs, so
        # this command builds every env: a P4 core here would put the artoo
        # envs into the P4 pool.
        core, stderr = self.core_seen_by(None, BUILD_ENV="firebeetle2")
        self.assertEqual(core, "unset")
        self.assertIn("PLATFORMIO_CORE_DIR left unset", stderr)

    def test_build_env_with_no_env_names_no_p4_core_anywhere(self):
        # The penv check, the pool record and the target field all read the
        # -e rule pin_core_dir uses: an exported BUILD_ENV is labelled as the
        # caller's export and names no core.
        _core, stderr = self.core_seen_by(None, BUILD_ENV="firebeetle2")
        self.assertIn("penv not checked", stderr)
        record = self.lock.read_text()
        self.assertNotIn(".platformio-p4", record)
        self.assertNotIn("pool:", record)
        self.assertIn("target: - (BUILD_ENV=firebeetle2 exported, not passed to pio)", record)

    def test_a_command_that_is_not_pio_names_no_env(self):
        # `-e` is the shell's flag here, not pio's: no env `c` or `-c`, no
        # core, and none of the notes about a pio command without -e.
        shell = 'echo "${PLATFORMIO_CORE_DIR:-unset}"'
        for command in (["sh", "-ec", shell], ["sh", "-e", "-c", shell]):
            with self.subTest(command=command[:-1]):
                core, stderr = self.core_seen_by(None, command=command)
                self.assertEqual(core, "unset")
                self.assertNotIn("names no env", stderr)
                self.assertNotIn("penv not checked", stderr)
                self.assertIn("target: -\n", self.lock.read_text())

    def test_envs_on_two_cores_get_no_core_and_no_pool(self):
        # Any one core would put the other chip's framework into its pool.
        core, stderr = self.core_seen_by(["firebeetle2", "artoo_esp32"])
        self.assertEqual(core, "unset")
        self.assertIn("build in different core dirs", stderr)
        self.assertNotIn("pool:", self.lock.read_text())

    def test_the_pool_record_names_the_pool_the_build_uses(self):
        # The registry and an exported core disagree: the record (and the
        # rebuild warning, which prints the same path) follows the core the
        # build runs in, not the registry's guess. The record line is asserted
        # because the warning depends on this worktree's sdkconfig.defaults.
        mine = self.tmp / "mine"
        self.core_seen_by("firebeetle2", PLATFORMIO_CORE_DIR=str(mine))
        record = self.lock.read_text()
        self.assertIn(f"pool: {mine}/packages/framework-arduinoespressif32-libs\n", record)
        self.assertNotIn(".platformio-p4", record)


class AmbiguousEnvSpelling(unittest.TestCase):
    """A pio command whose -e this module cannot read as pio does is refused (#592).

    click reads `-se firebeetle2` and `-vefirebeetle2` as env firebeetle2, and
    `-a -eartoo_esp32` as -a's value; explicit_envs() read the first two as no
    env and the third as an env. Operator, 2026-12-08: refuse them, never guess
    a pool.
    """

    # Each command, and the token the refusal names.
    REFUSED = (
        (["run", "-vefirebeetle2"], "-vefirebeetle2"),
        (["run", "-se", "firebeetle2"], "-se"),
        (["run", "-sefirebeetle2"], "-sefirebeetle2"),
        (["run", "-a", "-eartoo_esp32"], "-eartoo_esp32"),
        # -p/--port takes a value since PlatformIO Core 6.2 (run/cli.py).
        (["run", "-p", "-eartoo_esp32"], "-eartoo_esp32"),
        (["test", "-a", "--environment=artoo_esp32"], "--environment=artoo_esp32"),
        (["check", "--flags", "-eartoo_esp32"], "-eartoo_esp32"),
    )
    ACCEPTED = (
        (["run", "-e", "firebeetle2"], ".platformio-p4"),
        (["run", "-efirebeetle2"], ".platformio-p4"),
        (["run", "--environment", "firebeetle2"], ".platformio-p4"),
        (["run", "--environment=firebeetle2"], ".platformio-p4"),
        (["run", "-e", "artoo_esp32", "-e", "artoo_esp32"], ".platformio"),
        (["test", "-ftest_native/test_seq_engine", "-e", "firebeetle2"], ".platformio-p4"),
        (["run", "-a", "x", "-e", "firebeetle2"], ".platformio-p4"),
        (["check", "-e", "artoo_esp32", "--flags", "-Wextra"], ".platformio"),
    )

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="pio-lock-spell-"))
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.lock = self.tmp / "pio.lock"
        self.ran = self.tmp / "ran"
        self.stub = pio_stub(
            self.tmp,
            "import os, pathlib\n"
            f"pathlib.Path({str(self.ran)!r}).write_text('ran')\n"
            "print(os.environ.get('PLATFORMIO_CORE_DIR', 'unset'))",
        )

    def run_cli(self, args):
        env = child_env(self.lock, HOME=str(self.tmp))
        env.pop("PLATFORMIO_CORE_DIR")
        env.pop("BUILD_ENV", None)
        return subprocess.run(
            [sys.executable, PIO_LOCK, self.stub, *args],
            capture_output=True, text=True, timeout=30, env=env,
        )

    def test_an_unclear_spelling_is_refused_and_runs_nothing(self):
        for args, token in self.REFUSED:
            with self.subTest(args=args):
                proc = self.run_cli(args)
                self.assertEqual(proc.returncode, 2, proc.stderr)
                self.assertEqual(
                    proc.stderr.strip(),
                    f"pio_lock: spell the env as -e <env> on its own; '{token}' is ambiguous",
                )
                self.assertFalse(self.ran.exists(), "the refused command ran")
                self.assertFalse(self.lock.exists(), "the lock was taken")

    def test_another_subcommand_with_an_e_looking_token_is_refused(self):
        # The option table is run/test/check's: `pkg install -fe` is --force
        # then -e to click, and the table would read -f's value (r592e F2).
        for args, token in (
            (["pkg", "install", "-fe", "firebeetle2"], "-fe"),
            (["pkg", "install", "-e", "firebeetle2"], "-e"),
        ):
            with self.subTest(args=args):
                proc = self.run_cli(args)
                self.assertEqual(proc.returncode, 2, proc.stderr)
                self.assertEqual(
                    proc.stderr.strip(),
                    "pio_lock: reads -e only for pio run/test/check; spell it as pio"
                    " run/test/check, or export PLATFORMIO_CORE_DIR for that env's"
                    f" chip and run it outside pio_lock ('{token}')",
                )
                self.assertFalse(self.ran.exists(), "the refused command ran")
                self.assertFalse(self.lock.exists(), "the lock was taken")

    def test_a_root_option_before_the_subcommand_is_told_to_drop_it(self):
        # `--no-ansi` makes `run` unreadable here; outside the lock with no
        # core is never the advice (a firebeetle2 env would build in the artoo
        # pool).
        proc = self.run_cli(["--no-ansi", "run", "-e", "firebeetle2"])
        self.assertEqual(proc.returncode, 2, proc.stderr)
        self.assertEqual(
            proc.stderr.strip(),
            "pio_lock: reads -e only for pio run/test/check; put no option"
            " before the subcommand ('-e')",
        )
        self.assertFalse(self.ran.exists(), "the refused command ran")

    def test_another_subcommand_without_e_runs_with_no_core(self):
        proc = self.run_cli(["pkg", "list"])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(proc.stdout.strip(), "unset")
        self.assertTrue(self.ran.exists(), "pkg list did not run")

    def test_the_no_env_notes_are_for_run_test_check_only(self):
        # `pio pkg list` neither builds every env nor names a core; `pio run`
        # with no -e does both.
        for args, notes in ((["pkg", "list"], False), (["run"], True)):
            with self.subTest(args=args):
                proc = self.run_cli(args)
                self.assertEqual(proc.returncode, 0, proc.stderr)
                for text in ("names no env with -e", "penv not checked"):
                    if notes:
                        self.assertIn(text, proc.stderr)
                    else:
                        self.assertNotIn(text, proc.stderr)

    def test_the_accepted_spellings_pick_their_core(self):
        for args, core in self.ACCEPTED:
            with self.subTest(args=args):
                proc = self.run_cli(args)
                self.assertEqual(proc.returncode, 0, proc.stderr)
                self.assertEqual(proc.stdout.strip(), str(self.tmp / core))

    def test_the_spellings_against_pios_own_parser(self):
        # pio's click parser is the truth explicit_envs() stands in for. It
        # is importable when PlatformIO Core is installed for this Python;
        # make_context() parses only, it runs nothing.
        try:
            from platformio.check.cli import cli as check_cli
            from platformio.run.cli import cli as run_cli
            from platformio.test.cli import cli as test_cli
        except ImportError as err:
            self.skipTest(f"PlatformIO Core is not importable here: {err}")
        commands = {"run": run_cli, "test": test_cli, "check": check_cli}

        def pio_envs(args):
            command = commands[args[0]]
            ctx = command.make_context(command.name, list(args[1:]))
            return list(ctx.params["environment"])

        for args, _core in self.ACCEPTED:
            with self.subTest(accepted=args):
                self.assertEqual(pio_lock.explicit_envs(["pio", *args]), pio_envs(args))
        for args, _token in self.REFUSED:
            with self.subTest(refused=args):
                # Each refused form is one explicit_envs() would misread.
                self.assertNotEqual(pio_lock.explicit_envs(["pio", *args]), pio_envs(args))
                self.assertIsNotNone(pio_lock.ambiguous_env_token(["pio", *args]))


class PoolRecord(unittest.TestCase):
    """The record says which shared framework pool a build touched, and whether it moved."""

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="pio-lock-pool-"))
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.lock = self.tmp / "pio.lock"
        self.pool = self.tmp / "libs" / "esp32"
        self.pool.mkdir(parents=True)
        (self.pool / "sdkconfig").write_text("CONFIG_X=y\n")
        self.worktree = self.tmp / "wt"
        self.worktree.mkdir()
        import check_framework_envelope as envelope
        patches = [
            mock.patch.object(envelope, "resolved_sdkconfig_path",
                              return_value=self.pool / "sdkconfig"),
            mock.patch.object(pio_lock, "_git", side_effect=lambda args: (
                str(self.worktree) if args[-1] == "--show-toplevel" else "chore/x")),
            mock.patch.dict(os.environ, child_env(self.lock), clear=True),
        ]
        for patch in patches:
            patch.start()
            self.addCleanup(patch.stop)

    def build(self, env_name="artoo_esp32"):
        with pio_lock.build_lock(["pio", "run", "-e", env_name]):
            pass
        return self.lock.read_text()

    def test_a_worktree_without_the_stamp_is_told_it_rebuilds_the_pool(self):
        record = self.build()
        self.assertIn(f"pool: {self.pool}", record)
        self.assertIn("pool_rebuild: expected", record)

    def test_a_stamped_worktree_records_the_pool_without_predicting_a_rebuild(self):
        (self.worktree / "sdkconfig.defaults").write_text("# TASMOTA__0\n")
        record = self.build()
        self.assertIn(f"pool: {self.pool}", record)
        self.assertNotIn("pool_rebuild", record)

    def test_the_next_holder_says_the_pool_moved_under_the_last_build(self):
        self.build()
        os.utime(self.pool / "sdkconfig", (1, 1))  # what a rebuild does to it
        record = self.build()
        self.assertIn(f"previous_build_rebuilt_pool: {self.pool} ({self.worktree} building artoo_esp32)",
                      record)

    def test_an_unmoved_pool_says_nothing(self):
        self.build()
        self.assertNotIn("previous_build_rebuilt_pool", self.build())

    def test_a_target_with_no_overrides_records_no_pool(self):
        self.assertNotIn("pool:", self.build("native"))


if __name__ == "__main__":
    unittest.main()
