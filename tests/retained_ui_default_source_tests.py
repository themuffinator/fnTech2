from __future__ import annotations

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def _read(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8")


def test_retained_ui_cvars_default_to_enabled() -> None:
    rml_host = _read("src/client/ui_rmlui/rml_host.c")
    console_c = _read("src/client/console.c")
    meson_opts = _read("meson_options.txt")

    assert 'Cvar_Get("ui_backend", "modern", CVAR_ARCHIVE)' in rml_host
    assert 'Cvar_Get("ui_rmlui", "1", CVAR_ARCHIVE)' in rml_host
    assert 'Cvar_Get("ui_onScreenKeyboard", "1", CVAR_ARCHIVE)' in rml_host
    assert 'Cvar_Get("con_retained", "1", CVAR_ARCHIVE)' in console_c

    assert '!Q_stricmp(ui_backend->string, "modern")' in rml_host
    assert '!Q_stricmp(ui_backend->string, "retained")' in rml_host
    assert '!Q_stricmp(ui_backend->string, "rmlui")' in rml_host

    assert "option('rmlui'" in meson_opts
    rmlui_block = meson_opts.split("option('rmlui'", 1)[1].split(")", 1)[0]
    assert "value: 'auto'" in rmlui_block


def test_retained_ui_startup_reconciliation_preserves_classic_overrides() -> None:
    rml_host = _read("src/client/ui_rmlui/rml_host.c")

    assert 'Cvar_FindVar("ui_backend") != NULL' in rml_host
    assert 'Cvar_FindVar("ui_rmlui") != NULL' in rml_host
    assert 'if (rmlui_preset && !backend_preset)' in rml_host
    assert 'ui_rmlui->integer ? "modern" : "classic"' in rml_host
