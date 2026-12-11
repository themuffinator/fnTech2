from __future__ import annotations

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

import fntech2_meta  # noqa: E402
import generate_docs  # noqa: E402


def test_version_header_metadata_consistent() -> None:
    meta = fntech2_meta.base_metadata()
    assert meta["project_name"] == "fnTech2"
    assert meta["executable_basename"] == "fntech2"
    assert meta["version"] == f"{meta['version_major']}.{meta['version_minor']}.{meta['version_patch']}"
    assert meta["version_tweak"] == 0


def test_readme_matches_generated_template() -> None:
    meta = fntech2_meta.base_metadata()
    context = {**meta, "release_tag_example": f"{meta['tag_prefix']}{meta['version']}"}
    expected = generate_docs.render(generate_docs.README_TEMPLATE, context)
    actual = generate_docs.README_OUTPUT.read_text(encoding="utf-8")
    assert actual == expected, "README.md is out of date; run python scripts/generate_docs.py"


def test_install_readme_matches_generated_template() -> None:
    meta = fntech2_meta.base_metadata()
    context = {**meta, "release_tag_example": f"{meta['tag_prefix']}{meta['version']}"}
    expected = generate_docs.render(generate_docs.INSTALL_TEMPLATE, context)
    actual = generate_docs.INSTALL_OUTPUT.read_text(encoding="utf-8")
    assert actual == expected, ".install/README.html is out of date; run python scripts/generate_docs.py"
