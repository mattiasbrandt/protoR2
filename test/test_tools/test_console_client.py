"""Host-provable coverage for tools/console_client.py (#228, #264).

No board is involved anywhere in this file -- every "serial port" here is one
side of a real pty pair (pty.openpty()), and every "terminal" is either a pipe
(not a tty, exercising the is_tty=False skip path) or another pty (a real tty,
exercising the raw-mode enter/restore path). That is enough to drive the real
functions -- open_posix_port(), run_interactive(), interactive_fd() -- through
a real kernel fd without touching hardware or a controlling terminal.

What #228's pin (trap 1) is explicit about: this proves the HOST-SIDE
properties only -- termios save/restore, signal-to-clean-exit, that Ctrl-C
exits locally rather than reaching the serial fd (docs/console.md's already-
documented convention for every other supported Console terminal), and that
open_posix_port() never touches DTR/RTS regardless of the `writable` flag.
Whether attaching this tool to the real artoo-esp32 avoids a reset is #214's
measured, closed result for the underlying open (unchanged here) -- it is not
re-proven by this file, and this file makes no board-reset claim.
"""

import contextlib
import http.server
import importlib.util
import io
import os
import pty
import random
import select
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import termios
import threading
import time
import types
import unittest
import urllib.error
import urllib.parse
from pathlib import Path
from unittest import mock

REPO_ROOT = Path(__file__).resolve().parents[2]
MODULE_PATH = REPO_ROOT / "tools" / "console_client.py"

_spec = importlib.util.spec_from_file_location("console_client", MODULE_PATH)
console_client = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(console_client)


@contextlib.contextmanager
def watchdog(seconds, message):
    """Fail loudly instead of hanging the suite if a blocking call regresses.

    Every test in this file that calls into interactive_fd()/run_interactive()
    with a real blocking select() underneath it is wrapped in this: a signal
    test suite that can hang forever on a regression is worse than one that
    has no coverage there at all, because it takes the whole run down with it
    instead of reporting red.
    """
    def _raise(_signum, _frame):
        raise AssertionError(message)

    old = signal.signal(signal.SIGALRM, _raise)
    signal.alarm(seconds)
    try:
        yield
    finally:
        signal.alarm(0)
        signal.signal(signal.SIGALRM, old)


class OpenPosixPortWritable(unittest.TestCase):
    """The `writable` flag is the only difference from the proven-safe read path."""

    def setUp(self):
        self.master, self.slave = pty.openpty()
        self.slave_path = os.ttyname(self.slave)
        self.addCleanup(self._close_quietly, self.master)
        self.addCleanup(self._close_quietly, self.slave)

    @staticmethod
    def _close_quietly(fd):
        try:
            os.close(fd)
        except OSError:
            pass

    def test_default_open_is_still_read_only(self):
        fd = console_client.open_posix_port(self.slave_path, 115200)
        self.addCleanup(self._close_quietly, fd)
        with self.assertRaises(OSError):
            os.write(fd, b"x")

    def test_writable_open_can_write_and_the_byte_arrives(self):
        fd = console_client.open_posix_port(self.slave_path, 115200, writable=True)
        self.addCleanup(self._close_quietly, fd)
        os.write(fd, b"hi")
        r, _, _ = select.select([self.master], [], [], 2.0)
        self.assertEqual(r, [self.master], "the write-capable fd never reached the pty master")
        self.assertEqual(os.read(self.master, 8), b"hi")

    def test_stale_input_queued_before_open_is_flushed_not_delivered(self):
        # #264: TCIFLUSH runs immediately after termios inside
        # open_posix_port(), in every serial mode. Queue bytes on the
        # master BEFORE opening the slave through this function at all, so
        # they are sitting in the kernel's input queue under whatever line
        # discipline was in effect before this process's raw-mode termios
        # (and the flush) applied -- exactly the "fragment from before this
        # process existed" the flush exists to discard.
        os.write(self.master, b"stale garbage from before this process existed\n")
        time.sleep(0.05)  # let the kernel queue it before open() flushes

        fd = console_client.open_posix_port(self.slave_path, 115200)
        self.addCleanup(self._close_quietly, fd)

        r, _, _ = select.select([fd], [], [], 0.3)
        if r:
            self.fail(f"stale pre-open input was not flushed: {os.read(fd, 256)!r}")


class RunInteractiveDuplex(unittest.TestCase):
    """Drives run_interactive() against real pty/pipe fds, in a background thread."""

    def setUp(self):
        self.serial_master, raw_slave = pty.openpty()
        slave_path = os.ttyname(raw_slave)
        os.close(raw_slave)  # the master fd is what keeps the pty pair alive
        # Reopen the slave through the real code path (open_posix_port), not
        # the bare pty fd: a fresh pty defaults to ONLCR (\n -> \r\n on
        # output), which would make a write of b"help\n" arrive as
        # b"help\r\n" and misrepresent this as run_interactive's behaviour.
        # open_posix_port() clears OPOST, exactly like the real serial port
        # this stands in for.
        self.serial_slave = console_client.open_posix_port(
            slave_path, 115200, writable=True)
        self.stdin_r, self.stdin_w = os.pipe()
        self.stdout_r, self.stdout_w = os.pipe()
        for fd in (self.serial_master, self.serial_slave, self.stdin_r,
                   self.stdin_w, self.stdout_r, self.stdout_w):
            self.addCleanup(self._close_quietly, fd)

    @staticmethod
    def _close_quietly(fd):
        try:
            os.close(fd)
        except OSError:
            pass

    def run_in_thread(self):
        result = {}

        def go():
            result["rc"] = console_client.run_interactive(
                self.serial_slave, self.stdin_r, self.stdout_w)

        t = threading.Thread(target=go, daemon=True)
        t.start()
        return t, result

    def test_stdin_bytes_reach_the_serial_side(self):
        t, result = self.run_in_thread()
        os.write(self.stdin_w, b"help\n")
        r, _, _ = select.select([self.serial_master], [], [], 2.0)
        self.assertEqual(r, [self.serial_master], "typed bytes never reached the serial fd")
        self.assertEqual(os.read(self.serial_master, 64), b"help\n")

        os.write(self.stdin_w, b"\x03")  # local exit key (Ctrl-C)
        t.join(timeout=5)
        self.assertFalse(t.is_alive(), "run_interactive did not exit on Ctrl-C")
        self.assertEqual(result["rc"], 0)

    def test_serial_bytes_reach_stdout(self):
        t, result = self.run_in_thread()
        os.write(self.serial_master, b"< id=1 type=result status=ok\n")
        r, _, _ = select.select([self.stdout_r], [], [], 2.0)
        self.assertEqual(r, [self.stdout_r], "serial bytes never reached stdout")
        self.assertEqual(os.read(self.stdout_r, 64), b"< id=1 type=result status=ok\n")

        os.write(self.stdin_w, b"\x03")
        t.join(timeout=5)
        self.assertEqual(result["rc"], 0)

    def test_bytes_after_the_exit_key_in_the_same_chunk_are_dropped_not_forwarded(self):
        t, result = self.run_in_thread()
        os.write(self.stdin_w, b"ab\x03cd")
        t.join(timeout=5)
        self.assertFalse(t.is_alive())
        self.assertEqual(result["rc"], 0)

        r, _, _ = select.select([self.serial_master], [], [], 1.0)
        self.assertEqual(r, [self.serial_master], "the bytes before Ctrl-C must still be forwarded")
        self.assertEqual(os.read(self.serial_master, 64), b"ab")
        # nothing further arrives -- "cd" (after the escape) must not be sent
        r2, _, _ = select.select([self.serial_master], [], [], 0.3)
        self.assertEqual(r2, [], "bytes typed after Ctrl-C must not reach the serial port")

    def test_ctrl_c_exits_locally_and_is_not_forwarded(self):
        # This is the corrected property: docs/console.md already documents
        # Ctrl-C as the LOCAL client's own exit key for every supported
        # Console terminal ("that is your terminal program's own default
        # key, not something the firmware does"). It must end the loop
        # immediately and must NOT reach the serial side.
        t, result = self.run_in_thread()
        os.write(self.stdin_w, b"\x03")
        t.join(timeout=5)
        self.assertFalse(t.is_alive(), "Ctrl-C did not exit the loop locally")
        self.assertEqual(result["rc"], 0)

        r, _, _ = select.select([self.serial_master], [], [], 0.3)
        self.assertEqual(r, [], "Ctrl-C must not be forwarded to the serial fd")

    def test_returns_1_when_the_serial_side_disappears(self):
        t, result = self.run_in_thread()
        os.close(self.serial_master)  # the "device" vanishes
        t.join(timeout=5)
        self.assertFalse(t.is_alive(), "run_interactive hung instead of detecting the closed port")
        self.assertEqual(result["rc"], 1)


# ---------------------------------------------------------------------------
# embedded-cli's device->screen editor traffic (#267)
#
# Read from lib/embedded-cli/src/embedded_cli.c, not invented: lineBreak
# (:235), escSeqCursorRight/Left (:241/:244), escSeqCursorSave/Restore
# (:247/:250), escSeqInsertChar (:253), escSeqDeleteChar (:256), moveCursor()'s
# "\x1B[<n><dir>", and clearCurrentLine()'s carriage return + spaces + carriage
# return. The composites below are the sequences the library writes for the
# three edits #267 names -- Tab completion, history Up/Down, mid-line
# Backspace -- assembled from those primitives. Their exact composition is not
# what the assertions turn on: the colorizer's contract is that ANY byte
# stream comes out unchanged except for SGR at record line boundaries, so
# these exist to make that claim concrete against realistic traffic.
# ---------------------------------------------------------------------------

CLI_LINE_BREAK = b"\r\n"
CLI_PROMPT = b"> "
CLI_CURSOR_LEFT = b"\x1b[D"
CLI_CURSOR_SAVE = b"\x1b[s"
CLI_CURSOR_RESTORE = b"\x1b[u"
CLI_DELETE_CHAR = b"\x1b[P"


def cli_clear_line(width: int) -> bytes:
    """clearCurrentLine(): carriage return, `width` spaces, carriage return."""
    return b"\r" + b" " * width + b"\r"


# Tab with several candidates: clear the line, list each candidate on its own
# line, reprint the invitation and the buffered command (onAutocompleteRequest).
TAB_COMPLETION_STREAM = (
    cli_clear_line(14)
    + b"system.status.health" + CLI_LINE_BREAK
    + b"system.status.rc" + CLI_LINE_BREAK
    + CLI_PROMPT + b"system.status."
)

# History Up: clear the line, invitation, the recalled command, then the live
# autocompletion pass (cursor save, suggestion tail, spaces over the previous
# suggestion, cursor restore).
HISTORY_UP_STREAM = (
    cli_clear_line(20)
    + CLI_PROMPT + b"drive.action.move"
    + CLI_CURSOR_SAVE + b" speed=" + b"   " + CLI_CURSOR_RESTORE
)

# Backspace mid-line: cursor left, delete character (onControlInput's
# '\b'/0x7F branch), then the live autocompletion pass again.
BACKSPACE_STREAM = (
    CLI_CURSOR_LEFT + CLI_DELETE_CHAR
    + CLI_CURSOR_SAVE + b"h" + CLI_CURSOR_RESTORE
)


def strip_sgr(data: bytes) -> bytes:
    """Remove exactly the three SGR sequences the colorizer may insert."""
    for code in (console_client.SGR_RECORD, console_client.SGR_RECORD_ERR,
                 console_client.SGR_RESET):
        data = data.replace(code.encode("ascii"), b"")
    return data


def feed_in_chunks(colorizer, data: bytes, splits) -> bytes:
    """Feed `data` to `colorizer` split at `splits`, returning everything it
    wrote out, including whatever a final flush() releases."""
    out = bytearray()
    prev = 0
    for point in list(splits) + [len(data)]:
        out += colorizer.feed(data[prev:point])
        prev = point
    out += colorizer.flush()
    return bytes(out)


