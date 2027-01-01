#!/usr/bin/env python3
"""Stage one env's release images: the update files and the blank-board parts.

A release used to carry only `<env>-firmware.bin` and `<env>-filesystem.bin`,
which update a running droid but cannot bring up a blank board: that also
needs the bootloader, the partition table and boot_app0, each at its own flash
offset, and no asset or doc named them (#473). This script stages them from
the env's last build, plus `<env>-manifest.json`:

    {env, firmware, board, chip, tag, commit, firmware_version,
     filesystem_version, flash: [{part, file, offset, size, sha256}, ...]}
                                                         (flash sorted by offset)

A body env stages five images. An env whose row in tools/build_budgets.json
carries no filesystem budget builds no filesystem image, the dome's
(protoR2astropixels, ADR 0072, whose pages are inside its firmware): it stages
four, and its filesystem_version is null. data/fs-version.json is the body's
stamp and is never read for it.

`firmware` is the firmware the image says it is, read from its own marker
(tools/check_image_identity.py). It must be the firmware the env builds
(tools/ota_board_guard.py) and carry the firmware_version the manifest states,
or nothing is staged: both firmwares flash as `--chip esp32`, so nothing in
esptool would stop a body image going onto the dome.

Every offset comes from that build, never from a table typed here:

- bootloader, partitions, boot_app0 and their offsets: PlatformIO's build
  metadata, `extra.flash_images` in the env's idedata.json. A plain build
  never writes that file, so this script asks pio for it (`-t idedata`).
- firmware: the partition table the build wrote (partitions.bin), its
  `ota_0` row, the partition the bootloader starts after boot_app0 resets
  otadata. Where the metadata also carries `extra.application_offset`, the
  two must agree.
- filesystem, for an env that builds one: that partition table's `spiffs`
  row, the partition the LittleFS image is built for. The dome's table has a
  `spiffs` row too, with nothing built for it, so the row is never the test
  for whether an env has a filesystem image.

partitions.bin is read with the framework's own gen_esp32part.py, the tool
that wrote it, so its binary format is not re-implemented here.

Run it after the env's firmware build, and `buildfs` where it builds a
filesystem (CI runs
tools/check_build_budgets.py first, so the images passed the same budgets and
envelope check Verification holds them to):

    python3 tools/package_release.py --env artoo_esp32 --out release-artifacts [--tag v1.4.0]

It fails, and stages nothing it was unsure of, on a missing part, an image
the metadata names that is not on disk, overlapping regions, an image larger
than its partition, boot_app0 anywhere but the otadata partition, an image
that is not the env's firmware or version, or a pio or envelope failure. It
never ships the builder's firmware.factory.bin: that merge leaves LittleFS out
and only prints, without failing, when it cannot be made.
"""

import argparse
import contextlib
import hashlib
import importlib.util
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

import check_build_budgets  # tools/, beside this script: run_pio, the core dir, the budget rows
import check_framework_envelope  # tools/, beside this script
import check_image_identity  # tools/, beside this script: which firmware an image is
import ota_board_guard  # tools/, beside this script: which firmware an env builds

ROOT = Path(__file__).resolve().parents[1]
BUILD_ROOT = ROOT / ".pio" / "build"

# The three images a blank board needs besides the app (and the filesystem,
# where the env builds one), by the basename the build metadata gives them. A
# build whose metadata lacks one of them is refused rather than shipped
# without it.
REQUIRED_EXTRA_IMAGES = {
    "bootloader.bin": "bootloader",
    "partitions.bin": "partitions",
    "boot_app0.bin": "boot_app0",
}


class PackagingError(Exception):
    """A condition that makes the staged set unsafe to flash."""


def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 16), b""):
            digest.update(chunk)
    return digest.hexdigest()


def env_for_pio(env_name):
    """The environment pio runs in: this env's PlatformIO core dir."""
    env = os.environ.copy()
    env["PLATFORMIO_CORE_DIR"] = check_build_budgets.get_platformio_core_dir(
        env_name, check_build_budgets.load_budgets()
    )
    return env


