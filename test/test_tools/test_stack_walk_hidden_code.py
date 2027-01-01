"""Code the Xtensa listing prints as data, and calls through the log hook (#430).

The artoo-esp32 image keeps only part of its `.xt.prop` property table, and
objdump decodes an address in a gap between records by the next record's
flags, so a third of the image's function bodies print as literal words: frame
0, no calls. `Image._recover_data_bodies()` reads those bodies - and only those
- from a copy of the image with the tables removed. Taking the stripped copy for
every body would be wrong: where the tables mark in-body data correctly, the
stripped listing decodes it as instructions and a body that was fine loses a
real call.

The fakes below answer objdump for two listings of one image: the product one,
and the one of the copy objcopy writes, told apart by the copy's path.

src/main.cpp sets ESP-IDF's log print hook with esp_log_set_vprintf(), and
esp_log_va() and esp_log() call through the pointer it stores.
`Image.stitch_pointer_calls()` finds those callers in the listing - a load of
the pointer plus an indirect call - rather than taking them from a list.

The WiFi libraries call through a pointer to a table of function pointers,
`g_osi_funcs_p` -> `g_wifi_osi_funcs`, at a row offset each call site loads.
`Image.stitch_pointer_table_calls()` gives a caller only the rows its `l32i`
offsets name, and every row when it loads none (#696). A wrong filter makes a
stack look safer than it is, so the rows a caller gets are pinned here.
"""

import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "tools"))

import stack_usage_report as sur  # noqa: E402

ROOT_FN = 0x40100000   # decodes in both listings; calls the other two
HIDDEN = 0x40101000    # printed as data in the product listing only
DEEP = 0x40102000      # decodes in both; reached only from HIDDEN
STILL_DATA = 0x40103000  # printed as data in both listings
LOG_VA = 0x40104000    # calls through the hook pointer
SETTER = 0x40105000    # stores the hook pointer, calls nothing
HOOK = 0x40106000      # the installed hook
POINTER = 0x3FFB0470   # the pointer variable
OSI_DECIMAL = 0x40107000  # calls through the table at offset 8, printed in decimal
OSI_HEX = 0x40108000      # ... at offset 0x150, printed in hex
OSI_NONE = 0x40109000     # calls through the table at no row offset it loads
ROW_4 = 0x4010A000        # the table's rows: offset 4, 8 and 0x150
ROW_8 = 0x4010B000
ROW_150 = 0x4010C000
TABLE_POINTER = 0x3FFB0480
TABLE = 0x3FFB0500
TABLE_SIZE = 0x154
ROW_FRAMES = {ROW_4: 1024, ROW_8: 64, ROW_150: 256}

HIDDEN_FRAME = 96
DEEP_FRAME = 512
HOOK_FRAME = 2048

SYMBOLS = [
    "SYMBOL TABLE:",
    f"{ROOT_FN:08x} g     F .flash.text\t00000009 rootTask",
    f"{HIDDEN:08x} g     F .flash.text\t00000009 hiddenBody",
    f"{DEEP:08x} g     F .flash.text\t00000005 deepCallee",
    f"{STILL_DATA:08x} g     F .flash.text\t00000004 stillData",
    f"{LOG_VA:08x} g     F .flash.text\t0000000b esp_log_va",
    f"{SETTER:08x} g     F .flash.text\t00000008 esp_log_set_vprintf",
    f"{HOOK:08x} l     F .flash.text\t00000005 paLogIdfVprintf(char const*, __va_list_tag)",
    f"{POINTER:08x} g     O .dram0.data\t00000004 esp_log_vprint_func",
    f"{OSI_DECIMAL:08x} g     F .flash.text\t0000000e osiDecimal",
    f"{OSI_HEX:08x} g     F .flash.text\t0000000e osiHex",
    f"{OSI_NONE:08x} g     F .flash.text\t0000000b osiNone",
    f"{ROW_4:08x} g     F .flash.text\t00000005 row4",
    f"{ROW_8:08x} g     F .flash.text\t00000005 row8",
    f"{ROW_150:08x} g     F .flash.text\t00000005 row150",
    f"{TABLE_POINTER:08x} g     O .dram0.data\t00000004 g_osi_funcs_p",
    f"{TABLE:08x} g     O .dram0.data\t{TABLE_SIZE:08x} g_wifi_osi_funcs",
]