class InteractiveRecordColor(unittest.TestCase):
    """#267 defect 2: color in interactive mode.

    run_interactive() is a byte pump whose device->screen direction also
    carries embedded-cli's redraw sequences, so the risk the ticket names is
    corrupting that redraw. The contract InteractiveRecordColorizer keeps
    instead of parsing the stream into lines is asserted here: strip the SGR
    it inserts and you have its input back, byte for byte, whatever the
    chunk boundaries -- which is what makes "the redraw still works" a
    property rather than an opinion.
    """

    def test_disabled_is_a_byte_exact_passthrough(self):
        c = console_client.InteractiveRecordColorizer(enabled=False)
        stream = (b"< id=1 type=result status=err outcome=invalid\r\n"
                  + TAB_COMPLETION_STREAM)

        self.assertEqual(c.feed(stream), stream)
        self.assertEqual(c.flush(), b"", "a disabled colorizer must never hold a byte")
        self.assertIsNone(c.select_timeout(),
                          "a disabled colorizer must never make the caller poll")

    def test_record_line_is_wrapped_in_cyan_inside_its_terminator(self):
        c = console_client.InteractiveRecordColorizer(enabled=True)
        line = b"< id=1 type=field name=heapFree value=42120"

        out = c.feed(line + b"\r\n")

        self.assertEqual(
            out,
            console_client.SGR_RECORD.encode() + line
            + console_client.SGR_RESET.encode() + b"\r\n",
            "the reset must close the record BEFORE its terminator, so the "
            "color never spills onto the next line")

    def test_status_err_record_is_red(self):
        c = console_client.InteractiveRecordColorizer(enabled=True)
        line = b"< id=2 type=result status=err outcome=invalid reason=unknown-operation"

        out = c.feed(line + b"\r\n")

        self.assertTrue(out.startswith(console_client.SGR_RECORD_ERR.encode()))
        self.assertEqual(strip_sgr(out), line + b"\r\n")

    def test_log_lines_prompt_and_redraw_are_never_colored(self):
        c = console_client.InteractiveRecordColorizer(enabled=True)
        stream = (b"[INFO][SafetyMonitor] estop clear\r\n"
                  + CLI_PROMPT + b"system.stat"
                  + TAB_COMPLETION_STREAM + HISTORY_UP_STREAM + BACKSPACE_STREAM)

        out = feed_in_chunks(c, stream, [])

        self.assertEqual(out, stream,
                         "nothing that is not a Console Record may be touched")

    def test_redraw_traffic_survives_every_chunk_boundary(self):
        """The invariant, over the editor traffic #267 names by name, split at
        every single byte boundary: output minus SGR is the input."""
        stream = (
            cli_clear_line(11)
            + b"[WARN] rc link degraded" + CLI_LINE_BREAK
            + CLI_PROMPT + b"system.stat"
            + TAB_COMPLETION_STREAM
            + b"< id=7 type=begin operation=system.status.health\r\n"
            + b"< id=7 type=field name=estop value=false\r\n"
            + b"< id=7 type=end status=err outcome=failed\r\n"
            + HISTORY_UP_STREAM
            + BACKSPACE_STREAM
        )
        self.assertEqual(strip_sgr(stream), stream,
                         "fixture must not itself contain SGR, or the check is circular")

        for split in range(len(stream) + 1):
            c = console_client.InteractiveRecordColorizer(enabled=True)
            out = feed_in_chunks(c, stream, [split])
            self.assertEqual(strip_sgr(out), stream,
                             f"bytes changed when the stream split at {split}")

    def test_the_invariant_holds_for_adversarial_streams(self):
        """The fixtures above are assembled by hand from embedded_cli.c, so
        the invariant should not depend on how faithful they are. This feeds
        pseudo-random streams built from the bytes that actually decide the
        colorizer's state -- the record prefix's own characters, the two
        terminators, ESC and the bracket that starts every cursor sequence --
        at random chunk boundaries, and asserts the same property: strip the
        SGR and the input comes back byte for byte.

        Seeded, so a failure is reproducible rather than a flake."""
        rng = random.Random(20260904)
        alphabet = [b"<", b" ", b"i", b"d", b"=", b"\r", b"\n", b"\x1b",
                    b"[", b"D", b"s", b"u", b"P", b"x", b"1", b"e", b"r"]
        record = b"< id=5 type=result status=err outcome=invalid"
        colored_any = False

        for _ in range(300):
            stream = bytearray()
            while len(stream) < 120:
                if rng.random() < 0.1:
                    stream += record + b"\r\n"
                else:
                    stream += rng.choice(alphabet)
            stream = bytes(stream)
            self.assertEqual(strip_sgr(stream), stream,
                             "generated fixture must not itself contain SGR")

            splits = sorted(rng.sample(range(len(stream) + 1),
                                       k=rng.randint(0, 6)))
            c = console_client.InteractiveRecordColorizer(enabled=True)
            out = feed_in_chunks(c, stream, splits)

            self.assertEqual(strip_sgr(out), stream,
                             f"bytes changed for splits {splits} on {stream!r}")
            colored_any = colored_any or console_client.SGR_RESET.encode() in out

        self.assertTrue(colored_any,
                        "no record was ever colored -- the invariant held vacuously")

    def test_records_are_colored_whatever_the_chunk_boundary(self):
        stream = (b"< id=7 type=begin operation=system.status.health\r\n"
                  b"< id=7 type=end status=err outcome=failed\r\n")

        for split in range(len(stream) + 1):
            c = console_client.InteractiveRecordColorizer(enabled=True)
            out = feed_in_chunks(c, stream, [split])
            self.assertEqual(out.count(console_client.SGR_RECORD.encode()), 1,
                             f"split at {split} lost the ordinary record's color")
            self.assertEqual(out.count(console_client.SGR_RECORD_ERR.encode()), 1,
                             f"split at {split} lost the error record's color")
            self.assertEqual(out.count(console_client.SGR_RESET.encode()), 2,
                             f"split at {split} left a color unclosed")

    def test_sgr_is_inserted_only_at_a_line_boundary(self):
        """An SGR opener may only appear at the very start of the stream or
        directly after a CR or LF -- the one position at which an escape
        sequence provably cannot be in progress, which is what keeps the
        insertion out of the middle of a cursor sequence."""
        stream = (BACKSPACE_STREAM
                  + b"< id=9 type=item value=drive.action.move\r\n"
                  + HISTORY_UP_STREAM
                  + b"< id=9 type=end status=ok outcome=completed\r\n")
        c = console_client.InteractiveRecordColorizer(enabled=True)
        out = feed_in_chunks(c, stream, [])

        for code in (console_client.SGR_RECORD.encode(),
                     console_client.SGR_RECORD_ERR.encode()):
            start = 0
            while True:
                at = out.find(code, start)
                if at == -1:
                    break
                self.assertTrue(at == 0 or out[at - 1:at] in (b"\r", b"\n"),
                                f"color opened mid-line at offset {at}")
                start = at + len(code)

    def test_a_candidate_that_is_not_a_record_is_released_verbatim(self):
        c = console_client.InteractiveRecordColorizer(enabled=True)

        out = c.feed(b"< idle marker\r\n")

        self.assertEqual(out, b"< idle marker\r\n")
        self.assertEqual(c.flush(), b"")

    def test_a_held_candidate_asks_the_caller_to_poll_and_is_never_lost(self):
        c = console_client.InteractiveRecordColorizer(enabled=True)

        held = c.feed(b"< id")

        self.assertEqual(held, b"", "a candidate prefix must be held, not printed half-colored")
        self.assertEqual(c.select_timeout(), c.HOLD_TIMEOUT_S,
                         "a holding colorizer must make the caller time its select() out")
        self.assertEqual(c.flush(), b"< id", "held bytes must be released verbatim, never dropped")
        self.assertIsNone(c.select_timeout())

    def test_a_record_line_over_the_hold_limit_is_released_uncolored(self):
        c = console_client.InteractiveRecordColorizer(enabled=True)
        prefix = b"< id=1 "
        # One byte short of the limit: still a candidate, still held whole.
        almost = prefix + b"x" * (c.HOLD_LIMIT - len(prefix) - 1)
        self.assertEqual(c.feed(almost), b"", "a candidate under the limit must stay held")
        self.assertEqual(c.select_timeout(), c.HOLD_TIMEOUT_S)

        # The byte that reaches the limit releases the whole hold, uncolored,
        # and the colorizer stops holding rather than growing without bound.
        out = c.feed(b"x")

        self.assertEqual(out, almost + b"x")
        self.assertNotIn(console_client.SGR_RECORD.encode(), out,
                         "a line released at the limit is not a completed record")
        self.assertIsNone(c.select_timeout(), "nothing may still be held at the limit")

        # Whatever follows is ordinary pass-through: nothing is lost.
        tail = b"yyy\r\n"
        self.assertEqual(c.feed(tail), tail)
        self.assertEqual(c.flush(), b"")

    def test_a_record_mid_entry_is_left_alone(self):
        """A record written while the operator is mid-entry does not clear the
        input line (include/console_serial_output.h), so it does not start at
        column 0 and must not be colored as though it did."""
        c = console_client.InteractiveRecordColorizer(enabled=True)
        stream = CLI_PROMPT + b"system.stat" + b"< id=4 type=result status=ok\r\n"

        out = c.feed(stream)

        self.assertEqual(out, stream)


class InteractiveColorEndToEnd(unittest.TestCase):
    """The same thing through run_interactive() itself, over real fds."""

    def setUp(self):
        self.serial_master, raw_slave = pty.openpty()
        slave_path = os.ttyname(raw_slave)
        os.close(raw_slave)
        self.serial_slave = console_client.open_posix_port(slave_path, 115200, writable=True)
        self.stdin_r, self.stdin_w = os.pipe()
        self.stdout_r, self.stdout_w = os.pipe()
        for fd in (self.serial_master, self.serial_slave, self.stdin_r,
                   self.stdin_w, self.stdout_r, self.stdout_w):
            self.addCleanup(self._close_quietly, fd)

    @staticmethod
    def _close_quietly(fd):
        try:
            os.close(fd)
        except OSError:
            pass

    def run_in_thread(self, color):
        result = {}

        def go():
            result["rc"] = console_client.run_interactive(
                self.serial_slave, self.stdin_r, self.stdout_w, color=color)

        t = threading.Thread(target=go, daemon=True)
        t.start()
        return t, result

    def _read_stdout(self, expected_len, timeout=2.0):
        got = bytearray()
        deadline = time.monotonic() + timeout
        while len(got) < expected_len and time.monotonic() < deadline:
            r, _, _ = select.select([self.stdout_r], [], [], 0.2)
            if r:
                got += os.read(self.stdout_r, 4096)
        return bytes(got)

    def test_color_on_records_reach_the_screen_wrapped(self):
        t, result = self.run_in_thread(color=True)
        line = b"< id=1 type=result status=ok outcome=queued"
        os.write(self.serial_master, line + b"\r\n")

        expected = (console_client.SGR_RECORD.encode() + line
                    + console_client.SGR_RESET.encode() + b"\r\n")
        with watchdog(10, "run_interactive never wrote the colored record"):
            self.assertEqual(self._read_stdout(len(expected)), expected)

        os.write(self.stdin_w, b"\x03")
        t.join(timeout=5)
        self.assertEqual(result["rc"], 0)

    def test_color_off_is_byte_identical_to_the_wire(self):
        t, result = self.run_in_thread(color=False)
        wire = b"< id=1 type=result status=err outcome=invalid\r\n"
        os.write(self.serial_master, wire)

        with watchdog(10, "run_interactive never wrote the record"):
            self.assertEqual(self._read_stdout(len(wire)), wire)

        os.write(self.stdin_w, b"\x03")
        t.join(timeout=5)
        self.assertEqual(result["rc"], 0)

    def test_input_stays_byte_exact_with_color_on(self):
        """Non-negotiable: keystrokes reach the firmware unchanged. Color is
        a device->screen concern and must never touch this direction."""
        t, result = self.run_in_thread(color=True)
        typed = b"system.status.health\t\x1b[A\x7f\r"
        os.write(self.stdin_w, typed)

        got = bytearray()
        with watchdog(10, "typed bytes never reached the serial fd"):
            while len(got) < len(typed):
                r, _, _ = select.select([self.serial_master], [], [], 2.0)
                if not r:
                    break
                got += os.read(self.serial_master, 256)
        self.assertEqual(bytes(got), typed)

        os.write(self.stdin_w, b"\x03")
        t.join(timeout=5)
        self.assertEqual(result["rc"], 0)

    def test_a_half_arrived_record_still_reaches_the_screen(self):
        """The hold expires on a quiet port: a partial line is printed
        uncolored rather than sitting invisible until the next byte."""
        t, result = self.run_in_thread(color=True)
        os.write(self.serial_master, b"< id")

        with watchdog(10, "the held candidate was never released"):
            self.assertEqual(self._read_stdout(4), b"< id")

        os.write(self.stdin_w, b"\x03")
        t.join(timeout=5)
        self.assertEqual(result["rc"], 0)


class InteractiveFdTermiosAndSignals(unittest.TestCase):
    """interactive_fd() owns raw-mode enter/restore and signal conversion (trap 2)."""

    def setUp(self):
        self.serial_master, self.serial_slave = pty.openpty()
        self.addCleanup(self._close_quietly, self.serial_master)
        self.addCleanup(self._close_quietly, self.serial_slave)

    @staticmethod
    def _close_quietly(fd):
        try:
            os.close(fd)
        except OSError:
            pass

    def test_skips_termios_when_stdin_is_not_a_tty(self):
        # A pipe is not a tty. If interactive_fd() ever called tty.setraw() on
        # it unconditionally (removing the is_tty guard), tcgetattr()/setraw()
        # raise termios.error on a non-tty fd and this test goes red -- that is
        # the mutation this test is proven against.
        stdin_r, stdin_w = os.pipe()
        stdout_r, stdout_w = os.pipe()
        self.addCleanup(self._close_quietly, stdin_r)
        self.addCleanup(self._close_quietly, stdin_w)
        self.addCleanup(self._close_quietly, stdout_r)
        self.addCleanup(self._close_quietly, stdout_w)

        os.write(stdin_w, b"\x03")

        class FakeStdin:
            def fileno(self):
                return stdin_r

        class FakeStdout:
            def fileno(self):
                return stdout_w

        with mock.patch.object(console_client.sys, "stdin", FakeStdin()), \
             mock.patch.object(console_client.sys, "stdout", FakeStdout()):
            rc = console_client.interactive_fd(self.serial_slave)

        self.assertEqual(rc, 0)

    def test_restores_raw_mode_on_a_real_tty_after_a_clean_exit(self):
        stdin_master, stdin_slave = pty.openpty()
        stdout_r, stdout_w = os.pipe()
        self.addCleanup(self._close_quietly, stdin_master)
        self.addCleanup(self._close_quietly, stdin_slave)
        self.addCleanup(self._close_quietly, stdout_r)
        self.addCleanup(self._close_quietly, stdout_w)

        before = termios.tcgetattr(stdin_slave)

        class FakeStdin:
            def fileno(self):
                return stdin_slave

        class FakeStdout:
            def fileno(self):
                return stdout_w

        def send_exit_key_soon():
            # Written from a delayed thread, not before the call: a pty
            # slave starts in canonical (cooked) mode, and a lone control
            # byte with no trailing newline written while still canonical
            # sits in the kernel's uncommitted-line buffer and is never
            # delivered to a reader -- interactive_fd() must be the one to
            # switch the slave to raw mode (via tty.setraw()) before this
            # byte is written, or it is silently lost rather than read.
            time.sleep(0.2)
            os.write(stdin_master, b"\x03")

        threading.Thread(target=send_exit_key_soon, daemon=True).start()

        with watchdog(5, "interactive_fd() did not exit on Ctrl-C"):
            with mock.patch.object(console_client.sys, "stdin", FakeStdin()), \
                 mock.patch.object(console_client.sys, "stdout", FakeStdout()):
                rc = console_client.interactive_fd(self.serial_slave)

        after = termios.tcgetattr(stdin_slave)
        self.assertEqual(rc, 0)
        self.assertEqual(before, after, "raw mode was entered but not fully restored")

    def test_restores_raw_mode_even_when_the_loop_raises(self):
        # Proves the finally-block guarantee independent of run_interactive's
        # own control flow: force a real exception through interactive_fd()
        # and confirm termios is still put back, and that the exception is
        # propagated rather than swallowed (trap 3).
        stdin_master, stdin_slave = pty.openpty()
        stdout_r, stdout_w = os.pipe()
        self.addCleanup(self._close_quietly, stdin_master)
        self.addCleanup(self._close_quietly, stdin_slave)
        self.addCleanup(self._close_quietly, stdout_r)
        self.addCleanup(self._close_quietly, stdout_w)

        before = termios.tcgetattr(stdin_slave)

        class FakeStdin:
            def fileno(self):
                return stdin_slave

        class FakeStdout:
            def fileno(self):
                return stdout_w

        with mock.patch.object(console_client.sys, "stdin", FakeStdin()), \
             mock.patch.object(console_client.sys, "stdout", FakeStdout()), \
             mock.patch.object(console_client, "run_interactive",
                                side_effect=RuntimeError("boom")):
            with self.assertRaises(RuntimeError):
                console_client.interactive_fd(self.serial_slave)

        after = termios.tcgetattr(stdin_slave)
        self.assertEqual(before, after, "raw mode was not restored after an exception")

    def test_sigterm_is_converted_to_a_clean_exit_not_process_death(self):
        # SIGTERM's default disposition kills the process without running any
        # `finally` block. interactive_fd() must intercept it, or a supervisor
        # (or an operator's `kill`) sending SIGTERM leaves the terminal raw.
        stdin_master, stdin_slave = pty.openpty()  # never written to; loop just blocks
        stdout_r, stdout_w = os.pipe()
        self.addCleanup(self._close_quietly, stdin_master)
        self.addCleanup(self._close_quietly, stdin_slave)
        self.addCleanup(self._close_quietly, stdout_r)
        self.addCleanup(self._close_quietly, stdout_w)

        before = termios.tcgetattr(stdin_slave)

        class FakeStdin:
            def fileno(self):
                return stdin_slave

        class FakeStdout:
            def fileno(self):
                return stdout_w

        def send_sigterm_soon():
            time.sleep(0.2)
            os.kill(os.getpid(), signal.SIGTERM)

        threading.Thread(target=send_sigterm_soon, daemon=True).start()
        with watchdog(10, "interactive_fd() did not return within the watchdog window"):
            with mock.patch.object(console_client.sys, "stdin", FakeStdin()), \
                 mock.patch.object(console_client.sys, "stdout", FakeStdout()):
                rc = console_client.interactive_fd(self.serial_slave)

        after = termios.tcgetattr(stdin_slave)
        self.assertEqual(rc, 0)
        self.assertEqual(before, after, "raw mode was not restored after SIGTERM")
        # The handler interactive_fd() installed must not leak past its own call.
        self.assertEqual(signal.getsignal(signal.SIGTERM), signal.SIG_DFL)


