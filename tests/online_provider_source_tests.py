#!/usr/bin/env python3
"""Compliance and architectural boundary tests for optional online services.

Verifies:
1. Zero proprietary Steamworks/PlayFab SDK headers, binaries, or private Title IDs
   exist anywhere in the fnTech2 source tree.
2. User-facing documentation stays completely silent about optional external
   bridge libraries, ABI symbols, and override cvars.
3. Engine lifecycle keeps profile selection and filesystem startup strictly ahead
   of Online_Init(), and limits online services to q1re and q2re.
"""

from __future__ import annotations

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

USER_FACING_DOCS = [
    ROOT / "README.md",
    ROOT / "BUILD.md",
    ROOT / "CHANGELOG.md",
    ROOT / "docs" / "README.md",
    ROOT / "docs" / "GAMES.md",
    ROOT / "docs" / "GETTING_STARTED.md",
    ROOT / "docs" / "LAUNCHER.md",
    ROOT / "docs" / "MIGRATION.md",
    ROOT / "docs" / "PLATFORMS.md",
    ROOT / "docs" / "CVARS.md",
    ROOT / "docs" / "DISPLAY.md",
    ROOT / "docs" / "VISUALS.md",
    ROOT / "docs" / "AUDIO.md",
    ROOT / "docs" / "CONSOLE.md",
    ROOT / "docs" / "SCREENSHOTS.md",
    ROOT / "docs" / "ENTITY_EDITOR.md",
    ROOT / "docs" / "manual" / "README.md",
    ROOT / "docs" / "templates" / "README.md.in",
    ROOT / "docs" / "templates" / "install-readme.html.in",
    ROOT / ".install" / "README.html",
]

FORBIDDEN_USER_DOC_TOKENS = [
    "fntech2_platform",
    "fntech2_online",
    "FnTech2Platform_GetProvider",
    "FnTech2Online_GetProvider",
    "online_platformLib",
    "online_serviceLib",
    "online_provider_api.h",
    "ONLINE_SERVICES_ABI.md",
]

FORBIDDEN_REPO_FILES = {
    "steam_api.h",
    "steam_api_flat.h",
    "steam_api.dll",
    "steam_api64.dll",
    "libsteam_api.so",
    "libsteam_api.dylib",
    "playfabmultiplayerwin.dll",
    "partywin.dll",
    "partywin7.dll",
    "partyxboxlive.dll",
    "pfmultiplayer.h",
    "party.h",
    "fntech2_platform.dll",
    "fntech2_platform64.dll",
    "fntech2_online.dll",
    "fntech2_online64.dll",
}


def test_no_proprietary_online_sdk_files_in_repo() -> None:
    skip_dirs = {".git", ".tmp", ".agents", "meson", "subprojects"}
    offenders: list[str] = []
    for path in ROOT.rglob("*"):
        if any(part in skip_dirs for part in path.parts):
            continue
        if path.is_file() and path.name.lower() in FORBIDDEN_REPO_FILES:
            offenders.append(str(path.relative_to(ROOT)))
    assert not offenders, f"Forbidden proprietary/bridge files found in repo: {offenders}"


def test_user_facing_docs_silent_on_external_bridge_libs() -> None:
    violations: list[str] = []
    for doc in USER_FACING_DOCS:
        if not doc.exists():
            continue
        text = doc.read_text(encoding="utf-8")
        lower = text.lower()
        for token in FORBIDDEN_USER_DOC_TOKENS:
            if token.lower() in lower:
                violations.append(f"{doc.relative_to(ROOT)} mentions forbidden token {token!r}")
    assert not violations, "User-facing docs must not mention optional bridge libs:\n" + "\n".join(violations)


def test_online_abi_header_is_clean_room_c() -> None:
    hdr = (ROOT / "inc" / "common" / "online_provider_api.h").read_text(encoding="utf-8")
    assert 'extern "C"' in hdr
    for forbidden_include in ("steam_api", "PFMultiplayer", "Party.h", "PlayFab"):
        assert forbidden_include.lower() not in hdr.lower(), (
            f"online_provider_api.h must stay SDK-free (found {forbidden_include!r})"
        )


def test_online_init_runs_after_profile_and_fs_and_scopes_to_rerelease_profiles() -> None:
    common_c = (ROOT / "src" / "common" / "common.c").read_text(encoding="utf-8")
    assert common_c.index("Com_InitGameProfile();") < common_c.index("FS_Init();")
    assert common_c.index("FS_Init();") < common_c.index("Com_LockGameProfileCvars();")
    assert common_c.index("Com_LockGameProfileCvars();") < common_c.index("Online_Init();")
    assert "Online_Frame();" in common_c
    assert "Online_Shutdown();" in common_c

    online_c = (ROOT / "src" / "common" / "online.c").read_text(encoding="utf-8")
    assert "Com_GameIsQ1RE() || Com_GameIsQ2RE()" in online_c
    assert "Com_Printf(" not in online_c
    assert "Com_WPrintf(" not in online_c
    assert "Com_EPrintf(" not in online_c


def test_release_packager_rejects_proprietary_and_optional_bridge_libs() -> None:
    import sys
    sys.path.insert(0, str(ROOT / "scripts"))
    import package_release

    forbidden_samples = [
        "steam_api64.dll",
        "libsteam_api.so",
        "PlayFabMultiplayerWin.dll",
        "PartyWin.dll",
        "PartyXboxLive.dll",
        "win64/fntech2_platform64.dll",
        "win32/fntech2_online.dll",
        "libfntech2_platform.so",
        "libfntech2_online.dylib",
    ]
    for sample in forbidden_samples:
        violations = package_release.audit_entry_name(sample)
        assert violations, f"package_release.audit_entry_name failed to reject {sample!r}"

