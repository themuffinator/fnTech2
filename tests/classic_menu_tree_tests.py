#!/usr/bin/env python3
"""Structural, reachability, and compactness contracts for the Classic UI menu tree."""

from __future__ import annotations

from collections import deque
from pathlib import Path
import re


REPO_ROOT = Path(__file__).resolve().parents[1]
BUILTIN_MENUS = {"players", "servers", "demos", "maps", "mods"}
FIXED_SLOT_MENUS = {"loadgame", "savegame"}
MAX_MENU_DEPTH = 8
MAX_SETTINGS_MENU_ROWS = 18


def _read(relpath: str) -> str:
    return (REPO_ROOT / relpath).read_text(encoding="utf-8")


def _parse_menu_blocks(text: str, profile: str = "q2") -> dict[str, list[str]]:
    # Strip block comments before parsing so header syntax docs are ignored.
    cleaned = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    cleaned = re.sub(r"\\\r?\n\s*", " ", cleaned)

    menus: dict[str, list[str]] = {}
    current: str | None = None
    enabled = True
    branch = False
    seen_else = False

    for raw in cleaned.splitlines():
        line = raw.strip()
        if not line or line.startswith("//"):
            continue
        if line.startswith("ifprofile "):
            assert not branch
            _, key = line.split()
            target = key.lstrip("!")
            matches = profile in {"gravitybone", "tfol"} if target == "blendo" else target == profile
            enabled = matches != key.startswith("!")
            branch, seen_else = True, False
            continue
        if line == "else":
            assert branch and not seen_else
            enabled, seen_else = not enabled, True
            continue
        if line == "endif":
            assert branch
            branch, enabled = False, True
            continue
        if not enabled:
            continue
        if line.startswith("begin "):
            assert current is None, f"Nested 'begin' while inside '{current}'"
            name = line.split()[1]
            assert name not in menus, f"Duplicate menu definition '{name}'"
            menus[name] = []
            current = name
            continue
        if line == "end":
            assert current is not None, "Unmatched 'end' outside menu block"
            current = None
            continue
        if current is not None:
            menus[current].append(line)

    assert not branch
    assert current is None, f"Unclosed menu block '{current}'"
    return menus


def _pushmenu_targets(lines: list[str]) -> list[str]:
    targets: list[str] = []
    for line in lines:
        for match in re.finditer(r"\bpushmenu\s+([A-Za-z0-9_]+)", line):
            targets.append(match.group(1))
    return targets


def test_classic_menu_tree_is_valid_reachable_shallow_and_compact() -> None:
    menus = _parse_menu_blocks(_read("src/client/ui/q2pro.menu"))

    # Core entry points must remain present.
    for required in (
        "main",
        "game",
        "options",
        "video",
        "effects",
        "sound",
        "screen",
        "input",
        "gamepad",
        "gyro",
        "keys",
        "weapons",
        "storage",
        "downloads",
        "startserver",
    ):
        assert required in menus, f"Missing core Classic UI menu '{required}'"

    # Every pushmenu target must resolve to either a defined menu or a C built-in menu.
    adj: dict[str, list[str]] = {}
    for name, lines in menus.items():
        targets = _pushmenu_targets(lines)
        adj[name] = targets
        for target in targets:
            assert target in menus or target in BUILTIN_MENUS, (
                f"Menu '{name}' references unknown pushmenu target '{target}'"
            )

    # Every defined menu must be reachable from main/game within MAX_MENU_DEPTH.
    depth: dict[str, int] = {"main": 1, "game": 1}
    queue = deque(["main", "game"])
    while queue:
        cur = queue.popleft()
        for nxt in adj.get(cur, []):
            if nxt in menus and nxt not in depth:
                depth[nxt] = depth[cur] + 1
                queue.append(nxt)

    orphaned = sorted(set(menus) - set(depth))
    assert not orphaned, f"Orphaned Classic UI menus unreachable from main/game: {orphaned}"

    too_deep = {m: d for m, d in depth.items() if d >= MAX_MENU_DEPTH}
    assert not too_deep, f"Classic UI menus exceed safe stack depth (<{MAX_MENU_DEPTH}): {too_deep}"

    # No settings/bindings page may balloon into a giant scrolling wall.
    metadata_keywords = {"title", "banner", "background", "style", "plaque"}
    oversized: dict[str, int] = {}
    for name, lines in menus.items():
        if name in FIXED_SLOT_MENUS:
            continue
        rows = [l for l in lines if l.split()[0] not in metadata_keywords]
        if len(rows) > MAX_SETTINGS_MENU_ROWS:
            oversized[name] = len(rows)

    assert not oversized, (
        f"Classic UI menus exceed {MAX_SETTINGS_MENU_ROWS}-row neatness cap: {oversized}"
    )


