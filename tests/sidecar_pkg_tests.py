#!/usr/bin/env python3
"""Unit tests for deterministic engine sidecar package (fntech2-pkg.fnz)."""

from __future__ import annotations

import hashlib
import struct
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

import sidecar_pkg


def _sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


class SidecarPkgTests(unittest.TestCase):
    def test_reproducible_byte_identical_build(self) -> None:
        with tempfile.TemporaryDirectory(prefix="fntech2_fnz_repro_") as tmp:
            a = Path(tmp) / "a.fnz"
            b = Path(tmp) / "b.fnz"
            sidecar_pkg.write_sidecar_archive(a)
            sidecar_pkg.write_sidecar_archive(b)
            self.assertEqual(_sha256(a), _sha256(b))
            self.assertEqual(a.read_bytes(), b.read_bytes())
            names = sidecar_pkg.validate_sidecar_archive(a)
            for req in sidecar_pkg.DEFAULT_REQUIRED_ASSETS:
                self.assertIn(req, names)

            # Verify fixed UNIX ZIP metadata on every member
            with zipfile.ZipFile(a, "r") as zf:
                for info in zf.infolist():
                    self.assertEqual(info.date_time, (1980, 1, 1, 0, 0, 0))
                    self.assertEqual(info.create_system, 3)
                    self.assertEqual((info.external_attr >> 16) & 0o777, 0o644)

    def test_valid_and_invalid_member_names(self) -> None:
        valid = [
            "games/q2/baseq2/maps/base1.azb",
            "games/q2re/baseq2/maps/base1.lights.json",
            "games/q1/id1/maps/e1m1.fog",
            "games/q2/baseq2/maps/jug13@7ed4.ent",
            "games/q1re/id1/captions/q1re.json",
            "games/q2/baseq2/hud/fntech2-hud.json",
            "games/q2/baseq2/fntech2-hud.json",
            "games/hw/hw/maps/siege.azb",
        ]
        for path in valid:
            self.assertEqual(sidecar_pkg.sidecar_member_name(path), path)

        invalid = [
            "",
            "baseq2/maps/base1.azb",                 # unscoped
            "games/quake2/baseq2/maps/base1.azb",    # alias, not canonical key
            "games/q2/baseq2/maps/base1.ent",        # unhashed .ent forbidden
            "games/q2/baseq2/maps/base1.bsp",        # retail map forbidden
            "games/q2/baseq2/pak0.pak",              # retail archive forbidden
            "games/q2/baseq2/gamex86.dll",           # retail module forbidden
            "games/q2/baseq2/fntech2config.cfg",     # config forbidden
            "games/q2/../q1/id1/maps/e1m1.azb",      # traversal
            "games/q2\\baseq2/maps/base1.azb",       # backslash
            "C:/games/q2/baseq2/maps/base1.azb",     # drive prefix
            "/games/q2/baseq2/maps/base1.azb",       # absolute
            "games/q2/baseq2/maps/" + "a" * 240 + ".azb",  # exceeds MAX_ZPATH
        ]
        for path in invalid:
            with self.assertRaises(ValueError, msg=f"expected rejection for {path!r}"):
                sidecar_pkg.sidecar_member_name(path)

    def test_payload_validation_rejects_malformed_sidecars(self) -> None:
        # Valid FQAZ v1 header
        good_azb = b"FQAZ" + struct.pack("<II", 1, 0)
        sidecar_pkg.validate_sidecar_payload("games/q2/baseq2/maps/base1.azb", good_azb)

        with self.assertRaises(ValueError):
            sidecar_pkg.validate_sidecar_payload("games/q2/baseq2/maps/base1.azb", b"NOPE\x00\x00\x00\x00")
        with self.assertRaises(ValueError):
            sidecar_pkg.validate_sidecar_payload(
                "games/q2/baseq2/maps/base1.lights.json",
                b'{"version":1,"lights":[{"origin":[0,0,0]}],"version":1}',
            )
        with self.assertRaises(ValueError):
            sidecar_pkg.validate_sidecar_payload(
                "games/q2/baseq2/maps/base1.lights.json",
                b'{"version":1,"lights":[{"origin":[NaN,0,0]}]}',
            )
        with self.assertRaises(ValueError):
            sidecar_pkg.validate_sidecar_payload("games/q2/baseq2/maps/base1.fog", b"   \n")
        with self.assertRaises(ValueError):
            sidecar_pkg.validate_sidecar_payload("games/q2/baseq2/maps/jug13@7ed4.ent", b"not an entity block")

    def test_archive_rejects_duplicates_and_symlinks(self) -> None:
        with tempfile.TemporaryDirectory(prefix="fntech2_fnz_bad_") as tmp:
            dup_zip = Path(tmp) / "dup.fnz"
            with zipfile.ZipFile(dup_zip, "w") as zf:
                zf.writestr("games/q2/baseq2/maps/Base1.fog", "density 0.002\n")
                zf.writestr("games/q2/baseq2/maps/base1.fog", "density 0.003\n")
            with self.assertRaises(ValueError):
                sidecar_pkg.validate_sidecar_archive(dup_zip, required_assets=None)

            sym_zip = Path(tmp) / "sym.fnz"
            with zipfile.ZipFile(sym_zip, "w") as zf:
                zi = zipfile.ZipInfo("games/q2/baseq2/maps/base1.fog")
                zi.external_attr = 0o120777 << 16
                zf.writestr(zi, "/etc/passwd")
            with self.assertRaises(ValueError):
                sidecar_pkg.validate_sidecar_archive(sym_zip, required_assets=None)


if __name__ == "__main__":
    unittest.main()