class ReadOrNoneAndWriteAll(unittest.TestCase):
    """Direct coverage for the two non-blocking-fd helpers run_interactive() relies on.

    BlockingIOError is a subclass of OSError (docstring at the call sites), so
    the distinction between "retry, nothing happened" and "the peer is gone" or
    "a real I/O error" is easy to lose by mutation; these drive the helpers
    against real non-blocking pipe fds rather than mocks.
    """

    def test_read_or_none_returns_none_on_a_spurious_non_blocking_wakeup(self):
        r, w = os.pipe()
        os.set_blocking(r, False)
        self.addCleanup(os.close, r)
        self.addCleanup(os.close, w)

        self.assertIsNone(console_client._read_or_none(r, 64))

    def test_read_or_none_returns_the_bytes_when_data_is_available(self):
        r, w = os.pipe()
        self.addCleanup(os.close, r)
        self.addCleanup(os.close, w)
        os.write(w, b"x")

        self.assertEqual(console_client._read_or_none(r, 64), b"x")

    def test_write_all_drains_through_backpressure_via_retry(self):
        # A pipe's kernel buffer is bounded (commonly 64 KiB on Linux). Push
        # more than that through a non-blocking write end so at least one
        # os.write() call inside _write_all() must hit BlockingIOError and
        # retry, and confirm every byte still arrives, in order, rather than
        # being dropped, truncated, or raised as an error.
        r, w = os.pipe()
        os.set_blocking(w, False)
        self.addCleanup(os.close, r)
        self.addCleanup(os.close, w)
        payload = bytes(range(256)) * 1024  # 256 KiB, well past the pipe buffer

        received = {}

        def drain():
            got = bytearray()
            while len(got) < len(payload):
                got.extend(os.read(r, 65536))
            received["data"] = bytes(got)

        t = threading.Thread(target=drain, daemon=True)
        t.start()
        with watchdog(10, "_write_all() did not drain a backpressured pipe"):
            console_client._write_all(w, payload)
            t.join(timeout=9)

        self.assertFalse(t.is_alive(), "the reader thread never saw all the bytes")
        self.assertEqual(received.get("data"), payload)


class FakeConsolePeer:
    """Stands in for the firmware side of a pty pair for scripted-mode tests.

    Runs a background reader thread on the master fd, accumulating bytes
    until a CR/LF (matching a real command line's terminator) and looking
    the decoded line up in `responses` to write back -- or, for raw/key
    tests where there is no line terminator at all, every raw chunk
    received is appended to `raw_received` so a test can assert on the
    exact bytes the "firmware" side saw.
    """

    def __init__(self, master_fd: int, responses: dict[str, bytes] | None = None):
        self.master_fd = master_fd
        self.responses = responses or {}
        self.raw_received: list[bytes] = []
        self._buf = bytearray()
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()

    def _run(self):
        os.set_blocking(self.master_fd, False)
        while not self._stop.is_set():
            r, _, _ = select.select([self.master_fd], [], [], 0.05)
            if not r:
                continue
            try:
                chunk = os.read(self.master_fd, 256)
            except (BlockingIOError, OSError):
                continue
            if not chunk:
                continue
            self.raw_received.append(chunk)
            self._buf.extend(chunk)
            while b"\r" in self._buf or b"\n" in self._buf:
                idx = min((i for i in
                           (self._buf.find(b"\r"), self._buf.find(b"\n"))
                           if i != -1), default=-1)
                if idx == -1:
                    break
                line = bytes(self._buf[:idx]).decode("utf-8", "replace")
                del self._buf[:idx + 1]
                reply = self.responses.get(line)
                if reply is not None:
                    os.write(self.master_fd, reply)

    def close(self):
        self._stop.set()
        self._thread.join(timeout=2)


class ScriptedSerialEngine(unittest.TestCase):
    """#264: SerialTransport's send/reassembly, raw/key, listen, settle, and
    run_scripted()'s exit-code aggregation on the serial path -- against a
    real pty pair and a synthetic peer, never mocked I/O."""

    def setUp(self):
        self.master, self.slave = pty.openpty()
        self.addCleanup(self._close_quietly, self.master)
        self.addCleanup(self._close_quietly, self.slave)
        self.slave_path = os.ttyname(self.slave)
        self.fd = console_client.open_posix_port(self.slave_path, 115200, writable=True)
        self.addCleanup(self._close_quietly, self.fd)

    @staticmethod
    def _close_quietly(fd):
        try:
            os.close(fd)
        except OSError:
            pass

    def _peer(self, responses=None):
        peer = FakeConsolePeer(self.master, responses)
        self.addCleanup(peer.close)
        return peer

    def test_send_reassembles_a_multi_record_group_in_wire_order(self):
        self._peer({
            "system.status.health": (
                b"< id=1 type=begin operation=system.status.health\n"
                b"< id=1 type=field name=estop value=false\n"
                b"< id=1 type=end status=ok outcome=completed\n"
            ),
        })
        transport = console_client.SerialTransport(self.fd, self.slave_path, 115200, settle_seconds=0)

        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            records, closed = transport.send_line("system.status.health", timeout=2.0)

        self.assertTrue(closed)
        self.assertEqual([r.type for r in records], ["begin", "field", "end"])
        self.assertEqual(records[1].fields["name"], "estop")
        printed = out.getvalue()
        self.assertIn("--- send b'system.status.health\\r' ---", printed)
        # Wire order: the marker precedes the echoed records in the transcript.
        self.assertLess(printed.index("--- send"), printed.index("type=begin"))

    def test_a_foreign_id_interleaved_mid_group_never_ends_the_read(self):
        self._peer({
            "system.status.health": (
                b"< id=1 type=begin operation=system.status.health\n"
                b"< id=99 type=result status=ok outcome=queued\n"  # concurrent browser session
                b"< id=1 type=end status=ok outcome=completed\n"
            ),
        })
        transport = console_client.SerialTransport(self.fd, self.slave_path, 115200, settle_seconds=0)

        with contextlib.redirect_stdout(io.StringIO()):
            records, closed = transport.send_line("system.status.health", timeout=2.0)

        self.assertTrue(closed)
        self.assertEqual([r.id for r in records], [1, 1])

    def test_no_closing_record_times_out(self):
        self._peer({
            "system.status.health": b"< id=1 type=begin operation=system.status.health\n",
        })
        transport = console_client.SerialTransport(self.fd, self.slave_path, 115200, settle_seconds=0)

        with contextlib.redirect_stdout(io.StringIO()):
            records, closed = transport.send_line("system.status.health", timeout=0.5)

        self.assertFalse(closed)

    def test_dropped_on_the_closing_record_is_flagged_as_loss_not_timeout(self):
        self._peer({
            "system.status.health": (
                b"< id=1 type=begin operation=system.status.health\n"
                b"< id=1 type=end status=ok outcome=completed dropped=2\n"
            ),
        })
        transport = console_client.SerialTransport(self.fd, self.slave_path, 115200, settle_seconds=0)
        directives = [console_client.Directive("send", "system.status.health", "--send")]

        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            worst = console_client.run_scripted(transport, directives)

        self.assertEqual(worst, console_client.EXIT_LOSS)
        self.assertIn("[LOSS] dropped=2", out.getvalue())

    def test_blank_line_inside_a_group_is_an_anomaly_not_the_loss_signature(self):
        self._peer({
            "system.status.health": (
                b"< id=1 type=begin operation=system.status.health\n"
                b"\n"
                b"< id=1 type=end status=ok outcome=completed\n"
            ),
        })
        transport = console_client.SerialTransport(self.fd, self.slave_path, 115200, settle_seconds=0)
        directives = [console_client.Directive("send", "system.status.health", "--send")]

        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            worst = console_client.run_scripted(transport, directives)

        self.assertEqual(worst, console_client.EXIT_OK,
                          "a blank line alone must never change the exit code")
        self.assertIn("[ANOMALY] blank line inside record group id=1", out.getvalue())

    def test_raw_send_is_byte_exact_and_marked_in_wire_position(self):
        peer = self._peer()
        transport = console_client.SerialTransport(self.fd, self.slave_path, 115200, settle_seconds=0)

        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            transport.send_raw(console_client.unescape_raw("sys\\t"), listen_seconds=0.2)

        self.assertIn(r"--- send b'sys\t' ---", out.getvalue())
        self.assertEqual(b"".join(peer.raw_received), b"sys\t")

    def test_key_directive_sends_the_tab_byte_embedded_cli_expects(self):
        peer = self._peer()
        transport = console_client.SerialTransport(self.fd, self.slave_path, 115200, settle_seconds=0)

        with contextlib.redirect_stdout(io.StringIO()):
            transport.send_raw(console_client.resolve_key_bytes("tab"), listen_seconds=0.2)

        self.assertEqual(b"".join(peer.raw_received), b"\t")

    def test_settle_delays_only_the_first_send(self):
        self._peer({"a": b"< id=1 type=result status=ok outcome=queued\n"})
        transport = console_client.SerialTransport(self.fd, self.slave_path, 115200, settle_seconds=0.3)

        with contextlib.redirect_stdout(io.StringIO()):
            t0 = time.monotonic()
            transport.send_line("a", timeout=2.0)
            first_elapsed = time.monotonic() - t0

            t1 = time.monotonic()
            transport.send_line("a", timeout=2.0)
            second_elapsed = time.monotonic() - t1

        self.assertGreaterEqual(first_elapsed, 0.3)
        self.assertLess(second_elapsed, 0.15, "settle must not repeat after the first send")

    def test_run_scripted_serial_takes_the_worst_exit_code_across_directives(self):
        self._peer({
            "ok-one": b"< id=1 type=result status=ok outcome=queued\n",
            # no response registered for "will-timeout" -- times out by design
        })
        transport = console_client.SerialTransport(self.fd, self.slave_path, 115200, settle_seconds=0)
        directives = [
            console_client.Directive("send", "ok-one", "--send"),
            console_client.Directive("timeout", "0.3", "--timeout"),
            console_client.Directive("send", "will-timeout", "--send"),
        ]

        with contextlib.redirect_stdout(io.StringIO()):
            worst = console_client.run_scripted(transport, directives)

        self.assertEqual(worst, console_client.EXIT_TIMEOUT)

    def test_status_err_alone_never_changes_the_exit_code(self):
        # docs/console-protocol.md's own verdict rule: `line-too-long`,
        # `secret-not-settable`, `out-of-range` etc. are expected RESULTS of
        # rows, not tool failures -- only `dropped=` or a timeout do that.
        self._peer({
            "bad-op": b"< id=1 type=result status=err outcome=invalid reason=unknown-operation\n",
        })
        transport = console_client.SerialTransport(self.fd, self.slave_path, 115200,
                                                     settle_seconds=0)
        directives = [console_client.Directive("send", "bad-op", "--send")]

        with contextlib.redirect_stdout(io.StringIO()):
            worst = console_client.run_scripted(transport, directives)

        self.assertEqual(worst, console_client.EXIT_OK)


