from __future__ import annotations

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

MD_LINK_RE = re.compile(r"\[[^\]]+\]\(([^)]+)\)")
HTML_HREF_RE = re.compile(r'href="([^"]+)"')
HEADING_RE = re.compile(r"^(#{1,6})\s+(.+?)\s*$", re.MULTILINE)


def _slugify(heading: str) -> str:
    text = re.sub(r"`([^`]*)`", r"\1", heading)
    text = text.strip().lower()
    text = re.sub(r"[^\w\s-]", "", text)
    text = re.sub(r"\s+", "-", text)
    return text


def _headings_for(path: Path) -> set[str]:
    content = path.read_text(encoding="utf-8")
    return {_slugify(match.group(2)) for match in HEADING_RE.finditer(content)}


def _doc_files() -> list[Path]:
    files = [
        ROOT / "README.md",
        ROOT / "AGENTS.md",
        ROOT / "BUILD.md",
        ROOT / "CHANGELOG.md",
        ROOT / "CREDITS.md",
        ROOT / "THIRD_PARTY_NOTICES.md",
    ]
    files.extend(sorted((ROOT / "docs").rglob("*.md")))
    return [f for f in files if f.exists()]


def test_all_markdown_relative_links_resolve() -> None:
    missing: list[str] = []
    for doc in _doc_files():
        text = doc.read_text(encoding="utf-8")
        targets = [m.group(1) for m in MD_LINK_RE.finditer(text)]
        targets.extend(m.group(1) for m in HTML_HREF_RE.finditer(text))
        for raw_target in targets:
            target = raw_target.strip()
            if not target or target.startswith(("http://", "https://", "mailto:")):
                continue
            path_part, _, fragment = target.partition("#")
            if path_part:
                resolved = (doc.parent / path_part).resolve()
                if not resolved.exists():
                    missing.append(f"{doc.relative_to(ROOT)} -> {raw_target} (missing file)")
                    continue
                target_doc = resolved
            else:
                target_doc = doc
            if fragment and target_doc.suffix.lower() == ".md":
                slugs = _headings_for(target_doc)
                if fragment.lower() not in slugs:
                    missing.append(f"{doc.relative_to(ROOT)} -> {raw_target} (missing anchor #{fragment})")

    assert not missing, "Broken documentation links:\n" + "\n".join(missing)
