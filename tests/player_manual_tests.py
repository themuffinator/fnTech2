#!/usr/bin/env python3
"""Unit tests for the offline HTML player manual builder (scripts/player_manual.py)."""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

import player_manual


class PlayerManualTests(unittest.TestCase):
    def test_real_manual_builds_cleanly_with_all_guides_and_search_index(self) -> None:
        with tempfile.TemporaryDirectory(prefix="fntech2_manual_test_") as tmp:
            out_dir = Path(tmp) / "manual"
            written = player_manual.build_manual(out_dir)
            rel_written = sorted(
                f"{player_manual.MANUAL_DIR_NAME}/{p.relative_to(out_dir).as_posix()}"
                for p in written
            )
            self.assertEqual(rel_written, player_manual.manual_entries())

            index_html = (out_dir / "index.html").read_text(encoding="utf-8")
            self.assertIn("fnTech2 Player Guide", index_html)
            for anchor, key, _label in player_manual.GAME_LINKS:
                self.assertIn(f'href="games.html#{anchor}"', index_html)
                self.assertIn(f">{key}<", index_html)

            search_js = (out_dir / "assets" / "search-index.js").read_text(encoding="utf-8")
            prefix = "window.FNTECH2_MANUAL_INDEX = "
            pos = search_js.index(prefix) + len(prefix)
            payload = search_js[pos:].strip().rstrip(";")
            entries = json.loads(payload)
            self.assertGreater(len(entries), 40)
            self.assertTrue(any("r_renderer" in e.get("k", "") for e in entries))

            # Offline guarantee: zero external CDN stylesheet/script URLs
            for page in out_dir.glob("*.html"):
                text = page.read_text(encoding="utf-8")
                self.assertNotIn('src="http', text)
                self.assertNotIn('<link rel="stylesheet" href="http', text)

    def test_broken_link_and_missing_anchor_fail_build(self) -> None:
        with tempfile.TemporaryDirectory(prefix="fntech2_manual_bad_") as tmp:
            fake_root = Path(tmp)
            (fake_root / "docs" / "manual").mkdir(parents=True)
            for name in player_manual.THEME_FILES:
                (fake_root / "docs" / "manual" / name).write_text("/* test */\n", encoding="utf-8")

            guides = (
                player_manual.Guide("docs/A.md", "a.html", "Guide A", "Summary A", "start"),
                player_manual.Guide("docs/B.md", "b.html", "Guide B", "Summary B", "audio"),
            )
            (fake_root / "docs" / "A.md").write_text("# Guide A\n\nSee [B](B.md#missing-anchor).\n", encoding="utf-8")
            (fake_root / "docs" / "B.md").write_text("# Guide B\n\n## Real Section\n\nText.\n", encoding="utf-8")

            with self.assertRaises(player_manual.ManualError):
                player_manual.build_manual(
                    fake_root / "out", guides=guides, root=fake_root, check_games=False
                )

            # Raw HTML must also be rejected
            (fake_root / "docs" / "A.md").write_text("# Guide A\n\n<div>raw html</div>\n", encoding="utf-8")
            with self.assertRaises(player_manual.ManualError):
                player_manual.build_manual(
                    fake_root / "out", guides=guides, root=fake_root, check_games=False
                )

            # Missing file link must be rejected
            (fake_root / "docs" / "A.md").write_text("# Guide A\n\nSee [Missing](DOES_NOT_EXIST.md).\n", encoding="utf-8")
            with self.assertRaises(player_manual.ManualError):
                player_manual.build_manual(
                    fake_root / "out", guides=guides, root=fake_root, check_games=False
                )


if __name__ == "__main__":
    unittest.main()