class CrLfTerminatedWire(unittest.TestCase):
    """#267: the firmware now terminates every framed serial line with CR LF
    (src/console/console_serial_output.cpp, matching embedded-cli's own
    lineBreak) so records stop staircasing in the raw-mode terminal a Console
    session requires. The scripted parser was already written to tolerate that
    -- SerialTransport._read_group()/_drain_for() rstrip("\r"), the capture
    path rstrip()s -- and #267's acceptance criterion says prove it rather
    than assume it. Everything below feeds the peer CR LF, never a bare LF,
    and asserts on the PARSED values and the printed transcript, which is
    where a surviving CR would show up (a `dropped=2\r` reads as loss for the
    wrong reason; a `dropped=0\r` would read as loss when nothing was lost).

    Same pty pair, same real fds as ScriptedSerialEngine above: the client
    side is opened through open_posix_port(), which clears ICRNL/INLCR/IGNCR
    on the slave, so a CR written by the peer arrives as a CR and is not
    quietly translated by the line discipline before the code under test
    ever sees it.
    """

    def setUp(self):
        self.master, self.slave = pty.openpty()
        self.addCleanup(self._close_quietly, self.master)
        self.addCleanup(self._close_quietly, self.slave)
        self.slave_path = os.ttyname(self.slave)
        self.fd = console_client.open_posix_port(self.slave_path, 115200, writable=True)
        self.addCleanup(self._close_quietly, self.fd)

    @staticmethod
    def _close_quietly(fd):
        try:
            os.close(fd)
        except OSError:
            pass

    def _peer(self, responses=None):
        peer = FakeConsolePeer(self.master, responses)
        self.addCleanup(peer.close)
        return peer

    def test_send_group_parses_records_terminated_cr_lf(self):
        self._peer({
            "system.status.health": (
                b"< id=1 type=begin operation=system.status.health\r\n"
                b"< id=1 type=field name=heapFree value=42120\r\n"
                b"< id=1 type=end status=ok outcome=completed\r\n"
            ),
        })
        transport = console_client.SerialTransport(self.fd, self.slave_path, 115200,
                                                   settle_seconds=0)

        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            records, closed = transport.send_line("system.status.health", timeout=2.0)

        self.assertTrue(closed, "a CR LF terminated group must still close")
        self.assertEqual([r.type for r in records], ["begin", "field", "end"])
        # The CR must not survive into a field value: it is line-terminator
        # whitespace, not part of the last token on the line.
        self.assertEqual(records[0].fields["operation"], "system.status.health")
        self.assertEqual(records[1].fields["value"], "42120")
        self.assertEqual(records[2].fields["outcome"], "completed")
        printed = out.getvalue()
        self.assertIn("< id=1 type=end status=ok outcome=completed\n", printed)
        self.assertNotIn("\r", printed, "no carriage return may reach the transcript")

    def test_dropped_on_a_cr_lf_closing_record_still_reads_as_loss(self):
        self._peer({
            "system.status.health": (
                b"< id=1 type=begin operation=system.status.health\r\n"
                b"< id=1 type=end status=ok outcome=completed dropped=2\r\n"
            ),
        })
        transport = console_client.SerialTransport(self.fd, self.slave_path, 115200,
                                                   settle_seconds=0)
        directives = [console_client.Directive("send", "system.status.health", "--send")]

        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            worst = console_client.run_scripted(transport, directives)

        self.assertEqual(worst, console_client.EXIT_LOSS)
        # Exact: `dropped=2` and nothing else. ADR 0038's drop count is the
        # last token on the line, so it is the field a surviving CR lands in.
        self.assertIn("[LOSS] dropped=2 on closing record id=1", out.getvalue())

    def test_listen_window_prints_cr_lf_lines_without_the_carriage_return(self):
        self._peer({
            "listen-trigger": (
                b"[INFO][ConsoleTask] active\r\n"
                b"< id=3 type=result status=ok outcome=queued\r\n"
            ),
        })
        transport = console_client.SerialTransport(self.fd, self.slave_path, 115200,
                                                   settle_seconds=0)

        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            transport.send_raw(b"listen-trigger\r", listen_seconds=0.4)

        printed = out.getvalue()
        self.assertIn("[INFO][ConsoleTask] active\n", printed)
        self.assertIn("< id=3 type=result status=ok outcome=queued\n", printed)
        self.assertNotIn("\r\n", printed, "the listen window must not echo the wire CR")

    def test_capture_until_matches_a_cr_lf_terminated_line(self):
        """The read-only capture path (`--until`, the boot-log capture every
        epic uses) shares the wire with records and now sees CR LF on the
        firmware's pre-console-task log lines too."""
        os.write(self.master, b"boot: stage one\r\ninit complete\r\n")

        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = console_client.read_lines_fd(self.fd, time.time() + 2.0, "init complete")

        self.assertEqual(rc, 0, "--until must match a CR LF terminated line")
        printed = out.getvalue()
        self.assertIn("boot: stage one\n", printed)
        self.assertNotIn("\r", printed)


class DetachAndReattach(unittest.TestCase):
    """#264 "Detach survives": a real I/O error on the serial fd (measured
    below, not assumed -- closing a pty's master end makes the slave's next
    write raise EIO and its next read return EOF, matching a real unplugged
    USB-serial adapter) waits (bounded) for the port's by-id name to
    return via tools/resolve_upload_port.py's discover(), reopens through
    the same open_posix_port(), and writes a gap marker to the transcript.
    """

    def setUp(self):
        self.master1, self.slave1 = pty.openpty()
        self.slave1_path = os.ttyname(self.slave1)
        self.master2, self.slave2 = pty.openpty()
        self.slave2_path = os.ttyname(self.slave2)
        for fd in (self.master1, self.slave1, self.master2, self.slave2):
            self.addCleanup(self._close_quietly, fd)

    @staticmethod
    def _close_quietly(fd):
        try:
            os.close(fd)
        except OSError:
            pass

    def test_a_write_error_reattaches_by_id_and_marks_the_gap(self):
        fd1 = console_client.open_posix_port(self.slave1_path, 115200, writable=True)
        transport = console_client.SerialTransport(fd1, self.slave1_path, 115200,
                                                     settle_seconds=0)
        transport.by_id = "usb-Fake-if00"  # pretend this port has a stable identity

        # The detach: closing the master is what makes the NEXT write on
        # the slave fd raise EIO, measured above -- not simulated with a
        # mock of the write call itself.
        os.close(self.master1)

        peer2 = FakeConsolePeer(self.master2, {"a": b"< id=1 type=result status=ok outcome=queued\n"})
        self.addCleanup(peer2.close)

        calls = {"n": 0}

        def fake_discover():
            calls["n"] += 1
            if calls["n"] < 2:
                return []  # not back yet
            return [(self.slave2_path, "usb-Fake-if00")]

        with mock.patch.object(console_client.resolve_upload_port, "discover",
                                side_effect=fake_discover), \
             mock.patch.object(console_client.time, "sleep", return_value=None):
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                records, closed = transport.send_line("a", timeout=2.0)

        self.assertTrue(closed, "the resend after reattach must still reassemble normally")
        self.assertEqual(transport.port, self.slave2_path)
        printed = out.getvalue()
        self.assertIn("--- gap:", printed)
        self.assertIn("usb-Fake-if00", printed)
        self.assertIn(f"--- reattached: {self.slave2_path} ---", printed)

    def test_a_read_eof_reattaches_the_port_but_does_not_resend_the_in_flight_request(self):
        # The write succeeds (master1 is still open at that instant); the
        # detach lands a moment later, while THIS request is waiting on its
        # reply -- exercising _read_chunk_or_detach's EOF branch, distinct
        # from the write-failure path proven above. time.sleep() is left
        # real here (not mocked) so this background timer and the reattach
        # loop's own poll delay do not race each other through one patched
        # function.
        fd1 = console_client.open_posix_port(self.slave1_path, 115200, writable=True)
        transport = console_client.SerialTransport(
            fd1, self.slave1_path, 115200, settle_seconds=0, reattach_timeout=5.0)
        transport.by_id = "usb-Fake-if00"

        def detach_shortly():
            time.sleep(0.1)
            os.close(self.master1)

        threading.Thread(target=detach_shortly, daemon=True).start()

        calls = {"n": 0}

        def fake_discover():
            calls["n"] += 1
            if calls["n"] < 2:
                return []
            return [(self.slave2_path, "usb-Fake-if00")]

        with mock.patch.object(console_client.resolve_upload_port, "discover",
                                side_effect=fake_discover):
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                records, closed = transport.send_line("a", timeout=1.5)

        self.assertFalse(
            closed, "nothing was ever sent to the reattached port for THIS request")
        printed = out.getvalue()
        self.assertIn("--- gap:", printed)
        self.assertIn("--- reattached:", printed)
        self.assertEqual(transport.port, self.slave2_path)

        # The port itself has recovered: the NEXT directive works normally.
        peer2 = FakeConsolePeer(self.master2, {"b": b"< id=2 type=result status=ok outcome=queued\n"})
        self.addCleanup(peer2.close)
        with contextlib.redirect_stdout(io.StringIO()):
            records2, closed2 = transport.send_line("b", timeout=2.0)
        self.assertTrue(closed2, "a later directive must still work against the reattached port")

    def test_a_reattach_leaves_the_caller_a_live_fd_and_retires_the_original(self):
        # 2026-09-05, #274 row 260: main() closed the NUMBER it opened after a
        # replug row, which the reattach had already closed, so a passed row
        # ended in EBADF and a non-zero exit. The transport must hand its
        # caller the live fd, and the original number must already be gone.
        fd1 = console_client.open_posix_port(self.slave1_path, 115200, writable=True)
        transport = console_client.SerialTransport(fd1, self.slave1_path, 115200,
                                                     settle_seconds=0)
        transport.by_id = "usb-Fake-if00"
        os.close(self.master1)
        peer2 = FakeConsolePeer(self.master2, {"a": b"< id=1 type=result status=ok outcome=queued\n"})
        self.addCleanup(peer2.close)

        with mock.patch.object(console_client.resolve_upload_port, "discover",
                                return_value=[(self.slave2_path, "usb-Fake-if00")]), \
             mock.patch.object(console_client.time, "sleep", return_value=None):
            with contextlib.redirect_stdout(io.StringIO()):
                transport.send_line("a", timeout=2.0)

        self.assertGreaterEqual(transport.fd, 0, "the transport holds the reattached port")
        self.assertNotEqual(transport.fd, fd1)
        with self.assertRaises(OSError, msg="the original number was closed by the reattach"):
            os.close(fd1)
        os.close(transport.fd)  # what main() closes now; must not raise

    def test_giving_up_leaves_no_fd_for_the_caller_to_close(self):
        fd1 = console_client.open_posix_port(self.slave1_path, 115200, writable=True)
        transport = console_client.SerialTransport(
            fd1, self.slave1_path, 115200, settle_seconds=0, reattach_timeout=0.2)
        transport.by_id = "usb-Fake-if00"
        os.close(self.master1)

        with mock.patch.object(console_client.resolve_upload_port, "discover", return_value=[]), \
             mock.patch.object(console_client.time, "sleep", return_value=None):
            with self.assertRaises(console_client.ConsoleClientToolFailure):
                with contextlib.redirect_stdout(io.StringIO()):
                    transport.send_line("a", timeout=2.0)
        self.assertEqual(transport.fd, -1, "closed and not reopened: nothing left to close")

    def test_giving_up_after_the_bounded_wait_is_a_tool_failure(self):
        fd1 = console_client.open_posix_port(self.slave1_path, 115200, writable=True)
        transport = console_client.SerialTransport(
            fd1, self.slave1_path, 115200, settle_seconds=0, reattach_timeout=0.2)
        transport.by_id = "usb-Fake-if00"
        os.close(self.master1)

        with mock.patch.object(console_client.resolve_upload_port, "discover", return_value=[]), \
             mock.patch.object(console_client.time, "sleep", return_value=None):
            with self.assertRaises(console_client.ConsoleClientToolFailure):
                with contextlib.redirect_stdout(io.StringIO()):
                    transport.send_line("a", timeout=2.0)

    def test_a_port_with_no_by_id_name_waits_for_the_same_device_path(self):
        fd1 = console_client.open_posix_port(self.slave1_path, 115200, writable=True)
        transport = console_client.SerialTransport(fd1, self.slave1_path, 115200,
                                                     settle_seconds=0, reattach_timeout=0.2)
        self.assertIsNone(transport.by_id, "a pty path has no by-id entry to find")
        os.close(self.master1)

        with mock.patch.object(console_client.resolve_upload_port, "discover",
                                return_value=[(self.slave2_path, None)]), \
             mock.patch.object(console_client.time, "sleep", return_value=None):
            with self.assertRaises(console_client.ConsoleClientToolFailure):
                with contextlib.redirect_stdout(io.StringIO()):
                    transport.send_line("a", timeout=2.0)
        # Refusing here is correct: discover() never reports the ORIGINAL
        # path back (it reports a different one, self.slave2_path), and
        # with no by-id name there is nothing else to match against.


def _directives(*pairs):
    return [console_client.Directive(kind, arg, "test") for kind, arg in pairs]


