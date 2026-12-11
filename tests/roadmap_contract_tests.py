#!/usr/bin/env python3
"""Keep the brief fnTech2 roadmap index in step with its category documents.

docs/fntech2/ROADMAP.md lists every open task and the closed task IDs; the full
checkboxes, checkpoints, and evidence live in docs/fntech2/roadmap/<category>.md.
This suite fails when a task's state differs between the index and its category
document, when dashboard or 1.0 gate counts drift from the checkboxes, when an
open task is unplaced in version-1.md, or when a roadmap link/anchor is broken.
"""

from __future__ import annotations

import json
import re
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
FNTECH2_DOCS = ROOT / "docs" / "fntech2"
INDEX = FNTECH2_DOCS / "ROADMAP.md"
DETAIL = FNTECH2_DOCS / "roadmap"

TASK_ID = r"[A-Z][A-Z0-9]*-\d+"
CHECKBOX = re.compile(rf"^- \[( |x)\] \*\*({TASK_ID}) — ", re.M)
OPEN_LINE = re.compile(rf"^- \*\*({TASK_ID})\*\* ", re.M)
CLOSED_LINE = re.compile(r"^Closed: (.+)\.$", re.M)
CATEGORY_ROW = re.compile(r"^\| \[[^\]]+\]\(#([a-z0-9-]+)\) \| [^|]+ \| ([^|]+) \|", re.M)
LINK = re.compile(r"\]\(([^)\s]+)\)")
DATED_RECORD = re.compile(r"^\d{4}-\d{2}-\d{2}-.+\.md$")


def _slug(heading: str) -> str:
    text = re.sub(r"`([^`]*)`", r"\1", heading)
    text = text.strip().lower()
    text = re.sub(r"[^\w\- ]", "", text)
    text = re.sub(r"\s+", "-", text)
    return text


def _headings(text: str) -> set[str]:
    return {
        _slug(line.lstrip("#"))
        for line in text.splitlines()
        if re.match(r"#{1,6} ", line)
    }


def _sections(text: str) -> dict[str, str]:
    """H2 slug -> section body."""
    parts = re.split(r"^## (.+)$", text, flags=re.M)
    return {_slug(parts[k]): parts[k + 1] for k in range(1, len(parts), 2)}


def _check_links(path: Path, text: str) -> None:
    for target in LINK.findall(text):
        if re.match(r"[a-z][a-z0-9+.-]*:", target):
            continue
        base, _, anchor = target.partition("#")
        dest = path if not base else (path.parent / base).resolve()
        assert dest.exists(), f"{path.relative_to(ROOT)} links to missing {target}"
        if anchor and dest.suffix == ".md":
            assert anchor in _headings(dest.read_text(encoding="utf-8")), (
                f"{path.relative_to(ROOT)} links to missing heading {target}"
            )


def _collect_detail_tasks() -> tuple[str, dict[str, str], list[Path], dict[str, bool]]:
    index = INDEX.read_text(encoding="utf-8")
    index_sections = _sections(index)
    details = sorted(DETAIL.glob("*.md"))
    assert details, "docs/fntech2/roadmap/ holds no documents"

    detail_tasks: dict[str, bool] = {}
    for detail in details:
        text = detail.read_text(encoding="utf-8")
        tasks = {tid: mark == "x" for mark, tid in CHECKBOX.findall(text)}
        for tid in tasks:
            assert tid not in detail_tasks, f"{tid} has a checkbox in two category documents"
        detail_tasks.update(tasks)

    return index, index_sections, details, detail_tasks


def test_roadmap_index_links_all_category_docs_and_valid_anchors() -> None:
    index, _, details, _ = _collect_detail_tasks()
    linked = set(re.findall(r"\]\(roadmap/([a-z0-9-]+\.md)", index))
    missing = {d.name for d in details} - linked
    assert not missing, f"docs/fntech2/ROADMAP.md does not link {sorted(missing)}"

    _check_links(INDEX, index)
    for detail in details:
        _check_links(detail, detail.read_text(encoding="utf-8"))