def build_metadata(env_name, env):
    """Ask pio for the env's build metadata and return its parsed idedata.json.

    Runs under the build lock and keeps its log beside the build's
    (build-logs/<env>-idedata.log). The dump runs the env's pre-scripts and
    the platform's configuration again, which is the same step that can
    half-run the shared pool's rebuild during a `buildfs`, so the framework
    envelope is checked after it as well.
    """
    print(f"Reading build metadata for {env_name}...", file=sys.stderr)
    code = check_build_budgets.run_pio(
        ["pio", "run", "-e", env_name, "-t", "idedata"], env, 600, env_name, "idedata"
    )
    if code != 0:
        raise PackagingError(
            f"pio run -e {env_name} -t idedata "
            + ("timed out" if code is None else f"exited with code {code}")
        )
    with contextlib.redirect_stdout(sys.stderr):
        if check_framework_envelope.check(env_name, quiet=True) != 0:
            raise PackagingError(f"{env_name}: the framework envelope did not hold after -t idedata")
    path = BUILD_ROOT / env_name / "idedata.json"
    if not path.is_file():
        raise PackagingError(f"pio wrote no {path}")
    return json.loads(path.read_text(encoding="utf-8"))


def board_and_chip(env_name, env):
    """The env's board id and its chip, as esptool names it (`esp32p4`).

    The board comes from the resolved project config (an env inherits it
    through `extends`), the chip from that board's manifest in the env's own
    platform. tools/build_budgets.json's platform keys are not chips: its
    `esp32` entry is the default pool for every env that is not a P4.
    """
    out = subprocess.check_output(
        ["pio", "project", "config", "--json-output"], cwd=ROOT, env=env, text=True
    )
    options = dict(dict(json.loads(out)).get(f"env:{env_name}", []))
    board = options.get("board")
    if not board:
        raise PackagingError(f"env:{env_name} names no board in platformio.ini")
    out = subprocess.check_output(
        ["pio", "boards", "--installed", "--json-output"], cwd=ROOT, env=env, text=True
    )
    mcus = {b["mcu"] for b in json.loads(out) if b["id"] == board and b["platform"] == "espressif32"}
    if len(mcus) != 1:
        raise PackagingError(
            f"board {board} resolves to {sorted(mcus) or 'no'} espressif32 MCU in "
            f"{env['PLATFORMIO_CORE_DIR']}; expected exactly one"
        )
    return board, mcus.pop().lower()