class RowsSelection(unittest.TestCase):
    """#264: @row blocks, --rows (an explicit replay order, not file order),
    and --skip-manual (drop any block containing a pause)."""

    def test_split_separates_preamble_from_labelled_blocks(self):
        directives = _directives(
            ("timeout", "5"),
            ("row", "217 boot-check"),
            ("send", "system.status.health"),
            ("row", "260 detach-replug"),
            ("pause", "unplug the cable"),
            ("send", "system.status.health"),
        )
        preamble, blocks = console_client.split_into_row_blocks(directives)

        self.assertEqual([(d.kind, d.arg) for d in preamble], [("timeout", "5")])
        self.assertEqual([(b.ticket, b.label) for b in blocks],
                          [("217", "boot-check"), ("260", "detach-replug")])
        self.assertEqual([d.kind for d in blocks[0].directives], ["send"])
        self.assertEqual([d.kind for d in blocks[1].directives], ["pause", "send"])

    def test_rows_selects_in_the_order_given_not_file_order(self):
        directives = _directives(
            ("row", "217 boot-check"), ("send", "a"),
            ("row", "260 detach-replug"), ("send", "b"),
        )
        _, blocks = console_client.split_into_row_blocks(directives)

        selected = console_client.select_rows(blocks, "detach-replug,boot-check", False)

        self.assertEqual([b.label for b in selected], ["detach-replug", "boot-check"])

    def test_rows_with_an_unknown_name_raises_and_names_the_available_ones(self):
        directives = _directives(("row", "217 boot-check"), ("send", "a"))
        _, blocks = console_client.split_into_row_blocks(directives)

        with self.assertRaises(console_client.ScriptUsageError) as ctx:
            console_client.select_rows(blocks, "nonexistent", False)
        self.assertIn("nonexistent", str(ctx.exception))
        self.assertIn("boot-check", str(ctx.exception))

    def test_skip_manual_drops_only_blocks_containing_pause(self):
        directives = _directives(
            ("row", "217 boot-check"), ("send", "a"),
            ("row", "260 detach-replug"), ("pause", "unplug"), ("send", "b"),
        )
        _, blocks = console_client.split_into_row_blocks(directives)

        selected = console_client.select_rows(blocks, None, True)

        self.assertEqual([b.label for b in selected], ["boot-check"])

    def test_flatten_reprints_the_row_marker_for_run_scripted(self):
        directives = _directives(("row", "217 boot-check"), ("send", "a"))
        preamble, blocks = console_client.split_into_row_blocks(directives)

        flat = console_client.flatten_rows(preamble, blocks)

        self.assertEqual([(d.kind, d.arg) for d in flat],
                          [("row", "217 boot-check"), ("send", "a")])

    def test_end_to_end_skip_manual_over_http_runs_only_the_agent_row(self):
        script_path = os.path.join(
            tempfile.mkdtemp(), "rows.txt")
        with open(script_path, "w") as f:
            f.write(
                "@row 217 boot-check\n"
                "send a\n"
                "@row 260 detach-replug\n"
                "pause unplug the cable\n"
                "send b\n"
            )
        responses = {"a": (200, b'{"records":[{"id":1,"type":"result","status":"ok","outcome":"queued"}]}')}
        stub = _ConsoleStub(responses)
        self.addCleanup(stub.close)

        r = subprocess.run(
            [sys.executable, str(MODULE_PATH), "--http", stub.base_url,
             "--script", script_path, "--skip-manual"],
            capture_output=True, text=True, timeout=10,
        )
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("=== row 217 boot-check ===", r.stdout)
        self.assertNotIn("detach-replug", r.stdout)
        self.assertNotIn("[PAUSE]", r.stdout)


class ShippedBenchRows(unittest.TestCase):
    """#264: tools/bench_rows/{firebeetle2,artoo_esp32}.txt -- the
    replayable sheets #215/#216 own from here -- parse cleanly, declare no
    duplicate row names (--rows selects by name; a collision would make one
    row unreachable), and --skip-manual leaves at least one row runnable on
    each file (a sheet that is entirely manual would make the "and its
    agents drive" outcome false)."""

    BENCH_ROWS_DIR = REPO_ROOT / "tools" / "bench_rows"

    def _load(self, filename):
        directives = console_client.load_script_file(str(self.BENCH_ROWS_DIR / filename))
        return console_client.split_into_row_blocks(directives)

    def test_firebeetle2_rows_parse_with_no_duplicate_names(self):
        _, blocks = self._load("firebeetle2.txt")
        labels = [b.label for b in blocks]
        self.assertTrue(labels, "expected at least one @row block")
        self.assertEqual(len(labels), len(set(labels)), f"duplicate row names: {labels}")

    def test_artoo_esp32_rows_parse_with_no_duplicate_names(self):
        _, blocks = self._load("artoo_esp32.txt")
        labels = [b.label for b in blocks]
        self.assertTrue(labels, "expected at least one @row block")
        self.assertEqual(len(labels), len(set(labels)), f"duplicate row names: {labels}")

    def test_firebeetle2_has_at_least_one_agent_runnable_row(self):
        _, blocks = self._load("firebeetle2.txt")
        selected = console_client.select_rows(blocks, None, True)
        self.assertTrue(selected, "--skip-manual left nothing runnable")

    def test_artoo_esp32_has_at_least_one_agent_runnable_row(self):
        _, blocks = self._load("artoo_esp32.txt")
        selected = console_client.select_rows(blocks, None, True)
        self.assertTrue(selected, "--skip-manual left nothing runnable")

    def test_every_kept_answer_has_its_own_file_name(self):
        # A kept answer is never overwritten, so two steps in one sheet naming
        # the same file would make the second fail at the bench -- and the
        # first is usually the before-the-flash copy that cannot be retaken.
        for filename in ("firebeetle2.txt", "artoo_esp32.txt"):
            with self.subTest(sheet=filename):
                names = [
                    console_client.parse_http_step(d.arg, d.source).save
                    for d in console_client.load_script_file(str(self.BENCH_ROWS_DIR / filename))
                    if d.kind == "http"
                ]
                kept = [n for n in names if n is not None]
                self.assertEqual(len(kept), len(set(kept)), f"{filename} reuses a file: {kept}")

    def test_every_row_directive_is_a_known_kind(self):
        # load_script_file() already raises on an unknown directive keyword
        # (a bare command missing its `send` prefix is the classic mistake
        # here); this just proves both files actually get that far for
        # every row, not only the ones exercised above.
        for filename in ("firebeetle2.txt", "artoo_esp32.txt"):
            directives = console_client.load_script_file(str(self.BENCH_ROWS_DIR / filename))
            self.assertTrue(directives, filename)


class _ConsoleStubHandler(http.server.BaseHTTPRequestHandler):
    """Reproduces src/web/api_console.cpp's POST /api/console response
    shapes for exactly the commands a test registers, so HttpTransport is
    proven against the real three wire shapes (200, 500, 200+truncated)
    without a live board -- #266's panic makes a live-board transcript
    unavailable today."""

    def log_message(self, format, *args):
        pass  # keep test output on the actual assertions, not access logs

    def do_POST(self):
        if self.path != "/api/console":
            self.send_response(404)
            self.end_headers()
            return
        length = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(length)
        form = urllib.parse.parse_qs(body.decode("utf-8"))
        command = form.get("command", [""])[0]
        fixture = self.server.responses.get(command)
        if fixture is None:
            status, response_body = 404, b'{"ok":false,"error":"no fixture for command"}'
        else:
            status, response_body = fixture
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(response_body)))
        self.end_headers()
        self.wfile.write(response_body)


class _ConsoleStub:
    def __init__(self, responses: dict[str, tuple[int, bytes]]):
        self.httpd = http.server.HTTPServer(("127.0.0.1", 0), _ConsoleStubHandler)
        self.httpd.responses = responses
        self.thread = threading.Thread(target=self.httpd.serve_forever, daemon=True)
        self.thread.start()

    @property
    def base_url(self) -> str:
        return f"http://127.0.0.1:{self.httpd.server_port}"

    def close(self):
        self.httpd.shutdown()
        self.httpd.server_close()
        self.thread.join(timeout=2)


class HttpTransportAgainstAStub(unittest.TestCase):
    """#264: HttpTransport against a local stub reproducing the three
    src/web/api_console.cpp response shapes the coordinator pin names --
    the normal 200, the 500 "response too large for this adapter" record
    overflow, and the 200 envelope carrying "truncated":true. Live-board
    HTTP is unavailable (#266's panic); this is the stub proof the ticket
    asks for in its place.
    """

    def setUp(self):
        self.responses: dict[str, tuple[int, bytes]] = {}
        self.stub = _ConsoleStub(self.responses)
        self.addCleanup(self.stub.close)

    def test_a_normal_response_renders_the_wire_line_grammar(self):
        self.responses["system.status.health"] = (
            200,
            b'{"records":[{"id":1,"type":"begin","operation":"system.status.health"},'
            b'{"id":1,"type":"field","name":"estop","value":"false"},'
            b'{"id":1,"type":"end","status":"ok","outcome":"completed"}]}',
        )
        transport = console_client.HttpTransport(self.stub.base_url)

        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            records, closed = transport.send_line("system.status.health", timeout=2.0)

        self.assertTrue(closed)
        self.assertEqual([r.type for r in records], ["begin", "field", "end"])
        printed = out.getvalue()
        self.assertIn("< id=1 type=begin operation=system.status.health", printed)
        self.assertIn("< id=1 type=field name=estop value=false", printed)
        self.assertIn("< id=1 type=end status=ok outcome=completed", printed)

    def test_a_500_response_is_reported_as_adapter_capped_not_a_timeout(self):
        self.responses["operations"] = (
            500, b'{"ok":false,"error":"response too large for this adapter"}',
        )
        transport = console_client.HttpTransport(self.stub.base_url)

        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            with self.assertRaises(console_client.AdapterCapped) as ctx:
                transport.send_line("operations", timeout=2.0)

        self.assertIn("response too large for this adapter", str(ctx.exception))
        self.assertIn("[ADAPTER-CAPPED]", out.getvalue())

    def test_a_truncated_envelope_still_prints_its_records_then_caps(self):
        self.responses["system.status.logs"] = (
            200,
            b'{"records":[{"id":1,"type":"item","value":"line one"},'
            b'{"id":1,"type":"end","status":"ok","outcome":"completed"}],'
            b'"truncated":true}',
        )
        transport = console_client.HttpTransport(self.stub.base_url)

        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            with self.assertRaises(console_client.AdapterCapped):
                transport.send_line("system.status.logs", timeout=2.0)

        printed = out.getvalue()
        self.assertIn("< id=1 type=item value=line one", printed)
        self.assertIn("[ADAPTER-CAPPED] response envelope truncated=true", printed)

    def test_run_scripted_maps_adapter_capped_to_exit_4(self):
        self.responses["operations"] = (
            500, b'{"ok":false,"error":"response too large for this adapter"}',
        )
        transport = console_client.HttpTransport(self.stub.base_url)
        directives = [console_client.Directive("send", "operations", "--send")]

        with contextlib.redirect_stdout(io.StringIO()):
            worst = console_client.run_scripted(transport, directives)

        self.assertEqual(worst, console_client.EXIT_ADAPTER_CAPPED)

    def test_raw_key_listen_are_refused_over_http(self):
        transport = console_client.HttpTransport(self.stub.base_url)
        with self.assertRaises(console_client.ScriptUsageError):
            transport.send_raw(b"\t", 0.1)
        with self.assertRaises(console_client.ScriptUsageError):
            transport.capture(0.1)

    def test_unreachable_host_is_a_tool_failure_not_a_per_request_outcome(self):
        probe = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
        probe.close()  # nothing listens here now
        transport = console_client.HttpTransport(f"http://127.0.0.1:{port}")

        with self.assertRaises(console_client.ConsoleClientToolFailure):
            with contextlib.redirect_stdout(io.StringIO()):
                transport.send_line("system.status.health", timeout=1.0)

    def test_color_defaults_off_when_stdout_is_piped(self):
        # A real end-to-end process, not colorize_record_line() in
        # isolation: subprocess.run(capture_output=True) makes stdout a
        # pipe, which is exactly the case main()'s own
        # `sys.stdout.isatty()` decision (no --color/--no-color given) must
        # resolve to False for -- an error record proves it, since that is
        # the one line colorize_record_line() would otherwise wrap in
        # ANSI red.
        self.responses["bad-op"] = (
            200,
            b'{"records":[{"id":1,"type":"result","status":"err",'
            b'"outcome":"invalid","reason":"unknown-operation"}]}',
        )

        r = subprocess.run(
            [sys.executable, str(MODULE_PATH), "--http", self.stub.base_url, "--send", "bad-op"],
            capture_output=True, text=True, timeout=10,
        )

        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("status=err", r.stdout)
        self.assertNotIn("\x1b[", r.stdout, "ANSI reached a piped (non-TTY) transcript")


def _fake_args(**overrides):
    """A minimal stand-in for argparse's Namespace -- only the attributes
    build_provenance_header()/its helpers actually read."""
    base = dict(port="/dev/ttyFAKE0", baud=115200, http=None, status=None,
                board=None, image=None, http_base=None, run_dir=None, no_http=False)
    base.update(overrides)
    return types.SimpleNamespace(**base)


