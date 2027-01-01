"""Pin what tools/package_release.py stages, and what it refuses (#677).

A body env stages the update pair and the blank-board parts; the dome env
(protoR2astropixels, ADR 0072) builds no filesystem image, so it stages the
firmware and the blank-board parts only, and its manifest carries no
filesystem version. Every manifest names the firmware its image carries, read
from the image's own marker, so a body image can never be staged under the
dome's name or the other way round.

No PlatformIO and no framework install: the two pio calls
(`build_metadata()`, `board_and_chip()`) and the framework's gen_esp32part.py
are stubbed. The idedata.json files are recorded from real builds, with their
paths replaced by placeholders (test/fixtures/package_release/). Which
firmware an env builds is read from the real platformio.ini.
"""

import contextlib
import importlib.util
import io
import json
import shutil
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).parents[2]
TOOLS_DIR = ROOT / "tools"
FIXTURES = ROOT / "test" / "fixtures" / "package_release"
sys.path.insert(0, str(TOOLS_DIR))
SPEC = importlib.util.spec_from_file_location("package_release", TOOLS_DIR / "package_release.py")
PACKAGER = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = PACKAGER
SPEC.loader.exec_module(PACKAGER)

import check_build_budgets  # noqa: E402  (tools/, on the path above)
import check_image_identity as identity  # noqa: E402

FW_VERSION = "v1.12.0-3-gabcdef12"
FS_VERSION = "fs-v1.12.0-3-gabcdef12"

# The budget rows that matter here: a body row with the filesystem pair, and
# the dome's row without it (tools/build_budgets.json, "fs_rationale").
BUDGETS = {
    "envs": {
        "artoo_esp32": {"flash_budget_bytes": 1, "flash_ceiling_bytes": 2,
                        "fs_budget_bytes": 3, "fs_ceiling_bytes": 4},
        "astropixels": {"flash_budget_bytes": 1, "flash_ceiling_bytes": 2},
    },
}

# partitions/partitions_ota.csv, which both the body's artoo_esp32 and the
# dome use: (name, type, subtype, offset, size).
TABLE_4MB = [
    ("nvs", "data", "nvs", 0x9000, 0x5000),
    ("otadata", "data", "ota", 0xE000, 0x2000),
    ("app0", "app", "ota_0", 0x10000, 0x1A0000),
    ("app1", "app", "ota_1", 0x1B0000, 0x1A0000),
    ("spiffs", "data", "spiffs", 0x350000, 0xA0000),
    ("coredump", "data", "coredump", 0x3F0000, 0x10000),
]


class FakeRow:
    def __init__(self, name, ptype, subtype, offset, size):
        self.name, self.type, self.subtype, self.offset, self.size = name, ptype, subtype, offset, size


class FakeTable:
    def __init__(self, rows):
        self.rows = [FakeRow(*row) for row in rows]

    def find_by_type(self, ptype, subtype):
        return (row for row in self.rows if row.type == ptype and row.subtype == subtype)


def fake_gen_esp32part(rows):
    """Stands in for the framework's gen_esp32part module: a table from `rows`."""
    class PartitionTable:
        @staticmethod
        def from_binary(_data):
            return FakeTable(rows)

    return type("gen_esp32part", (), {"PartitionTable": PartitionTable})


def app_image(firmware, version=FW_VERSION, size=4096):
    """A firmware.bin whose first bytes are what check_image_identity reads."""
    data = bytearray(max(size, identity.PREFIX_BYTES))
    data[0] = identity.IMAGE_MAGIC
    data[identity.APP_DESC_OFFSET:identity.APP_DESC_OFFSET + 4] = identity.APP_DESC_MAGIC.to_bytes(4, "little")
    if firmware is not None:
        marker = identity.MARKER_TAG + firmware.encode() + b"\0" + version.encode() + b"\0"
        data[identity.MARKER_OFFSET:identity.MARKER_OFFSET + len(marker)] = marker
    return bytes(data)


