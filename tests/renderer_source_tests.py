"""Source-level contract tests for the modular OpenGL and Vulkan renderers."""

from pathlib import Path
import subprocess
import sys

REPO_ROOT = Path(__file__).resolve().parent.parent


def test_vulkan_spirv_headers_are_up_to_date():
    script = REPO_ROOT / "scripts" / "gen_vk_shaders.py"
    assert script.is_file(), "Vulkan SPIR-V generator script missing"
    proc = subprocess.run(
        [sys.executable, str(script), "--check"],
        cwd=REPO_ROOT,
        capture_output=True,
        text=True,
        check=False,
    )
    assert proc.returncode == 0, (
        "Vulkan SPIR-V headers are out of date or failed validation:\n"
        f"stdout:\n{proc.stdout}\nstderr:\n{proc.stderr}"
    )


def test_no_vendored_stb_sources_or_includes():
    vk_dir = REPO_ROOT / "src" / "rend_vk"
    gl_dir = REPO_ROOT / "src" / "refresh"
    renderer_dir = REPO_ROOT / "src" / "renderer"

    for root in (vk_dir, gl_dir, renderer_dir):
        for path in root.rglob("*"):
            if not path.is_file():
                continue
            assert "stb_image" not in path.name.lower(), f"Vendored stb file present: {path}"
            if path.suffix in {".c", ".h"}:
                text = path.read_text(encoding="utf-8", errors="ignore")
                assert "stb_image.h" not in text, f"stb_image.h referenced in {path}"
                assert "stb_image_write.h" not in text, f"stb_image_write.h referenced in {path}"


def test_vulkan_uses_dynamic_loader_without_static_prototypes():
    qvk_h = (REPO_ROOT / "src" / "rend_vk" / "qvk.h").read_text(encoding="utf-8")
    qvk_c = (REPO_ROOT / "src" / "rend_vk" / "qvk.c").read_text(encoding="utf-8")
    vk_local_h = (REPO_ROOT / "src" / "rend_vk" / "vk_local.h").read_text(encoding="utf-8")
    meson_text = (REPO_ROOT / "meson.build").read_text(encoding="utf-8")

    assert "VK_NO_PROTOTYPES" in qvk_h
    assert "Sys_LoadLibrary" in qvk_c
    assert '#include "qvk.h"' in vk_local_h
    assert "vulkan-1" in qvk_c
    assert "libvulkan.so.1" in qvk_c
    assert "vulkan-1.lib" not in meson_text


def test_video_drivers_expose_native_window_for_vulkan():
    vulkan_drivers = [
        REPO_ROOT / "src" / "windows" / "wgl.c",
        REPO_ROOT / "src" / "unix" / "video" / "sdl.c",
        REPO_ROOT / "src" / "unix" / "video" / "x11.c",
        REPO_ROOT / "src" / "unix" / "video" / "wayland.c",
    ]
    for path in vulkan_drivers:
        text = path.read_text(encoding="utf-8")
        assert ".get_native_window =" in text, f"Missing get_native_window hook in {path}"
        assert "VID_IsVulkanRenderer()" in text, f"Missing VID_IsVulkanRenderer guard in {path}"

    egl_text = (REPO_ROOT / "src" / "windows" / "egl.c").read_text(encoding="utf-8")
    assert "VID_IsVulkanRenderer()" in egl_text, "win32egl should decline Vulkan probe"


def test_renderer_menu_and_dispatch_contracts():
    menu_text = (REPO_ROOT / "src" / "client" / "ui" / "q2pro.menu").read_text(encoding="utf-8")
    refresh_text = (REPO_ROOT / "src" / "client" / "refresh.c").read_text(encoding="utf-8")
    client_main = (REPO_ROOT / "src" / "client" / "main.c").read_text(encoding="utf-8")
    vk_main = (REPO_ROOT / "src" / "rend_vk" / "vk_main.c").read_text(encoding="utf-8")
    gl_main = (REPO_ROOT / "src" / "refresh" / "main.c").read_text(encoding="utf-8")

    assert 'pairs "renderer" r_renderer OpenGL opengl Vulkan vulkan' in menu_text
    assert "R_SelectRenderer(" in refresh_text
    assert "CL_SetModulateCheatFlags" in client_main
    assert ".is_vulkan = true" in vk_main
    assert "R_RegisterSharedCvarSync(true)" in vk_main
    assert "R_RegisterSharedCvarSync(false)" in gl_main