class ProvenanceAndColor(unittest.TestCase):
    """#264: the provenance header's mandatory-image-identity cascade,
    by-id lookup, and the two-state color rule."""

    def test_colorize_leaves_non_record_lines_untouched(self):
        for line in ("[TIMEOUT] send did not close", "--- send b'x' ---",
                     "[54012][W][WebServer] heap floor", ""):
            self.assertEqual(console_client.colorize_record_line(line, True), line)

    def test_colorize_disabled_is_always_a_no_op(self):
        line = "< id=1 type=end status=err outcome=invalid"
        self.assertEqual(console_client.colorize_record_line(line, False), line)

    def test_colorize_marks_an_ok_record_and_an_error_record_with_different_colors(self):
        ok = console_client.colorize_record_line(
            "< id=1 type=end status=ok outcome=completed", True)
        err = console_client.colorize_record_line(
            "< id=1 type=end status=err outcome=invalid", True)
        ok_code = ok.split("< id=", 1)[0]
        err_code = err.split("< id=", 1)[0]
        self.assertTrue(ok_code, "an ok record must still be colored (state 1 of the two)")
        self.assertTrue(err_code, "an error record must still be colored (state 2 of the two)")
        self.assertNotEqual(ok_code, err_code,
                             "ok and error records must use different ANSI codes")

    def test_lookup_by_id_finds_the_stable_name_for_the_requested_device(self):
        with tempfile.TemporaryDirectory() as root:
            device = os.path.join(root, "ttyACM0")
            open(device, "w").close()
            by_id_dir = os.path.join(root, "by-id")
            os.mkdir(by_id_dir)
            os.symlink(device, os.path.join(by_id_dir, "usb-Espressif-if00"))
            with mock.patch.object(
                console_client.resolve_upload_port, "discover",
                return_value=[(device, "usb-Espressif-if00")],
            ):
                self.assertEqual(console_client.lookup_by_id(device), "usb-Espressif-if00")

    def test_lookup_by_id_returns_none_for_an_unlisted_device(self):
        with mock.patch.object(console_client.resolve_upload_port, "discover", return_value=[]):
            self.assertIsNone(console_client.lookup_by_id("/dev/ttyNOPE"))

    def test_image_identity_prefers_http_status_over_the_image_flag(self):
        args = _fake_args(image="operator-label")
        with mock.patch.object(console_client, "fetch_json_status",
                                return_value={"firmwareVersion": "v9", "fsVersion": "fs-v9"}), \
             mock.patch.object(console_client, "git_head_and_dirty", return_value=("abcdef01", False)), \
             mock.patch.object(console_client, "lookup_by_id", return_value=None):
            args.status = "http://10.0.0.5"
            header = console_client.build_provenance_header(args)
        self.assertIn("IMAGE: firmwareVersion=v9 fsVersion=fs-v9", header)

    def test_image_identity_falls_back_to_the_image_flag_when_status_is_unreachable(self):
        args = _fake_args(image="operator-label", status="http://10.0.0.5")
        with mock.patch.object(console_client, "fetch_json_status", return_value=None), \
             mock.patch.object(console_client, "git_head_and_dirty", return_value=("abcdef01", False)), \
             mock.patch.object(console_client, "lookup_by_id", return_value=None):
            header = console_client.build_provenance_header(args)
        self.assertIn("IMAGE: operator-label", header)

    def test_image_identity_is_an_explicit_unknown_line_absent_both(self):
        args = _fake_args()
        with mock.patch.object(console_client, "git_head_and_dirty", return_value=("abcdef01", False)), \
             mock.patch.object(console_client, "lookup_by_id", return_value=None):
            header = console_client.build_provenance_header(args)
        self.assertIn("IMAGE: UNKNOWN (not evidence)", header)

    def test_board_line_states_the_operator_assertion_without_a_verdict(self):
        args = _fake_args(board="firebeetle2")
        with mock.patch.object(console_client, "git_head_and_dirty", return_value=("abcdef01", False)), \
             mock.patch.object(console_client, "lookup_by_id", return_value=None):
            header = console_client.build_provenance_header(args)
        self.assertIn("BOARD: firebeetle2 (asserted)", header)

    def test_board_line_is_explicit_when_not_asserted(self):
        args = _fake_args()
        with mock.patch.object(console_client, "git_head_and_dirty", return_value=("abcdef01", False)), \
             mock.patch.object(console_client, "lookup_by_id", return_value=None):
            header = console_client.build_provenance_header(args)
        self.assertIn("BOARD: (not asserted)", header)

    def test_the_http_base_and_run_dir_are_on_the_header(self):
        args = _fake_args(http_base="http://10.0.0.22", run_dir="bench-run")
        with mock.patch.object(console_client, "fetch_json_status", return_value=None), \
             mock.patch.object(console_client, "git_head_and_dirty", return_value=("abcdef01", False)), \
             mock.patch.object(console_client, "lookup_by_id", return_value=None):
            header = console_client.build_provenance_header(args)
        self.assertIn("HTTP-BASE: http://10.0.0.22", header)
        self.assertIn(f"RUN-DIR: {os.path.abspath('bench-run')}", header)

    def test_the_http_base_answers_the_image_line_when_nothing_else_does(self):
        args = _fake_args(http_base="http://10.0.0.22")
        with mock.patch.object(console_client, "fetch_json_status",
                                return_value={"firmwareVersion": "v7", "fsVersion": "fs-v7"}) as fetch, \
             mock.patch.object(console_client, "git_head_and_dirty", return_value=("abcdef01", False)), \
             mock.patch.object(console_client, "lookup_by_id", return_value=None):
            header = console_client.build_provenance_header(args)
        fetch.assert_called_once_with("http://10.0.0.22")
        self.assertIn("IMAGE: firmwareVersion=v7 fsVersion=fs-v7", header)

    def test_no_http_says_so_and_asks_nobody_for_the_image(self):
        args = _fake_args(no_http=True)
        with mock.patch.object(console_client, "fetch_json_status") as fetch, \
             mock.patch.object(console_client, "git_head_and_dirty", return_value=("abcdef01", False)), \
             mock.patch.object(console_client, "lookup_by_id", return_value=None):
            header = console_client.build_provenance_header(args)
        fetch.assert_not_called()
        self.assertIn("HTTP-BASE: none (--no-http asserted: http steps are skipped)", header)

    def test_repo_line_is_explicit_unknown_when_git_metadata_is_unavailable(self):
        args = _fake_args()
        with mock.patch.object(console_client, "git_head_and_dirty", return_value=None), \
             mock.patch.object(console_client, "lookup_by_id", return_value=None):
            header = console_client.build_provenance_header(args)
        self.assertIn("REPO: UNKNOWN", header)

    def test_git_head_and_dirty_reads_the_real_repo(self):
        result = console_client.git_head_and_dirty(str(REPO_ROOT))
        self.assertIsNotNone(result)
        sha, dirty = result
        self.assertRegex(sha, r"^[0-9a-f]{8}$")
        self.assertIsInstance(dirty, bool)

    def test_git_head_and_dirty_is_none_outside_a_git_checkout(self):
        with tempfile.TemporaryDirectory() as root:
            self.assertIsNone(console_client.git_head_and_dirty(root))


class DirectiveParsingAndHelpers(unittest.TestCase):
    """#264: the small pure-logic pieces the scripted engine is built from."""

    def test_blank_and_comment_lines_are_skipped(self):
        self.assertIsNone(console_client.parse_directive_line("", "f:1"))
        self.assertIsNone(console_client.parse_directive_line("   ", "f:2"))
        self.assertIsNone(console_client.parse_directive_line("# a comment", "f:3"))

    def test_row_marker_is_split_from_send_lines(self):
        d = console_client.parse_directive_line("@row 260 detach-replug", "f:1")
        self.assertEqual((d.kind, d.arg), ("row", "260 detach-replug"))

    def test_send_argument_keeps_embedded_spaces_and_quotes(self):
        d = console_client.parse_directive_line(
            'send wifi.config.settings mode=client sta-ssid="Workshop WiFi"', "f:1")
        self.assertEqual(d.kind, "send")
        self.assertEqual(d.arg, 'wifi.config.settings mode=client sta-ssid="Workshop WiFi"')

    def test_unknown_directive_raises(self):
        with self.assertRaises(console_client.ScriptUsageError):
            console_client.parse_directive_line("frobnicate foo", "f:1")

    def test_a_bad_or_missing_sheet_is_an_error_line_and_exit_1_not_a_traceback(self):
        with tempfile.TemporaryDirectory() as root:
            bad = os.path.join(root, "bad.txt")
            with open(bad, "w") as f:
                f.write("@row 1 fine\nsystem.status.health\n")  # the missing `send`
            for sheet, fragment in ((bad, "bad.txt:2: unknown directive"),
                                    (os.path.join(root, "absent.txt"), "could not read --script")):
                with self.subTest(sheet=sheet):
                    r = subprocess.run(
                        [sys.executable, str(MODULE_PATH), "--port", "/dev/ttyNONEXISTENT",
                         "--script", sheet],
                        capture_output=True, text=True, timeout=10,
                    )
                    self.assertEqual(r.returncode, console_client.EXIT_TOOL_FAILURE)
                    self.assertIn(fragment, r.stderr)
                    self.assertNotIn("Traceback", r.stderr)

    def test_resolve_key_bytes_maps_known_names(self):
        self.assertEqual(console_client.resolve_key_bytes("tab"), b"\t")
        self.assertEqual(console_client.resolve_key_bytes("up,up,enter"), b"\x1b[A\x1b[A\r")

    def test_resolve_key_bytes_rejects_unknown_name(self):
        with self.assertRaises(console_client.ScriptUsageError):
            console_client.resolve_key_bytes("pageup")

    def test_unescape_raw_matches_backslash_escape_grammar(self):
        self.assertEqual(console_client.unescape_raw("sys\\t"), b"sys\t")
        self.assertEqual(console_client.unescape_raw("a\\r"), b"a\r")

    def test_build_sendlen_line_pads_with_filler(self):
        line = console_client.build_sendlen_line(10, "ab")
        self.assertEqual(len(line), 10)
        self.assertTrue(line.startswith("ab"))

    def test_build_sendlen_line_truncates_an_oversized_prefix(self):
        self.assertEqual(console_client.build_sendlen_line(3, "abcdef"), "abc")

    def test_pause_without_a_controlling_terminal_fails_loudly(self):
        with mock.patch.object(console_client.sys.stdin, "isatty", return_value=False):
            with self.assertRaises(console_client.ScriptUsageError):
                console_client.run_pause("unplug the cable")

    def test_pause_with_a_controlling_terminal_waits_for_enter(self):
        with mock.patch.object(console_client.sys.stdin, "isatty", return_value=True), \
             mock.patch("builtins.input", return_value="") as mocked_input:
            console_client.run_pause("unplug the cable")
        mocked_input.assert_called_once()

    def test_pause_renders_each_escaped_newline_as_its_own_step_line(self):
        # A sheet line is one directive, but the operator reads steps: a
        # literal two-character \\n in the message starts a new line.
        out = io.StringIO()
        with mock.patch.object(console_client.sys.stdin, "isatty", return_value=True), \
             mock.patch("builtins.input", return_value=""), \
             contextlib.redirect_stdout(out):
            console_client.run_pause("Step 1: unplug.\\nStep 2: wait 5 seconds.\\nStep 3: press Enter here.")
        lines = out.getvalue().splitlines()
        self.assertEqual(lines[0], "[PAUSE] Step 1: unplug.")
        self.assertEqual(lines[1].strip(), "Step 2: wait 5 seconds.")
        self.assertEqual(lines[2].strip(), "Step 3: press Enter here.")
        self.assertIn("press Enter", lines[3])


class HttpStepParsing(unittest.TestCase):
    """The `http` directive's grammar: a method, a path, POST pairs in written
    order, and an optional `> FILE`. Every refusal here happens when the
    sheet loads, before anything is sent."""

    def test_a_get_is_a_method_and_a_path(self):
        step = console_client.parse_http_step("GET /api/config", "f:1")
        self.assertEqual((step.method, step.path, step.form, step.save),
                         ("GET", "/api/config", [], None))

    def test_a_query_rides_in_the_path(self):
        step = console_client.parse_http_step("GET /api/seq?name=wave", "f:1")
        self.assertEqual(step.path, "/api/seq?name=wave")

    def test_post_pairs_keep_their_written_order_and_repeats(self):
        step = console_client.parse_http_step(
            "POST /api/config rcInputMode=elrs enableRcCh1=true enableRcCh1=false", "f:1")
        self.assertEqual(step.form, [("rcInputMode", "elrs"), ("enableRcCh1", "true"),
                                     ("enableRcCh1", "false")])

    def test_a_value_keeps_a_hash_an_equals_and_a_quoted_space(self):
        step = console_client.parse_http_step(
            'POST /api/manual-command command=#st note=a=b droidName="R2 D2"', "f:1")
        self.assertEqual(step.form, [("command", "#st"), ("note", "a=b"),
                                     ("droidName", "R2 D2")])

    def test_the_answer_file_is_named_after_a_redirect_either_spelling(self):
        for arg in ("GET /api/config > before.json", "GET /api/config >before.json"):
            with self.subTest(arg=arg):
                step = console_client.parse_http_step(arg, "f:1")
                self.assertEqual((step.path, step.save), ("/api/config", "before.json"))

    def test_a_post_can_keep_its_answer_too(self):
        step = console_client.parse_http_step(
            "POST /api/console command=system.status.health > health.json", "f:1")
        self.assertEqual(step.form, [("command", "system.status.health")])
        self.assertEqual(step.save, "health.json")

    def test_malformed_steps_are_refused_with_their_source(self):
        cases = {
            "": "method and a path",
            "GET": "method and a path",
            "PUT /api/config": "not one of GET, POST",
            "get /api/config": "not one of GET, POST",
            "GET api/config": "single '/'",
            "GET //evil.example/api": "single '/'",
            "GET http://10.0.0.22/api/config": "single '/'",
            "GET /api/config k=v": "GET carries no body",
            "POST /api/config rcMember": "not a key=value pair",
            "POST /api/config =rc_radio": "not a key=value pair",
            "GET /api/config > ../escape.json": "not a file name",
            "GET /api/config > sub/dir.json": "not a file name",
            "GET /api/config > .hidden": "not a file name",
            "GET /api/config >": "must be the last thing",
            "GET /api/config > a.json b.json": "must be the last thing",
            "POST /api/config > a.json k=v": "must be the last thing",
            'POST /api/config droidName="R2': "No closing quotation",
        }
        for arg, fragment in cases.items():
            with self.subTest(arg=arg):
                with self.assertRaises(console_client.ScriptUsageError) as ctx:
                    console_client.parse_http_step(arg, "sheet.txt:7")
                self.assertIn(fragment, str(ctx.exception))
                self.assertIn("sheet.txt:7", str(ctx.exception))

    def test_a_malformed_step_fails_the_sheet_at_load_not_at_the_bench(self):
        with tempfile.TemporaryDirectory() as root:
            path = os.path.join(root, "sheet.txt")
            with open(path, "w") as f:
                f.write("@row 1 fine\nsend help\n@row 2 broken\nhttp GET api/config\n")
            with self.assertRaises(console_client.ScriptUsageError) as ctx:
                console_client.load_script_file(path)
        self.assertIn(":4", str(ctx.exception))

    def test_the_directive_line_carries_the_whole_step_verbatim(self):
        d = console_client.parse_directive_line(
            "http POST /api/config rcMember=rc_radio > after.json", "f:1")
        self.assertEqual((d.kind, d.arg), ("http", "POST /api/config rcMember=rc_radio > after.json"))


class HttpStepSelection(unittest.TestCase):
    """An `http` step needs no person, so it never makes a row manual; and
    the rows a refusal names are the ones that were selected."""

    def test_a_row_of_sends_and_http_steps_is_agent_runnable(self):
        _, blocks = console_client.split_into_row_blocks(_directives(
            ("row", "369 radio"), ("http", "POST /api/config rcMember=rc_radio"),
            ("send", "system.api.get-components"),
            ("row", "370 amber"), ("pause", "change the receiver on Configuration"),
        ))
        selected = console_client.select_rows(blocks, None, True)
        self.assertEqual([b.label for b in selected], ["radio"])

    def test_the_rows_using_and_keeping_http_answers_are_named(self):
        flat = _directives(
            ("timeout", "8"),
            ("row", "413 before"), ("http", "GET /api/config > before.json"),
            ("http", "GET /api/servo/outputs > outputs.json"),
            ("row", "355 image"), ("http", "GET /api/status"),
            ("row", "219 discovery"), ("send", "operations"),
        )
        using, saving = console_client.http_step_rows(flat)
        self.assertEqual(using, ["413 before", "355 image"])
        self.assertEqual(saving, ["413 before"])

    def test_a_step_before_any_row_is_named_as_the_preamble(self):
        using, _ = console_client.http_step_rows(_directives(("http", "GET /api/status")))
        self.assertEqual(using, ["(preamble)"])


