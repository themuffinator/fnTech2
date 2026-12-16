#!/usr/bin/env python3
"""Source and menu contract tests for BOT-02 (gametype breadth, classic support, Start Server UI)."""

from __future__ import annotations

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def _read(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8")


def test_startserver_menu_exposes_bot_count_skill_and_autofill() -> None:
    menu = _read("src/client/ui/q2pro.menu")
    start_idx = menu.index("begin startserver")
    end_idx = menu.index("end", start_idx)
    block = menu[start_idx:end_idx]

    assert '"rules" _ui_start_rules' in block
    assert '"bot count" bot_startCount' in block
    assert '"bot skill" bot_skill' in block
    assert '"bot auto-fill" bot_minClients' in block
    assert '"begin game!" "forcemenuoff; bot_startmatch"' in block


def test_rmlui_create_server_uses_bot_startmatch_and_exposes_autofill() -> None:
    rml = _read("src/client/ui_rmlui/assets/multiplayer.rml")
    cpp = "\n".join(
        _read(f"src/client/ui_rmlui/{name}")
        for name in ("rml_runtime.cpp", "rml_screens.cpp", "rml_settings_catalog.cpp")
    )

    assert "host_rules_label" in rml
    assert "host_bot_skill_label" in rml
    assert "host_bot_autofill_label" in rml
    assert "step_host('bot_autofill'" in rml

    assert "bot_startmatch" in cpp
    assert 'addbot %d' not in cpp  # regression guard: never pass skill integer as bot name


def test_bot_bridge_mission_packs_team_normalization_and_zero_interference() -> None:
    bridge = _read("src/server/bot_bridge.c")
    core = _read("src/bot/bot_core.cpp")
    obj = _read("src/bot/bot_objective.cpp")
    mgr = _read("src/bot/bot_manager.cpp")

    # Exact EF_FLAG1/EF_FLAG2 bit shifts (BIT(18)/BIT(19))
    assert "kEfFlag1 = (1ULL << 18)" in obj
    assert "kEfFlag2 = (1ULL << 19)" in obj
    assert "kEfFlag1 = (1ULL << 18)" in mgr
    assert "kEfFlag2 = (1ULL << 19)" in mgr

    # Extended q2re/WORR flag classnames
    assert '"item_flag_team_red"' in obj
    assert '"item_flag_team_blue"' in obj

    # Classic Xatrix, Rogue, and Threewave CTF model/item classification
    for token in (
        "v_chainf",
        "v_plaunch",
        "g_boom",
        "v_shotx",
        "v_beamer",
        "v_dist",
        "items/quadfire",
        "items/ddamage",
        "items/adrenal",
        "ctf/resistance",
        "ctf/strength",
        "ctf/haste",
        "ctf/regeneration",
        "ammo/am_flechette",
        "objects/ammo",
    ):
        assert token in bridge, f"missing classic mission-pack asset match {token!r} in bot_bridge.c"

    # Team normalization, Threewave CTF spectator fix, classic Co-op monster health, and Start Server helpers
    assert "bridge_normalize_team_id" in bridge
    assert "bridge_classic_client_team" in bridge
    assert "SV_BotStartMatch_f" in bridge
    assert "SV_AddBots_f" in bridge
    assert "bot_startCount" in bridge

    # Zero-interference guards when bot_enable == 0
    assert "!bot_enable || !bot_enable->integer" in bridge
    assert "config_.nav_lazy || !config_.enable" in core
