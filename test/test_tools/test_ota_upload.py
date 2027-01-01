"""The ArduinoOTA password tools/ota_upload.py hands espota.

The dome's ArduinoOTA asks a fixed password (astropixels/src/update/dome_ota.cpp)
so a push that did not come through this tool is turned away; the tool sends it
for an `astropixels` target only. No device, no network: the board and image
checks and espota itself are stood in for.
"""

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path

TOOLS_DIR = Path(__file__).parents[2] / "tools"
sys.path.insert(0, str(TOOLS_DIR))
SPEC = importlib.util.spec_from_file_location("ota_upload", TOOLS_DIR / "ota_upload.py")
OTA_UPLOAD = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(OTA_UPLOAD)
GUARD = OTA_UPLOAD.ota_board_guard


class OtaPasswordArgumentTest(unittest.TestCase):
    def push(self, env, board, extra=()):
        sent = []
        stand_ins = {
            "enforce_board_match": lambda *a, **k: board,
            "enforce_image_matches_board": lambda image, reported: "protor2astropixels",
        }
        originals = {name: getattr(GUARD, name) for name in stand_ins}
        original_espota = OTA_UPLOAD._patched_espota_main
        with tempfile.TemporaryDirectory() as tmp:
            image = Path(tmp) / "firmware.bin"
            image.write_bytes(b"\0" * 16)
            try:
                for name, stand_in in stand_ins.items():
                    setattr(GUARD, name, stand_in)
                OTA_UPLOAD._patched_espota_main = lambda path, timeout: (lambda args: sent.append(args) or 0)
                code = OTA_UPLOAD.main(
                    ["--env", env, "--host", "192.168.4.1", "-f", str(image),
                     "--espota-path", str(image), *extra]
                )
            finally:
                for name, original in originals.items():
                    setattr(GUARD, name, original)
                OTA_UPLOAD._patched_espota_main = original_espota
        self.assertEqual(0, code)
        return sent[0]

    def test_the_dome_gets_its_fixed_password(self):
        args = self.push("astropixels_ota", GUARD.BOARD_ASTROPIXELS)
        self.assertIn("-a", args)
        self.assertEqual(GUARD.DOME_OTA_PASSWORD, args[args.index("-a") + 1])

    def test_a_body_board_gets_none(self):
        self.assertNotIn("-a", self.push("artoo_esp32_ota", GUARD.BOARD_ARTOO_ESP32))

    def test_an_explicit_auth_wins(self):
        args = self.push("artoo_esp32_ota", GUARD.BOARD_ARTOO_ESP32, ("--auth", "mine"))
        self.assertEqual("mine", args[args.index("-a") + 1])


if __name__ == "__main__":
    unittest.main()