class _DroidRoutesHandler(http.server.BaseHTTPRequestHandler):
    """A stand-in for the droid's own routes, answering the shapes a bench
    row meets: a JSON 200, a form POST echoed back, a 404, a 400 refusal, an
    answer that stalls, and a connection closed with no answer at all."""

    def log_message(self, format, *args):
        pass

    def _answer(self, status, body, content_type="application/json"):
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        self.server.seen.append(("GET", self.path, None, None))
        if self.path == "/api/config":
            self._answer(200, b'{"rc":{"member":"rc_radio"}}')
        elif self.path == "/api/stall":
            time.sleep(self.server.stall_seconds)
            try:
                self._answer(200, b"{}")
            except (BrokenPipeError, ConnectionResetError):
                pass  # the client gave up on its timeout: the outcome under test

        elif self.path == "/api/hangup":
            self.close_connection = True  # no status line: the peer just goes
        else:
            self._answer(404, b'{"error":"not found"}')

    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(length)
        self.server.seen.append(("POST", self.path, body, self.headers.get("Content-Type")))
        if self.path == "/api/config":
            form = urllib.parse.parse_qs(body.decode("utf-8"))
            if "rcMember" in form and form["rcMember"] != ["rc_radio"]:
                self._answer(400, b'{"error":"rcMember is not a radio this firmware lists"}')
                return
            self._answer(200, b'{"ok":true}')
        else:
            self._answer(404, b'{"error":"not found"}')


class _DroidRoutesStub:
    def __init__(self, stall_seconds: float = 1.5):
        self.httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), _DroidRoutesHandler)
        self.httpd.seen = []
        self.httpd.stall_seconds = stall_seconds
        self.httpd.daemon_threads = True
        self.thread = threading.Thread(target=self.httpd.serve_forever, daemon=True)
        self.thread.start()

    @property
    def base_url(self) -> str:
        return f"http://127.0.0.1:{self.httpd.server_port}"

    @property
    def seen(self):
        return self.httpd.seen

    def close(self):
        self.httpd.shutdown()
        self.httpd.server_close()
        self.thread.join(timeout=2)


def _closed_port_url() -> str:
    probe = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    probe.bind(("127.0.0.1", 0))
    port = probe.getsockname()[1]
    probe.close()  # nothing listens here now
    return f"http://127.0.0.1:{port}"


class _NoTransport:
    """run_scripted() needs a transport; an `http`-only run must never touch
    it, and this one says so loudly if it is touched."""

    def __getattr__(self, name):
        raise AssertionError(f"an http step reached the Console transport ({name})")


class HttpStepsAgainstAStub(unittest.TestCase):
    """The `http` directive against a local server standing in for the
    droid's routes: what reaches the wire, what reaches the transcript, what
    is kept, and that no answer at all is a failed step rather than a crash."""

    def setUp(self):
        self.stub = _DroidRoutesStub()
        self.addCleanup(self.stub.close)
        self.run_dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.run_dir, True)

    def run_steps(self, *steps, base=None, timeout=2.0, skip=False):
        side = console_client.HttpSideChannel(
            self.stub.base_url if base is None else base, self.run_dir, skip=skip)
        directives = [console_client.Directive("http", s, "test") for s in steps]
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            worst = console_client.run_scripted(_NoTransport(), directives, timeout, side)
        return worst, out.getvalue()

    def test_a_get_prints_its_marker_status_and_body(self):
        worst, out = self.run_steps("GET /api/config")
        self.assertEqual(worst, console_client.EXIT_OK)
        self.assertIn(f"--- http GET {self.stub.base_url}/api/config ---", out)
        self.assertIn("HTTP 200 OK (28 bytes, application/json)", out)
        self.assertIn('{"rc":{"member":"rc_radio"}}\n', out)
        self.assertEqual(self.stub.seen, [("GET", "/api/config", None, None)])

    def test_a_post_sends_its_pairs_form_encoded_in_order(self):
        worst, out = self.run_steps(
            'POST /api/config rcMember=rc_radio droidName="R2 D2" command=#st')
        self.assertEqual(worst, console_client.EXIT_OK)
        method, path, body, content_type = self.stub.seen[0]
        self.assertEqual((method, path), ("POST", "/api/config"))
        self.assertEqual(body, b"rcMember=rc_radio&droidName=R2+D2&command=%23st")
        self.assertTrue(content_type.startswith("application/x-www-form-urlencoded"))
        self.assertIn("body=b'rcMember=rc_radio&droidName=R2+D2&command=%23st' ---", out)
        self.assertIn('{"ok":true}', out)

    def test_a_post_with_no_pairs_sends_an_empty_body(self):
        worst, _ = self.run_steps("POST /api/config")
        self.assertEqual(worst, console_client.EXIT_OK)
        self.assertEqual(self.stub.seen[0][:3], ("POST", "/api/config", b""))

    def test_a_kept_answer_is_the_exact_body_in_the_run_directory(self):
        worst, out = self.run_steps("GET /api/config > before-flash-config.json")
        self.assertEqual(worst, console_client.EXIT_OK)
        path = os.path.join(self.run_dir, "before-flash-config.json")
        with open(path, "rb") as f:
            self.assertEqual(f.read(), b'{"rc":{"member":"rc_radio"}}')
        self.assertIn(f"--- kept {path} (28 bytes, HTTP 200) ---", out)

    def test_a_kept_answer_is_never_overwritten(self):
        path = os.path.join(self.run_dir, "before.json")
        with open(path, "wb") as f:
            f.write(b"the before-the-flash copy")
        worst, out = self.run_steps("GET /api/config > before.json", "GET /api/status")
        self.assertEqual(worst, console_client.EXIT_HTTP_STEP_FAILED)
        self.assertIn(f"[HTTP-FAILED] GET {self.stub.base_url}/api/config: answer not kept in {path}", out)
        with open(path, "rb") as f:
            self.assertEqual(f.read(), b"the before-the-flash copy")
        self.assertEqual(len(self.stub.seen), 2, "the run carried on to the next step")

    def test_a_404_is_an_answer_not_a_failure(self):
        worst, out = self.run_steps("GET /api/nope")
        self.assertEqual(worst, console_client.EXIT_OK)
        self.assertIn("HTTP 404 Not Found", out)
        self.assertIn('{"error":"not found"}', out)
        self.assertNotIn("[HTTP-FAILED]", out)

    def test_a_refusal_is_printed_and_can_be_kept(self):
        worst, out = self.run_steps("POST /api/config rcMember=nope > refusal.json")
        self.assertEqual(worst, console_client.EXIT_OK)
        self.assertIn("HTTP 400 Bad Request", out)
        self.assertIn("rcMember is not a radio this firmware lists", out)
        with open(os.path.join(self.run_dir, "refusal.json"), "rb") as f:
            self.assertIn(b"rcMember is not a radio", f.read())
        self.assertIn("HTTP 400) ---", out)

    def test_a_refused_connection_is_a_failed_step_and_the_run_carries_on(self):
        dead = _closed_port_url()
        side = console_client.HttpSideChannel(dead, self.run_dir)
        live = console_client.HttpSideChannel(self.stub.base_url, self.run_dir)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            first = side.request(console_client.parse_http_step("GET /api/config > a.json", "t"), 2.0)
            second = live.request(console_client.parse_http_step("GET /api/config", "t"), 2.0)
        self.assertFalse(first)
        self.assertTrue(second)
        self.assertIn(f"[HTTP-FAILED] GET {dead}/api/config:", out.getvalue())
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "a.json")),
                         "nothing is kept when nothing answered")

    def test_run_scripted_maps_a_refused_connection_to_exit_5(self):
        worst, out = self.run_steps("GET /api/config", base=_closed_port_url())
        self.assertEqual(worst, console_client.EXIT_HTTP_STEP_FAILED)
        self.assertIn("[HTTP-FAILED]", out)

    def test_a_stalled_answer_fails_within_the_timeout(self):
        started = time.monotonic()
        worst, out = self.run_steps("GET /api/stall", timeout=0.5)
        self.assertLess(time.monotonic() - started, 2.5)
        self.assertEqual(worst, console_client.EXIT_HTTP_STEP_FAILED)
        self.assertIn(f"[HTTP-FAILED] GET {self.stub.base_url}/api/stall:", out)

    def test_a_hangup_with_no_answer_is_a_failed_step(self):
        worst, out = self.run_steps("GET /api/hangup")
        self.assertEqual(worst, console_client.EXIT_HTTP_STEP_FAILED)
        self.assertIn(f"[HTTP-FAILED] GET {self.stub.base_url}/api/hangup:", out)

    def test_no_http_prints_a_skip_and_sends_nothing(self):
        worst, out = self.run_steps("POST /api/config rcMember=rc_radio > x.json", skip=True)
        self.assertEqual(worst, console_client.EXIT_OK)
        self.assertIn("[HTTP-SKIPPED] POST /api/config: --no-http", out)
        self.assertEqual(self.stub.seen, [])
        self.assertEqual(os.listdir(self.run_dir), [])

    def test_a_step_with_no_side_channel_is_a_usage_error(self):
        directives = [console_client.Directive("http", "GET /api/config", "sheet:3")]
        with self.assertRaises(console_client.ScriptUsageError):
            console_client.run_scripted(_NoTransport(), directives, 1.0, None)


class _ResettingServer:
    """Accepts a connection and resets it (RST, as the droid's accept limiter
    does) for the first `resets` connections, then answers 200. Records the
    monotonic time each connection was accepted."""

    def __init__(self, resets: int):
        self.resets = resets
        self.accepted: list[float] = []
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(8)
        self.sock.settimeout(0.2)
        self._stop = threading.Event()
        self.thread = threading.Thread(target=self._serve, daemon=True)
        self.thread.start()

    @property
    def base_url(self) -> str:
        return f"http://127.0.0.1:{self.sock.getsockname()[1]}"

    def _serve(self):
        import struct
        while not self._stop.is_set():
            try:
                conn, _ = self.sock.accept()
            except socket.timeout:
                continue
            except OSError:
                return
            self.accepted.append(time.monotonic())
            if len(self.accepted) <= self.resets:
                # SO_LINGER 0 makes close() send RST instead of FIN.
                conn.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
                conn.close()
                continue
            conn.recv(4096)
            conn.sendall(b"HTTP/1.0 200 OK\r\nContent-Length: 2\r\n\r\nok")
            conn.close()

    def close(self):
        self._stop.set()
        self.thread.join(timeout=2)
        self.sock.close()


class _AnswerThenDropServer:
    """Reads each request and records its request line, then ends it one of
    three ways: `answer-then-rst` answers a status line and part of a body and
    RSTs; `close` closes with no answer (FIN: RemoteDisconnected on the
    client); `rst` RSTs with no answer (a bare ECONNRESET, as the droid's
    response-deadline override sends after its handler ran). Every way the
    request reached the handler, so the client must not send a POST again."""

    def __init__(self, end: str):
        assert end in ("answer-then-rst", "close", "rst"), end
        self.end = end
        self.requests: list[bytes] = []
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(8)
        self.sock.settimeout(0.2)
        self._stop = threading.Event()
        self.thread = threading.Thread(target=self._serve, daemon=True)
        self.thread.start()

    @property
    def base_url(self) -> str:
        return f"http://127.0.0.1:{self.sock.getsockname()[1]}"

    def _serve(self):
        import struct
        while not self._stop.is_set():
            try:
                conn, _ = self.sock.accept()
            except socket.timeout:
                continue
            except OSError:
                return
            self.requests.append(self._read_request(conn).split(b"\r\n")[0])
            if self.end == "answer-then-rst":
                conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 1000\r\n\r\npartial")
            if self.end != "close":
                conn.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
            conn.close()

    @staticmethod
    def _read_request(conn) -> bytes:
        """The whole request, head and body. http.client sends the body in a
        second send(); closing with it unread would RST instead of FIN, so
        `close` would test a reset rather than a close without an answer."""
        data = b""
        while b"\r\n\r\n" not in data:
            chunk = conn.recv(65536)
            if not chunk:
                return data
            data += chunk
        head, _, body = data.partition(b"\r\n\r\n")
        length = 0
        for line in head.split(b"\r\n")[1:]:
            name, _, value = line.partition(b":")
            if name.strip().lower() == b"content-length":
                length = int(value.strip())
        while len(body) < length:
            chunk = conn.recv(65536)
            if not chunk:
                break
            body += chunk
        return data

    def close(self):
        self._stop.set()
        self.thread.join(timeout=2)
        self.sock.close()


