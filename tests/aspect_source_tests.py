from __future__ import annotations

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def _read(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8")


def test_fov_wiring_uses_shared_aspect_module() -> None:
    view_c = _read("src/client/view.c")
    mesh_c = _read("src/refresh/mesh.c")
    tent_c = _read("src/client/tent.c")
    menu = _read("src/client/ui/q2pro.menu")
    playerconfig_c = _read("src/client/ui/playerconfig.c")

    assert "Aspect_CalcViewportFov" in view_c
    assert 'Cvar_Get("cl_adjustfov", "1", CVAR_ARCHIVE)' in view_c
    assert "Aspect_CalcViewportFov" in mesh_c
    assert "Aspect_CalcViewportFov" in tent_c
    assert 'values "fov scaling" cl_adjustfov "fixed hor" "hor+/vert+" "fixed vert"' in menu
    assert "Aspect_CalcFovPair" in playerconfig_c


def test_ui_scaling_and_layout_support_wide_and_tall() -> None:
    draw_c = _read("src/refresh/draw.c")
    wheel_c = _read("src/client/wheel.c")
    menu_c = _read("src/client/ui/menu.c")
    demos_c = _read("src/client/ui/demos.c")
    servers_c = _read("src/client/ui/servers.c")
    screen_c = _read("src/client/screen.c")

    assert "Aspect_ClampScale" in draw_c
    assert "r_config.width >= 3840" not in draw_c
    assert "min(real_hud_width, real_hud_height)" in wheel_c
    assert "R_SetScale(scr.hud_scale);" in wheel_c
    assert "Menu_EnsureFocusVisible" in menu_c
    assert "Menu_ShiftItems" in menu_c
    assert "m_demos.list.numcolumns = 1;" in demos_c
    assert "m_servers.list.numItems > 0" in servers_c
    assert "scr.vrect.width * scr.hud_scale" in screen_c


def test_crop_43_wiring_across_client_menus_and_backends() -> None:
    screen_c = _read("src/client/screen.c")
    ui_c = _read("src/client/ui/ui.c")
    menu = _read("src/client/ui/q2pro.menu")
    rml_cpp = "\n".join(
        _read(f"src/client/ui_rmlui/{name}")
        for name in ("rml_runtime.cpp", "rml_screens.cpp", "rml_settings_catalog.cpp")
    )
    gl_main = _read("src/refresh/main.c")
    vk_main = _read("src/rend_vk/vk_main.c")

    assert 'Cvar_Get("r_crop_43", "0", CVAR_ARCHIVE)' in screen_c
    assert "r_config.crop_x" in ui_c
    assert 'toggle "4:3 screen crop" r_crop_43' in menu
    assert '"r_crop_43"' in rml_cpp
    assert "Aspect_CalcCrop43" in gl_main
    assert "Aspect_CalcCrop43" in vk_main