def load_gen_esp32part(env):
    """The framework's own partition-table tool, from this env's core dir."""
    path = (
        Path(env["PLATFORMIO_CORE_DIR"])
        / "packages" / "framework-arduinoespressif32" / "tools" / "gen_esp32part.py"
    )
    if not path.is_file():
        raise PackagingError(f"no {path}: the framework is not installed in this core dir")
    spec = importlib.util.spec_from_file_location("gen_esp32part", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    module.quiet = True  # its status() prints otherwise
    return module


def builds_filesystem(env_name):
    """Whether the env builds a filesystem image: its budget row has the fs pair.

    tools/check_build_budgets.py images a filesystem for an env only when its
    row carries both fs_budget_bytes and fs_ceiling_bytes. That rule is
    written inline in its main(), so it is repeated here as the same two-key
    test, on the same row: both keys, a filesystem; neither, none.

    A row with only one of the two is refused. The budget script skips
    buildfs for it without a word, so staging it as an env without a
    filesystem would publish a body set with no pages image, and a manifest
    saying the body has none.
    """
    row = check_build_budgets.load_budgets()["envs"].get(env_name)
    if row is None:
        raise PackagingError(f"tools/build_budgets.json has no row for {env_name}")
    keys = ("fs_budget_bytes", "fs_ceiling_bytes")
    present = [key for key in keys if row.get(key) is not None]
    if len(present) == 1:
        (missing,) = set(keys) - set(present)
        raise PackagingError(
            f"tools/build_budgets.json's {env_name} row has {present[0]} but no {missing}: "
            "give it both or neither"
        )
    return len(present) == 2


def one_partition(table, ptype, subtype):
    rows = list(table.find_by_type(ptype, subtype))
    if len(rows) != 1:
        raise PackagingError(f"partitions.bin has {len(rows)} {ptype}/{subtype} rows, expected one")
    return rows[0]


def plan_images(env_name, idedata, env):
    """Every image to stage, as (part, source path, offset, region size or None).

    `region size` is the partition the image must fit, where there is one.
    """
    build_dir = BUILD_ROOT / env_name
    extra = idedata.get("extra", {})
    flash_images = extra.get("flash_images") or []
    images = []
    seen = {}
    for item in flash_images:
        path = Path(item["path"])
        name = path.name
        if "factory" in name:
            raise PackagingError(f"{name} is in the flash images; a factory image is never shipped")
        if name in seen:
            raise PackagingError(f"two flash images are both named {name}")
        if not path.is_file():
            raise PackagingError(f"the build metadata names {path}, which does not exist")
        part = REQUIRED_EXTRA_IMAGES.get(name, path.stem)
        seen[name] = part
        images.append((part, path, int(item["offset"], 0), None))
    missing = sorted(set(REQUIRED_EXTRA_IMAGES) - set(seen))
    if missing:
        raise PackagingError(
            f"the build metadata's flash_images lacks {', '.join(missing)}; "
            "a blank board cannot boot without it"
        )

    partitions_bin = next(path for part, path, _, _ in images if part == "partitions")
    gen = load_gen_esp32part(env)
    table = gen.PartitionTable.from_binary(partitions_bin.read_bytes())
    app = one_partition(table, "app", "ota_0")

    declared = extra.get("application_offset")
    if declared is not None and int(declared, 0) != app.offset:
        raise PackagingError(
            f"extra.application_offset is {declared} but partitions.bin puts ota_0 at {app.offset:#x}"
        )

    # boot_app0 is the initial image of the otadata partition (it points the
    # bootloader at ota_0), and its offset comes from the board manifest, not
    # from this table, so the two must agree: written anywhere else it would
    # land in another partition and leave otadata stale. Its size is then
    # held to that partition by check_layout.
    otadata = one_partition(table, "data", "ota")
    boot_app0 = next(image for image in images if image[0] == "boot_app0")
    if boot_app0[2] != otadata.offset:
        raise PackagingError(
            f"boot_app0 is at {boot_app0[2]:#x} but partitions.bin puts otadata at {otadata.offset:#x}"
        )
    images[images.index(boot_app0)] = (*boot_app0[:3], otadata.size)

    firmware = build_dir / "firmware.bin"
    if not firmware.is_file():
        raise PackagingError(f"no {firmware}: build the firmware first")
    images.append(("firmware", firmware, app.offset, app.size))

    littlefs = build_dir / "littlefs.bin"
    if builds_filesystem(env_name):
        if not littlefs.is_file():
            raise PackagingError(f"no {littlefs}: run buildfs first")
        fs = one_partition(table, "data", "spiffs")
        images.append(("filesystem", littlefs, fs.offset, fs.size))
    elif littlefs.is_file():
        # Left by an older build in this tree. A data partition with nothing
        # built for it is never in the release files: writing this image would
        # overwrite whatever that partition holds on the board.
        print(f"{env_name} builds no filesystem image: not staging {littlefs}", file=sys.stderr)
    return sorted(images, key=lambda image: image[2])


def check_layout(images):
    """No image larger than its partition, and no two images overlapping."""
    end_of_previous, previous = 0, None
    for part, path, offset, region in images:
        size = path.stat().st_size
        if size == 0:
            raise PackagingError(f"{path} is empty")
        if region is not None and size > region:
            raise PackagingError(f"{part} is {size:,} B, larger than its {region:,} B partition")
        if offset < end_of_previous:
            raise PackagingError(
                f"{part} at {offset:#x} overlaps {previous}, which ends at {end_of_previous:#x}"
            )
        end_of_previous, previous = offset + size, part


def firmware_of(env_name, image, firmware_version):
    """The firmware `image` carries, refused unless it is the env's at firmware_version."""
    try:
        dome = ota_board_guard.env_builds_dome_firmware(env_name)
    except ota_board_guard.OtaBoardGuardError as e:
        raise PackagingError(str(e)) from e
    expected = check_image_identity.PROTOR2ASTROPIXELS if dome else check_image_identity.PROTOR2
    firmware, version = check_image_identity.read_file_identity(image)
    if (firmware, version) != (expected, firmware_version):
        shown = f"{firmware} {version}" if version else firmware
        raise PackagingError(
            f"{image} reads as {shown}, expected {expected} {firmware_version} "
            "(tools/check_image_identity.py)"
        )
    return firmware


def read_version(name, key):
    path = ROOT / "data" / name
    try:
        return json.loads(path.read_text(encoding="utf-8"))[key]
    except (OSError, ValueError, KeyError) as e:
        raise PackagingError(f"cannot read {key} from {path}: {e}") from e


def package(env_name, out_dir, tag=None):
    env = env_for_pio(env_name)
    idedata = build_metadata(env_name, env)
    images = plan_images(env_name, idedata, env)
    check_layout(images)
    board, chip = board_and_chip(env_name, env)
    commit = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    # Stamped into data/ by tools/extract_version.py during this build.
    # fs-version.json is read only for an env that builds a filesystem image:
    # otherwise it holds the body's last stamp and would name the wrong thing.
    firmware_version = read_version("fw-version.json", "firmwareVersion")
    parts = {part: path for part, path, _, _ in images}
    filesystem_version = (
        read_version("fs-version.json", "fsVersion") if "filesystem" in parts else None
    )
    firmware = firmware_of(env_name, parts["firmware"], firmware_version)

    out_dir.mkdir(parents=True, exist_ok=True)
    # The update files keep their published names: the update guide and every
    # earlier release use them.
    names = {"firmware": f"{env_name}-firmware.bin", "filesystem": f"{env_name}-filesystem.bin"}
    flash = []
    for part, path, offset, _ in images:
        name = names.get(part, f"{env_name}-{part}.bin")
        target = out_dir / name
        shutil.copyfile(path, target)
        flash.append({
            "part": part,
            "file": name,
            "offset": f"{offset:#x}",
            "size": target.stat().st_size,
            "sha256": sha256(target),
        })

    manifest = {
        "env": env_name,
        "firmware": firmware,
        "board": board,
        "chip": chip,
        "tag": tag or None,
        "commit": commit,
        "firmware_version": firmware_version,
        "filesystem_version": filesystem_version,
        "flash": flash,
    }
    manifest_path = out_dir / f"{env_name}-manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return manifest_path, manifest


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    parser.add_argument("--env", required=True, help="the PlatformIO env to stage")
    parser.add_argument("--out", required=True, type=Path, help="directory to stage into")
    parser.add_argument("--tag", default="", help="the release tag, empty for a dry run")
    args = parser.parse_args(argv)
    try:
        path, manifest = package(args.env, args.out, args.tag)
    except PackagingError as e:
        print(f"package_release.py: {args.env}: {e}", file=sys.stderr)
        return 1
    except subprocess.CalledProcessError as e:
        print(f"package_release.py: {args.env}: {' '.join(e.cmd)} exited with {e.returncode}",
              file=sys.stderr)
        return 1
    print(f"Staged {len(manifest['flash'])} images and {path.name} in {args.out}", file=sys.stderr)
    print(json.dumps(manifest, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
