from __future__ import annotations

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def test_sdl3_wrap_pins_latest_3_4_22() -> None:
    wrap = (ROOT / "subprojects" / "sdl3.wrap").read_text(encoding="utf-8")
    assert "directory = SDL3-3.4.22" in wrap
    assert "release-3.4.22/SDL3-3.4.22.tar.gz" in wrap
    assert "patch_directory = sdl3" in wrap
    assert "dependency_names = sdl3" in wrap
    match = re.search(r"^source_hash\s*=\s*([0-9a-f]{64})$", wrap, re.MULTILINE)
    assert match is not None, "subprojects/sdl3.wrap must include a 64-hex SHA-256 source_hash"


def test_sdl3_packagefiles_configure_3_4_22_and_portable_backends() -> None:
    pkg_dir = ROOT / "subprojects" / "packagefiles" / "sdl3"
    top_meson = (pkg_dir / "meson.build").read_text(encoding="utf-8")
    audio_meson = (pkg_dir / "src" / "audio" / "meson.build").read_text(encoding="utf-8")
    video_meson = (pkg_dir / "src" / "video" / "meson.build").read_text(encoding="utf-8")

    assert (pkg_dir / "LICENSE.build").exists()
    assert "version: '3.4.22'" in top_meson
    assert "HAVE_PTHREAD_CONDATTR_SETCLOCK" in top_meson
    assert "HAVE_SEM_CLOCKWAIT" in top_meson
    assert "HAVE_SHELLSCALINGAPI_H" in top_meson
    assert "have_wasapi" in top_meson
    assert "SDL_AUDIO_DRIVER_WASAPI" in audio_meson
    assert "SDL_AUDIO_DRIVER_DUMMY" in audio_meson
    assert "SDL_VIDEO_DRIVER_DUMMY" in video_meson
    # libusb must remain optional on Linux so minimal CI/dev setups keep building.
    assert "libusb_dep = dependency(\n    'libusb-1.0',\n    required: false," in top_meson


def test_no_sdl2_leftovers_in_project_build_or_source() -> None:
    targets = [
        ROOT / "meson.build",
        ROOT / "meson_options.txt",
        ROOT / ".github" / "workflows" / "build.yml",
        ROOT / ".ci" / "nightly.sh",
        ROOT / "src" / "unix" / "meson.build",
        ROOT / "src" / "unix" / "video" / "sdl.c",
        ROOT / "src" / "unix" / "sound" / "sdl.c",
        ROOT / "src" / "windows" / "system.c",
    ]
    for path in targets:
        text = path.read_text(encoding="utf-8")
        assert not re.search(r"\bsdl2\b", text, re.IGNORECASE), f"Unexpected SDL2 reference in {path}"


def test_sdl3_audio_driver_uses_stream_format_and_bounded_wrap() -> None:
    sound_sdl = (ROOT / "src" / "unix" / "sound" / "sdl.c").read_text(encoding="utf-8")
    assert "SDL_GetAudioStreamFormat(" in sound_sdl
    assert "SDL_GetAudioDeviceFormat(" not in sound_sdl
    assert "SDL_AUDIO_S16" in sound_sdl
    assert "SDL_AUDIO_S16LE" not in sound_sdl
    assert "while (additional_amount > 0)" in sound_sdl


def test_sdl3_video_driver_uses_idiomatic_sdl3_apis() -> None:
    video_sdl = (ROOT / "src" / "unix" / "video" / "sdl.c").read_text(encoding="utf-8")
    assert "SDL_WindowFlags flags = SDL_GetWindowFlags(" in video_sdl
    assert "Uint32 flags = SDL_GetWindowFlags(" not in video_sdl
    assert "SDL_PIXELFORMAT_RGBA32" in video_sdl
    assert "SDL_CreateSurface(" in video_sdl
    assert "SDL_AddSurfaceAlternateImage(" in video_sdl
    assert "SDL_SetWindowIcon(" in video_sdl
    assert "SDL_CreateWindowWithProperties(" in video_sdl
    assert "SDL_GetWindowDisplayScale(" in video_sdl
    assert "SDL_GetPrimarySelectionText(" in video_sdl
    assert "SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED" in video_sdl
    assert "SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED" in video_sdl
    assert "event->integer_x" in video_sdl
    assert "event->integer_y" in video_sdl
    assert "SDL_SetEventFilter(" not in video_sdl


def test_windows_system_cleanly_handles_sdl3_shutdown() -> None:
    win_sys = (ROOT / "src" / "windows" / "system.c").read_text(encoding="utf-8")
    assert "#include <SDL3/SDL.h>" in win_sys
    assert "vid->fatal_shutdown()" in win_sys
    assert "SDL_Quit();" in win_sys


def test_sdl3_fullscreen_keyboard_grab_cvar() -> None:
    video_sdl = (ROOT / "src" / "unix" / "video" / "sdl.c").read_text(encoding="utf-8")
    assert 'Cvar_Get("in_grab_keyboard", "1", CVAR_ARCHIVE)' in video_sdl
    assert "sdl_apply_keyboard_grab(" in video_sdl
    assert "sdl_in_grab_keyboard->integer != 0" in video_sdl
    assert "sdl_in_grab_keyboard->changed = NULL;" in video_sdl
