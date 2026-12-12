from __future__ import annotations

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def test_openal_wrap_uses_local_packagefiles_overlay() -> None:
    wrap = (ROOT / "subprojects" / "openal-soft.wrap").read_text(encoding="utf-8")
    assert "directory = openal-soft-1.24.3" in wrap
    assert "patch_directory = openal-soft" in wrap
    assert "patch_url" not in wrap
    assert "dependency_names = openal" in wrap
    match = re.search(r"^source_hash\s*=\s*([0-9a-f]{64})$", wrap, re.MULTILINE)
    assert match is not None, "subprojects/openal-soft.wrap must include a 64-hex SHA-256 source_hash"


def test_openal_packagefiles_detect_windows_wasapi_correctly() -> None:
    pkg_dir = ROOT / "subprojects" / "packagefiles" / "openal-soft"
    top_meson = (pkg_dir / "meson.build").read_text(encoding="utf-8")
    options_txt = (pkg_dir / "meson_options.txt").read_text(encoding="utf-8")

    assert (pkg_dir / "LICENSE.build").exists()
    assert (pkg_dir / "hexify.py").exists()
    assert (pkg_dir / "utils" / "meson.build").exists()
    assert "version: '1.24.3'" in top_meson
    # Regression guard: upstream WrapDB checked nonexistent `wasapi.h`, disabling WASAPI on Windows.
    assert "wasapi.h" not in top_meson
    assert "cpp.has_header('mmdeviceapi.h'" in top_meson
    assert "cpp.has_header('audioclient.h'" in top_meson
    assert "cpp.has_header('spatialaudioclient.h'" in top_meson
    assert "cpp.has_header('avrt.h'" in top_meson
    assert "cpp.find_library('avrt'" in top_meson
    assert "cpp.find_library('ole32'" in top_meson
    assert "cdata.set('HAVE_WASAPI', have_wasapi)" in top_meson
    assert "if get_option('utils')" in top_meson
    assert "'wasapi'" in options_txt
    assert "'dsound'" in options_txt


def test_qal_uses_al_driver_for_external_library_and_preserves_builtin_device_selection() -> None:
    qal_c = (ROOT / "src" / "client" / "sound" / "qal.c").read_text(encoding="utf-8")
    qal_h = (ROOT / "src" / "client" / "sound" / "qal.h").read_text(encoding="utf-8")
    al_c = (ROOT / "src" / "client" / "sound" / "al.c").read_text(encoding="utf-8")

    assert 'al_driver = Cvar_Get("al_driver", "", 0);' in qal_c
    assert "if (!*al_driver->string)" in qal_c
    assert "if (!*al_device->string)" not in qal_c
    assert "if (handle) {" in qal_c
    assert "if (*al_device->string)" not in qal_c
    assert "const char *QAL_GetDeviceName(void)" in qal_c
    assert "const char *QAL_GetDeviceName(void);" in qal_h
    assert "AL_DEVICE:" in al_c


def test_sound_channels_are_zero_initialized_before_stop_all_sounds() -> None:
    sound_main = (ROOT / "src" / "client" / "sound" / "main.c").read_text(encoding="utf-8")
    assert "s_channels = Z_TagMallocz(sizeof(*s_channels) * s_maxchannels, TAG_SOUND);" in sound_main
    assert "s_channels = Z_TagMalloc(" not in sound_main