class PackagerTest(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="package_release_"))
        self.addCleanup(shutil.rmtree, self.tmp)
        self.build_root = self.tmp / "build"
        self.framework = self.tmp / "framework"
        self.out = self.tmp / "out"
        self.rows = list(TABLE_4MB)
        self.versions_read = []
        patches = [
            mock.patch.object(PACKAGER, "BUILD_ROOT", self.build_root),
            mock.patch.object(PACKAGER, "env_for_pio",
                              lambda env_name: {"PLATFORMIO_CORE_DIR": str(self.tmp)}),
            mock.patch.object(PACKAGER, "build_metadata", lambda env_name, env: self.idedata(env_name)),
            mock.patch.object(PACKAGER, "board_and_chip", lambda env_name, env: ("board", "esp32")),
            mock.patch.object(PACKAGER, "load_gen_esp32part", lambda env: fake_gen_esp32part(self.rows)),
            mock.patch.object(PACKAGER, "read_version", self.read_version),
            mock.patch.object(check_build_budgets, "load_budgets", lambda: BUDGETS),
        ]
        for patch in patches:
            patch.start()
            self.addCleanup(patch.stop)

    def read_version(self, name, key):
        self.versions_read.append(name)
        return {"fw-version.json": FW_VERSION, "fs-version.json": FS_VERSION}[name]

    def idedata(self, env_name):
        text = (FIXTURES / f"{env_name}-idedata.json").read_text(encoding="utf-8")
        text = text.replace("$BUILD", str(self.build_root / env_name)).replace("$FRAMEWORK", str(self.framework))
        return json.loads(text)

    def build(self, env_name, firmware, littlefs=True, bootloader_size=64):
        """A build dir as the env's last build leaves it."""
        build_dir = self.build_root / env_name
        build_dir.mkdir(parents=True)
        self.framework.mkdir(exist_ok=True)
        (build_dir / "bootloader.bin").write_bytes(b"\x01" * bootloader_size)
        (build_dir / "partitions.bin").write_bytes(b"\x02" * 64)
        (self.framework / "boot_app0.bin").write_bytes(b"\x03" * 64)
        (build_dir / "firmware.bin").write_bytes(firmware)
        if littlefs:
            (build_dir / "littlefs.bin").write_bytes(b"\x04" * 128)

    def package(self, env_name):
        with contextlib.redirect_stderr(io.StringIO()):
            return PACKAGER.package(env_name, self.out)[1]

    def plan(self, env_name):
        images = PACKAGER.plan_images(env_name, self.idedata(env_name), {"PLATFORMIO_CORE_DIR": str(self.tmp)})
        return {part: offset for part, _, offset, _ in images}

    def assert_refused(self, env_name, *named):
        with self.assertRaises(PACKAGER.PackagingError) as caught:
            self.package(env_name)
        for word in named:
            self.assertIn(word, str(caught.exception))
        self.assertFalse(self.out.exists() and any(self.out.iterdir()), "a refused env staged files")
        return str(caught.exception)


class BodyEnvTest(PackagerTest):
    def test_a_body_env_stages_five_images_and_its_filesystem_version(self):
        self.build("artoo_esp32", app_image(identity.PROTOR2))
        manifest = self.package("artoo_esp32")
        parts = {entry["part"]: entry for entry in manifest["flash"]}
        self.assertEqual(sorted(parts), ["boot_app0", "bootloader", "filesystem", "firmware", "partitions"])
        self.assertEqual(parts["firmware"]["offset"], "0x10000")
        self.assertEqual(parts["firmware"]["file"], "artoo_esp32-firmware.bin")
        self.assertEqual(parts["filesystem"]["offset"], "0x350000")
        self.assertEqual(parts["filesystem"]["file"], "artoo_esp32-filesystem.bin")
        self.assertEqual(manifest["filesystem_version"], FS_VERSION)
        self.assertEqual(manifest["firmware_version"], FW_VERSION)
        self.assertEqual(
            sorted(path.name for path in self.out.iterdir()),
            sorted([entry["file"] for entry in manifest["flash"]] + ["artoo_esp32-manifest.json"]),
        )

    def test_a_budget_row_with_half_the_filesystem_pair_is_refused(self):
        # A hand-editing slip in tools/build_budgets.json: check_build_budgets.py
        # quietly skips buildfs for such a row, so staging it as "no filesystem"
        # would publish a body set without its pages image.
        half = {"envs": {"artoo_esp32": {"flash_budget_bytes": 1, "flash_ceiling_bytes": 2,
                                         "fs_budget_bytes": 3}}}
        self.build("artoo_esp32", app_image(identity.PROTOR2))
        with mock.patch.object(check_build_budgets, "load_budgets", lambda: half):
            self.assert_refused("artoo_esp32", "artoo_esp32", "fs_ceiling_bytes")

    def test_a_missing_bootloader_is_refused(self):
        self.build("artoo_esp32", app_image(identity.PROTOR2))
        (self.build_root / "artoo_esp32" / "bootloader.bin").unlink()
        with self.assertRaisesRegex(PACKAGER.PackagingError, "bootloader.bin"):
            self.plan("artoo_esp32")

    def test_an_overlap_is_refused(self):
        # The bootloader at 0x1000 runs past the partition table at 0x8000.
        self.build("artoo_esp32", app_image(identity.PROTOR2), bootloader_size=0x7001)
        images = PACKAGER.plan_images("artoo_esp32", self.idedata("artoo_esp32"), {})
        with self.assertRaisesRegex(PACKAGER.PackagingError, "overlaps"):
            PACKAGER.check_layout(images)

    def test_an_image_larger_than_its_partition_is_refused(self):
        self.rows = [row if row[2] != "ota_0" else ("app0", "app", "ota_0", 0x10000, 1024) for row in TABLE_4MB]
        self.build("artoo_esp32", app_image(identity.PROTOR2))
        images = PACKAGER.plan_images("artoo_esp32", self.idedata("artoo_esp32"), {})
        with self.assertRaisesRegex(PACKAGER.PackagingError, "larger than its"):
            PACKAGER.check_layout(images)

    def test_boot_app0_off_otadata_is_refused(self):
        self.rows = [row if row[2] != "ota" else ("otadata", "data", "ota", 0xD000, 0x2000) for row in TABLE_4MB]
        self.build("artoo_esp32", app_image(identity.PROTOR2))
        with self.assertRaisesRegex(PACKAGER.PackagingError, "otadata"):
            self.plan("artoo_esp32")