class HttpStepPacing(unittest.TestCase):
    """The droid's accept limiter (PA_ACCEPT_BURST 6, PA_ACCEPT_PER_SECOND 8)
    resets connections that arrive faster than 8/s, so the client paces its own
    steps and retries a GET's reset once."""

    def side(self, server, **kw):
        self.addCleanup(server.close)
        return console_client.HttpSideChannel(server.base_url, None, **kw)

    def request(self, side, path="/api/status"):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            ok = side.request(console_client.parse_http_step(f"GET {path}", "t"), 2.0)
        return ok, out.getvalue()

    def test_the_default_gap_is_at_or_above_the_limiters_refill_interval(self):
        self.assertGreaterEqual(console_client.HTTP_MIN_GAP_SECONDS, 1 / 8)

    def test_back_to_back_steps_are_spaced_by_the_gap(self):
        server = _ResettingServer(resets=0)
        side = self.side(server, min_gap=0.2)
        for _ in range(3):
            self.assertTrue(self.request(side)[0])
        gaps = [b - a for a, b in zip(server.accepted, server.accepted[1:])]
        self.assertEqual(len(gaps), 2)
        for gap in gaps:
            self.assertGreaterEqual(gap, 0.18)

    def test_one_reset_is_retried_after_the_backoff(self):
        server = _ResettingServer(resets=1)
        side = self.side(server, min_gap=0.0, reset_backoff=0.2)
        ok, out = self.request(side)
        self.assertTrue(ok)
        self.assertIn("[HTTP-RETRY]", out)
        self.assertNotIn("[HTTP-FAILED]", out)
        self.assertIn("HTTP 200 OK", out)
        self.assertEqual(len(server.accepted), 2)
        self.assertGreaterEqual(server.accepted[1] - server.accepted[0], 0.18)

    def test_a_second_reset_fails_the_step_rather_than_looping(self):
        server = _ResettingServer(resets=5)
        side = self.side(server, min_gap=0.0, reset_backoff=0.0)
        ok, out = self.request(side)
        self.assertFalse(ok)
        self.assertIn("[HTTP-FAILED]", out)
        self.assertEqual(len(server.accepted), 2, "one retry, no more")

    def test_a_refused_connection_is_not_retried(self):
        side = console_client.HttpSideChannel(_closed_port_url(), None, min_gap=0.0)
        ok, out = self.request(side)
        self.assertFalse(ok)
        self.assertNotIn("[HTTP-RETRY]", out)

    def post_once(self, server):
        self.addCleanup(server.close)
        side = console_client.HttpSideChannel(
            server.base_url, None, min_gap=0.0, reset_backoff=0.0)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            ok = side.request(console_client.parse_http_step(
                "POST /api/seq/test name=DM:SE30", "t"), 2.0)
        return ok, out.getvalue()

    def test_a_reset_after_the_status_line_fails_and_sends_the_post_once(self):
        # The droid answered, so its handler ran: a retry would run the
        # sequence twice. The limiter never resets after a status line.
        server = _AnswerThenDropServer("answer-then-rst")
        ok, out = self.post_once(server)
        self.assertFalse(ok)
        self.assertIn("[HTTP-FAILED]", out)
        self.assertNotIn("[HTTP-RETRY]", out)
        self.assertEqual(server.requests, [b"POST /api/seq/test HTTP/1.1"])

    def test_a_post_closed_without_an_answer_is_not_sent_again(self):
        # RemoteDisconnected: the whole request went out before the close.
        server = _AnswerThenDropServer("close")
        ok, out = self.post_once(server)
        self.assertFalse(ok)
        self.assertNotIn("[HTTP-RETRY]", out)
        self.assertEqual(server.requests, [b"POST /api/seq/test HTTP/1.1"])

    def test_a_post_reset_after_it_was_read_is_not_sent_again(self):
        # No status line, but the handler had the request: the droid's
        # response-deadline override resets after the handler acted.
        server = _AnswerThenDropServer("rst")
        ok, out = self.post_once(server)
        self.assertFalse(ok)
        self.assertIn("[HTTP-FAILED]", out)
        self.assertNotIn("[HTTP-RETRY]", out)
        self.assertEqual(server.requests, [b"POST /api/seq/test HTTP/1.1"])

    def test_a_get_reset_after_it_was_read_is_retried(self):
        server = _AnswerThenDropServer("rst")
        side = self.side(server, min_gap=0.0, reset_backoff=0.0)
        ok, out = self.request(side, "/api/config")
        self.assertIn("[HTTP-RETRY]", out)
        self.assertEqual(server.requests, [b"GET /api/config HTTP/1.1"] * 2)

    def test_only_a_get_is_ever_resent(self):
        # urllib wraps a failure while it connects and sends in a URLError.
        # Even that reset does not prove the droid never ran the route: its
        # HTTP library calls the handler on a body cut short (#604).
        while_sending = urllib.error.URLError(ConnectionResetError(104, "reset"))
        after_sending = ConnectionResetError(104, "reset")
        retryable = console_client.HttpSideChannel._retryable_reset
        self.assertIsNone(retryable(while_sending, "POST"))
        self.assertIsNone(retryable(after_sending, "POST"))
        self.assertIsNotNone(retryable(while_sending, "GET"))
        self.assertIsNotNone(retryable(after_sending, "GET"))
        self.assertIsNone(retryable(urllib.error.URLError(ConnectionRefusedError()), "GET"))

    def test_a_post_reset_while_it_was_sent_is_sent_once(self):
        sent = []

        def urlopen(request, timeout):
            sent.append(request.get_method())
            raise urllib.error.URLError(ConnectionResetError(104, "Connection reset by peer"))
        side = console_client.HttpSideChannel(
            "http://127.0.0.1:9", None, min_gap=0.0, reset_backoff=0.0)
        out = io.StringIO()
        with mock.patch.object(console_client.urllib.request, "urlopen", urlopen), \
                contextlib.redirect_stdout(out):
            ok = side.request(console_client.parse_http_step(
                "POST /api/seq/test name=DM:SE30", "t"), 2.0)
        self.assertFalse(ok)
        self.assertEqual(sent, ["POST"])
        self.assertNotIn("[HTTP-RETRY]", out.getvalue())
        self.assertIn("[HTTP-FAILED] POST", out.getvalue())
        self.assertIn("Connection reset by peer", out.getvalue())

    def test_the_step_timeout_starts_after_the_pacing_gap(self):
        # A step timeout under the gap used to be spent on the gap itself.
        server = _ResettingServer(resets=0)
        side = self.side(server, min_gap=0.3)
        step = console_client.parse_http_step("GET /api/status", "t")
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            first = side.request(step, 2.0)
            second = side.request(step, 0.2)
        self.assertTrue(first)
        self.assertTrue(second, out.getvalue())
        self.assertNotIn("[HTTP-FAILED]", out.getvalue())


class HttpStepsEndToEnd(unittest.TestCase):
    """main(): the base and run-directory refusals, decided on the rows
    actually selected and before any port is opened, and a whole run that
    mixes Console sends and `http` steps."""

    SHEET = (
        "timeout 2\n"
        "@row 219 discovery\n"
        "send operations\n"
        "@row 413 before-the-flash\n"
        "http GET /api/config > before-flash-config.json\n"
        "@row 355 the-image\n"
        "http GET /api/status\n"
    )

    def setUp(self):
        root = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, root, True)
        self.sheet = os.path.join(root, "sheet.txt")
        with open(self.sheet, "w") as f:
            f.write(self.SHEET)
        self.run_dir = os.path.join(root, "run")
        self.console = _ConsoleStub({"operations": (
            200, b'{"records":[{"id":1,"type":"end","status":"ok","outcome":"completed"}]}')})
        self.addCleanup(self.console.close)
        self.droid = _DroidRoutesStub()
        self.addCleanup(self.droid.close)

    def client(self, *extra):
        return subprocess.run(
            [sys.executable, str(MODULE_PATH), "--script", self.sheet, "--no-color", *extra],
            capture_output=True, text=True, timeout=20,
        )

    def test_no_base_is_refused_before_the_port_opens_and_names_the_rows(self):
        # No --http either, so the transport would be the serial default:
        # the refusal must come first, not an open() error for a missing port.
        r = self.client("--port", "/dev/ttyNONEXISTENT")
        self.assertEqual(r.returncode, console_client.EXIT_TOOL_FAILURE)
        self.assertIn("no --http-base", r.stderr)
        self.assertIn("413 before-the-flash, 355 the-image", r.stderr)
        self.assertNotIn("could not open", r.stderr)
        self.assertEqual(r.stdout, "")

    def test_a_kept_answer_with_no_run_dir_is_refused_and_names_the_row(self):
        r = self.client("--port", "/dev/ttyNONEXISTENT", "--http-base", self.droid.base_url)
        self.assertEqual(r.returncode, console_client.EXIT_TOOL_FAILURE)
        self.assertIn("no --run-dir", r.stderr)
        self.assertIn("413 before-the-flash", r.stderr)
        self.assertNotIn("355 the-image", r.stderr)

    def test_rows_that_send_no_http_need_no_base(self):
        r = self.client("--http", self.console.base_url, "--rows", "discovery")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("=== row 219 discovery ===", r.stdout)

    def test_no_http_and_a_base_together_are_refused(self):
        r = self.client("--port", "/dev/ttyNONEXISTENT", "--no-http",
                        "--http-base", self.droid.base_url)
        self.assertEqual(r.returncode, console_client.EXIT_TOOL_FAILURE)
        self.assertIn("--no-http", r.stderr)

    def test_a_whole_run_mixes_console_sends_and_http_steps(self):
        r = self.client("--http", self.console.base_url, "--http-base", self.droid.base_url,
                        "--run-dir", self.run_dir)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(f"HTTP-BASE: {self.droid.base_url}", r.stdout)
        self.assertIn(f"RUN-DIR: {self.run_dir}", r.stdout)
        self.assertIn("< id=1 type=end status=ok outcome=completed", r.stdout)
        self.assertIn(f"--- http GET {self.droid.base_url}/api/config ---", r.stdout)
        self.assertIn("HTTP 404 Not Found", r.stdout)  # the stub has no /api/status
        with open(os.path.join(self.run_dir, "before-flash-config.json"), "rb") as f:
            self.assertEqual(f.read(), b'{"rc":{"member":"rc_radio"}}')

    def test_a_run_dir_is_neither_created_nor_named_when_no_selected_row_keeps_an_answer(self):
        # make bench-rows always passes one; a replay that keeps nothing must
        # not leave an empty folder behind (factory review of #595, finding 5).
        r = self.client("--http", self.console.base_url, "--http-base", self.droid.base_url,
                        "--run-dir", self.run_dir, "--rows", "discovery,the-image")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertNotIn("RUN-DIR:", r.stdout)
        self.assertFalse(os.path.exists(self.run_dir))

    def test_no_http_keeps_no_answer_so_it_creates_no_run_dir(self):
        # --no-http goes with the serial transport only; the run directory is
        # decided before the port opens, so a missing port still shows it.
        r = self.client("--port", "/dev/ttyNONEXISTENT", "--no-http", "--run-dir", self.run_dir)
        self.assertEqual(r.returncode, console_client.EXIT_TOOL_FAILURE)
        self.assertIn("could not open", r.stderr)
        self.assertFalse(os.path.exists(self.run_dir))

    def test_the_http_base_defaults_to_the_http_transport(self):
        # One stub serving both: --http's base is the droid, so an `http`
        # step with no --http-base goes there.
        r = self.client("--http", self.droid.base_url, "--rows", "the-image")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(f"--- http GET {self.droid.base_url}/api/status ---", r.stdout)

    def test_a_failed_step_exits_5_after_finishing_the_run(self):
        r = self.client("--http", self.console.base_url, "--http-base", _closed_port_url(),
                        "--run-dir", self.run_dir)
        self.assertEqual(r.returncode, console_client.EXIT_HTTP_STEP_FAILED, r.stderr)
        self.assertEqual(r.stdout.count("[HTTP-FAILED]"), 2)
        self.assertIn("=== row 355 the-image ===", r.stdout)

    def test_the_command_line_flag_is_the_same_directive(self):
        r = subprocess.run(
            [sys.executable, str(MODULE_PATH), "--http-base", self.droid.base_url,
             "--port", "/dev/ttyNONEXISTENT", "--http-step", "GET api/config"],
            capture_output=True, text=True, timeout=20,
        )
        self.assertEqual(r.returncode, console_client.EXIT_TOOL_FAILURE)
        self.assertIn("--http-step: http: path 'api/config'", r.stderr)

    def test_no_http_is_refused_beside_the_http_transport(self):
        # --http is itself a network path to the droid, so asserting there is
        # none contradicts it.
        r = self.client("--http", self.console.base_url, "--no-http", "--rows", "the-image")
        self.assertEqual(r.returncode, console_client.EXIT_TOOL_FAILURE)
        self.assertIn("--no-http", r.stderr)

    def test_no_http_lifts_both_refusals_for_a_networkless_board(self):
        # The serial case, decided without a port: a board with no network
        # runs the http rows' sends, and its skips are in the transcript.
        args = types.SimpleNamespace(no_http=True, http_base=None, http=None, run_dir=None)
        flat = console_client.flatten_rows(*console_client.split_into_row_blocks(
            console_client.load_script_file(self.sheet)))
        self.assertIsNone(console_client.http_side_channel_refusal(args, flat))


class ReadLinesFdBurstDrain(unittest.TestCase):
    """#264: a burst delivered in ONE os.read() call must not strand its
    later lines behind a single-line-per-select()-wakeup drain.

    Proven against a real pty pair, not a mocked read(): the whole point is
    that a short multi-line burst genuinely arrives as one kernel read (well
    under the 256-byte request), which is exactly the case the old
    read_fd_line()/read_lines_fd() pair mishandled -- see their docstrings.
    """

    def setUp(self):
        self.master, self.slave = pty.openpty()
        self.addCleanup(self._close_quietly, self.master)
        self.addCleanup(self._close_quietly, self.slave)

    @staticmethod
    def _close_quietly(fd):
        try:
            os.close(fd)
        except OSError:
            pass

    def _open_reader(self):
        slave_path = os.ttyname(self.slave)
        return console_client.open_posix_port(slave_path, 115200)

    def test_a_burst_delivered_in_one_read_prints_every_line(self):
        fd = self._open_reader()
        self.addCleanup(self._close_quietly, fd)
        os.write(self.master, b"line one\nline two\nline three\n")
        # Give the kernel a moment to queue the whole burst before the first
        # select() wake-up -- what makes one os.read() see all of it.
        time.sleep(0.05)

        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = console_client.read_lines_fd(fd, time.time() + 1.0, None)

        self.assertEqual(rc, 0)
        self.assertEqual(out.getvalue().splitlines(),
                          ["line one", "line two", "line three"])

    def test_until_matches_the_last_line_of_a_burst_not_just_the_first(self):
        fd = self._open_reader()
        self.addCleanup(self._close_quietly, fd)
        os.write(self.master, b"line one\nline two\ninit complete\n")
        time.sleep(0.05)

        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = console_client.read_lines_fd(fd, time.time() + 1.0, "init complete")

        self.assertEqual(rc, 0, "the --until string was already in the buffer but was never reached")
        self.assertIn("init complete", out.getvalue())

    def test_a_trailing_partial_chunk_at_the_deadline_is_still_printed(self):
        fd = self._open_reader()
        self.addCleanup(self._close_quietly, fd)
        os.write(self.master, b"line one\nno newline yet")
        time.sleep(0.05)

        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = console_client.read_lines_fd(fd, time.time() + 0.3, None)

        self.assertEqual(rc, 0)
        self.assertEqual(out.getvalue().splitlines(),
                          ["line one", "no newline yet"],
                          "the unterminated tail was discarded at the deadline")


if __name__ == "__main__":
    unittest.main()