def test_roadmap_index_matches_category_checkboxes_and_dashboard_counts() -> None:
    index, index_sections, details, detail_tasks = _collect_detail_tasks()

    assert not CHECKBOX.search(index), (
        "task checkboxes belong in docs/fntech2/roadmap/<category>.md, not ROADMAP.md"
    )

    dashboard_rows = dict(CATEGORY_ROW.findall(index))
    for detail in details:
        text = detail.read_text(encoding="utf-8")
        tasks = {tid: mark == "x" for mark, tid in CHECKBOX.findall(text)}
        if not tasks:
            continue

        owners = [
            name
            for name, body in index_sections.items()
            if f"](roadmap/{detail.name})" in body
        ]
        assert len(owners) == 1, (
            f"exactly one ROADMAP.md section must link roadmap/{detail.name}: {owners}"
        )
        owner = owners[0]
        body = index_sections[owner]

        listed_open = OPEN_LINE.findall(body)
        closed_match = CLOSED_LINE.search(body)
        listed_closed = closed_match.group(1).split(", ") if closed_match else []
        want_open = [tid for tid, done in tasks.items() if not done]
        want_closed = [tid for tid, done in tasks.items() if done]

        assert listed_open == want_open, (
            f"{owner}: open tasks {listed_open} differ from roadmap/{detail.name} {want_open}"
        )
        assert listed_closed == want_closed, (
            f"{owner}: closed tasks {listed_closed} differ from roadmap/{detail.name} {want_closed}"
        )

        row = dashboard_rows.get(owner)
        families = list(dict.fromkeys(tid.rsplit("-", 1)[0] for tid in tasks))
        expected = ", ".join(
            f"{sum(done for tid, done in tasks.items() if tid.startswith(f + '-'))} / "
            f"{sum(tid.startswith(f + '-') for tid in tasks)}"
            for f in families
        )
        assert row is not None and row.strip() == expected, (
            f"{owner}: dashboard shows {row!r}, checkboxes give {expected!r}"
        )

    total = len(detail_tasks)
    closed = sum(detail_tasks.values())
    summary = f"| Roadmap tasks closed | **{closed} / {total}** ({total - closed} open) |"
    assert summary in index, f"the progress overview must read {summary!r}"


def test_roadmap_version_1_gate_places_every_open_task_once() -> None:
    index, _, _, detail_tasks = _collect_detail_tasks()
    gate_doc = DETAIL / "version-1.md"
    assert gate_doc.exists(), "docs/fntech2/roadmap/version-1.md is missing"

    parts = _sections(gate_doc.read_text(encoding="utf-8"))
    gate_body = parts.get("the-10-gate")
    after_body = parts.get("after-10")
    assert gate_body is not None and after_body is not None, (
        "roadmap/version-1.md needs 'The 1.0 gate' and 'After 1.0' sections"
    )

    gate = re.findall(rf"^\| \*\*({TASK_ID})\*\* \|", gate_body, re.M)
    after = re.findall(
        rf"\b({TASK_ID})\b",
        "\n".join(line for line in after_body.splitlines() if line.startswith("- **")),
    )
    listed = gate + after

    for tid in listed:
        assert tid in detail_tasks, (
            f"roadmap/version-1.md lists {tid}, which no category document defines"
        )

    twice = sorted({tid for tid in listed if listed.count(tid) > 1})
    assert not twice, f"roadmap/version-1.md lists {twice} more than once"

    unplaced = [tid for tid, done in detail_tasks.items() if not done and tid not in listed]
    assert not unplaced, f"open tasks {unplaced} are neither in the 1.0 gate nor after 1.0"

    closed = sum(detail_tasks[tid] for tid in gate)
    count = f"**{closed} / {len(gate)} gate tasks closed.**"
    assert count in gate_body, f"roadmap/version-1.md must read {count!r}"
    assert f"{closed} / {len(gate)} gate tasks closed" in index, (
        f"ROADMAP.md must show {closed} / {len(gate)} gate tasks closed"
    )


def test_dated_evidence_records_have_valid_json_companions() -> None:
    records = sorted(
        p for p in FNTECH2_DOCS.glob("*.md") if DATED_RECORD.match(p.name)
    )
    assert records, "expected at least one dated record in docs/fntech2/"
    for record in records:
        companion = record.with_suffix(".json")
        assert companion.exists(), (
            f"{record.relative_to(ROOT)} is missing sibling JSON companion {companion.name}"
        )
        data = json.loads(companion.read_text(encoding="utf-8"))
        assert isinstance(data, dict) and data.get("record") == record.stem, (
            f"{companion.relative_to(ROOT)} must be a JSON object with record == {record.stem!r}"
        )


def main() -> None:
    test_roadmap_index_links_all_category_docs_and_valid_anchors()
    test_roadmap_index_matches_category_checkboxes_and_dashboard_counts()
    test_roadmap_version_1_gate_places_every_open_task_once()
    test_dated_evidence_records_have_valid_json_companions()
    _, _, details, detail_tasks = _collect_detail_tasks()
    closed = sum(detail_tasks.values())
    print(f"roadmap_contract: ok ({len(details)} documents, {closed} / {len(detail_tasks)} tasks closed)")


if __name__ == "__main__":
    main()