def table_dump():
    """`objdump -s` of the table: a version word, then the three rows."""
    words = [0] * (TABLE_SIZE // 4)
    words[0] = 4
    words[1], words[2], words[0x150 // 4] = ROW_4, ROW_8, ROW_150
    raw = b"".join(w.to_bytes(4, "little") for w in words)
    lines = ["Contents of section .dram0.data:"]
    for at in range(0, len(raw), 16):
        chunk = raw[at:at + 16]
        groups = " ".join(chunk[i:i + 4].hex() for i in range(0, len(chunk), 4))
        lines.append(f" {TABLE + at:08x} {groups}  ................")
    return lines


def body(addr, *insns):
    """Listing lines for one body: (raw bytes, mnemonic, operands) per insn."""
    lines, pc = [], addr
    for raw, mnem, ops in insns:
        lines.append(f"{pc:08x}:\t{raw:<14}\t{mnem}\t{ops}".rstrip())
        pc += len(raw) // 2
    return lines


def header(addr, name):
    return ["", f"{addr:08x} <{name}>:"]


ENTRY = "004136"   # entry a1, N: 3 bytes, first byte 0x36
RETW = "f01d"      # retw.n: 2 bytes, first byte 0x1d
CALL8 = "000025"   # call8: 3 bytes, first byte 0x25

COMMON = (
    header(ROOT_FN, "rootTask")
    + body(ROOT_FN, (ENTRY, "entry", "a1, 32"),
           (CALL8, "call8", f"{HIDDEN:08x} <hiddenBody>"),
           (RETW, "retw.n", ""))
    + header(STILL_DATA, "stillData")
    + body(STILL_DATA, ("00613600", ".word", "0x00613600"))
    + header(LOG_VA, "esp_log_va")
    + body(LOG_VA, (ENTRY, "entry", "a1, 32"),
           ("fff981", "l32r", f"a8, 40100f00 <rootTask-0x100> ({POINTER:08x} <esp_log_vprint_func>)"),
           ("0088a2", "l32i", "a8, a8, 0"),
           ("0008e0", "callx8", "a8"))
    + header(SETTER, "esp_log_set_vprintf")
    + body(SETTER, (ENTRY, "entry", "a1, 32"),
           ("fff921", "l32r", f"a2, 40100f04 <rootTask-0xfc> ({POINTER:08x} <esp_log_vprint_func>)"),
           (RETW, "retw.n", ""))
    + header(HOOK, "paLogIdfVprintf(char const*, __va_list_tag)")
    + body(HOOK, (ENTRY, "entry", f"a1, {HOOK_FRAME}"), (RETW, "retw.n", ""))
    + header(OSI_DECIMAL, "osiDecimal")
    + body(OSI_DECIMAL, (ENTRY, "entry", "a1, 32"),
           ("fff931", "l32r", f"a3, 40100f08 <rootTask-0xf8> ({TABLE_POINTER:08x} <g_osi_funcs_p>)"),
           ("0338", "l32i.n", "a3, a3, 0"),
           ("022382", "l32i", "a8, a3, 8"),
           ("0008e0", "callx8", "a8"))
    + header(OSI_HEX, "osiHex")
    + body(OSI_HEX, (ENTRY, "entry", "a1, 32"),
           ("fff931", "l32r", f"a3, 40100f08 <rootTask-0xf8> ({TABLE_POINTER:08x} <g_osi_funcs_p>)"),
           ("0338", "l32i.n", "a3, a3, 0"),
           ("542382", "l32i", "a8, a3, 0x150"),
           ("0008e0", "callx8", "a8"))
    + header(OSI_NONE, "osiNone")
    + body(OSI_NONE, (ENTRY, "entry", "a1, 32"),
           ("fff931", "l32r", f"a3, 40100f08 <rootTask-0xf8> ({TABLE_POINTER:08x} <g_osi_funcs_p>)"),
           ("0338", "l32i.n", "a3, a3, 0"),
           ("0003e0", "callx8", "a3"))
    + header(ROW_4, "row4")
    + body(ROW_4, (ENTRY, "entry", f"a1, {ROW_FRAMES[ROW_4]}"), (RETW, "retw.n", ""))
    + header(ROW_8, "row8")
    + body(ROW_8, (ENTRY, "entry", f"a1, {ROW_FRAMES[ROW_8]}"), (RETW, "retw.n", ""))
    + header(ROW_150, "row150")
    + body(ROW_150, (ENTRY, "entry", f"a1, {ROW_FRAMES[ROW_150]}"), (RETW, "retw.n", ""))
)

# The product listing: hiddenBody is literal words, and deepCallee decodes as
# a leaf.
PRODUCT = (
    ["Disassembly of section .flash.text:"]
    + COMMON
    + header(HIDDEN, "hiddenBody")
    + body(HIDDEN, ("00613600", ".word", "0x00613600"),
           ("25000000", ".word", "0x25000000"))
    + header(DEEP, "deepCallee")
    + body(DEEP, (ENTRY, "entry", f"a1, {DEEP_FRAME}"), (RETW, "retw.n", ""))
)

# The stripped listing: hiddenBody decodes, and so does deepCallee - but with a
# call the product listing does not have, the way in-body data the property
# table marked correctly decodes as a phantom instruction once it is gone.
STRIPPED = (
    ["Disassembly of section .flash.text:"]
    + COMMON
    + header(HIDDEN, "hiddenBody")
    + body(HIDDEN, (ENTRY, "entry", f"a1, {HIDDEN_FRAME}"),
           (CALL8, "call8", f"{DEEP:08x} <deepCallee>"),
           (RETW, "retw.n", ""))
    + header(DEEP, "deepCallee")
    + body(DEEP, (ENTRY, "entry", f"a1, {DEEP_FRAME}"),
           (CALL8, "call8", f"{HOOK:08x} <paLogIdfVprintf(char const*, __va_list_tag)>"))
)


class TwoListingImage(sur.Image):
    """Answers objdump from PRODUCT, or from STRIPPED for objcopy's copy."""

    def _run(self, argv):
        self.argvs = getattr(self, "argvs", []) + [argv]
        if argv[0].endswith("objcopy"):
            return iter([])
        if "-t" in argv:
            return iter(SYMBOLS)
        if "-s" in argv:
            return iter(table_dump())
        if any(arg.endswith("no-xt-prop.elf") for arg in argv):
            return iter(STRIPPED)
        return iter(PRODUCT)


def image(arch="xtensa"):
    return TwoListingImage("fake", Path("fake.elf"), Path("/tc/xtensa-esp32-elf-objdump"), arch)


class ABodyPrintedAsDataIsReadFromTheStrippedCopy(unittest.TestCase):
    def setUp(self):
        self.image = image()

    def test_objcopy_removes_both_property_tables(self):
        copies = [a for a in self.image.argvs if a[0].endswith("objcopy")]
        self.assertEqual(len(copies), 1)
        self.assertEqual(copies[0][0], "/tc/xtensa-esp32-elf-objcopy")
        self.assertIn("--remove-section=.xt.prop", copies[0])
        self.assertIn("--remove-section=.xt.lit", copies[0])

    def test_the_hidden_body_gets_its_frame_and_its_call(self):
        fn = self.image.funcs[HIDDEN]
        self.assertEqual((fn.frame, fn.frame_kind), (HIDDEN_FRAME, "fixed"))
        self.assertEqual([c[0] for c in fn.calls], [DEEP])
        self.assertEqual(self.image.recovered_bodies, {HIDDEN})

    def test_a_decoded_body_keeps_the_product_listing(self):
        # The stripped listing gives deepCallee a call; the walk must not take it.
        self.assertEqual(self.image.funcs[DEEP].calls, [])
        walker = sur.Walker([self.image], sur.DEFAULT_PRUNE)
        total, chain, _ = walker.depth(self.image, self.image.funcs[ROOT_FN])
        self.assertEqual(total, HIDDEN_FRAME + DEEP_FRAME)
        self.assertEqual([step[0] for step in chain], ["hiddenBody", "deepCallee"])

    def test_a_body_still_data_stays_undecoded_and_counted(self):
        self.assertEqual(self.image.funcs[STILL_DATA].frame_kind, "undecoded")
        self.assertEqual(self.image.data_bodies, {STILL_DATA})
        # Printed as data is not "could not be framing-checked".
        self.assertNotIn("stillData", self.image.unvalidated_bodies)

    def test_riscv_is_never_stripped(self):
        riscv = image("riscv")
        self.assertFalse(any(a[0].endswith("objcopy") for a in riscv.argvs))
        self.assertEqual(riscv.funcs[HIDDEN].frame_kind, "undecoded")

    def test_a_recovered_body_can_still_be_walked_from_its_archive(self):
        class Archives(sur.ArchiveBodies):
            def __init__(self):
                pass

            def body(self, name):
                return {"hiddenBody": (HIDDEN_FRAME, {"stillData"})}.get(name)

        adopted = self.image.adopt_archive_bodies(["hiddenBody"], Archives())
        self.assertEqual(adopted, ["hiddenBody"])
        with self.assertRaises(sur.Fatal):
            self.image.adopt_archive_bodies(["deepCallee"], Archives())


class TheLogHookIsWalkedFromEveryCallThroughItsPointer(unittest.TestCase):
    def setUp(self):
        self.image = image()

    def test_the_callers_are_found_not_listed(self):
        callers = self.image.stitch_pointer_calls("esp_log_vprint_func",
                                                  ["paLogIdfVprintf"])
        # The setter loads the pointer too, but makes no call through it.
        self.assertEqual([fn.name for fn in callers], ["esp_log_va"])
        walker = sur.Walker([self.image], sur.DEFAULT_PRUNE)
        total, chain, _ = walker.depth(self.image, self.image.funcs[LOG_VA])
        self.assertEqual(total, HOOK_FRAME)
        self.assertEqual(chain[0][3], "stitched via esp_log_vprint_func")

    def test_an_absent_pointer_or_callee_is_reported(self):
        with self.assertRaises(KeyError):
            self.image.stitch_pointer_calls("renamed_func", ["paLogIdfVprintf"])
        with self.assertRaises(KeyError):
            self.image.stitch_pointer_calls("esp_log_vprint_func", ["renamedHook"])

    def test_a_pointer_nothing_calls_through_is_refused(self):
        self.image.funcs[LOG_VA].indirect = []
        with self.assertRaises(sur.Fatal):
            self.image.stitch_pointer_calls("esp_log_vprint_func", ["paLogIdfVprintf"])

    def test_riscv_names_the_pointer_after_a_hash(self):
        fn = sur.Function(LOG_VA, "esp_log_va")
        riscv = image("riscv")
        riscv._riscv_flow(fn, LOG_VA, "lw",
                          f"a5,-1780(gp) # {POINTER:08x} <esp_log_vprint_func>",
                          None, {})
        self.assertEqual(fn.refs, {POINTER})


class ATableCallerGetsTheRowsItLoads(unittest.TestCase):
    def setUp(self):
        self.image = image()
        self.callers = self.image.stitch_pointer_table_calls("g_osi_funcs_p",
                                                             "g_wifi_osi_funcs")

    def stitched(self, addr):
        return sorted(c[0] for c in self.image.funcs[addr].calls
                      if c[1] == "stitched via g_osi_funcs_p")

    def test_the_callers_are_found_not_listed(self):
        self.assertEqual([fn.name for fn in self.callers],
                         ["osiDecimal", "osiHex", "osiNone"])

    def test_a_decimal_offset_gets_that_row_only(self):
        self.assertEqual(self.stitched(OSI_DECIMAL), [ROW_8])

    def test_a_hex_offset_gets_that_row_only(self):
        self.assertEqual(self.stitched(OSI_HEX), [ROW_150])

    def test_a_caller_that_loads_no_row_offset_keeps_every_row(self):
        self.assertEqual(self.stitched(OSI_NONE), [ROW_4, ROW_8, ROW_150])
        walker = sur.Walker([self.image], sur.DEFAULT_PRUNE)
        total, _chain, _ = walker.depth(self.image, self.image.funcs[OSI_NONE])
        self.assertEqual(total, ROW_FRAMES[ROW_4])


if __name__ == "__main__":
    unittest.main()