def test_classic_ui_section_keyword_and_safe_default_focus() -> None:
    script_c = _read("src/client/ui/script.c")
    menu_c = _read("src/client/ui/menu.c")

    assert "Parse_Section(" in script_c
    assert '!strcmp(cmd, "section")' in script_c
    assert "Static_Free(" in menu_c
    assert "case MTYPE_STATIC:\n            Static_Free(item);" in menu_c
    assert "if (UI_IsItemSelectable(cand))" in menu_c


def test_gravity_bone_retail_menu_routes() -> None:
    script = _read("src/client/ui/q2pro.menu")
    menus = _parse_menu_blocks(script, "gravitybone")
    assert "game" not in menus  # Escape during play uses the retail main menu.
    assert _pushmenu_targets(menus["main"]) == ["singleplayer", "options", "quit"]
    assert _pushmenu_targets(menus["singleplayer"]) == ["loadgame", "savegame", "credits"]
    assert 'action "Start New Game" "forcemenuoff; newgame"' in menus["singleplayer"]
    assert _pushmenu_targets(menus["options"])[:3] == ["sound", "controls", "video"]
    assert 'action "Cancel (N)" popmenu' in menus["quit"]
    retail_keys = [
        ("Move Forward", "+forward"), ("Move Backwards", "+back"), ("Move Left", "+moveleft"),
        ("Move Right", "+moveright"), ("Jump", "+moveup"), ("Crouch", "+movedown"),
        ("Use Item", "+attack"), ("Select Previous Item", "weapprev"), ("Select Next Item", "weapnext"),
        ("Action", "+use"), ("Center View", "centerview"), ("Quick Save", '"save quick"'),
        ("Quick Load", '"load quick"'),
    ]
    assert [line for line in menus["keys"] if line.startswith("bind ")] == [
        f'bind "{action}" {cmd}' for action, cmd in retail_keys
    ]
    for name in ("sound", "controls"):
        assert any(line.startswith('action "Reset Defaults"') for line in menus[name])
    for op in ("loadgame", "savegame"):
        assert all(f"{op} save{i}" in menus[op] for i in range(1, 20))
    seen = {"main"}
    queue = deque(["main"])
    while queue:
        page = queue.popleft()
        for target in _pushmenu_targets(menus[page]):
            if target not in seen:
                queue.append(target)
                seen.add(target)
    assert not (seen & {"multiplayer", "players", "gameplay", "downloads", "weapons",
                        "railtrail", "chathud", "skill_select", "mods", "maps", "demos"})
    for other in ("q2", "kmq2"):
        sibling = _parse_menu_blocks(script, other)
        assert "game" in sibling and "skill_select" in sibling
        assert "savegame save16" not in sibling["savegame"]

def test_thirty_flights_retail_menu_routes() -> None:
    menus = _parse_menu_blocks(_read("src/client/ui/q2pro.menu"), "tfol")
    assert "game" not in menus and "skill_select" not in menus
    assert _pushmenu_targets(menus["main"]) == ["singleplayer", "options", "quit"]
    starts = [line for line in menus["singleplayer"] if "forcemenuoff" in line]
    assert len(starts) == 4
    for i, alias in enumerate(("newgame", "gravitybonegame")):
        for mode in (0, 1):
            assert f"set commentary {mode}; set skill 1; {alias}" in starts[2 * i + mode]
    assert [line for line in menus["savegame"] if line.startswith("savegame ")] == [
        f"savegame save{i}" for i in range(2, 25)
    ]
    assert all(f"loadgame save{i}" in menus["loadgame"] for i in range(25))
    assert len([line for line in menus["keys"] if line.startswith("bind ")]) == 13
    assert any("Chris Remo" in line for line in menus["credits"])
    assert not any("Xavier Cugat" in line for line in menus["credits"])
