from __future__ import annotations

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def test_game_profile_initialized_before_filesystem() -> None:
    common_c = (ROOT / "src" / "common" / "common.c").read_text(encoding="utf-8")
    init_profile_idx = common_c.index("Com_InitGameProfile();")
    fs_init_idx = common_c.index("FS_Init();")
    lock_idx = common_c.index("Com_LockGameProfileCvars();")
    assert init_profile_idx < fs_init_idx < lock_idx


def test_homedir_not_overwritten_when_explicit() -> None:
    files_c = (ROOT / "src" / "common" / "files.c").read_text(encoding="utf-8")
    assert "com_rerelease->integer == RERELEASE_MODE_YES && !sys_homedir->string[0]" in files_c


def test_builtin_menu_registers_application_name() -> None:
    files_c = (ROOT / "src" / "common" / "files.c").read_text(encoding="utf-8")
    assert 'APPLICATION ".menu"' in files_c


def test_agents_temp_gitignored() -> None:
    gitignore = (ROOT / ".gitignore").read_text(encoding="utf-8").splitlines()
    assert ".agents/temp/" in gitignore
    assert ".tmp/" in gitignore