class DomeEnvTest(PackagerTest):
    def test_the_dome_stages_four_images_and_no_filesystem(self):
        # The dome's table keeps its spiffs row, and an older build left a
        # littlefs.bin beside the firmware: neither makes a filesystem image.
        self.build("astropixels", app_image(identity.PROTOR2ASTROPIXELS), littlefs=True)
        manifest = self.package("astropixels")
        self.assertEqual(
            [(entry["part"], entry["file"], entry["offset"]) for entry in manifest["flash"]],
            [
                ("bootloader", "astropixels-bootloader.bin", "0x1000"),
                ("partitions", "astropixels-partitions.bin", "0x8000"),
                ("boot_app0", "astropixels-boot_app0.bin", "0xe000"),
                ("firmware", "astropixels-firmware.bin", "0x10000"),
            ],
        )
        self.assertIsNone(manifest["filesystem_version"])
        self.assertEqual(manifest["firmware_version"], FW_VERSION)
        self.assertNotIn("fs-version.json", self.versions_read)
        self.assertEqual(
            sorted(path.name for path in self.out.iterdir()),
            sorted([entry["file"] for entry in manifest["flash"]] + ["astropixels-manifest.json"]),
        )


class FirmwareFieldTest(PackagerTest):
    def test_the_manifest_names_the_dome_firmware(self):
        self.build("astropixels", app_image(identity.PROTOR2ASTROPIXELS), littlefs=False)
        self.assertEqual(self.package("astropixels")["firmware"], "protor2astropixels")

    def test_the_manifest_names_the_body_firmware(self):
        self.build("artoo_esp32", app_image(identity.PROTOR2))
        self.assertEqual(self.package("artoo_esp32")["firmware"], "protor2")

    def test_a_dome_env_with_a_body_image_is_refused(self):
        self.build("astropixels", app_image(identity.PROTOR2), littlefs=False)
        self.assert_refused("astropixels", "protor2astropixels", "reads as protor2 ")

    def test_a_body_env_with_the_dome_image_is_refused(self):
        self.build("artoo_esp32", app_image(identity.PROTOR2ASTROPIXELS))
        self.assert_refused("artoo_esp32", "protor2astropixels", "expected protor2")

    def test_an_image_of_another_version_is_refused(self):
        self.build("artoo_esp32", app_image(identity.PROTOR2, version="v0.0.0-other"))
        self.assert_refused("artoo_esp32", "v0.0.0-other", FW_VERSION)

    def test_an_image_with_no_marker_is_refused(self):
        self.build("artoo_esp32", app_image(None))
        self.assert_refused("artoo_esp32", "unknown", "protor2")


if __name__ == "__main__":
    unittest.main()
