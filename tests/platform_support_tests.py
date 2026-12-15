#!/usr/bin/env python3
"""Platform support, CI workflow matrix, ARM64 cross-file, and companion helper tests."""

from __future__ import annotations

import re
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

import build_companion_games


class PlatformSupportTests(unittest.TestCase):
    def test_build_workflow_covers_all_required_platforms_and_features(self) -> None:
        wf = (ROOT / ".github" / "workflows" / "build.yml").read_text(encoding="utf-8")
        for required in (
            "-Dwerror=true",
            "-Dunit-tests=true",
            "-Dlauncher=enabled",
            "-Drmlui=enabled",
            "-Dvulkan=enabled",
            "rmlui,freetype2",
            "libasound2-dev libpulse-dev",
            "source-tests:",
            "mingw:",
            "msvc:",
            "linux:",
            "linux-arm64:",
            "macos-arm64:",
            "cc: gcc",
            "cc: clang",
            "ubuntu-24.04-arm",
            "macos-14",
        ):
            self.assertIn(required, wf, f"missing {required!r} in .github/workflows/build.yml")

    def test_aarch64_cross_file_contract(self) -> None:
        cross = (ROOT / ".ci" / "aarch64-linux-gnu.txt").read_text(encoding="utf-8")
        self.assertIn("aarch64-linux-gnu-gcc", cross)
        self.assertIn("aarch64-linux-gnu-g++", cross)
        self.assertIn("cpu_family = 'aarch64'", cross)
        self.assertIn("system = 'linux'", cross)

    def test_platforms_doc_covers_tiers_and_companion_workflow(self) -> None:
        doc = (ROOT / "docs" / "PLATFORMS.md").read_text(encoding="utf-8")
        for token in (
            "Tier 1 (1.0)",
            "Tier 2",
            "Windows x64",
            "Windows x86",
            "Linux x64",
            "Steam Deck",
            "Linux ARM64",
            "macOS Apple Silicon",
            "build_companion_games.py",
            "FNTECH2_GAMELIB_DIR",
            "/app/lib/fntech2",
            "VK_KHR_portability_subset",
        ):
            self.assertIn(token, doc)

    def test_unix_video_drivers_is_headless_never_recurse_into_com_headless(self) -> None:
        for rel in ("src/unix/video/x11.c", "src/unix/video/wayland.c", "src/unix/video/sdl.c"):
            src = (ROOT / rel).read_text(encoding="utf-8")
            idx = src.find("static bool is_headless(void)")
            self.assertNotEqual(idx, -1, f"missing is_headless() in {rel}")
            body = src[idx : src.find("}", idx) + 1]
            code_only = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
            code_only = re.sub(r"//.*", "", code_only)
            for forbidden in ("Com_IsWindowless", "Com_IsHeadless", "Com_HeadlessMode"):
                self.assertNotIn(
                    forbidden,
                    code_only,
                    f"{rel} is_headless() must not call {forbidden}() (causes mutual recursion)",
                )

    def test_companion_builder_default_dir_and_validation(self) -> None:
        mod_dir = build_companion_games.default_modules_dir()
        self.assertEqual(mod_dir.name, "modules")
        with self.assertRaises(ValueError):
            build_companion_games.build_companions(
                build_dir=ROOT / ".tmp" / "unused",
                output_dir=ROOT / ".tmp" / "unused-out",
                classic=False,
                rerelease=False,
            )


if __name__ == "__main__":
    unittest.main()
