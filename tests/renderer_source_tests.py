"""Source-level contract tests for the modular OpenGL and Vulkan renderers."""

from pathlib import Path
import importlib.util
import os
import subprocess
import sys

REPO_ROOT = Path(__file__).resolve().parent.parent


def _read_rmlui_cpp() -> str:
    return "\n".join(
        (REPO_ROOT / "src" / "client" / "ui_rmlui" / name).read_text(encoding="utf-8")
        for name in ("rml_runtime.cpp", "rml_screens.cpp", "rml_settings_catalog.cpp")
    )


def _load_gen_vk_shaders():
    script = REPO_ROOT / "scripts" / "gen_vk_shaders.py"
    spec = importlib.util.spec_from_file_location("gen_vk_shaders", script)
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def test_vulkan_spirv_headers_are_up_to_date():
    script = REPO_ROOT / "scripts" / "gen_vk_shaders.py"
    assert script.is_file(), "Vulkan SPIR-V generator script missing"
    cmd = [sys.executable, str(script), "--check"]
    require_spirv_val = os.environ.get("FNTECH2_REQUIRE_SPIRV_VAL", "").strip().lower() in {
        "1", "true", "yes", "on",
    }
    if not require_spirv_val:
        gen_vk_shaders = _load_gen_vk_shaders()
        if gen_vk_shaders.locate_sdk_tool("spirv-val") is None:
            cmd.append("--skip-spirv-val")
    proc = subprocess.run(
        cmd,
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


def test_q2re_dlight_and_shadowmapping_contracts():
    bsp_c = (REPO_ROOT / "src" / "common" / "bsp.c").read_text(encoding="utf-8")
    sv_ents = (REPO_ROOT / "src" / "server" / "entities.c").read_text(encoding="utf-8")
    cl_precache = (REPO_ROOT / "src" / "client" / "precache.c").read_text(encoding="utf-8")
    cl_effects = (REPO_ROOT / "src" / "client" / "effects.c").read_text(encoding="utf-8")
    cl_entities = (REPO_ROOT / "src" / "client" / "entities.c").read_text(encoding="utf-8")
    cl_tent = (REPO_ROOT / "src" / "client" / "tent.c").read_text(encoding="utf-8")
    cl_view = (REPO_ROOT / "src" / "client" / "view.c").read_text(encoding="utf-8")
    frontend_c = (REPO_ROOT / "src" / "renderer" / "shadow_frontend.c").read_text(encoding="utf-8")
    gl_shadow = (REPO_ROOT / "src" / "refresh" / "shadow.c").read_text(encoding="utf-8")
    gl_shader = (REPO_ROOT / "src" / "refresh" / "shader.c").read_text(encoding="utf-8")
    vk_shadow = (REPO_ROOT / "src" / "rend_vk" / "vk_shadow.c").read_text(encoding="utf-8")
    vk_entity = (REPO_ROOT / "src" / "rend_vk" / "vk_entity.c").read_text(encoding="utf-8")
    vk_entity_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_entity.frag").read_text(encoding="utf-8")
    vk_world_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_world_shadow.frag").read_text(encoding="utf-8")

    # True 2-hop PVS2 matrix and server PVS2 replication for q2re shadow casters.
    assert "bsp->pvs2_matrix" in bsp_c
    assert "DVIS_PVS2" in sv_ents
    assert "sv_shadow_strict_replication" in sv_ents

    # Strict configstring parsing without off-by-one CS_ITEMS overlap.
    assert "index < cl.csr.shadowlights + cl.csr.max_shadowlights" in cl_precache
    assert "V_AddLightExVis(" in cl_effects
    assert "V_AddLightWithKey(" in cl_effects
    assert "V_AddLightWithKey(" in cl_tent
    assert "RF_FULLBRIGHT | RF_NOSHADOW" in cl_tent
    assert "shadow_skip_effects" in cl_entities
    assert "CL_ApplyFlashlightTorsoMotion" in cl_entities
    assert "DL_SHADOW_LIGHT" in cl_view
    assert "DL_SHADOW_DYNAMIC" in cl_view

    # Shared frontend exact frustum culling, page budgeting, and wide-cone cubemap fallback.
    assert "ShadowFrontend_InitViewCull" in frontend_c
    assert "ShadowFrontend_LightPageCost" in frontend_c
    assert "DEG2RAD(85.0f)" in frontend_c

    # OpenGL and Vulkan parity: BSP tree traversal, IGN Poisson PCF, dist2 early-out,
    # lean shadow vertex shader, multi-pool EndFrame guard, and viewweapon spotlight bypass.
    assert "ShadowFrontend_InitViewCull" in gl_shadow
    assert "GL_Shadow_CapacityBucket" in gl_shadow
    assert "shadow_disk_rotation" in gl_shader
    assert "dist2 >= light_radius * light_radius" in gl_shader
    assert "vk_shadow_vert_spv" in vk_shadow
    assert "VK_Shadow_AnyResolutionPoolResources()" in vk_shadow
    assert "VK_Shadow_InvalidatePoolMappings" in vk_shadow
    assert "ShadowFrontend_InitViewCull" in vk_shadow
    assert "VK_ENTITY_VERTEX_WEAPON" in vk_entity
    assert "VK_ENTITY_VERTEX_WEAPON" in vk_entity_frag
    assert "owner_weapon_spot" in vk_entity_frag
    assert "shadow_disk_rotation" in vk_world_frag
    assert "dist2 >= light_radius * light_radius" in vk_world_frag


def test_q2re_fog_model_parity_contracts():
    """Q2RE fog uses Euclidean eye distance and fogs in-place sky brushes.

    Evidence: docs/fntech2/2026-12-14-q2re-fog-model-parity.md (Q2REX q2dm1
    intermission black-box fit). Other profiles keep planar-depth fog.
    """
    rd = REPO_ROOT / "src"
    refresh_h = (REPO_ROOT / "inc" / "refresh" / "refresh.h").read_text(encoding="utf-8")
    cl_view = (rd / "client" / "view.c").read_text(encoding="utf-8")
    gl_h = (rd / "refresh" / "gl.h").read_text(encoding="utf-8")
    gl_main = (rd / "refresh" / "main.c").read_text(encoding="utf-8")
    gl_tess = (rd / "refresh" / "tess.c").read_text(encoding="utf-8")
    gl_sky = (rd / "refresh" / "sky.c").read_text(encoding="utf-8")
    gl_shader = (rd / "refresh" / "shader.c").read_text(encoding="utf-8")
    vk_shadow = (rd / "rend_vk" / "vk_shadow.c").read_text(encoding="utf-8")
    shaders = rd / "rend_vk" / "shaders"

    # Profile-scoped selection: only Q2RE enables the radial model.
    assert "bool        fog_radial;" in refresh_h
    assert "cl.refdef.fog_radial = Com_GameIsQ2RE();" in cl_view

    # OpenGL: dedicated state bit, world-position varying, radial distance,
    # and distance fog for sky brushes only (the projected skybox keeps the
    # sky_factor-only path).
    assert "#define GLS_FOG_RADIAL          BIT_ULL(58)" in gl_h
    assert "GLS_FOG_WORLDPOS        (GLS_FOG_HEIGHT | GLS_FOG_RADIAL)" in gl_h
    assert "glr.fd.fog_radial" in gl_main
    assert "glr.fog_bits_sky_brush |= GLS_FOG_GLOBAL | GLS_FOG_RADIAL;" in gl_main
    assert "state |= glr.fog_bits_sky_brush;" in gl_tess
    assert "glr.fog_bits_sky;" in gl_sky
    assert "float frag_depth = length(v_world_pos - u_vieworg.xyz);" in gl_shader
    assert "float frag_depth = gl_FragCoord.z / gl_FragCoord.w;" in gl_shader
    assert "(bits & (GLS_FOG_HEIGHT | GLS_DYNAMIC_LIGHTS" not in gl_shader

    # Vulkan parity: same flag in the fog UBO and every fog site.
    assert "VK_FOG_RADIAL = BIT(3)" in vk_shadow
    assert "fd->fog_radial" in vk_shadow
    for name in (
        "vk_entity.frag",
        "vk_entity_unlit_fx.frag",
        "vk_entity_gpu_bmodel_texture_replace.frag",
        "vk_world_shadow.frag",
        "vk_world_texture_replace.frag",
        "vk_world_sky.frag",
    ):
        src = (shaders / name).read_text(encoding="utf-8")
        assert "#define VK_FOG_RADIAL 8u" in src, name
        assert "length(in_world_pos - view_origin.xyz)" in src, name
    sky_frag = (shaders / "vk_world_sky.frag").read_text(encoding="utf-8")
    assert "(in_flags & VK_WORLD_VERTEX_SKY) == 0u" in sky_frag


def test_vulkan_sky_array_keeps_the_face_color_format():
    """Copying an sRGB sky into UNORM would bypass decoding in the linear pipeline."""
    world = (REPO_ROOT / "src/rend_vk/vk_world.c").read_text(encoding="utf-8")
    sky = world.split("static bool VK_World_CreateSkyTextureArray(void)\n{", 1)[1].split("\n}", 1)[0]
    assert "VK_UI_GetImageFormat(image)" in sky
    assert "face_format == VK_FORMAT_UNDEFINED" in sky
    assert "face_format != format" in sky
    assert "format = face_format;" in sky
    assert ".format = format," in sky
    assert ".format = image_info.format," in sky
    assert "VK_FORMAT_R8G8B8A8_UNORM" not in sky


def test_bloom_pyramid_and_parity_contracts():
    bloom_h = (REPO_ROOT / "inc" / "renderer" / "bloom_params.h").read_text(encoding="utf-8")
    gl_h = (REPO_ROOT / "src" / "refresh" / "gl.h").read_text(encoding="utf-8")
    gl_main = (REPO_ROOT / "src" / "refresh" / "main.c").read_text(encoding="utf-8")
    gl_shader = (REPO_ROOT / "src" / "refresh" / "shader.c").read_text(encoding="utf-8")
    gl_texture = (REPO_ROOT / "src" / "refresh" / "texture.c").read_text(encoding="utf-8")
    vk_main = (REPO_ROOT / "src" / "rend_vk" / "vk_main.c").read_text(encoding="utf-8")
    vk_post = (REPO_ROOT / "src" / "rend_vk" / "vk_postprocess.c").read_text(encoding="utf-8")
    vk_entity = (REPO_ROOT / "src" / "rend_vk" / "vk_entity.c").read_text(encoding="utf-8")
    vk_beam_vert = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_entity_gpu_beam.vert").read_text(encoding="utf-8")
    vk_world_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_world_shadow.frag").read_text(encoding="utf-8")
    vk_prefilter = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_bloom_prefilter.frag").read_text(encoding="utf-8")
    vk_down = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_bloom_downsample.frag").read_text(encoding="utf-8")
    vk_up = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_bloom_upsample.frag").read_text(encoding="utf-8")
    renderer_c = (REPO_ROOT / "src" / "renderer" / "renderer.c").read_text(encoding="utf-8")

    # Shared math header and progressive pyramid defaults.
    assert "R_Bloom_CalcMipChain" in bloom_h
    assert "R_Bloom_BuildSymmetricGaussian" in bloom_h
    assert '#include "renderer/bloom_params.h"' in gl_h
    assert '#include "renderer/bloom_params.h"' in vk_post
    assert '{ "gl_bloom_levels",             "vk_bloom_levels",             "5"' in renderer_c
    assert '{ "gl_bloom_downscale",          "vk_bloom_downscale",          "2"' in renderer_c

    # OpenGL: HDR float bloom targets, Karis prefilter, progressive pyramid, no box mipmap hack.
    assert "GL_R11F_G11F_B10F" in gl_texture
    assert "GLS_BLOOM_DOWNSAMPLE" in gl_main
    assert "GLS_BLOOM_UPSAMPLE" in gl_main
    assert "GLS_BLOOM_SHOW" in gl_main
    assert "karis_weight" in gl_shader
    assert "postfx_sanitize" in gl_shader
    assert "contribution = max(br - threshold, soft);" in gl_shader
    assert "gl_bloom_height" not in gl_h

    # Vulkan: R11G11B10F bloom chain, progressive pyramid pipelines, no vkCmdBlitImage / dead vk_bloom.frag.
    assert not (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_bloom.frag").exists()
    assert "VK_FORMAT_B10G11R11_UFLOAT_PACK32" in vk_post
    assert "bloom_downsample_pipeline" in vk_post
    assert "bloom_upsample_pipeline" in vk_post
    assert "vkCmdBlitImage" not in vk_post
    assert "karis_weight" in vk_prefilter
    assert "sanitize_bloom" in vk_prefilter
    assert "contribution = max(br - threshold, soft);" in vk_prefilter
    assert "0.03125" in vk_down
    assert "0.0625" in vk_up

    # Cross-backend correctness parity fixes: MSAA depth resolve, beam bloom shell, world glow intensity.
    assert "!liquid_refraction && !depth_dof && !bloom_emission" in vk_main
    assert "VK_ENTITY_VERTEX_BLOOM_SHELL" in vk_beam_vert
    assert "pipeline_gpu_beam_bloom_extract_alpha" in vk_entity
    assert "shadow_glowmap_tuning.x" in vk_world_frag


def test_blendo_lighting_contracts():
    def source(name):
        return (REPO_ROOT / "src" / name).read_text(encoding="utf-8")

    client = source("client/view.c")
    policy = source("common/game_cvar_profile.c")
    assert "KMQ2_STAT_BLOOMINTENSITY" in client and "KMQ2_STAT_BLOOMALPHA" in client
    assert 'Cvar_Get("cl_gunfov", "90"' in source("client/main.c")
    assert 'Cvar_Get("fov", "90"' in source("client/main.c")
    assert '"cl_gunfov", PMASK_BLENDO' in policy
    assert '"fov", PBIT(GRAVITYBONE)' in policy
    assert '"gl_dotshading", PMASK_BLENDO' in policy
    assert 'Cvar_Get("gl_dotshading",' in source("refresh/main.c")
    assert 'Cvar_Get("gl_dotshading",' in source("rend_vk/vk_entity.c")
    for name in ("refresh/world.c", "rend_vk/vk_world.c"):
        assert "Com_GameIsBlendo() && !bsp->relight" in source(name)
    # Both shader compilers must see the same input, including the cache digest.
    assert "SZ_Write(buf, gl_blendo_bloom, gl_blendo_bloom_size)" in source("refresh/shader.c")
    assert '#include "../../renderer/blendo_bloom.glsl"' in source("rend_vk/shaders/vk_bloom_prefilter.frag")
    assert "blendo_bloom.glsl" in (REPO_ROOT / "scripts/gen_vk_shaders.py").read_text(encoding="utf-8")
    assert "blendo_bloom[2] > 0.0f && !GL_IsLinearPipeline()" in source("refresh/main.c")
    assert "blendo_bloom[2] > 0.0f && !linear_pipe" in source("rend_vk/vk_postprocess.c")


def test_bmodel_texture_mapping_and_getpicsize_contracts():
    import re

    # VK_UI_GetPicSize / R_GetPicSize return image->transparent (NOT success).
    # Treating a false return as failure breaks opaque bmodel textures, opaque
    # 2D pics, and opaque LUTs (forcing 64x64 fallback UV scaling on doors/switches).
    bad_getpicsize = re.compile(
        r"(?:!\s*|&&\s*|\|\|\s*|if\s*\(\s*)(?:VK_UI_GetPicSize|R_GetPicSize)\s*\("
    )
    for root in (REPO_ROOT / "src" / "rend_vk", REPO_ROOT / "src" / "renderer"):
        for path in sorted(root.glob("*.c")):
            text = path.read_text(encoding="utf-8")
            match = bad_getpicsize.search(text)
            assert match is None, (
                f"{path.relative_to(REPO_ROOT)} treats GetPicSize transparency "
                f"return as success: {match.group(0)!r}"
            )

    vk_entity = (REPO_ROOT / "src" / "rend_vk" / "vk_entity.c").read_text(encoding="utf-8")
    vk_world = (REPO_ROOT / "src" / "rend_vk" / "vk_world.c").read_text(encoding="utf-8")
    gl_tess = (REPO_ROOT / "src" / "refresh" / "tess.c").read_text(encoding="utf-8")

    assert "VK_Entity_ResolveBspFaceTexinfo(" in vk_entity
    assert "VK_Entity_CanUseGpuBspModel(" in vk_entity
    assert vk_entity.count("SURF_N64_UV") >= 2
    assert vk_world.count("SURF_N64_UV") >= 3
    assert "texinfo_alt" in gl_tess
    assert "texinfo_alt" in vk_entity


def test_hdr_gamma_and_bloom_parity_contracts():
    hdr_h = (REPO_ROOT / "inc" / "renderer" / "hdr_params.h").read_text(encoding="utf-8")
    renderer_c = (REPO_ROOT / "src" / "renderer" / "renderer.c").read_text(encoding="utf-8")
    win_client = (REPO_ROOT / "src" / "windows" / "client.c").read_text(encoding="utf-8")
    gl_h = (REPO_ROOT / "src" / "refresh" / "gl.h").read_text(encoding="utf-8")
    gl_main = (REPO_ROOT / "src" / "refresh" / "main.c").read_text(encoding="utf-8")
    gl_mesh = (REPO_ROOT / "src" / "refresh" / "mesh.c").read_text(encoding="utf-8")
    gl_shader = (REPO_ROOT / "src" / "refresh" / "shader.c").read_text(encoding="utf-8")
    gl_texture = (REPO_ROOT / "src" / "refresh" / "texture.c").read_text(encoding="utf-8")
    vk_main = (REPO_ROOT / "src" / "rend_vk" / "vk_main.c").read_text(encoding="utf-8")
    vk_post = (REPO_ROOT / "src" / "rend_vk" / "vk_postprocess.c").read_text(encoding="utf-8")
    vk_ui = (REPO_ROOT / "src" / "rend_vk" / "vk_ui.c").read_text(encoding="utf-8")
    vk_post_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_postprocess.frag").read_text(encoding="utf-8")
    vk_prefilter = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_bloom_prefilter.frag").read_text(encoding="utf-8")
    vk_entity_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_entity.frag").read_text(encoding="utf-8")
    vk_crt_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_crt.frag").read_text(encoding="utf-8")
    rml_cpp = _read_rmlui_cpp()

    # Shared HDR / gamma math header and synced cvars.
    assert "R_Hdr_TonemapAgx" in hdr_h
    assert "R_Hdr_TonemapPbrNeutral" in hdr_h
    assert "R_Hdr_TonemapReinhard" in hdr_h
    assert "R_Gamma_BuildRamp16" in hdr_h
    assert '#include "renderer/hdr_params.h"' in gl_h
    assert '#include "renderer/hdr_params.h"' in vk_post
    assert '{ "gl_hdr_tonemap",              "vk_hdr_tonemap",              "0"' in renderer_c
    assert '{ "gl_hdr_white",                "vk_hdr_white",                "4.0"' in renderer_c

    # Full-range 16-bit Win32 hardware gamma ramp (0..65535, not table[i] << 8).
    assert "* 257u" in win_client
    assert "table[i] << 8" not in win_client

    # Live shader display gamma (no CVAR_FILES texture reload on shader backends).
    assert "GL_GetDisplayGamma" in gl_texture
    assert "GL_GetDisplayGamma" in gl_main
    assert "VK_UI_GetDisplayGamma" in vk_ui
    assert "VK_UI_GetDisplayGamma" in vk_post
    assert "display_gamma_active" in vk_post
    assert "postfx_apply_display_gamma" in gl_shader
    assert "apply_display_gamma" in vk_post_frag

    # Linear-light HDR bloom prefilter and tone-mapper parity across GL and VK.
    assert "bloom_to_linear" in gl_shader
    assert "bloom_to_linear" in vk_prefilter
    for fn in ("tonemap_aces", "tonemap_agx", "tonemap_pbr_neutral", "tonemap_reinhard"):
        assert fn in gl_shader
        assert fn in vk_post_frag

    # Sanitized 18% middle-gray asymmetric auto-exposure + shared VK ping-pong chain.
    assert "0.18 * u_postfx_hdr.x" in gl_shader
    assert "0.18 * post_controls.hdr.x" in vk_post_frag
    assert "vk_postprocess.auto_exposure[0]" in vk_post
    assert "VK_PostProcess_ResetAutoExposure" in vk_main
    assert "frame->auto_exposure[" not in vk_post

    # Remaining bloom parity & fnTech3 CRT parity across GL and VK.
    assert "GLS_BLOOM_SHELL" in gl_mesh
    assert "VK_ENTITY_VERTEX_ITEM_COLORIZE) != 0u)" in vk_entity_frag
    assert "crt_warp_uv" in gl_shader
    assert "crt_warp_uv" in vk_crt_frag
    assert "crt_sample_horizontal_beam" in gl_shader
    assert "crt_sample_horizontal_beam" in vk_crt_frag
    assert "crt_scanline_factor" in gl_shader
    assert "crt_scanline_factor" in vk_crt_frag
    assert "crt_phosphor_mask" in gl_shader
    assert "crt_phosphor_mask" in vk_crt_frag
    assert "crt_apply" in gl_shader
    assert "crt_apply" in vk_crt_frag
    assert '#include "renderer/crt_params.h"' in gl_h
    assert '#include "renderer/crt_params.h"' in vk_post
    for cvar_name in (
        '"r_crt"',
        '"r_crt_amount"',
        '"r_crt_scanline_strength"',
        '"r_crt_mask_strength"',
        '"r_crt_curvature"',
        '"r_crt_chromatic"',
    ):
        assert cvar_name in gl_main
        assert cvar_name in vk_post
        assert cvar_name in rml_cpp

    # RmlUi settings expose live gamma and HDR controls.
    assert '"r_gamma"' in rml_cpp
    assert '"gl_hdr"' in rml_cpp
    assert '"gl_hdr_tonemap"' in rml_cpp
    assert '"gl_hdr_auto_exposure"' in rml_cpp


def test_opengl_intel_shader_recompile_prevention_contracts():
    gl_main = (REPO_ROOT / "src" / "refresh" / "main.c").read_text(encoding="utf-8")
    gl_shader = (REPO_ROOT / "src" / "refresh" / "shader.c").read_text(encoding="utf-8")
    gl_texture = (REPO_ROOT / "src" / "refresh" / "texture.c").read_text(encoding="utf-8")

    # Prefer RGBA16F over alpha-less R11G11B10F for OpenGL bloom targets so
    # transitioning back to 4-channel RGBA FBO_SCENE MRT does not trigger
    # Intel OpenGL API_ID_RECOMPILE_FRAGMENT_SHADER warnings on every MRT shader.
    bloom_fn_start = gl_texture.index("static bool GL_InitBloomTargets(")
    bloom_fn_end = gl_texture.index("static bool GL_InitFramebuffersWithFormat(", bloom_fn_start)
    bloom_fn = gl_texture[bloom_fn_start:bloom_fn_end]
    assert bloom_fn.index("GL_RGBA16F") < bloom_fn.index("GL_R11F_G11F_B10F")

    # Avoid gl_FragCoord.xy in default-framebuffer postfx/CRT passes (which
    # triggers Y-orientation fragment shader recompiles on Intel OpenGL).
    assert "floor(mod(v_tc * u_crt_texel.zw, 4.0))" in gl_shader
    assert "floor(mod(gl_FragCoord.xy, 4.0))" not in gl_shader
    assert "vec2 crt_pos = v_tc * u_crt_texel.zw;" in gl_shader
    assert "crt_apply(tc, crt_pos)" in gl_shader
    assert "crt_scanline_factor(vec3 color, float pos_y)" in gl_shader
    assert "gls.u_block.crt_texel[2] = (float)max(vw, 1);" in gl_main

    # Sync MRT draw buffers and shadow bindings before lazy shader linking.
    state_fn_start = gl_shader.index("static void shader_state_bits(")
    state_fn_end = gl_shader.index("static void shader_array_bits(", state_fn_start)
    state_fn = gl_shader[state_fn_start:state_fn_end]
    assert state_fn.index("qglDrawBuffers(") < state_fn.index("shader_use_program(")
    assert state_fn.index("GL_Shadow_DepthTexture()") < state_fn.index("shader_use_program(")


def test_voodoo2_retro_mode_parity_contracts():
    retro_h = (REPO_ROOT / "inc" / "renderer" / "retro_params.h").read_text(encoding="utf-8")
    gl_h = (REPO_ROOT / "src" / "refresh" / "gl.h").read_text(encoding="utf-8")
    gl_main = (REPO_ROOT / "src" / "refresh" / "main.c").read_text(encoding="utf-8")
    gl_shader = (REPO_ROOT / "src" / "refresh" / "shader.c").read_text(encoding="utf-8")
    vk_post = (REPO_ROOT / "src" / "rend_vk" / "vk_postprocess.c").read_text(encoding="utf-8")
    vk_frag = (
        REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_postprocess.frag"
    ).read_text(encoding="utf-8")
    presets_c = (REPO_ROOT / "src" / "client" / "presets.c").read_text(encoding="utf-8")
    rml_cpp = _read_rmlui_cpp()

    assert "R_Voodoo_BuildParams" in retro_h
    assert '#include "renderer/retro_params.h"' in gl_h
    assert '#include "renderer/retro_params.h"' in vk_post
    assert "postfx_voodoo" in gl_h
    assert "postfx_voodoo2" in gl_h
    assert "u_postfx_voodoo" in gl_shader
    assert "u_postfx_voodoo2" in gl_shader
    assert "vec4 voodoo;" in vk_frag
    assert "vec4 voodoo2;" in vk_frag

    for helper in ("voodoo_dither_threshold", "voodoo_quantize_rgb565"):
        assert helper in gl_shader
        assert helper in vk_frag

    # Keep the symmetric 5-tap 22-bit 4x1 DAC reconstruction identical in GL & VK.
    assert "(qm2 + qp2) * 0.125 + (qm1 + q0 + qp1) * 0.25" in gl_shader
    assert "(qm2 + qp2) * 0.125 + (qm1 + q0 + qp1) * 0.25" in vk_frag

    # Voodoo2 activates the composite pass and disables the raw scaled blit bypass in VK.
    assert "vk_postprocess.voodoo_active" in vk_post
    assert "!vk_postprocess.voodoo_active" in vk_post

    # Cvars registered in GL, VK, and RmlUi settings, plus 3dfx Voodoo2 preset.
    for cvar_name in (
        '"r_voodoo"',
        '"r_voodoo_dither"',
        '"r_voodoo_filter"',
        '"r_voodoo_gamma"',
        '"r_voodoo_res_height"',
    ):
        assert cvar_name in gl_main
        assert cvar_name in vk_post
        assert cvar_name in rml_cpp
    assert '"r_voodoo2"' in gl_main
    assert '"r_voodoo2"' in vk_post
    assert "PRESET_VOODOO2" in presets_c
    assert '"voodoo2"' in presets_c


def test_retro_software_psx_n64_and_fullscreen_crt_parity_contracts():
    retro_h = (REPO_ROOT / "inc" / "renderer" / "retro_params.h").read_text(encoding="utf-8")
    gl_main = (REPO_ROOT / "src" / "refresh" / "main.c").read_text(encoding="utf-8")
    gl_mesh = (REPO_ROOT / "src" / "refresh" / "mesh.c").read_text(encoding="utf-8")
    gl_shader = (REPO_ROOT / "src" / "refresh" / "shader.c").read_text(encoding="utf-8")
    gl_tex = (REPO_ROOT / "src" / "refresh" / "texture.c").read_text(encoding="utf-8")
    vk_main = (REPO_ROOT / "src" / "rend_vk" / "vk_main.c").read_text(encoding="utf-8")
    vk_post = (REPO_ROOT / "src" / "rend_vk" / "vk_postprocess.c").read_text(encoding="utf-8")
    vk_shadow = (REPO_ROOT / "src" / "rend_vk" / "vk_shadow.c").read_text(encoding="utf-8")
    vk_entity = (REPO_ROOT / "src" / "rend_vk" / "vk_entity.c").read_text(encoding="utf-8")
    vk_post_frag = (
        REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_postprocess.frag"
    ).read_text(encoding="utf-8")
    presets_c = (REPO_ROOT / "src" / "client" / "presets.c").read_text(encoding="utf-8")
    rml_cpp = _read_rmlui_cpp()
    settings_rml = (
        REPO_ROOT / "src" / "client" / "ui_rmlui" / "assets" / "settings.rml"
    ).read_text(encoding="utf-8")
    title_rml = (
        REPO_ROOT / "src" / "client" / "ui_rmlui" / "assets" / "title.rml"
    ).read_text(encoding="utf-8")
    menu_txt = (REPO_ROOT / "src" / "client" / "ui" / "q2pro.menu").read_text(
        encoding="utf-8"
    )

    # Shared C math & palette LUT contracts.
    for sym in (
        "R_Retro_Build3DParams",
        "R_Retro_BuildPostParams",
        "R_Retro_HashPalette",
        "R_Retro_BuildPaletteLut32",
    ):
        assert sym in retro_h

    # GL & VK post-process shader parity for ref_soft, PSX, and N64.
    for helper in (
        "retro_software_palette",
        "retro_quantize_rgb555",
        "n64_dither_threshold",
        "n64_quantize_rgb555",
        "texelFetch(",
    ):
        assert helper in gl_shader
        assert helper in vk_post_frag

    # 3D PSX vertex snapping, affine UVs, r_lerpmodels, and N64 3-point filtering.
    assert "u_retro_3d" in gl_shader
    assert "v_tc_affine" in gl_shader
    assert "sample_n64_3point" in gl_shader
    assert "r_lerpmodels" in gl_mesh
    assert "r_lerpmodels" in vk_entity
    assert "VK_SHADER_STAGE_VERTEX_BIT" in vk_shadow
    assert "VK_PostProcess_FillRetro3D" in vk_shadow

    vk_shaders_dir = REPO_ROOT / "src" / "rend_vk" / "shaders"
    for vert_name in (
        "vk_world.vert",
        "vk_world_shadow.vert",
        "vk_world_texture_replace.vert",
        "vk_entity.vert",
        "vk_entity_gpu_md2.vert",
        "vk_entity_gpu_md5.vert",
        "vk_entity_gpu_bmodel.vert",
        "vk_entity_gpu_bmodel_texture_replace.vert",
        "vk_entity_gpu_particle.vert",
        "vk_entity_gpu_beam.vert",
    ):
        src = (vk_shaders_dir / vert_name).read_text(encoding="utf-8")
        assert "layout(location = 13) noperspective out vec2 out_uv_affine;" in src
        assert "shadow_glowmap_tuning.yz" in src

    for frag_name in (
        "vk_world_shadow.frag",
        "vk_world_texture_replace.frag",
        "vk_entity.frag",
        "vk_entity_gpu_bmodel_texture_replace.frag",
    ):
        src = (vk_shaders_dir / frag_name).read_text(encoding="utf-8")
        assert "layout(location = 13) noperspective in vec2 in_uv_affine;" in src
        assert "sample_n64_3point" in src
        assert "retro_resolve_uv" in src

    # Cvars registered in GL, VK, and RmlUi.
    for cvar_name in (
        '"r_retro_software"',
        '"r_retro_software_palette"',
        '"r_retro_software_dither"',
        '"r_retro_software_res_height"',
        '"r_psx"',
        '"r_psx_snap"',
        '"r_psx_affine"',
        '"r_psx_dither"',
        '"r_psx_res_height"',
        '"r_n64"',
        '"r_n64_3point"',
        '"r_n64_vi_blur"',
        '"r_n64_dither"',
        '"r_n64_res_height"',
    ):
        assert cvar_name in gl_main
        assert cvar_name in vk_post
        assert cvar_name in rml_cpp
    assert '"r_softmode"' in gl_main and '"r_softmode"' in vk_post
    assert '"r_ps1"' in gl_main and '"r_ps1"' in vk_post
    assert '"r_lerpmodels"' in gl_main and '"r_lerpmodels"' in vk_entity and '"r_lerpmodels"' in rml_cpp

    # Presets wired into catalog, data-driven RmlUi surfaces, and classic menu.
    assert "settings-preset-cards" in settings_rml
    assert "step_preset(" in title_rml
    assert "Presets_GetInfo" in rml_cpp or "preset_cards" in rml_cpp
    assert "apply_preset" in rml_cpp
    for enum_name, key in (
        ("PRESET_SOFTWARE", "software"),
        ("PRESET_VERITE", "verite"),
        ("PRESET_MYSTIQUE", "mystique"),
        ("PRESET_POWERVR", "powervr"),
        ("PRESET_PSX", "psx"),
        ("PRESET_N64", "n64"),
    ):
        assert enum_name in presets_c
        assert f'"{key}"' in presets_c
        assert key in menu_txt

    # REND-13 composable analog / 1998 TFT LCD / Monochrome phosphor stages.
    crt_h = (REPO_ROOT / "inc" / "renderer" / "crt_params.h").read_text(encoding="utf-8")
    vk_crt_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_crt.frag").read_text(
        encoding="utf-8"
    )
    assert "R_DisplaySignal_BuildParams" in crt_h
    for helper in (
        "display_ntsc_sample",
        "display_lcd_apply",
        "display_mono_apply",
    ):
        assert helper in gl_shader
        assert helper in vk_crt_frag
    for cvar_name in (
        '"r_signal_ntsc"',
        '"r_signal_ntsc_strength"',
        '"r_display_lcd"',
        '"r_display_lcd_grid"',
        '"r_display_lcd_ghosting"',
        '"r_display_mono"',
        '"r_display_mono_persistence"',
    ):
        assert cvar_name in gl_main
        assert cvar_name in vk_post
        assert cvar_name in rml_cpp
    assert "GL_EnsureCrtHistoryFramebuffer" in gl_tex
    assert "VK_PostProcess_UsesDisplayHistory" in vk_post
    assert "VK_DisplayHistoryCopy_Record" in vk_main

    # CRT must apply as a final post-UI full-screen pass (3D + HUD + menus + console)
    # on both OpenGL and Vulkan.
    assert "bool GL_EnsureCrtFramebuffer(" in gl_tex
    end_frame_start = gl_main.index("void GL_R_EndFrame(void)")
    end_frame_end = gl_main.index("bool GL_R_VideoSync(void)", end_frame_start)
    end_frame_fn = gl_main[end_frame_start:end_frame_end]
    assert end_frame_fn.index("GL_Flush2D();") < end_frame_fn.index("GL_DrawCrtEndFrame();")
    assert end_frame_fn.index("GL_DrawCrtEndFrame();") < end_frame_fn.index("vid->swap_buffers();")

    rec_start = vk_main.index("static bool VK_RecordCommandBuffer(")
    rec_end = vk_main.index("static bool VK_WaitForFrame(", rec_start)
    rec_fn = vk_main[rec_start:rec_end]
    assert rec_fn.rindex("VK_UI_Record(") < rec_fn.index("VK_PostProcess_RecordCrt(")
    assert rec_fn.index("VK_PostProcess_RecordCrt(") < rec_fn.index("VK_Screenshot_RecordCopy(")
    assert "VK_PostProcess_RefreshCrtState();" in vk_main


def test_renderer_audit_fixes_contracts():
    presets_c = (REPO_ROOT / "src" / "client" / "presets.c").read_text(encoding="utf-8")
    rml_cpp = _read_rmlui_cpp()
    shadow_fe = (REPO_ROOT / "src" / "renderer" / "shadow_frontend.c").read_text(encoding="utf-8")
    cvar_sync = (REPO_ROOT / "src" / "renderer" / "cvar_sync.c").read_text(encoding="utf-8")
    hdr_h = (REPO_ROOT / "inc" / "renderer" / "hdr_params.h").read_text(encoding="utf-8")
    gl_surf = (REPO_ROOT / "src" / "refresh" / "surf.c").read_text(encoding="utf-8")
    gl_shader = (REPO_ROOT / "src" / "refresh" / "shader.c").read_text(encoding="utf-8")
    gl_main = (REPO_ROOT / "src" / "refresh" / "main.c").read_text(encoding="utf-8")
    gl_tex = (REPO_ROOT / "src" / "refresh" / "texture.c").read_text(encoding="utf-8")
    gl_img = (REPO_ROOT / "src" / "refresh" / "images.c").read_text(encoding="utf-8")
    vk_main = (REPO_ROOT / "src" / "rend_vk" / "vk_main.c").read_text(encoding="utf-8")
    vk_post = (REPO_ROOT / "src" / "rend_vk" / "vk_postprocess.c").read_text(encoding="utf-8")
    vk_ui = (REPO_ROOT / "src" / "rend_vk" / "vk_ui.c").read_text(encoding="utf-8")
    vk_world = (REPO_ROOT / "src" / "rend_vk" / "vk_world.c").read_text(encoding="utf-8")
    vk_post_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_postprocess.frag").read_text(encoding="utf-8")
    vk_prefilter = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_bloom_prefilter.frag").read_text(encoding="utf-8")
    q1_bsp = (REPO_ROOT / "src" / "q1" / "q1_bsp.c").read_text(encoding="utf-8")

    # 1. No dead r_shadow_res in presets or settings UI; legacy alias synced in shadow_frontend.
    assert '"r_shadow_res"' not in presets_c
    assert '"r_shadow_res"' not in rml_cpp
    assert '"r_shadowmap_size"' in presets_c
    assert '"r_shadowmap_size"' in rml_cpp
    assert '"r_shadow_res"' in shadow_fe

    # 2. Truthful hardware probing (no fabricated 2048 MiB discrete fallback).
    assert "dedicated_vram_mib = 2048" not in presets_c
    assert "R_GetHardwareInfo" in presets_c
    assert "GL_R_GetHardwareInfo" in gl_main
    assert "VK_R_GetHardwareInfo" in vk_main

    # 3. No 64 MiB static BSS lm_buffer; dynamic per-page allocation freed on GL_FreeWorld.
    assert "static byte lm_buffer[" not in gl_surf
    assert "LM_FreeBuffers();" in gl_surf

    # 4. Linear-light 2-pass log-luminance auto-exposure (no full-res gamma mipmaps),
    # positive log-luma bias for unsigned float target safety, and direct-scene exposure binding.
    assert "GLS_LUMA_DOWNSAMPLE" in gl_shader
    assert "GLS_LUMA_DOWNSAMPLE" in gl_main
    assert "qglGenerateMipmap" not in gl_main
    assert "auto_exposure_luma" in vk_post
    assert "direct_linear_scene && !vk_postprocess.hdr_auto_active" in vk_post
    assert "scene_to_linear" in vk_post_frag
    assert "log_sum * 0.0625 + 10.0" in gl_shader
    assert "(log_sum / 64.0) - 10.0" in gl_shader
    assert "log_sum * 0.0625 + 10.0" in vk_post_frag
    assert "(log_sum / 64.0) - 10.0" in vk_post_frag

    # 5. Exact IEC 61966-2-1 sRGB EOTF/OETF for AgX and default HDR gamma.
    assert "R_Hdr_SrgbToLinear(Q_clipf(or_" in hdr_h
    assert "postfx_srgb_to_linear_iec" in gl_shader
    assert "srgb_to_linear_iec" in vk_post_frag
    assert "srgb_to_linear_iec" in vk_prefilter

    # 6. Lossless Q1 HDR .lit2 / LIGHTING_E5BGR9 preservation into FP16 lightmaps.
    assert "Q1_BSP_DecodeRGB9E5Float" in q1_bsp
    assert "bsp->lightmap_hdr" in q1_bsp
    assert "GL_RGBA16F" in gl_surf
    assert "VK_UI_RegisterRawImageRGBA16F" in vk_world

    # 7. Dynamic cvar_sync (no 256 cap) and zero ad-hoc *_syncing flags across renderer.
    assert "R_CVAR_SYNC_MAX_LINKS" not in cvar_sync
    assert "R_CvarSync_Unregister" in cvar_sync
    for src in (shadow_fe, gl_img, gl_tex, gl_main, vk_main, vk_ui, vk_world):
        assert "_syncing" not in src


def test_rend11_realtime_lighting_and_shadow_contracts():
    map_lights_h = (REPO_ROOT / "inc" / "renderer" / "map_lights.h").read_text(encoding="utf-8")
    map_lights_c = (REPO_ROOT / "src" / "renderer" / "map_lights.c").read_text(encoding="utf-8")
    shadow_fe_h = (REPO_ROOT / "inc" / "renderer" / "shadow_frontend.h").read_text(encoding="utf-8")
    shadow_fe_c = (REPO_ROOT / "src" / "renderer" / "shadow_frontend.c").read_text(encoding="utf-8")
    gl_h = (REPO_ROOT / "src" / "refresh" / "gl.h").read_text(encoding="utf-8")
    gl_shader = (REPO_ROOT / "src" / "refresh" / "shader.c").read_text(encoding="utf-8")
    gl_shadow = (REPO_ROOT / "src" / "refresh" / "shadow.c").read_text(encoding="utf-8")
    gl_surf = (REPO_ROOT / "src" / "refresh" / "surf.c").read_text(encoding="utf-8")
    gl_main = (REPO_ROOT / "src" / "refresh" / "main.c").read_text(encoding="utf-8")
    gl_prof = (REPO_ROOT / "src" / "refresh" / "profile.c").read_text(encoding="utf-8")
    vk_shadow_h = (REPO_ROOT / "src" / "rend_vk" / "vk_shadow.h").read_text(encoding="utf-8")
    vk_shadow_c = (REPO_ROOT / "src" / "rend_vk" / "vk_shadow.c").read_text(encoding="utf-8")
    vk_world_c = (REPO_ROOT / "src" / "rend_vk" / "vk_world.c").read_text(encoding="utf-8")
    vk_world_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_world_shadow.frag").read_text(encoding="utf-8")
    vk_ent_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_entity.frag").read_text(encoding="utf-8")
    vk_post_c = (REPO_ROOT / "src" / "rend_vk" / "vk_postprocess.c").read_text(encoding="utf-8")
    vk_post_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_postprocess.frag").read_text(encoding="utf-8")
    vk_main = (REPO_ROOT / "src" / "rend_vk" / "vk_main.c").read_text(encoding="utf-8")
    vk_debug = (REPO_ROOT / "src" / "rend_vk" / "vk_debug.c").read_text(encoding="utf-8")
    presets_c = (REPO_ROOT / "src" / "client" / "presets.c").read_text(encoding="utf-8")
    q2pro_menu = (REPO_ROOT / "src" / "client" / "ui" / "q2pro.menu").read_text(encoding="utf-8")
    rml_cpp = _read_rmlui_cpp()

    # 1. Clean-room map-light, sky-exposure & GI pipeline invariants
    for sym in (
        "R_MapLights_ParseEntityString",
        "R_MapLights_ExtractEmissiveSurfaces",
        "R_MapLights_AnalyzeSkyboxFaces",
        "R_MapLights_RayHitsSky",
        "R_MapLights_BuildFaceLuxelSky",
        "R_MapLights_GatherFrameLights",
        "R_MapLights_UpdateDynamicGi",
    ):
        assert sym in map_lights_h
        assert sym in map_lights_c
    assert "R_MapLights_BuildFaceLuxelSky" in gl_surf
    assert "R_MapLights_BuildFaceLuxelSky" in vk_world_c

    # 2. Shadow frontend REND-11 upgrades (128 pages, budget planner, source-plane clip, far cascade, report)
    assert "ShadowFrontend_SnapLogLadder8" in shadow_fe_h
    assert "ShadowFrontend_ClipFrustumToSourcePlane" in shadow_fe_h
    assert "ShadowFrontend_PlanTileAtlasBudget" in shadow_fe_h
    assert "ShadowFrontend_IsIdleForRelease" in shadow_fe_h
    assert "ShadowFrontend_Report" in shadow_fe_h
    assert "r_shadow_csm_stable_cascades" in shadow_fe_c
    assert "r_shadow_csm_far_map" in shadow_fe_c
    assert "r_shadow_sun_angle" in shadow_fe_c
    assert "r_shadow_residency_sec" in shadow_fe_c
    assert "r_shadow_idle_release_sec" in shadow_fe_c
    assert "r_shadow_fairness_aging" in shadow_fe_c
    assert "r_shadow_offscreen_cull" in shadow_fe_c

    # 3. Dual OpenGL & Vulkan parity (128-page SSBO, GI grid, textureGather PCSS, SSAO, r_shadow_report, PERF_JSON)
    assert "#define GL_SHADOW_MAX_PAGES 128" in gl_h
    assert "#define VK_SHADOW_MAX_PAGES 128" in vk_shadow_h
    assert "GL_Shadow_ReleaseIdleResources" in gl_shadow
    assert "VK_Shadow_ReleaseIdleResources" in vk_shadow_c
    assert "r11_sample_gi_grid" in gl_shader
    assert "r11_sample_gi_grid" in vk_world_frag
    assert "r11_sample_gi_grid" in vk_ent_frag
    assert "textureGather" in gl_shader
    assert "textureGather" in vk_world_frag
    assert "textureGather" in vk_ent_frag
    assert "postfx_eval_ssao" in gl_shader
    assert "eval_ssao" in vk_post_frag
    assert "VK_PostProcess_UsesSsao" in vk_post_c
    assert '"r_shadow_report"' in gl_main
    assert '"r_shadow_report"' in vk_main
    assert '\\"lighting\\":{' in gl_prof
    assert '\\"lighting\\":{' in vk_debug

    # 4. Presets & Menus preserve classic default and expose REND-11 controls
    for cvar_name in (
        "r_lighting_mode",
        "r_sun_auto",
        "r_realtime_gi",
        "r_ssao",
        "r_shadow_csm_stable_cascades",
        "r_shadow_csm_far_map",
    ):
        assert f'"{cvar_name}"' in presets_c
        assert cvar_name in q2pro_menu
        assert f'"{cvar_name}"' in rml_cpp


def test_rend12_volumetrics_contracts():
    vol_h = (REPO_ROOT / "inc" / "renderer" / "volumetrics.h").read_text(encoding="utf-8")
    vol_c = (REPO_ROOT / "src" / "renderer" / "volumetrics.c").read_text(encoding="utf-8")
    gl_vol = (REPO_ROOT / "src" / "refresh" / "volumetrics.c").read_text(encoding="utf-8")
    gl_shader = (REPO_ROOT / "src" / "refresh" / "shader.c").read_text(encoding="utf-8")
    gl_main = (REPO_ROOT / "src" / "refresh" / "main.c").read_text(encoding="utf-8")
    gl_prof = (REPO_ROOT / "src" / "refresh" / "profile.c").read_text(encoding="utf-8")
    vk_vol_h = (REPO_ROOT / "src" / "rend_vk" / "vk_volumetrics.h").read_text(encoding="utf-8")
    vk_vol_c = (REPO_ROOT / "src" / "rend_vk" / "vk_volumetrics.c").read_text(encoding="utf-8")
    vk_shadow_c = (REPO_ROOT / "src" / "rend_vk" / "vk_shadow.c").read_text(encoding="utf-8")
    vk_post_c = (REPO_ROOT / "src" / "rend_vk" / "vk_postprocess.c").read_text(encoding="utf-8")
    vk_main = (REPO_ROOT / "src" / "rend_vk" / "vk_main.c").read_text(encoding="utf-8")
    vk_debug = (REPO_ROOT / "src" / "rend_vk" / "vk_debug.c").read_text(encoding="utf-8")
    vk_world_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_world_shadow.frag").read_text(encoding="utf-8")
    vk_ent_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_entity.frag").read_text(encoding="utf-8")
    vk_unlit_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_entity_unlit_fx.frag").read_text(encoding="utf-8")
    vk_post_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_postprocess.frag").read_text(encoding="utf-8")
    vk_vol_dens = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_vol_density.comp").read_text(encoding="utf-8")
    vk_vol_scat = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_vol_scatter.comp").read_text(encoding="utf-8")
    vk_vol_int = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_vol_integrate.comp").read_text(encoding="utf-8")
    vk_vol_ray = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_vol_raymarch.frag").read_text(encoding="utf-8")
    presets_c = (REPO_ROOT / "src" / "client" / "presets.c").read_text(encoding="utf-8")
    q2pro_menu = (REPO_ROOT / "src" / "client" / "ui" / "q2pro.menu").read_text(encoding="utf-8")
    rml_cpp = _read_rmlui_cpp()

    # 1. Shared clean-room frontend & radiometry contracts
    for sym in (
        "R_Volumetrics_BuildFrameUniforms",
        "R_Volumetrics_ParseEntities",
        "R_Vol_LruPool_Acquire",
        "R_Vol_NearRamp",
        "R_Vol_SoftCeilingRGB",
        "R_Vol_MultiScatterTransmittance",
        "R_Vol_HenyeyGreenstein",
        "R_Vol_BeerLambertSegment",
        "R_Vol_ClipRayToFrustum6",
    ):
        assert sym in vol_h
        assert sym in vol_c

    # 2. Dual-tier OpenGL & Vulkan compute froxels + Tier 1 LRU raymarch parity
    assert "GL_Volumetrics_DispatchCompute" in gl_vol
    assert "GL_Volumetrics_RenderRaymarch" in gl_vol
    assert "GL_Vol_DestroyFroxelTextures" in gl_vol and "GL_Vol_DestroyLruTargets" in gl_vol
    assert "VK_Volumetrics_RecordCompute" in vk_vol_h and "VK_Volumetrics_RecordCompute" in vk_vol_c
    assert "VK_Volumetrics_RecordRaymarch" in vk_vol_h and "VK_Volumetrics_RecordRaymarch" in vk_vol_c
    assert "VK_Volumetrics_RecordCompute(" in vk_main
    assert "VK_Volumetrics_RecordRaymarch(" in vk_main
    assert "R_Vol_LruPool_Acquire" in gl_vol and "R_Vol_LruPool_Acquire" in vk_vol_c

    # 3. Vulkan SPIR-V shaders implement 4-stage pipeline + transparent additive attenuation
    assert "u_density_img" in vk_vol_dens
    assert "u_scatter_out" in vk_vol_scat
    assert "u_integrated_out" in vk_vol_int
    assert "ray_push" in vk_vol_ray
    assert "apply_volumetrics" in vk_post_frag
    assert "postfx_apply_volumetrics" in gl_shader
    for frag in (vk_world_frag, vk_ent_frag, vk_unlit_frag):
        assert "VOL_BLEND_SPEC" in frag
        assert "vol_froxel_sampler" in frag
    assert "u_volumetric_3d" in gl_shader

    # 4. Zero-cost rollback, legacy height-fog isolation, debug leak mode, report & PERF_JSON
    assert "R_Volumetrics_IsEnabled()" in gl_main
    assert "R_Volumetrics_IsEnabled()" in vk_shadow_c
    assert "VK_PostProcess_UsesVolumetrics" in vk_post_c
    assert '"r_volumetric_report"' in gl_main
    assert '"r_volumetric_report"' in vk_main
    assert '\\"volumetrics\\":{' in gl_prof
    assert '\\"volumetrics\\":{' in vk_debug

    # 5. Presets & Classic/RmlUi menus expose REND-12 controls
    assert '"r_volumetrics"' in presets_c
    assert '"r_volumetric_quality"' in presets_c
    for cvar_name in (
        "r_volumetrics",
        "r_volumetric_quality",
        "r_volumetric_density",
        "r_volumetric_intensity",
        "r_volumetric_anisotropy",
        "r_volumetric_sun_intensity",
        "r_volumetric_max_distance",
        "r_volumetric_max_lights",
        "r_volumetric_noise",
        "r_volumetric_temporal",
    ):
        assert cvar_name in q2pro_menu
        assert f'"{cvar_name}"' in rml_cpp


def test_rend10_pbr_materials_tangents_and_ibl_parity() -> None:
    """REND-10: Unified legacy+PBR material registry, tangents, IBL/probes, GL/VK parity."""
    mat_h = (REPO_ROOT / "inc" / "renderer" / "material.h").read_text(encoding="utf-8")
    mat_c = (REPO_ROOT / "src" / "renderer" / "material.c").read_text(encoding="utf-8")
    bsp_c = (REPO_ROOT / "src" / "common" / "bsp.c").read_text(encoding="utf-8")
    q1_bsp_c = (REPO_ROOT / "src" / "q1" / "q1_bsp.c").read_text(encoding="utf-8")
    kmq2_script_c = (REPO_ROOT / "src" / "common" / "kmq2_script.c").read_text(encoding="utf-8")
    gl_pbr = (REPO_ROOT / "src" / "refresh" / "pbr.c").read_text(encoding="utf-8")
    gl_shader = (REPO_ROOT / "src" / "refresh" / "shader.c").read_text(encoding="utf-8")
    gl_main = (REPO_ROOT / "src" / "refresh" / "main.c").read_text(encoding="utf-8")
    gl_prof = (REPO_ROOT / "src" / "refresh" / "profile.c").read_text(encoding="utf-8")
    vk_pbr_h = (REPO_ROOT / "src" / "rend_vk" / "vk_pbr.h").read_text(encoding="utf-8")
    vk_pbr_c = (REPO_ROOT / "src" / "rend_vk" / "vk_pbr.c").read_text(encoding="utf-8")
    vk_ui_c = (REPO_ROOT / "src" / "rend_vk" / "vk_ui.c").read_text(encoding="utf-8")
    vk_shadow_c = (REPO_ROOT / "src" / "rend_vk" / "vk_shadow.c").read_text(encoding="utf-8")
    vk_world_c = (REPO_ROOT / "src" / "rend_vk" / "vk_world.c").read_text(encoding="utf-8")
    vk_main = (REPO_ROOT / "src" / "rend_vk" / "vk_main.c").read_text(encoding="utf-8")
    vk_debug = (REPO_ROOT / "src" / "rend_vk" / "vk_debug.c").read_text(encoding="utf-8")
    vk_world_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_world_shadow.frag").read_text(encoding="utf-8")
    vk_ent_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_entity.frag").read_text(encoding="utf-8")
    presets_c = (REPO_ROOT / "src" / "client" / "presets.c").read_text(encoding="utf-8")
    q2pro_menu = (REPO_ROOT / "src" / "client" / "ui" / "q2pro.menu").read_text(encoding="utf-8")
    rml_cpp = _read_rmlui_cpp()

    # 1. Shared material registry, companion discovery, ORM packing, heuristics, tangents, BRDF, IBL, probes
    for sym in (
        "R_Material_DiscoverCompanions",
        "R_Material_ParseMatBuffer",
        "R_Material_BuildNormalHeightRgba",
        "R_Material_PackOrmRgba",
        "R_Material_SynthesizeHeuristicRgba",
        "R_Tangent_ComputeBspVertex",
        "R_Tangent_ComputeMesh",
        "R_Tangent_PackSnorm10_10_10_2",
        "R_PBR_MultiScatterComp",
        "R_PBR_EvalDirectBRDF",
        "R_PBR_ToksvigRoughness",
        "R_PBR_MultiBounceAO",
        "R_PBR_SpecularAO",
        "R_IBL_GenerateBrdfLut",
        "R_IBL_GenerateEnvFromSkybox",
        "R_Probes_BuildFromBsp",
        "R_Probes_BoxParallaxDir",
    ):
        assert sym in mat_h
        assert sym in mat_c

    # 2. BSPX DELUXEMAP/LIGHTINGDIR and extended .script PBR directives
    assert '"DELUXEMAP"' in bsp_c and '"LIGHTINGDIR"' in bsp_c
    assert '"DELUXEMAP"' in q1_bsp_c and '"LIGHTINGDIR"' in q1_bsp_c
    assert '"roughness"' in kmq2_script_c and '"metallic"' in kmq2_script_c

    # 3. OpenGL & Vulkan parity + zero-VRAM rollback on r_pbr 0
    assert "GL_PBR_ReleaseAllResources" in gl_pbr
    assert "GLSEXT_PBR_MATERIAL" in gl_shader
    assert "pbr_eval_direct_spec" in gl_shader and "pbr_eval_probes" in gl_shader
    assert "pbr_parallax_uv" in gl_shader and "pbr_multi_bounce_ao" in gl_shader
    assert "VK_PBR_BeginFrame" in vk_pbr_h and "VK_PBR_BeginFrame" in vk_pbr_c
    assert "VK_UI_ReleaseAllPbrMaterials" in vk_ui_c
    assert "VK_UI_EnsureImagePbr" in vk_ui_c
    assert "VK_Shadow_SetPbrParams" in vk_shadow_c
    assert "R_Material_IsActive()" in vk_world_c
    assert "VK_WORLD_PBR_ENABLED" in vk_world_frag
    assert "pbr_eval_direct_spec" in vk_world_frag and "pbr_eval_probes" in vk_world_frag
    assert "pbr_parallax_uv" in vk_world_frag and "pbr_multi_bounce_ao" in vk_world_frag
    assert "VK_ENTITY_PBR_ENABLED" in vk_ent_frag
    assert "pbr_eval_direct_spec" in vk_ent_frag and "pbr_eval_probes" in vk_ent_frag

    # 4. Diagnostics, gfxinfo, and FNTECH2_PERF_JSON telemetry
    assert "R_Material_PrintInfo()" in gl_main
    assert "R_Material_PrintInfo()" in vk_main
    assert "R_Material_FormatTelemetryJson" in gl_prof
    assert "R_Material_FormatTelemetryJson" in vk_debug

    # 5. Presets and Classic/RmlUi menus expose REND-10 controls
    assert '"r_pbr"' in presets_c
    assert '"r_parallax"' in presets_c
    for cvar_name in ("r_pbr", "r_parallax", "r_pbr_ibl_strength", "r_pbr_spec_aa"):
        assert cvar_name in q2pro_menu
        assert f'"{cvar_name}"' in rml_cpp


def test_rend14_to_20_and_perf13_parity_contracts():
    gl_h = (REPO_ROOT / "src" / "refresh" / "gl.h").read_text(encoding="utf-8")
    gl_main = (REPO_ROOT / "src" / "refresh" / "main.c").read_text(encoding="utf-8")
    gl_shader = (REPO_ROOT / "src" / "refresh" / "shader.c").read_text(encoding="utf-8")
    gl_shadow = (REPO_ROOT / "src" / "refresh" / "shadow.c").read_text(encoding="utf-8")
    gl_models = (REPO_ROOT / "src" / "refresh" / "models.c").read_text(encoding="utf-8")
    gl_prof = (REPO_ROOT / "src" / "refresh" / "profile.c").read_text(encoding="utf-8")
    vk_main = (REPO_ROOT / "src" / "rend_vk" / "vk_main.c").read_text(encoding="utf-8")
    vk_shadow = (REPO_ROOT / "src" / "rend_vk" / "vk_shadow.c").read_text(encoding="utf-8")
    vk_post = (REPO_ROOT / "src" / "rend_vk" / "vk_postprocess.c").read_text(encoding="utf-8")
    vk_post_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_postprocess.frag").read_text(encoding="utf-8")
    vk_world_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_world_shadow.frag").read_text(encoding="utf-8")
    vk_ent = (REPO_ROOT / "src" / "rend_vk" / "vk_entity.c").read_text(encoding="utf-8")
    vk_debug = (REPO_ROOT / "src" / "rend_vk" / "vk_debug.c").read_text(encoding="utf-8")
    presets_c = (REPO_ROOT / "src" / "client" / "presets.c").read_text(encoding="utf-8")
    q2pro_menu = (REPO_ROOT / "src" / "client" / "ui" / "q2pro.menu").read_text(encoding="utf-8")
    rml_cpp = _read_rmlui_cpp()

    # OpenGL 16-TMU cap strictly preserved via non-overlapping aliases
    assert "TMU_LIGHT_COOKIES = TMU_VOLUMETRIC_2D" in gl_h
    assert "TMU_BRDF_LUT" in gl_h and "= TMU_EXPOSURE" in gl_h

    # REND-14 SSR + Contact Shadows + REND-19 CAS/TAA parity across GL and VK
    assert "postfx_eval_ssr" in gl_shader and "eval_ssr" in vk_post_frag
    assert "postfx_eval_taa" in gl_shader and "eval_taa" in vk_post_frag
    assert "R_TAA_SetActiveJitter(0.0f, 0.0f)" in gl_main
    assert "R_TAA_SetActiveJitter(0.0f, 0.0f)" in vk_main
    assert "VK_PostProcess_RecordTemporalHistoryCopy" in vk_post

    # REND-15 Cookies/IES + Coronas + Multi-Bounce GI
    assert "eval_light_cookie" in gl_shader and "eval_light_cookie" in vk_world_frag
    assert "GL_DrawCoronas" in (REPO_ROOT / "src" / "refresh" / "tess.c").read_text(encoding="utf-8")
    assert "VK_Entity_AddCoronas" in vk_ent

    # REND-17 Portals + REND-20 Subdivision & glTF 2.0
    assert "R_Portals_BuildSubview" in gl_main
    assert "R_Portals_BuildSubview" in (REPO_ROOT / "src" / "rend_vk" / "vk_world.c").read_text(encoding="utf-8")
    assert "MOD_LoadGLTF" in gl_models and "MOD_ApplyLoadTimeSubdivision" in gl_models
    assert "VK_Entity_LoadGLTF" in vk_ent and "VK_Entity_SubdivideMd2Mesh" in vk_ent

    # PERF-13 Mip streaming, AssetResidency, and copy-free dual-cube shadows
    assert "IMG_TickMipStreaming" in gl_main and "VK_UI_TickMipStreaming" in vk_main
    assert "GL_Shadow_AcquireDualDynLayer" in gl_shadow
    assert "VK_Shadow_AcquireDualDynLayerPlus1" in vk_shadow
    assert '"ssr":%s,"taa":%s,"residency":%s,"portals":%s' in gl_prof.replace('\\"', '"')
    assert '"ssr":%s,"taa":%s,"residency":%s,"portals":%s' in vk_debug.replace('\\"', '"')

    # Presets + Classic & Modern RmlUi settings expose new toggles
    for cvar in (
        "r_ssr", "r_contact_shadows", "r_light_cookies", "r_light_ies",
        "r_coronas", "r_pbr_sss", "r_pbr_clearcoat", "r_weather_wetness",
        "r_portals", "r_shadow_vogel_pcf", "r_smoke_lighting",
        "r_reactive_decals", "r_hdr_scotopic", "r_taa",
        "r_model_subdivision", "r_mipStreaming",
    ):
        assert f'"{cvar}"' in presets_c
        assert cvar in q2pro_menu
        assert f'"{cvar}"' in rml_cpp


def test_shared_skybox_faces_are_reuploaded_on_map_return():
    images = (REPO_ROOT / "src/refresh/images.c").read_text(encoding="utf-8")
    texture = (REPO_ROOT / "src/refresh/texture.c").read_text(encoding="utf-8")
    upload = texture.split("static bool GL_UploadSkyboxSide(", 1)[1].split("return true;", 1)[0]
    assert "GL_ForceCubemap(TEXNUM_CUBEMAP_DEFAULT)" in upload
    lookup = images.split("image = lookup_image(name, type, hash, baselen);", 1)[1]
    lookup = lookup.split("R_LoadPerf_RecordLruHit(false)", 1)[0]
    assert "IF_CUBEMAP | IF_TURBULENT" in lookup and "!image->texnum" in lookup
    assert lookup.index("List_Remove(&image->entry)") < lookup.index("return image;")


def test_liquid_include_affects_only_liquid_shader_provenance():
    gen = _load_gen_vk_shaders()
    variants = [entry for _, group in gen.SHADER_GROUPS for entry in group
                if entry[0] == "vk_world_shadow.frag"]
    original = gen.canonical_source_bytes
    baseline = [gen.module_provenance(entry) for entry in variants]
    gen.canonical_source_bytes = lambda name: (
        original(name) + (b"\n// edited" if name.endswith("liquid_surface.glsl") else b"")
    )
    changed = [entry[1] for entry, before in zip(variants, baseline)
               if gen.module_provenance(entry) != before]
    assert changed
    assert changed == [entry[1] for entry in variants if entry[1].startswith("vk_world_liquid_")]


def test_liquid_medium_and_ripple_shader_provenance():
    gen = _load_gen_vk_shaders()
    variants = [entry for _, group in gen.SHADER_GROUPS for entry in group
                if entry[0] in ("vk_world_shadow.frag", "vk_world.vert", "vk_liquid_caustics.frag")]
    original = gen.canonical_source_bytes
    baseline = [gen.module_provenance(entry) for entry in variants]
    for include in ("liquid_medium.glsl", "liquid_ripples.glsl"):
        gen.canonical_source_bytes = lambda name: (
            original(name) + (b"\\n// edited" if name.endswith(include) else b"")
        )
        changed = [entry[1] for entry, before in zip(variants, baseline)
                   if gen.module_provenance(entry) != before]
        assert changed
        if include == "liquid_medium.glsl":
            assert changed == [v[1] for v in variants if v[0] == "vk_liquid_caustics.frag"]
        else:
            assert changed == [v[1] for v in variants if v[0] == "vk_world.vert"
                               or v[1].startswith("vk_world_liquid_")]


def test_enhanced_liquids_q2rex_port_and_parity_contracts():
    liq_h = (REPO_ROOT / "inc" / "renderer" / "liquids.h").read_text(encoding="utf-8")
    liq_c = (REPO_ROOT / "src" / "renderer" / "liquids.c").read_text(encoding="utf-8")
    surface = (REPO_ROOT / "src" / "renderer" / "liquid_surface.glsl").read_text(encoding="utf-8")
    gl_surf = (REPO_ROOT / "src" / "refresh" / "surf.c").read_text(encoding="utf-8")
    gl_main = (REPO_ROOT / "src" / "refresh" / "main.c").read_text(encoding="utf-8")
    gl_tess = (REPO_ROOT / "src" / "refresh" / "tess.c").read_text(encoding="utf-8")
    gl_shader = (REPO_ROOT / "src" / "refresh" / "shader.c").read_text(encoding="utf-8")
    vk_main = (REPO_ROOT / "src" / "rend_vk" / "vk_main.c").read_text(encoding="utf-8")
    vk_world = (REPO_ROOT / "src" / "rend_vk" / "vk_world.c").read_text(encoding="utf-8")
    vk_shadow = (REPO_ROOT / "src" / "rend_vk" / "vk_shadow.c").read_text(encoding="utf-8")
    vk_world_vert = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_world.vert").read_text(encoding="utf-8")
    vk_world_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_world_shadow.frag").read_text(encoding="utf-8")
    vk_caustics_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_liquid_caustics.frag").read_text(encoding="utf-8")
    vk_haze_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_lava_haze.frag").read_text(encoding="utf-8")
    cl_tent = (REPO_ROOT / "src" / "client" / "tent.c").read_text(encoding="utf-8")
    presets_c = (REPO_ROOT / "src" / "client" / "presets.c").read_text(encoding="utf-8")
    q2pro_menu = (REPO_ROOT / "src" / "client" / "ui" / "q2pro.menu").read_text(encoding="utf-8")
    rml_cpp = _read_rmlui_cpp()
    vk_post_c = (REPO_ROOT / "src" / "rend_vk" / "vk_postprocess.c").read_text(encoding="utf-8")
    vk_post_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_postprocess.frag").read_text(encoding="utf-8")

    # 1. Shared frontend registers single tiered r_liquid_quality + orthogonal toggles + legacy bridges
    for cvar in (
        "r_liquid_quality",
        "r_liquid_lightmaps",
        "r_underwater_strips",
        "r_underwater_magnitude",
        "r_underwater_speed",
        "r_underwater_spread",
        "r_skipUnderWaterFX",
    ):
        assert f'"{cvar}"' in liq_c, f"Missing cvar {cvar} in liquids.c"

    for sym in (
        "R_Liquids_BuildQualityConfig",
        "R_Liquids_MapSupportsLightmaps",
        "R_Liquids_FaceAllowsLightmap",
        "R_Liquids_ClassifySurface",
        "R_Liquids_PackUniforms",
        "R_Liquids_BuildProceduralAtlas",
        "R_Liquids_RippleSim_Step",
        "R_Liquids_UpdateCameraRipples",
        "R_Liquids_SubdividePoly",
        "R_Liquids_GetUnderwaterWarp",
    ):
        assert sym in liq_h and sym in liq_c

    # 2. OpenGL & Vulkan 1:1 parity: 4-octave wave normals, 2D ripple grid, 5-mip refraction,
    #    hybrid SSR/IBL/planar reflections, deferred Ultra caustics, and zero milky hacks.
    assert "R_Liquids_MapSupportsLightmaps" in gl_surf
    assert "R_Liquids_FaceAllowsLightmap" in vk_world
    assert "R_Liquids_SubdividePoly" in gl_surf and "R_Liquids_SubdividePoly" in vk_world
    assert "eval_liquid_wave_height" in gl_shader and "eval_liquid_wave_height" in vk_world_vert
    assert "R_Liquids_GetUnderwaterWarp" in gl_main and "R_Liquids_GetUnderwaterWarp" in gl_shader
    assert "R_Liquids_GetUnderwaterWarp" in vk_post_c and "post_controls.uw_warp" in vk_post_frag
    assert "R_Liquids_PackUniforms" in gl_main and "R_Liquids_PackUniforms" in vk_world
    scene = (REPO_ROOT / "src/renderer/liquid_scene.c").read_text(encoding="utf-8")
    assert "R_Liquids_PrepareScene" in gl_main and "R_Liquids_PrepareScene" in vk_main
    assert "R_Liquids_UpdateCameraRipples" in scene and "R_Liquids_UpdateRippleSim" in scene
    assert "R_Liquids_IsWaterfall" in gl_tess and "R_Liquids_IsWaterfall" in vk_world
    gl_surf = (REPO_ROOT / "src/refresh/surf.c").read_text(encoding="utf-8")
    assert "R_Liquids_SubdivideFall" in gl_surf and "R_Liquids_SubdivideFall" in vk_world
    assert "R_Liquids_UseFlatFall" in gl_tess and "R_Liquids_UseFlatFall" in vk_world
    for shader in (gl_shader, vk_world_vert, vk_world_frag):
        assert "sheet_bounds[8]" in shader and "sheet_flux[64]" in shader
    assert "liq_sheet(world_pos" in gl_shader and "liq_sheet(world_pos" in vk_world_vert
    assert "liq_sheet(pos)" in surface
    assert "R_Liquids_ApplyBodies" in scene and "R_Liquids_WaterVelocity" in scene
    assert 'GLS_CAUSTICS_ENABLE | GLS_REFLECT_ENABLE | GLS_WARP_ENABLE))\n      qglBindAttribLocation(program, VERT_ATTR_NORMAL, "a_norm")' in gl_shader
    assert "liq_fall_normal" in gl_shader and "liq_fall_normal" in vk_world_frag
    assert "gl_liquid_medium_size" in gl_shader and "liquid_medium.glsl" in vk_caustics_frag
    assert "VK_Shadow_SetLiquidParams" in vk_shadow and "VK_Shadow_SetLiquidParams" in vk_world
    assert "GL_CopySceneDepthForFX" in gl_tess
    assert "VK_LiquidDepthCopy_Record" in vk_main
    assert "SZ_Write(buf, gl_liquid_surface, gl_liquid_surface_size)" in gl_shader
    assert '#include "../../renderer/liquid_surface.glsl"' in vk_world_frag
    for fn in ("liq_eval_wave_octaves", "liq_fall_normal", "liq_lava", "liq_planar", "liq_resolve", "liq_composite"):
        assert fn in gl_shader and fn in vk_world_frag and fn in surface
    assert "liq_eval_ssr" in surface and "liquid_valid_refract_uv" in surface
    assert "LIQ_SCREEN_Y 1.0" in gl_shader and "LIQ_SCREEN_Y -1.0" in vk_world_frag
    assert gl_shader.count("SZ_Write(buf, gl_liquid_ripples, gl_liquid_ripples_size)") == 2
    for shader in (vk_world_vert, vk_world_frag):
        assert "liquid_ripples.glsl" in shader and "pool_grids[4]" in shader
    ripples = (REPO_ROOT / "src/renderer/liquid_ripples.glsl").read_text(encoding="utf-8")
    assert "vec4 liq_ripple(" in ripples and "256.0 / 255.0, r.a" in ripples
    for shader in (gl_shader, vk_world_frag):
        assert "vec3(liq_wave_h, liq_rip.zw)" in shader
    assert "vec3 heights;" in surface and "s.heights.z" in surface
    assert "R_Liquids_Banks()" in gl_main and "R_Liquids_Banks()" in vk_shadow
    assert "13344" in vk_world_vert and "13344" in vk_shadow
    assert "R_Liquids_CameraMedium" in gl_main and "R_Liquids_CameraMedium" in vk_post_c
    assert "uw_inscatter" in gl_shader and "uw_inscatter" in vk_post_frag
    assert "GLSEXT_DEFERRED_CAUSTICS" in gl_shader
    assert "GLSEXT_LAVA_HEAT_HAZE" in gl_shader and "GL_DrawLavaHeatHaze" in gl_tess and "GL_DrawLavaHeatHaze" in gl_main
    assert "VK_WORLD_LIQUID" in vk_world_frag
    assert "pipeline_liquid_alpha" in vk_world and "vk_world_liquid_frag_spv" in vk_world
    assert "pipeline_deferred_caustics" in vk_world and "liquid_atlas_sampler" in vk_caustics_frag
    assert "pipeline_lava_haze" in vk_world and "VK_World_RecordLavaHeatHaze" in vk_main
    assert "liquid_haze_sampler" in vk_haze_frag and "VK_Shadow_SetLavaHeatHazeParams" in vk_shadow
    assert "R_Liquids_BuildLavaHazeMap" in liq_h and "R_Liquids_BuildLavaHazeMap" in liq_c
    assert "diffuse = vec4(desired, 1.0);" in gl_shader
    assert "color = vec4(desired, 1.0);" in vk_world_frag
    # Ensure previous non-physical milky/soapy hacks and double-blending hacks stay removed
    assert "sheen_ceil" not in gl_shader + vk_world_frag + surface
    assert "clamp((desired - scene_base" not in surface
    assert "clamp((desired - scene_base" not in gl_shader
    assert "clamp((desired - scene_base" not in vk_world_frag
    assert "8192u" in vk_world_vert and "4096u" in vk_world_vert

    # 3. Water explosions emit interactive ripples
    assert "TE_ROCKET_EXPLOSION_WATER" in cl_tent
    assert "R_LiquidRipples_Add" in cl_tent

    # 4. Presets, classic menu, and RmlUi expose consolidated r_liquid_quality + r_liquid_lightmaps
    for cvar in ("r_liquid_quality", "r_liquid_lightmaps"):
        assert f'"{cvar}"' in presets_c
        assert cvar in q2pro_menu
        assert f'"{cvar}"' in rml_cpp
    for retired in ("r_caustics", "r_reflectivewater", "r_liquid", "r_liquid_waves", "r_warp_refraction", "r_underwater"):
        assert f'"{retired}"' not in presets_c
        assert f'"{retired}"' not in rml_cpp


def test_fog_heightfog_and_volumetric_replacement_contracts():
    fog_h = (REPO_ROOT / "inc" / "renderer" / "fog_params.h").read_text(encoding="utf-8")
    vol_h = (REPO_ROOT / "inc" / "renderer" / "volumetrics.h").read_text(encoding="utf-8")
    vol_c = (REPO_ROOT / "src" / "renderer" / "volumetrics.c").read_text(encoding="utf-8")
    gl_main = (REPO_ROOT / "src" / "refresh" / "main.c").read_text(encoding="utf-8")
    gl_shader = (REPO_ROOT / "src" / "refresh" / "shader.c").read_text(encoding="utf-8")
    gl_tess = (REPO_ROOT / "src" / "refresh" / "tess.c").read_text(encoding="utf-8")
    gl_vol = (REPO_ROOT / "src" / "refresh" / "volumetrics.c").read_text(encoding="utf-8")
    vk_main = (REPO_ROOT / "src" / "rend_vk" / "vk_main.c").read_text(encoding="utf-8")
    vk_shadow = (REPO_ROOT / "src" / "rend_vk" / "vk_shadow.c").read_text(encoding="utf-8")
    vk_world = (REPO_ROOT / "src" / "rend_vk" / "vk_world.c").read_text(encoding="utf-8")
    vk_entity = (REPO_ROOT / "src" / "rend_vk" / "vk_entity.c").read_text(encoding="utf-8")
    vk_post = (REPO_ROOT / "src" / "rend_vk" / "vk_postprocess.c").read_text(encoding="utf-8")
    vk_vol_comp = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_vol_composite.frag").read_text(encoding="utf-8")
    vk_world_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_world_shadow.frag").read_text(encoding="utf-8")
    vk_ent_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_entity.frag").read_text(encoding="utf-8")
    vk_lava_haze = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_lava_haze.frag").read_text(encoding="utf-8")
    q1_bsp = (REPO_ROOT / "src" / "q1" / "q1_bsp.c").read_text(encoding="utf-8")
    q1_cl_main = (REPO_ROOT / "src" / "q1" / "q1_cl_main.c").read_text(encoding="utf-8")
    q1_cl_parse = (REPO_ROOT / "src" / "q1" / "q1_cl_parse.c").read_text(encoding="utf-8")
    game3_proxy = (REPO_ROOT / "src" / "server" / "game3_proxy" / "game3_proxy.c").read_text(encoding="utf-8")
    q2pro_menu = (REPO_ROOT / "src" / "client" / "ui" / "q2pro.menu").read_text(encoding="utf-8")
    rml_cpp = _read_rmlui_cpp()
    cvars_md = (REPO_ROOT / "docs" / "CVARS.md").read_text(encoding="utf-8")

    # 1. Shared overflow-free, pipeline-linearized fog math & Q1RE worldspawn metadata.
    for sym in ("R_Fog_SrgbToLinear", "R_Fog_ColorToPipeline", "R_Fog_NormalizeRgb", "R_Fog_EvalHeightFog"):
        assert sym in fog_h
    assert "R_Fog_ColorToPipeline" in gl_shader
    assert "R_Fog_ColorToPipeline" in vk_shadow
    assert "R_Fog_ColorToPipeline" in vol_c

    # 2. Height-fog single-start.w fraction (no double subtraction) & exp clamp in GL & VK.
    assert "float hf_span = u_heightfog_end.w - u_heightfog_start.w;" in gl_shader
    assert "clamp(-hf_k * min(eye, pos), -80.0, 40.0)" in gl_shader
    assert "float hf_span = shadow_heightfog_end.w - shadow_heightfog_start.w;" in vk_world_frag
    assert "float hf_span = shadow_heightfog_end.w - shadow_heightfog_start.w;" in vk_ent_frag
    assert "clamp(-hf_k * min(eye, pos), -80.0, 40.0)" in vk_world_frag
    assert "clamp(-hf_k * min(eye, pos), -80.0, 40.0)" in vk_ent_frag

    # 3. Q1RE full global + height fog + _fog/_skyfog support.
    assert '"_fog"' in q1_bsp
    assert '"_skyfog"' in q1_bsp
    assert '"heightfog_density"' in q1_bsp
    assert "Q1_CL_SetHeightFog" in q1_cl_main
    assert "Q1_CL_EvalHeightFog" in q1_cl_main
    assert "Q1_HeightFog_f" in q1_cl_main
    assert "ws->has_heightfog" in q1_cl_parse

    # 4. game3_proxy heightfog wire sync & sky_factor byte scaling.
    assert "FOG_BIT_HEIGHTFOG_FALLOFF" in game3_proxy
    assert "FOG_BIT_HEIGHTFOG_DENSITY" in game3_proxy
    assert "Q_clip_uint8(ps->fog.sky_factor * 255)" in game3_proxy

    # 5. Pre-transparent opaque volumetric composite & optional fog replacement across GL & VK.
    assert "R_Volumetrics_ReplacesMapFog" in vol_h and "R_Volumetrics_ReplacesMapFog" in vol_c
    assert "R_Volumetrics_SetFrameContext" in vol_h and "R_Volumetrics_SetFrameContext" in vol_c
    assert '"r_volumetric_fog_replace"' in vol_c
    assert "GLSEXT_VOLUMETRIC_OPAQUE" in gl_shader and "GLSEXT_VOLUMETRIC_OPAQUE" in gl_tess
    assert "GL_Volumetrics_CompositeOpaque" in gl_main and "GL_Volumetrics_CompositeOpaque" in gl_tess
    assert "VK_World_RecordVolComposite" in vk_world and "VK_World_RecordVolComposite" in vk_main
    assert "VK_PostProcess_SetVolOpaqueComposited" in vk_post and "VK_PostProcess_SetVolOpaqueComposited" in vk_main
    assert "VK_Entity_RecordOpaqueOnly" in vk_entity and "VK_Entity_RecordAlphaBack" in vk_entity
    assert "vol_froxel_sampler" in vk_vol_comp
    assert "VK_FOG_SKY_BRUSH" in vk_shadow and "VK_FOG_SKY_BRUSH" in vk_world_frag
    assert "shadow_fog_color_density" in vk_lava_haze
    assert "r_volumetric_fog_replace" in q2pro_menu
    assert '"r_volumetric_fog_replace"' in rml_cpp
    assert "`r_volumetric_fog_replace`" in cvars_md


def test_camera_motion_blur_depth_reprojection_and_parity_contracts():
    mb_h = (REPO_ROOT / "inc" / "renderer" / "motion_blur.h").read_text(encoding="utf-8")
    mb_c = (REPO_ROOT / "src" / "renderer" / "motion_blur.c").read_text(encoding="utf-8")
    rend_c = (REPO_ROOT / "src" / "renderer" / "renderer.c").read_text(encoding="utf-8")
    gl_h = (REPO_ROOT / "src" / "refresh" / "gl.h").read_text(encoding="utf-8")
    gl_main = (REPO_ROOT / "src" / "refresh" / "main.c").read_text(encoding="utf-8")
    gl_shader = (REPO_ROOT / "src" / "refresh" / "shader.c").read_text(encoding="utf-8")
    vk_main = (REPO_ROOT / "src" / "rend_vk" / "vk_main.c").read_text(encoding="utf-8")
    vk_post_h = (REPO_ROOT / "src" / "rend_vk" / "vk_postprocess.h").read_text(encoding="utf-8")
    vk_post_c = (REPO_ROOT / "src" / "rend_vk" / "vk_postprocess.c").read_text(encoding="utf-8")
    vk_post_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_postprocess.frag").read_text(encoding="utf-8")
    presets_h = (REPO_ROOT / "inc" / "client" / "presets.h").read_text(encoding="utf-8")
    presets_c = (REPO_ROOT / "src" / "client" / "presets.c").read_text(encoding="utf-8")
    q2pro_menu = (REPO_ROOT / "src" / "client" / "ui" / "q2pro.menu").read_text(encoding="utf-8")
    rml_cpp = _read_rmlui_cpp()
    cvars_md = (REPO_ROOT / "docs" / "CVARS.md").read_text(encoding="utf-8")
    visuals_md = (REPO_ROOT / "docs" / "VISUALS.md").read_text(encoding="utf-8")

    # 1. Shared frontend owns cvars, quality tiers, and VP reprojection evaluation
    for cvar in ("r_motionBlur", "r_motionBlurStrength", "r_motionBlurMax"):
        assert f'"{cvar}"' in mb_c
    for sym in (
        "R_MotionBlur_RegisterCvars",
        "R_MotionBlur_SampleCountForQuality",
        "R_MotionBlur_ResolveConfig",
        "R_MotionBlur_GetConfig",
        "R_MotionBlur_IsRequested",
        "R_MotionBlur_EvaluateFrame",
    ):
        assert sym in mb_h and sym in mb_c
    assert "R_MotionBlur_RegisterCvars();" in rend_c

    # 2. OpenGL parity: depth-reprojected blur, viewmodel exclusion, IGN jitter, MSAA depth resolve
    assert "vec4_t      motion_blur;" in gl_h
    assert "R_MotionBlur_EvaluateFrame" in gl_main
    assert "R_MotionBlur_IsRequested()" in gl_main
    assert "vec4 u_motion_blur;" in gl_shader
    assert "postfx_eval_motion_blur" in gl_shader
    assert "if (raw_c <= 0.305) return cur_rgb;" in gl_shader
    assert "if (sraw <= 0.305) continue;" in gl_shader

    # 3. Vulkan parity: depth-reprojected blur, descriptor invalidation, MSAA depth resolve, Y-down flip
    assert "VK_PostProcess_UsesMotionBlur" in vk_post_h
    assert "VK_PostProcess_UsesMotionBlur()" in vk_main
    assert "R_MotionBlur_EvaluateFrame" in vk_post_c
    assert "descriptor_motion_blur_active" in vk_post_c
    assert "-mb_out.fallback_vel[1]" in vk_post_c
    assert "vec4 motion_blur;" in vk_post_frag
    assert "eval_motion_blur" in vk_post_frag
    assert "if (raw_c <= 0.305)" in vk_post_frag
    assert "if (sraw <= 0.305)" in vk_post_frag
    # Motion blur must evaluate before TAA/SSR/SSAO/volumetrics so scene taps never drop AO/volumetrics
    assert vk_post_frag.index("eval_motion_blur(tc, raw_c.rgb, frag_local)") < vk_post_frag.index("eval_ssao(tc")

    # 4. Menus, dependency gating, presets, and documentation
    assert "SETTINGS_DEP_MOTION_BLUR" in presets_h
    assert "SETTINGS_DEP_MOTION_BLUR" in presets_c
    for cvar in ("r_motionBlur", "r_motionBlurStrength", "r_motionBlurMax"):
        assert cvar in q2pro_menu
        assert f'"{cvar}"' in rml_cpp
        assert cvar in cvars_md
        assert cvar in visuals_md
    assert 'values "camera motion blur" r_motionBlur "off" "low" "medium" "high"' in q2pro_menu
    assert "SETTINGS_DEP_MOTION_BLUR" in rml_cpp




def test_rend_perf_polish_parity_and_safety_contracts():
    gl_h = (REPO_ROOT / "src" / "refresh" / "gl.h").read_text(encoding="utf-8")
    gl_shader = (REPO_ROOT / "src" / "refresh" / "shader.c").read_text(encoding="utf-8")
    vk_world = (REPO_ROOT / "src" / "rend_vk" / "vk_world.c").read_text(encoding="utf-8")
    vk_entity = (REPO_ROOT / "src" / "rend_vk" / "vk_entity.c").read_text(encoding="utf-8")
    vk_shadow = (REPO_ROOT / "src" / "rend_vk" / "vk_shadow.c").read_text(encoding="utf-8")
    snd_main = (REPO_ROOT / "src" / "client" / "sound" / "main.c").read_text(encoding="utf-8")

    # GLS_SHADER_MASK must include GLS_BLEND_MASK so translucent 3D passes never
    # trigger opaque-only SSR alpha writes or lose depth-fade/volumetric-fog blend paths.
    mask_start = gl_h.index("#define GLS_SHADER_MASK")
    mask_end = gl_h.index("#define GLS_UNIFORM_MASK", mask_start)
    assert "GLS_BLEND_MASK" in gl_h[mask_start:mask_end]
    assert "Canonicalize GLS_BLEND_MASK" in gl_shader

    # Linked portals & cameras (det > 0) vs mirrored reflections (det < 0) use distinct
    # Vulkan cull pipelines matching OpenGL's GL_CW / GL_CCW split.
    assert "pipeline_reflect_opaque_flip" in vk_world
    assert "VK_ENTITY_BLEND_REFLECT_OPAQUE_FLIP" in vk_entity

    # Vulkan cold-startup specialization & lazy lightmap-debug deferral.
    assert "VK_Shadow_ConfiguredFilterSpec" in vk_shadow
    assert "VK_World_EnsureLightmapDebugPipelines" in vk_world

    # Sound asset residency passes (evicted_count, budget_bytes) in parameter order.
    assert "st.evicted_count, (uint64_t)st.budget_bytes" in snd_main


def test_rend22_enhanced_effects_parity_contracts():
    efx_h = (REPO_ROOT / "inc" / "renderer" / "enhanced_fx.h").read_text(encoding="utf-8")
    efx_c = (REPO_ROOT / "src" / "renderer" / "enhanced_fx.c").read_text(encoding="utf-8")
    gl_h = (REPO_ROOT / "src" / "refresh" / "gl.h").read_text(encoding="utf-8")
    gl_efx = (REPO_ROOT / "src" / "refresh" / "enhanced_fx_gl.c").read_text(encoding="utf-8")
    gl_shader = (REPO_ROOT / "src" / "refresh" / "shader.c").read_text(encoding="utf-8")
    gl_main = (REPO_ROOT / "src" / "refresh" / "main.c").read_text(encoding="utf-8")
    gl_profile = (REPO_ROOT / "src" / "refresh" / "profile.c").read_text(encoding="utf-8")
    vk_efx = (REPO_ROOT / "src" / "rend_vk" / "vk_enhanced_fx.c").read_text(encoding="utf-8")
    vk_main = (REPO_ROOT / "src" / "rend_vk" / "vk_main.c").read_text(encoding="utf-8")
    vk_world = (REPO_ROOT / "src" / "rend_vk" / "vk_world.c").read_text(encoding="utf-8")
    vk_debug = (REPO_ROOT / "src" / "rend_vk" / "vk_debug.c").read_text(encoding="utf-8")
    q2pro_menu = (REPO_ROOT / "src" / "client" / "ui" / "q2pro.menu").read_text(encoding="utf-8")
    rml_cpp = _read_rmlui_cpp()
    presets_c = (REPO_ROOT / "src" / "client" / "presets.c").read_text(encoding="utf-8")

    # 1. Unified tiered cvar + orthogonal toggles + Q2REX bridges
    assert "r_effects_quality" in efx_c
    assert "r_effects_gore" in efx_c
    assert "r_effects_gore_lifetime" in efx_c
    assert "r_team_weapon_colors" in efx_c
    assert "r_enhanced_effects" in efx_c
    assert "sizeof(r_gpu_fx_instance_t) == 80" in efx_h
    assert "sizeof(r_gpu_fx_distort_instance_t) == 64" in efx_h
    assert "sizeof(r_blood_decal_vertex_t) == 36" in efx_h

    # 2. OpenGL parity: strict <= 16 TMUs, SSBO + Tier 1 VBO fallback, 0-cost skip, mirror reflection
    tmu_block = gl_h.split("typedef enum {", 1)[1].split("} glTmu_t;", 1)[0]
    tmu_before_max = [
        line.strip() for line in tmu_block.split("MAX_TMUS,", 1)[0].splitlines()
        if line.strip().startswith("TMU_")
    ]
    assert len(tmu_before_max) <= 16, f"OpenGL TMU count exceeded 16: {len(tmu_before_max)}"
    assert "TMU_FX_ATLAS" in tmu_block.split("MAX_TMUS,", 1)[1]
    assert "TMU_BLOOD_NORMAL" in tmu_block.split("MAX_TMUS,", 1)[1]
    assert "write_enhanced_fx_vs" in gl_shader
    assert "write_fx_distortion_fs" in gl_shader
    assert "write_blood_decals_fs" in gl_shader
    assert "GL_DrawBloodDecals();" in gl_main
    assert "GL_DrawFXDistortion();" in gl_main
    assert "GL_DrawEnhancedFX();" in gl_main
    assert "GL_ReleaseEnhancedFXAtlases();" in gl_efx
    assert "R_EnhancedFX_FormatTelemetryJson" in gl_profile

    # 3. Vulkan parity: embedded SPIR-V header, premultiplied MRT without independentBlend, 0-cost skip
    assert '#include "vk_enhanced_fx_spv.h"' in vk_efx
    assert "VK_EnhancedFX_PrepareFrame" in vk_main
    assert "VK_EnhancedFX_RecordBloodDecals" in vk_main
    assert "VK_EnhancedFX_RecordDistortion" in vk_main
    assert "VK_EnhancedFX_RecordFX" in vk_main
    assert "VK_EnhancedFX_RecordReflection" in vk_main
    assert "VK_EnhancedFX_GetImpactDecalAtlasSet" in vk_world
    assert "R_EnhancedFX_FormatTelemetryJson" in vk_debug

    # 4. Menus and all 14 experience presets
    assert "begin effects_enhanced" in q2pro_menu
    assert 'values "effects quality" r_effects_quality' in q2pro_menu
    assert '"r_effects_quality"' in rml_cpp
    assert presets_c.count('"r_effects_quality"') == 14

    # 5. Gore & impact decal parity audit regressions
    gl_tess = (REPO_ROOT / "src" / "refresh" / "tess.c").read_text(encoding="utf-8")
    vk_efx_vs = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_enhanced_fx.vert").read_text(encoding="utf-8")
    vk_dist_vs = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_fx_distortion.vert").read_text(encoding="utf-8")
    # PBR wet-blood decals follow r_effects_gore (orthogonal to r_decals) in both GL & VK
    gl_bld_fn = gl_efx.split("void GL_DrawBloodDecals(void)", 1)[1].split("const r_blood_decal_vertex_t", 1)[0]
    vk_bld_fn = vk_efx.split("bool VK_EnhancedFX_HasBloodDecals(void)", 1)[1].split("}", 1)[0]
    assert "R_Decals_Enabled()" not in gl_bld_fn
    assert "R_Decals_Enabled()" not in vk_bld_fn
    # Vulkan dlights/sun/GI/shadows on persistent blood decals must not depend on batch->has_lit_fx
    assert "batch->has_lit_fx" not in vk_efx
    # Impact hot-ember glow overlay shifts 4x4 UVs onto tile 12 in both GL and VK, with additive+bloom in VK
    assert "(3.0f - (float)(dp->atlas_tile >> 2u)) * 0.25f" in gl_tess
    assert "(3.0f - (float)(dp->atlas_tile >> 2u)) * 0.25f" in vk_world
    vk_decals_fn = vk_world.split("void VK_World_RecordDecals", 1)[1].split("bool VK_World_GetCurrentView", 1)[0]
    assert "vk_world.pipeline_script_add" in vk_decals_fn
    # Vulkan raytracing defers decals past VK_RT_RecordFrame so RT never overwrites decals/blood
    assert "if (!rt_active)" in vk_main.split("VK_World_RecordOpaque(", 1)[1][:300]
    # SSBO packed metadata read directly as uint (zero floatBitsToUint denormal hazard)
    assert "uint meta_bits;" in gl_shader
    assert "uint meta_bits;" in vk_efx_vs and "uint meta_bits;" in vk_dist_vs
    # Uniform-control-flow UV derivatives (no dotted quad-border LOD corruption) & atlas maxLod clamp
    vk_efx_fs = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_enhanced_fx.frag").read_text(encoding="utf-8")
    vk_bld_fs = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_blood_decals.frag").read_text(encoding="utf-8")
    gl_tex = (REPO_ROOT / "src" / "refresh" / "texture.c").read_text(encoding="utf-8")
    assert "vec2 luv_dx = dFdx(luv);" in vk_efx_fs and "vec2 luv_dx = dFdx(luv);" in gl_shader
    assert "vec2 uv_dx = dFdx(v_uv_local.xy);" in vk_bld_fs and "vec2 uv_dx = dFdx(v_uv_local.xy);" in gl_shader
    assert ".maxLod = 3.0f" in vk_efx and "GL_TEXTURE_MAX_LEVEL, 3" in gl_tex

    # 6. Round 2 Gore Rewrite parity: retained 36B indexed blood passes, shader optimizations & modular CL_Gore
    vk_bld_vs = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_blood_decals.vert").read_text(encoding="utf-8")
    assert "qglDrawElements(GL_TRIANGLES," in gl_efx and "vkCmdDrawIndexed(" in vk_efx
    assert "blood_vert_revision" in gl_efx and "blood_vert_revision" in vk_efx
    assert "gl_efx_bind_blood_attribs" in gl_efx and "VK_FORMAT_R16G16B16A16_UNORM" in vk_efx
    # GPU-side spawn_time/lifetime/wet_boost unpack in both GL and VK vertex shaders
    assert "a_efx_1.w * 65535.0 + 0.5" in gl_shader and "a_efx_1.w * 65535.0 + 0.5" in vk_bld_vs
    # Beer-Lambert optical absorption, zero-sqrt probe falloff, dry IBL skip, mist shadowmap skip
    assert "vec3 T_lin = exp(-sigma * opt);" in gl_shader
    assert "vec3 T_lin = exp(-sigma * opt);" in vk_bld_fs
    assert "wet > 0.05 && imask > 0.02" in gl_shader and "wet > 0.05 && imask > 0.02" in vk_bld_fs
    assert "1.0 - d2 / rmax2" in gl_shader and "1.0 - d2 / rmax2" in vk_bld_fs
    assert "true, !is_mist," in gl_shader and "true, !is_mist," in vk_efx_fs
    # Silky confetti-free mist dissipation, zero mist specular, capped meniscus Fresnel, corpse gib latch
    assert "bool wmist = is_wet && tile0 <= 3u;" in gl_shader and "bool wmist = is_wet && tile0 <= 3u;" in vk_efx_fs
    assert "is_mist ? 0.0 :" in gl_shader and "is_mist ? 0.0 :" in vk_efx_fs
    assert "min(F0 + (1.0 - F0) * (ff2 * ff2 * ff1), mix(0.10, 0.24, edge_meniscus))" in gl_shader
    assert "min(F0 + (1.0 - F0) * (ff2 * ff2 * ff1), mix(0.10, 0.24, edge_meniscus))" in vk_bld_fs
    client_h = (REPO_ROOT / "src" / "client" / "client.h").read_text(encoding="utf-8")
    entities_c = (REPO_ROOT / "src" / "client" / "entities.c").read_text(encoding="utf-8")
    gore_c = (REPO_ROOT / "src" / "client" / "gore.c").read_text(encoding="utf-8")
    assert "gore_gib_noted" in client_h and "gore_gib_noted" in entities_c
    assert "gore_gib_latch_t" in gore_c and "gore_gib_burst_t" in gore_c


def test_rend22_all_games_effects_coverage():
    """Verify design-intent enhanced effects coverage across all 22 id Tech 2 profiles."""
    efx_c = (REPO_ROOT / "src" / "client" / "enhanced_effects.c").read_text(encoding="utf-8")
    gore_c = (REPO_ROOT / "src" / "client" / "gore.c").read_text(encoding="utf-8")
    blood_c = (REPO_ROOT / "src" / "renderer" / "blood_decals.c").read_text(encoding="utf-8")
    effects_c = (REPO_ROOT / "src" / "client" / "effects.c").read_text(encoding="utf-8")
    tent_c = (REPO_ROOT / "src" / "client" / "tent.c").read_text(encoding="utf-8")
    entities_c = (REPO_ROOT / "src" / "client" / "entities.c").read_text(encoding="utf-8")
    kmq2_proxy = (REPO_ROOT / "src" / "server" / "kmq2_proxy" / "kmq2_proxy.c").read_text(encoding="utf-8")
    q1_main = (REPO_ROOT / "src" / "q1" / "q1_cl_main.c").read_text(encoding="utf-8")
    q1_parse = (REPO_ROOT / "src" / "q1" / "q1_cl_parse.c").read_text(encoding="utf-8")
    qw_cl = (REPO_ROOT / "src" / "q1" / "qw_cl.c").read_text(encoding="utf-8")
    h2_fx = (REPO_ROOT / "src" / "q1" / "h2_effects.c").read_text(encoding="utf-8")
    hw_cl = (REPO_ROOT / "src" / "q1" / "hw_cl.c").read_text(encoding="utf-8")
    heretic2_proxy = (REPO_ROOT / "src" / "server" / "heretic2_proxy" / "heretic2_proxy.c").read_text(encoding="utf-8")
    heretic2_cl = (REPO_ROOT / "src" / "client" / "heretic2_client.c").read_text(encoding="utf-8")
    kingpin_cl = (REPO_ROOT / "src" / "client" / "kingpin_client.c").read_text(encoding="utf-8")
    sin_proxy = (REPO_ROOT / "src" / "server" / "sin_proxy" / "sin_proxy.c").read_text(encoding="utf-8")
    dk_weap = (REPO_ROOT / "src" / "daikatana" / "dk_weapons.c").read_text(encoding="utf-8")
    dk_ent = (REPO_ROOT / "src" / "daikatana" / "dk_entities.c").read_text(encoding="utf-8")
    sof_game = (REPO_ROOT / "src" / "sof" / "sof_game.c").read_text(encoding="utf-8")
    anox_rpg = (REPO_ROOT / "src" / "anachronox" / "anox_rpg.c").read_text(encoding="utf-8")
    anox_ent = (REPO_ROOT / "src" / "anachronox" / "anox_entities.c").read_text(encoding="utf-8")
    ufo_ptl = (REPO_ROOT / "src" / "ufoai" / "client" / "battlescape" / "cl_particle.cpp").read_text(encoding="utf-8")
    ufo_rend = (REPO_ROOT / "src" / "ufoai" / "client" / "renderer" / "r_fntech2.cpp").read_text(encoding="utf-8")

    # Core: retained blood engine paint decals independent of gore, modular CL_Gore & zero-gore guards
    assert "R_BloodDecals_HasPaint" in blood_c
    assert "CL_Gore_SpawnImpact" in gore_c and "CL_Gore_SpawnImpact" in efx_c
    assert "CL_Gore_NoteGibEvent" in gore_c and "CL_Gore_NoteGibEvent" in efx_c
    assert "Com_GameIsPaintball2() || Com_GameIsAnachronox()" in efx_c
    assert "CL_EnhancedFX_UpdateEnergyBeam" in efx_c
    assert "KP_TE_BLOOD_POOL" in kingpin_cl and "CL_FX_IMPACT_BLOOD" in kingpin_cl

    # Q2 / Q2RE / KMQ2 / Blendo / D-Day / AQtion / Paintball 2
    assert "CL_FX_MUZZLE_CO2_PUFF" in effects_c
    assert "MZ2_CARRIER_ROCKET_2" in effects_c
    assert "CL_FX_EXPLO_PAINT_GRENADE" in tent_c
    assert "KMQ2_TE_SPLASH_MAGIC_RAIL_RGB" in kmq2_proxy and "KMQ2_TE_SPLASH_MAGIC_RAIL_RGB" in tent_c
    assert "!Com_GameIsBlendo()" in effects_c and "!Com_GameIsBlendo()" in entities_c

    # Quake 1 / Q1RE / QuakeWorld / Hexen II / HexenWorld
    assert "Q1_CL_InstallEnhancedFXHooks" in q1_main
    assert "CL_LiquidSplash_SetPointContentsHook" in q1_main
    assert "H2_TE_STREAM_COLORBEAM" in q1_parse and "SZ_ReadByte(msg)" in q1_parse
    assert "HW_TE_STREAM_COLORBEAM" in hw_cl and "CL_EnhancedFX_SpawnExplosion" in hw_cl
    assert "CL_FX_EXPLO_ACID" in h2_fx and "CL_FX_SPECIAL_MATERIAL_CHUNKS" in h2_fx
    assert "CL_FX_TELEPORT_PLAYER" in qw_cl

    # Commercial Licensees: Heretic II, Kingpin, SiN, Daikatana, SoF, Anachronox
    assert "s->s.effects = (effects_t)0;" in heretic2_proxy
    assert "CL_FX_SPECIAL_ARCANE_RING" in heretic2_cl
    assert "KP_TE_CONCUSSION_EXPLOSION_BIG" in kingpin_cl and "R_Material_NotifyRainActivity" in kingpin_cl
    assert "SIN_TE_SPLASH_MAGIC" in sin_proxy and "SIN_TE_SPLASH_MAGIC" in tent_c
    assert "EF_BFG | EF_ANIM_ALLFAST" in sin_proxy and "EF_BFG | EF_ANIM_ALLFAST" in dk_weap
    assert "DK_IsRoboticMonster" in dk_ent and "DK_TE_SPLASH_MAGIC" in dk_ent
    assert "SOF_TE_SPLASH_MAGIC" in sof_game and "Com_GameIsSoF()" in tent_c
    assert "ANOX_TE_SPLASH_MAGIC" in anox_rpg and "RF_SHELL_RED | RF_SHELL_GREEN | RF_SHELL_BLUE" in anox_ent

    # UFO:AI: fixed trig ops, all 6 style_t modes, sustained lights, and surface flares
    assert "cos(*(float*) cmdData" in ufo_ptl
    assert "tan(*(float*) cmdData" in ufo_ptl
    for sym in ("STYLE_BEAM", "STYLE_LINE", "STYLE_AXIS", "STYLE_ROTATED", "STYLE_CIRCLE",
                "R_UpdateSustainedLights()", "R_DrawFlares()", "R_EnhancedFX_IsEnabled()"):
        assert sym in ufo_rend


def test_own_player_shadowmaps_include_carried_weapon_and_linked_models():
    """First-person own-player shadow casters must include carried weapon & linked models."""
    entities_c = (REPO_ROOT / "src" / "client" / "entities.c").read_text(encoding="utf-8")
    kingpin_c = (REPO_ROOT / "src" / "client" / "kingpin_client.c").read_text(encoding="utf-8")
    gl_shadow = (REPO_ROOT / "src" / "refresh" / "shadow.c").read_text(encoding="utf-8")
    vk_shadow = (REPO_ROOT / "src" / "rend_vk" / "vk_shadow.c").read_text(encoding="utf-8")
    frontend = (REPO_ROOT / "src" / "renderer" / "shadow_frontend.c").read_text(encoding="utf-8")

    # Shared modelindex2 (VWep + custom linked weapon) resolver used by both FP shadow & TP paths
    assert "static qhandle_t CL_ResolveLinkedModel2(" in entities_c
    fp_start = entities_c.index("if (s1->number == cl.frame.clientNum + 1 && !cl.thirdPersonView)")
    fp_end = entities_c.index("goto skip;", fp_start)
    fp_block = entities_c[fp_start:fp_end]
    assert "shadow_ent.model = CL_ResolveLinkedModel2(s1, NULL);" in fp_block
    assert "s1->modelindex2" in fp_block
    assert "s1->modelindex3" in fp_block
    assert "s1->modelindex4" in fp_block
    assert "VectorSet(shadow_ent.scale, s1->scale, s1->scale, s1->scale);" in fp_block
    assert "shadow_ent.hidden_mesh_mask" in fp_block
    assert "RF_VIEWERMODEL | RF_CASTSHADOW" in fp_block

    # Kingpin first-person shadow caster parity for 3-part body + carried weapon
    assert "ent.owner_entity = entnum;" in kingpin_c
    kp_fp = kingpin_c[kingpin_c.index("if (entnum == cl.frame.clientNum + 1 && !cl.thirdPersonView)"):]
    assert "ent.flags |= RF_VIEWERMODEL | RF_CASTSHADOW;" in kp_fp[:400]

    # RF_MIRRORMODEL consistency across GL, Vulkan CPU fallback, and shadow frontend bounds
    assert "ent->flags & RF_MIRRORMODEL" in gl_shadow
    assert "caster->entity.flags & RF_MIRRORMODEL" in vk_shadow
    assert "ent->flags & RF_MIRRORMODEL" in frontend


def test_vulkan_raytracing_hybrid_and_full_contracts():
    """Vulkan Hybrid RT (rt_hybrid) & Full Path Tracing (rt_full) contracts."""
    ml_h = (REPO_ROOT / "inc" / "renderer" / "map_lights.h").read_text(encoding="utf-8")
    ml_c = (REPO_ROOT / "src" / "renderer" / "map_lights.c").read_text(encoding="utf-8")
    gl_main = (REPO_ROOT / "src" / "refresh" / "main.c").read_text(encoding="utf-8")
    vk_main = (REPO_ROOT / "src" / "rend_vk" / "vk_main.c").read_text(encoding="utf-8")
    vk_post = (REPO_ROOT / "src" / "rend_vk" / "vk_postprocess.c").read_text(encoding="utf-8")
    vk_debug = (REPO_ROOT / "src" / "rend_vk" / "vk_debug.c").read_text(encoding="utf-8")
    vk_rt_h = (REPO_ROOT / "src" / "rend_vk" / "vk_rt.h").read_text(encoding="utf-8")
    vk_rt_c = (REPO_ROOT / "src" / "rend_vk" / "vk_rt.c").read_text(encoding="utf-8")
    vk_rt_bvh_h = (REPO_ROOT / "src" / "rend_vk" / "vk_rt_bvh.h").read_text(encoding="utf-8")
    vk_rt_bvh_c = (REPO_ROOT / "src" / "rend_vk" / "vk_rt_bvh.c").read_text(encoding="utf-8")
    vk_rt_spv = (REPO_ROOT / "src" / "rend_vk" / "vk_rt_spv.h").read_text(encoding="utf-8")
    q2pro_menu = (REPO_ROOT / "src" / "client" / "ui" / "q2pro.menu").read_text(encoding="utf-8")
    rml_cpp = _read_rmlui_cpp()

    # 1. Unified lighting modes + OpenGL clean fallback to realtime
    for sym in ("R_LIGHTING_RT_HYBRID", "R_LIGHTING_RT_FULL", "R_LightingMode_IsRaytraced"):
        assert sym in ml_h
    assert '"rt_hybrid"' in ml_c and '"rt_full"' in ml_c
    assert "R_LightingMode_IsRaytraced(" in gl_main
    assert "R_LIGHTING_REALTIME" in gl_main

    # 2. Vulkan 1.2 + dual HW ray_query and Compute SAH BVH backends
    assert "VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME" in vk_main
    assert "VK_KHR_RAY_QUERY_EXTENSION_NAME" in vk_main
    assert "VK_RT_BACKEND_HARDWARE" in vk_rt_h and "VK_RT_BACKEND_COMPUTE" in vk_rt_h
    assert "VK_RT_BvhBuild" in vk_rt_bvh_h and "VK_RT_BvhBuild" in vk_rt_bvh_c
    assert "VK_RT_BvhBuildFast" in vk_rt_bvh_h and "VK_RT_BvhBuildFast" in vk_rt_bvh_c
    assert "vk_rt_destroy_all_gpu" in vk_rt_c
    for sym in (
        "vk_rt_hybrid_hw_comp_spv",
        "vk_rt_hybrid_sw_comp_spv",
        "vk_rt_pathtrace_hw_comp_spv",
        "vk_rt_pathtrace_sw_comp_spv",
        "vk_rt_liquid_refl_hw_comp_spv",
        "vk_rt_liquid_refl_sw_comp_spv",
        "vk_rt_refl_only_hw_comp_spv",
        "vk_rt_refl_only_sw_comp_spv",
        "vk_rt_refl_temporal_comp_spv",
        "vk_rt_refl_atrous_comp_spv",
        "vk_rt_refl_composite_comp_spv",
        "vk_rt_denoise_temporal_comp_spv",
        "vk_rt_denoise_atrous_comp_spv",
        "vk_rt_composite_comp_spv",
    ):
        assert sym in vk_rt_spv
    assert "VK_RT_MODE_REFLECTIONS" in vk_rt_h and "VK_RT_IsReflectionsOnlyActive" in vk_rt_h
    assert "VK_RT_WillReplaceLighting" in vk_rt_h and "VK_RT_IsLightingActive" in vk_rt_h

    # 3. Pipeline integration, SSAO/SSR suppression, telemetry, and UI menus
    assert "VK_RT_PrepareFrame" in vk_main and "VK_RT_RecordFrame" in vk_main
    assert '"r_rt_report"' in vk_main
    assert "VK_RT_IsActive()" in vk_post
    assert '"raytracing":{' in vk_debug.replace('\\"', '"')
    for cvar in (
        "r_rt_backend",
        "r_rt_quality",
        "r_rt_scale",
        "r_rt_bounces",
        "r_rt_reflections",
        "r_rt_gi",
        "r_rt_denoise",
        "r_rt_accumulate",
        "r_rt_liquids",
    ):
        assert cvar in q2pro_menu
        assert f'"{cvar}"' in rml_cpp


def test_optical_blood_decals_and_gore_physics_parity():
    """2-pass Beer-Lambert optical blood decals and gore physics maintain GL/VK parity."""
    prog_key = (REPO_ROOT / "inc" / "renderer" / "program_key.h").read_text(encoding="utf-8")
    gl_shader = (REPO_ROOT / "src" / "refresh" / "shader.c").read_text(encoding="utf-8")
    gl_efx = (REPO_ROOT / "src" / "refresh" / "enhanced_fx_gl.c").read_text(encoding="utf-8")
    vk_efx = (REPO_ROOT / "src" / "rend_vk" / "vk_enhanced_fx.c").read_text(encoding="utf-8")
    vk_bld_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_blood_decals.frag").read_text(encoding="utf-8")
    vk_fx_vert = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_enhanced_fx.vert").read_text(encoding="utf-8")
    bld_c = (REPO_ROOT / "src" / "renderer" / "blood_decals.c").read_text(encoding="utf-8")
    gore_c = (REPO_ROOT / "src" / "client" / "gore.c").read_text(encoding="utf-8")
    efx_c = (REPO_ROOT / "src" / "client" / "enhanced_effects.c").read_text(encoding="utf-8")

    # 1. Exact 2-pass optical Beer-Lambert stain (Pass 1 multiply) + scatter/specular (Pass 2 add)
    assert "GLSEXT_BLOOD_DECALS_STAIN" in prog_key
    assert "GLSEXT_BLOOD_DECALS_STAIN" in gl_shader
    assert "GLSEXT_BLOOD_DECALS_STAIN" in gl_efx
    assert "qglBlendFunc(GL_DST_COLOR, GL_ZERO);" in gl_efx
    assert "qglBlendFunc(GL_ONE, GL_ONE);" in gl_efx
    assert "VK_BLOOD_STAIN_PASS" in vk_bld_frag
    assert "VK_EFX_BLEND_MULTIPLY" in vk_efx
    assert "VK_EFX_BLEND_ADD" in vk_efx
    assert "pipe_blood_stain" in vk_efx
    # Exact linear-light multiply inside legacy sRGB framebuffers across both GL and VK
    srgb_t_expr = "pow(max(T_lin, vec3(0.0)), vec3(1.0 / 2.2))"
    assert srgb_t_expr in vk_bld_frag
    assert srgb_t_expr in gl_shader
    # Exact per-vertex BSP lightmap sampling for floor/wall shadow fidelity
    assert "blood_sample_face_lightmap" in bld_c

    # 2. Wet-blood droplet velocity-stretch aspect cap parity (no 20u red laser needles)
    stretch_cap = "if ((flags & FX_FLAG_WET_BLOOD) != 0u) hlen = min(hlen, hw * 4.2);"
    assert stretch_cap in vk_fx_vert
    assert stretch_cap in gl_shader

    # 3. Unified -800 u/s^2 gravity, impact coalescing, and floor-only chunk settling
    assert "GORE_GRAVITY" in gore_c and "-800.0f" in gore_c
    assert "gore_note_impact_cluster(" in gore_c
    assert "fx_impact_cluster_t" in efx_c
    assert "hit.normal[2] > 0.55f" in efx_c

    # 4. Round 5 dramatic gore physics, multi-angle wet meniscus specular, atlas v10, & optimizations
    vk_fx_frag = (REPO_ROOT / "src" / "rend_vk" / "shaders" / "vk_enhanced_fx.frag").read_text(encoding="utf-8")
    atlas_c = (REPO_ROOT / "src" / "renderer" / "enhanced_fx_atlas.c").read_text(encoding="utf-8")
    assert "gore_spawn_splash_crown(" in gore_c
    assert "wet_rib_grav" in efx_c and "phys_active_count" in efx_c
    assert "vec3 kdir2 = normalize(vec3(-0.42, -0.35, 0.84));" in vk_bld_frag
    assert "vec3 kdir2 = normalize(vec3(-0.42, -0.35, 0.84));" in gl_shader
    assert "vec3 kdir_ov = normalize(vec3(V.x * 0.38, V.y * 0.38, 0.92));" in vk_bld_frag
    assert "vec3 kdir_ov = normalize(vec3(V.x * 0.38, V.y * 0.38, 0.92));" in gl_shader
    assert "float peak_c = max(base_rgb.r, max(base_rgb.g, base_rgb.b));" in vk_fx_frag
    assert "float peak_c = max(base_rgb.r, max(base_rgb.g, base_rgb.b));" in gl_shader
    assert "FX_ATLAS_CACHE_VERSION 10u" in atlas_c
    assert "slot = (slot > 0u) ? (slot - 1u) : (cap - 1u);" in bld_c






