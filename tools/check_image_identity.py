#!/usr/bin/env python3
"""Say which firmware a firmware image is, from its own bytes.

The rule is include/image_identity.h's, read the same way: an ESP32 app image
(magic 0xE9) with its app description at offset 32 (magic 0xABCD5432) carries
the marker at offset 288, straight after the app description:

    "PA-FW:" <firmware name> NUL <PA_FIRMWARE_VERSION> NUL, zero-padded

to 153 bytes. The name is ``protor2`` (the Body Controller) or
``protor2astropixels`` (the Dome Controller, ADR 0072); anything else, a file
too short to hold the marker, or an image without one reads as ``unknown``.
The app description's own version and project name are never used: the
version is the framework libs' git describe, always -dirty, and the project
name is the checkout's folder name.

    python3 tools/check_image_identity.py .pio/build/astropixels/firmware.bin
    python3 tools/check_image_identity.py --expect protor2astropixels <file.bin>

With ``--expect`` it exits 1 unless every file reads as that firmware.
``tools/ota_board_guard.py`` checks an OTA push with it, and
``tools/check_build_budgets.py`` checks every image it builds.
"""
from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path

PROTOR2 = "protor2"
PROTOR2ASTROPIXELS = "protor2astropixels"
UNKNOWN = "unknown"
FIRMWARE_NAMES = (PROTOR2, PROTOR2ASTROPIXELS)

IMAGE_MAGIC = 0xE9
APP_DESC_MAGIC = 0xABCD5432
APP_DESC_OFFSET = 24 + 8
MARKER_OFFSET = APP_DESC_OFFSET + 256
MARKER_TAG = b"PA-FW:"
# include/image_identity.h kImageMarkerBytes: the tag, the longer name and its
# NUL, and STATUS_VERSION_STAMP_MAX (include/version_stamp.h).
MARKER_BYTES = len(MARKER_TAG) + len(PROTOR2ASTROPIXELS) + 1 + 128
PREFIX_BYTES = MARKER_OFFSET + MARKER_BYTES


def read_identity(data: bytes) -> tuple[str, str]:
    """(firmware, version) of an image's first bytes; ("unknown", "") when unsure."""
    unknown = (UNKNOWN, "")
    if len(data) < PREFIX_BYTES or data[0] != IMAGE_MAGIC:
        return unknown
    (desc_magic,) = struct.unpack_from("<I", data, APP_DESC_OFFSET)
    if desc_magic != APP_DESC_MAGIC:
        return unknown
    marker = data[MARKER_OFFSET:MARKER_OFFSET + MARKER_BYTES]
    if not marker.startswith(MARKER_TAG):
        return unknown
    fields = marker[len(MARKER_TAG):].split(b"\0")
    # A name and a version each ended by a NUL inside the marker: split gives
    # at least three pieces only then.
    if len(fields) < 3:
        return unknown
    name, version = fields[0], fields[1]
    if name.decode("ascii", "replace") not in FIRMWARE_NAMES or not version:
        return unknown
    # Printable, no space, and neither " nor \: the version is written into
    # JSON unescaped (include/image_identity.h imageVersionCharOk()).
    if any(byte <= 0x20 or byte > 0x7E or byte in b'"\\' for byte in version):
        return unknown
    return name.decode("ascii"), version.decode("ascii")


def read_file_identity(path: Path) -> tuple[str, str]:
    """(firmware, version) of the image at path. Raises OSError when it cannot be read."""
    with open(path, "rb") as image:
        return read_identity(image.read(PREFIX_BYTES))


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Say which firmware an image file is.")
    parser.add_argument("files", nargs="+", type=Path, help="firmware .bin files")
    parser.add_argument(
        "--expect",
        choices=FIRMWARE_NAMES,
        help="exit 1 unless every file reads as this firmware",
    )
    args = parser.parse_args(argv)

    mismatched = 0
    for path in args.files:
        try:
            firmware, version = read_file_identity(path)
        except OSError as error:
            print(f"{path}: cannot be read ({error})", file=sys.stderr)
            mismatched += 1
            continue
        shown = f"{firmware} {version}" if version else firmware
        if args.expect and firmware != args.expect:
            print(f"{path}: {shown}, expected {args.expect}", file=sys.stderr)
            mismatched += 1
        else:
            print(f"{path}: {shown}")
    return 1 if mismatched else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
