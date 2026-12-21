project('fnTech2', 'c', 'cpp',
  license: 'GPL-2.0-or-later',
  version: run_command(find_program('python3', 'python'), 'version.py', check: true).stdout().strip(),
  meson_version: '>= 1.10.0',
  default_options: [
    meson.version().version_compare('>=1.3.0') ? 'c_std=gnu11,c11' : 'c_std=gnu11',
    'cpp_std=c++17',
    'buildtype=debugoptimized',
  ],
)

common_src = [
  'src/common/aspect.c',
  'src/common/bsp.c',
  'src/common/cmd.c',
  'src/common/cmodel.c',
  'src/common/common.c',
  'src/common/comp_policy.c',
  'src/common/console_privacy.c',
  'src/common/crc.c',
  'src/common/cvar.c',
  'src/common/error.c',
  'src/common/field.c',
  'src/common/fifo.c',
  'src/common/files.c',
  'src/common/fs_index.c',
  'src/common/game_cvar_profile.c',
  'src/common/game_icon.cpp',
  'src/common/game_profile.cpp',
  'src/common/game_profile_engine.c',
  'src/common/game_theme_palette.c',
  'src/common/game_ui_spec.c',
  'src/common/game3_convert.c',
  'src/common/game3_pmove/new.c',
  'src/common/game3_pmove/old.c',
  'src/common/h2_shim_host.c',
  'src/common/heretic2_assets.c',
  'src/common/heretic2_proto.c',
  'src/common/arena.c',
  'src/common/sidecar_pkg.c',
  'src/common/storage.c',
  'src/common/jobs.c',
  'src/common/kmq2_script.c',
  'src/server/save_kmq2.c',
  'src/common/natsort.c',
  'src/common/hash_map.c',
  'src/common/loc.c',
  'src/common/math.c',
  'src/common/mdfour.c',
  'src/common/mem_budget.c',
  'src/common/msg.c',
  'src/common/net/chan.c',
  'src/common/net/net.c',
  'src/common/online.c',
  'src/common/relight.c',
  'src/common/pmove.c',
  'src/common/prompt.c',
  'src/common/q2_expansions.c',
  'src/common/q2proto_shared.c',
  'src/common/sizebuf.c',
  'src/common/steam.c',
  'src/common/utils.c',
  'src/common/zone.c',
  'src/common/features.h',
  'src/common/mapdb.c',
  'src/shared/shared.c',

  'q2proto/src/q2proto_client.c',
  'q2proto/src/q2proto_coords.c',
  'q2proto/src/q2proto_crc.c',
  'q2proto/src/q2proto_error.c',
  'q2proto/src/q2proto_internal_common.c',
  'q2proto/src/q2proto_internal_debug.c',
  'q2proto/src/q2proto_internal_download.c',
  'q2proto/src/q2proto_internal_fmt.c',
  'q2proto/src/q2proto_internal_maybe_zpacket.c',
  'q2proto/src/q2proto_internal_packing.c',
  'q2proto/src/q2proto_multicast.c',
  'q2proto/src/q2proto_proto_kex.c',
  'q2proto/src/q2proto_proto_q2pro_extdemo.c',
  'q2proto/src/q2proto_proto_q2pro.c',
  'q2proto/src/q2proto_proto_q2repro.c',
  'q2proto/src/q2proto_proto_r1q2.c',
  'q2proto/src/q2proto_proto_vanilla.c',
  'q2proto/src/q2proto_protocol.c',
  'q2proto/src/q2proto_server.c',
  'q2proto/src/q2proto_solid.c',
  'q2proto/src/q2proto_sound.c',
  'q2proto/src/q2proto_string.c',

  'src/common/daikatana_assets.c',
  'src/common/dkm.c',
  'src/common/q2proto-glue.c',
  'src/common/q2proto-packing.c',
  'src/common/kingpin_proto.c',
  'src/common/mdx.c',
  'src/common/sin_assets.c',
  'src/common/sin_model.c',
  'src/common/skm.c',
  'src/common/anox_assets.c',
  'src/common/anox_model.c',
  'src/common/sof_assets.c',
  'src/common/sof_ghoul.c',

  'src/q1/q1_wad.c',
  'src/q1/q1_bsp.c',
  'src/q1/q1_model.c',
  'src/q1/q1_net.c',
  'src/q1/q1_online.c',
  'src/q1/q1_progs.c',
  'src/q1/q1_pr_cmds.c',
  'src/q1/q1_world.c',
  'src/q1/q1_sv_move.c',
  'src/q1/q1_sv_phys.c',
  'src/q1/q1_save.c',
  'src/q1/q1_sv_main.c',
  'src/q1/q1_effectinfo.c',
  'src/q1/q1_loc.c',
  'src/q1/h2_strings.c',
  'src/q1/h2_pr_cmds.c',
  'src/q1/qw_common.c',
  'src/q1/qw_pmove.c',
  'src/q1/qw_pr_cmds.c',
  'src/q1/qw_sv.c',
  'src/q1/hw_common.c',
  'src/q1/hw_pmove.c',
  'src/q1/hw_pr_cmds.c',
  'src/q1/hw_sv.c',

  'inc/q1/h2_defs.h',
  'inc/q1/qw_defs.h',
  'inc/q1/hw_defs.h',
  'inc/q1/q1_bsp.h',
  'inc/q1/q1_client.h',
  'inc/q1/q1_defs.h',
  'inc/q1/q1_model.h',
  'inc/q1/q1_net.h',
  'inc/q1/q1_online.h',
  'inc/q1/q1_progs.h',
  'inc/q1/q1_server.h',
  'inc/q1/q1_wad.h',
  'inc/q1/q1_world.h',
  'inc/q1/q1_effectinfo.h',
  'inc/q1/q1_loc.h',
  'inc/q1/q1_csqc.h',
  'inc/q1/q1_slist.h',

  'inc/shared/atomic.h',
  'inc/shared/base85.h',
  'inc/shared/files.h',
  'inc/shared/game.h',
  'inc/shared/game3_shared.h',
  'inc/shared/heretic2_game.h',
  'inc/shared/list.h',
  'inc/shared/m_flash.h',
  'inc/shared/platform.h',
  'inc/shared/shared.h',
  'inc/shared/sin_game.h',

  'inc/common/aspect.h',
  'inc/common/natsort.h',
  'inc/common/async.h',
  'inc/common/bsp.h',
  'inc/common/cmd.h',
  'inc/common/cmodel.h',
  'inc/common/common.h',
  'inc/common/cvar.h',
  'inc/common/error.h',
  'inc/common/field.h',
  'inc/common/fifo.h',
  'inc/common/files.h',
  'inc/common/fs_index.h',
  'inc/common/game_cvar_profile.h',
  'inc/common/game_icon.h',
  'inc/common/game_manager.h',
  'inc/common/game_profile.h',
  'inc/common/game_theme_palette.h',
  'inc/common/game_ui_spec.h',
  'inc/common/gamedll.h',
  'inc/common/h2_quake2_shim.h',
  'inc/common/hash_map.h',
  'inc/common/heretic2_proto.h',
  'inc/common/intreadwrite.h',
  'inc/common/jobs.h',
  'inc/common/loc.h',
  'inc/common/math.h',
  'inc/common/mdfour.h',
  'inc/common/mem_budget.h',
  'inc/common/msg.h',
  'inc/common/online.h',
  'inc/common/online_provider_api.h',
  'inc/common/pmove.h',
  'inc/common/prompt.h',
  'inc/common/protocol.h',
  'inc/common/sizebuf.h',
  'inc/common/steam.h',
  'inc/common/tests.h',
  'inc/common/utils.h',
  'inc/common/zone.h',

  'inc/common/net/chan.h',
  'inc/common/net/net.h',

  'inc/format/bsp.h',
  'inc/format/daikatana.h',
  'inc/format/dkm.h',
  'inc/format/heretic2.h',
  'inc/format/md2.h',
  'inc/format/md3.h',
  'inc/format/pak.h',
  'inc/format/pcx.h',
  'inc/format/sin.h',
  'inc/format/skm.h',
  'inc/format/sof.h',
  'inc/format/sp2.h',
  'inc/format/wal.h',
  'inc/sof/sof_game.h',
  'inc/sof/sof_hud.h',

  'inc/system/hunk.h',
  'inc/system/pthread.h',
  'inc/system/system.h',
]

client_src = [
  'src/client/ascii.c',
  'src/client/anox_hud.c',
  'src/client/cgame.c',
  'src/client/cgame_classic.c',
  'src/client/comp_mp.c',
  'src/client/daikatana_hud.c',
  'src/client/console.c',
  'src/client/demo.c',
  'src/client/demo_q2test.c',
  'src/client/download.c',
  'src/client/effects.c',
  'src/client/enhanced_effects.c',
  'src/client/gore.c',
  'src/client/entities.c',
  'src/client/gamepad.c',
  'src/client/gamepad_motion.c',
  'src/client/heretic2_client.c',
  'src/client/input.c',
  'src/client/input_policy.c',
  'src/client/keys.c',
  'src/client/kingpin_client.c',
  'src/client/kingpin_client.h',
  'src/client/liquid_splash.c',
  'src/client/locs.c',
  'src/client/main.c',
  'src/client/mod_config.c',
  'src/client/mumble_link.c',
  'src/client/newfx.c',
  'src/client/parse.c',
  'src/client/pickup_visibility.c',
  'src/client/precache.c',
  'src/client/predict.c',
  'src/client/presets.c',
  'src/client/refresh.c',
  'src/client/save_ui.c',
  'src/client/screen.c',
  'src/client/sof_hud.c',
  'src/client/vid_policy.c',
  'src/client/sound/acoustics.c',
  'src/client/sound/acoustics.h',
  'src/client/sound/audio_zones.c',
  'src/client/sound/audio_zones.h',
  'src/client/sound/budget.c',
  'src/client/sound/budget.h',
  'src/client/sound/main.c',
  'src/client/sound/mem.c',
  'src/client/sound/midi_synth.c',
  'src/client/sound/midi_synth.h',
  'src/client/sound/qal_hotplug.c',
  'src/client/sound/qal_hotplug.h',
  'src/client/sound/qal.h',
  'src/client/sound/sound.h',
  'src/client/sound/stream_async.c',
  'src/client/sound/stream_async.h',
  'src/client/sound/subtitles.c',
  'src/client/sound/subtitles.h',
  'src/client/tent.c',
  'src/client/view.c',
  'src/client/wheel.c',
  'src/q1/q1_cl_main.c',
  'src/q1/q1_cl_parse.c',
  'src/q1/q1_csqc.c',
  'src/q1/q1_menu.c',
  'src/q1/q1_muzzle.c',
  'src/q1/q1_sbar.c',
  'src/q1/q1_slist.c',
  'src/q1/h2_effects.c',
  'src/q1/h2_sbar.c',
  'src/q1/h2_menu.c',
  'src/q1/qw_cl.c',
  'src/q1/hw_cl.c',
  'src/client/client.h',
  'src/client/cgame_classic.h',
  'src/common/async.c',
  'src/common/gamedll.c',
  'src/server/antilag.c',
  'src/server/commands.c',
  'src/server/entities.c',
  'src/server/game.c',
  'src/server/game3_proxy/game3_proxy.c',
  'src/server/heretic2_proxy/heretic2_pmove.c',
  'src/server/heretic2_proxy/heretic2_proxy.c',
  'src/server/kmq2_proxy/kmq2_pmove.c',
  'src/server/kmq2_proxy/kmq2_proxy.c',
  'src/server/kingpin_proxy/kingpin_pmove.c',
  'src/server/kingpin_proxy/kingpin_proxy.c',
  'src/server/q2test_proxy/q2test_proxy.c',
  'src/server/sin_proxy/sin_pmove.c',
  'src/server/sin_proxy/sin_proxy.c',
  'src/daikatana/dk_tables.c',
  'src/daikatana/dk_weapons.c',
  'src/daikatana/dk_entities.c',
  'src/daikatana/dk_game.c',
  'inc/daikatana/dk_game.h',
  'src/anachronox/anox_entities.c',
  'src/anachronox/anox_game.c',
  'src/anachronox/anox_rpg.c',
  'src/sof/sof_game.c',
  'src/server/init.c',
  'src/server/main.c',
  'src/server/send.c',
  'src/server/user.c',
  'src/server/bot_bridge.c',
  'src/server/nav.c',
  'src/server/world.c',
  'src/server/server.h',
  'src/shared/base85.c',
  'src/shared/m_flash.c',

  'inc/server/bot.h',
  'inc/server/bot_api.h',
  'inc/server/server.h',

  'inc/client/client.h',
  'inc/client/enhanced_effects.h',
  'inc/client/gore.h',
  'inc/client/gamepad.h',
  'inc/client/heretic2_client.h',
  'inc/client/input.h',
  'inc/client/input_policy.h',
  'inc/client/keys.h',
  'inc/client/liquid_splash.h',
  'inc/client/pickup_visibility.h',
  'inc/client/presets.h',
  'inc/client/ui.h',
  'inc/client/ui_modern.h',
  'inc/client/video.h',

  'inc/client/sound/dma.h',
  'inc/client/sound/sound.h',
]

ui_src = [
  'src/client/ui/demos.c',
  'src/client/ui/menu.c',
  'src/client/ui/mods.c',
  'src/client/ui/playerconfig.c',
  'src/client/ui/playermodels.c',
  'src/client/ui/script.c',
  'src/client/ui/servers.c',
  'src/client/ui/mapdb.c',
  'src/client/ui/ui.c',
  'src/client/ui/ui.h',
]

refresh_src = [
  'src/renderer/cvar_sync.c',
  'src/renderer/dds.c',
  'src/renderer/debug_common.c',
  'src/renderer/blood_decals.c',
  'src/renderer/decals.c',
  'src/renderer/enhanced_fx.c',
  'src/renderer/enhanced_fx_atlas.c',
  'src/renderer/asset_residency.c',
  'src/renderer/blue_noise.c',
  'src/renderer/frame_snapshot.c',
  'src/renderer/fx_atlas.c',
  'src/renderer/gltf_loader.c',
  'src/renderer/player_visibility.c',
  'src/renderer/presentation_fx.c',
  'src/renderer/gpu_driven.c',
  'src/renderer/hw_caps.c',
  'src/renderer/image_codec.c',
  'src/renderer/ktx2.c',
  'src/renderer/light_cluster.c',
  'src/renderer/light_cookies.c',
  'src/renderer/liquid_flow.c',
  'src/renderer/liquid_volume.c',
  'src/renderer/liquid_scene.c',
  'src/renderer/liquids.c',
  'src/renderer/load_profiler.c',
  'src/renderer/map_lights.c',
  'src/renderer/material.c',
  'src/renderer/md5_loader.c',
  'src/renderer/model_subdiv.c',
  'src/renderer/motion_blur.c',
  'src/renderer/portals.c',
  'src/renderer/render_graph.c',
  'src/renderer/renderer.c',
  'src/renderer/shadow_frontend.c',
  'src/renderer/sky3d.c',
  'src/renderer/ssr.c',
  'src/renderer/taa.c',
  'src/renderer/volumetrics.c',
  'src/renderer/tex_lru.c',
  'src/renderer/view_setup.c',
  'src/refresh/draw.c',
  'src/refresh/enhanced_fx_gl.c',
  'src/refresh/hq2x.c',
  'src/refresh/images.c',
  'src/refresh/legacy.c',
  'src/refresh/main.c',
  'src/refresh/mesh.c',
  'src/refresh/mesh3d.c',
  'src/refresh/models.c',
  'src/refresh/profile.c',
  'src/refresh/qgl.c',
  'src/refresh/shader.c',
  'src/refresh/shadow.c',
  'src/refresh/sky.c',
  'src/refresh/sky3d_gl.c',
  'src/refresh/sky3d_gl.h',
  'src/refresh/state.c',
  'src/refresh/surf.c',
  'src/refresh/tess.c',
  'src/refresh/texture.c',
  'src/refresh/pbr.c',
  'src/refresh/volumetrics.c',
  'src/refresh/world.c',
  'src/refresh/debug.c',
  'src/refresh/debug_text.c',
  'src/refresh/arbfp.h',
  'src/refresh/gl.h',
  'src/refresh/images.h',
  'src/refresh/qgl.h',

  'inc/refresh/debug.h',
  'inc/refresh/refresh.h',
  'inc/renderer/cvar_sync.h',
  'inc/renderer/dds.h',
  'inc/renderer/enhanced_fx.h',
  'inc/renderer/frame_snapshot.h',
  'inc/renderer/gpu_driven.h',
  'inc/renderer/hw_caps.h',
  'inc/renderer/image_codec.h',
  'inc/renderer/ktx2.h',
  'inc/renderer/load_profiler.h',
  'inc/renderer/map_lights.h',
  'inc/renderer/program_key.h',
  'inc/renderer/render_graph.h',
  'inc/renderer/renderer_backend.h',
  'inc/renderer/shadow_frontend.h',
  'inc/renderer/volumetrics.h',
  'inc/renderer/tex_lru.h',
  'inc/renderer/view_setup.h',
]

server_src = [
  'src/client/null.c',
  'src/common/gamedll.c',
  'src/server/antilag.c',
  'src/server/commands.c',
  'src/server/entities.c',
  'src/server/game.c',
  'src/server/game3_proxy/game3_proxy.c',
  'src/server/heretic2_proxy/heretic2_pmove.c',
  'src/server/heretic2_proxy/heretic2_proxy.c',
  'src/server/kmq2_proxy/kmq2_pmove.c',
  'src/server/kmq2_proxy/kmq2_proxy.c',
  'src/server/kingpin_proxy/kingpin_pmove.c',
  'src/server/kingpin_proxy/kingpin_proxy.c',
  'src/server/q2test_proxy/q2test_proxy.c',
  'src/server/sin_proxy/sin_pmove.c',
  'src/server/sin_proxy/sin_proxy.c',
  'src/daikatana/dk_tables.c',
  'src/daikatana/dk_weapons.c',
  'src/daikatana/dk_entities.c',
  'src/daikatana/dk_game.c',
  'inc/daikatana/dk_game.h',
  'src/anachronox/anox_entities.c',
  'src/anachronox/anox_game.c',
  'src/anachronox/anox_rpg.c',
  'src/sof/sof_game.c',
  'src/server/init.c',
  'src/server/main.c',
  'src/server/send.c',
  'src/server/user.c',
  'src/server/bot_bridge.c',
  'src/server/nav.c',
  'src/server/world.c',
  'src/server/server.h',
  'src/shared/base85.c',

  'inc/server/bot.h',
  'inc/server/bot_api.h',
  'inc/server/server.h',
]

bot_src = [
  'src/bot/bot_aim.cpp',
  'src/bot/bot_chat.cpp',
  'src/bot/bot_combat.cpp',
  'src/bot/bot_core.cpp',
  'src/bot/bot_manager.cpp',
  'src/bot/bot_movement.cpp',
  'src/bot/bot_objective.cpp',
  'src/bot/bot_perception.cpp',
  'src/bot/bot_physics.cpp',
  'src/bot/bot_tactics.cpp',
  'src/bot/bot_traits.cpp',
  'src/bot/bot_weapons.cpp',
  'src/bot/nav_bsp_extract.cpp',
  'src/bot/nav_mesh.cpp',
  'src/bot/nav_volume.cpp',
  'src/bot/nav_graph.cpp',
  'src/bot/nav_query.cpp',
  'src/bot/nav_system.cpp',
]

game_src = [
  'src/game/g_ai.c',
  'src/game/g_chase.c',
  'src/game/g_cmds.c',
  'src/game/g_combat.c',
  'src/game/g_func.c',
  'src/game/g_items.c',
  'src/game/g_main.c',
  'src/game/g_misc.c',
  'src/game/g_monster.c',
  'src/game/g_phys.c',
  'src/game/g_ptrs.c',
  'src/game/g_save.c',
  'src/game/g_spawn.c',
  'src/game/g_svcmds.c',
  'src/game/g_target.c',
  'src/game/g_trigger.c',
  'src/game/g_turret.c',
  'src/game/g_utils.c',
  'src/game/g_weapon.c',
  'src/game/m_actor.c',
  'src/game/m_berserk.c',
  'src/game/m_boss2.c',
  'src/game/m_boss31.c',
  'src/game/m_boss32.c',
  'src/game/m_boss3.c',
  'src/game/m_brain.c',
  'src/game/m_chick.c',
  'src/game/m_flipper.c',
  'src/game/m_float.c',
  'src/game/m_flyer.c',
  'src/game/m_gladiator.c',
  'src/game/m_gunner.c',
  'src/game/m_hover.c',
  'src/game/m_infantry.c',
  'src/game/m_insane.c',
  'src/game/m_medic.c',
  'src/game/m_move.c',
  'src/game/m_mutant.c',
  'src/game/m_parasite.c',
  'src/game/m_soldier.c',
  'src/game/m_supertank.c',
  'src/game/m_tank.c',
  'src/game/p_client.c',
  'src/game/p_hud.c',
  'src/game/p_trail.c',
  'src/game/p_view.c',
  'src/game/p_weapon.c',
  'src/shared/base85.c',
  'src/shared/m_flash.c',
  'src/shared/shared.c',
]

cc = meson.get_compiler('c')
cpp = meson.get_compiler('cpp')

win32 = host_machine.system() == 'windows'
x86 = host_machine.cpu_family() == 'x86'

cpuremap = {
  'x86': win32 ? 'x86' : 'i386',
  'aarch64': 'arm64',
}

cpu = host_machine.cpu_family()
if cpu in cpuremap
  cpu = cpuremap[cpu]
endif

if win32
  sys = cpu.endswith('64') ? 'Win64' : 'Win32'
else
  sys = host_machine.system()
  if sys.endswith('bsd')
    sys = sys.substring(0, -3) + sys.substring(-3).to_upper()
  endif
  sys = sys[0].to_upper() + sys.substring(1)
endif

bindir = '.'
datadir = '.'
libdir = '.'
homedir = ''
default_prefix = ''

system_wide = not win32 and get_option('system-wide')
if system_wide
  bindir = get_option('prefix') / get_option('bindir')
  datadir = get_option('prefix') / get_option('datadir') / meson.project_name()
  libdir = get_option('prefix') / get_option('libdir') / meson.project_name()
  homedir = get_option('homedir')
else
  default_prefix = get_option('prefix')
endif

common_args = ['-DHAVE_CONFIG_H', '-DQ2PROTO_CONFIG_H="common/q2proto_config.h"']
if win32
  common_args += '-D_USE_MATH_DEFINES'
else
  common_args += ['-D_GNU_SOURCE', '-D_FILE_OFFSET_BITS=64']
  add_project_arguments('-D_FILE_OFFSET_BITS=64', language: 'cpp')
endif

engine_args = []
if win32
  engine_args += '-D_WIN32_WINNT=0x0601'
endif

common_link_args = []
exe_link_args = []
dll_link_args = []

if cc.get_argument_syntax() == 'gcc'
  if x86
    add_global_arguments('-msse2', '-mfpmath=sse', language: 'c')
  endif

  test_args = [
    '-Werror=vla',
    '-Wformat-security',
    '-Wno-microsoft-anon-tag',
    '-Wpointer-arith',
    '-Wstrict-prototypes',
    '-fms-extensions',
    '-fno-math-errno',
    '-fno-trapping-math',
    '-fsigned-char',
    '-Wno-nontrivial-memcall', # rerelease-game uses memset() on "non-trivial" C++ structs
  ]

  common_args += cc.get_supported_arguments(test_args)
  engine_args += cc.get_supported_arguments(['-Wmissing-prototypes'])

  if win32
    common_args += '-D__USE_MINGW_ANSI_STDIO=1'
    common_link_args += '-Wl,--nxcompat,--dynamicbase'

    if cpu == 'x86_64'
      exe_link_args += '-Wl,--high-entropy-va,--image-base=0x140000000'
      dll_link_args += '-Wl,--high-entropy-va,--image-base=0x180000000'
    elif cpu == 'x86'
      exe_link_args += '-Wl,--large-address-aware'
    endif

    dll_link_args += '-static-libgcc'
  endif
elif cc.get_id() == 'msvc'
  common_args += ['/wd4146', '/wd4244', '/wd4305', '/D_CRT_SECURE_NO_WARNINGS', '/wd4267', '/wd4018']
  if get_option('buildtype') != 'debug'
    common_args += ['/Oi', '/Ot', '/Gy', '/Gw']
    if get_option('buildtype') == 'release'
      common_args += '/Ob3'
    endif
    exe_link_args += ['/INCREMENTAL:NO', '/OPT:REF', '/OPT:ICF']
    dll_link_args += ['/INCREMENTAL:NO', '/OPT:REF', '/OPT:ICF']
  endif
  if cpu == 'x86'
    exe_link_args += '/LARGEADDRESSAWARE'
  endif
endif

# MacOS linker warning fix taken from ffmpeg meson wrapper
if host_machine.system() in ['darwin', 'ios']
  # Xcode Clang doesn't default to -fno-common while upstream llvm.org
  # Clang (and GCC) do. This avoids linker warnings on Xcode 16.3 about
  # "reducing alignment of section __DATA,__common from 0x8000 to 0x4000
  # because it exceeds segment maximum alignment".
  common_args += cc.get_supported_arguments('-fno-common')
  add_project_arguments(cpp.get_supported_arguments('-fno-common'), language: 'cpp')
endif

if cpp.get_argument_syntax() == 'gcc'
  if x86
    add_global_arguments('-msse2', '-mfpmath=sse', language: 'cpp')
  endif
  add_project_arguments(cpp.get_supported_arguments([
    '-fsigned-char',
    '-fno-math-errno',
    '-fno-trapping-math',
  ]), language: 'cpp')
elif cpp.get_id() == 'msvc'
  if get_option('buildtype') != 'debug'
    msvc_cpp_opt_args = ['/Oi', '/Ot', '/Gy', '/Gw']
    if get_option('buildtype') == 'release'
      msvc_cpp_opt_args += '/Ob3'
    endif
    add_project_arguments(msvc_cpp_opt_args, language: 'cpp')
  endif
endif

add_project_arguments(common_args, language: 'c')
add_project_link_arguments(common_link_args, language: 'c')

if cc.get_id() == 'msvc' or cpp.get_id() == 'msvc'
  if cc.get_id() == 'msvc' and cpp.get_id() == 'msvc'
    cc_ver_parts = cc.version().split('.')
    cpp_ver_parts = cpp.version().split('.')
    if cc_ver_parts.length() >= 2 and cpp_ver_parts.length() >= 2
      cc_mm = cc_ver_parts[0] + '.' + cc_ver_parts[1]
      cpp_mm = cpp_ver_parts[0] + '.' + cpp_ver_parts[1]
      if cc_mm != cpp_mm
        error(
          'MSVC C/C++ compiler mismatch: C is ' + cc.version()
          + ' but C++ is ' + cpp.version()
          + '. Activate a single consistent Visual Studio environment and run "meson setup --wipe <builddir>".'
        )
      endif
    endif
  endif

  msvc_ref = cc.get_id() == 'msvc' ? cc : cpp
  msvc_ver_parts = msvc_ref.version().split('.')
  if msvc_ver_parts.length() >= 2
    msvc_major_minor = msvc_ver_parts[0] + '.' + msvc_ver_parts[1]
    msvc_msc_ver = (msvc_ver_parts[0].to_int() * 100 + msvc_ver_parts[1].to_int()).to_string()

    # Catch reconfigure/regenerate attempts invoked from a different VS shell
    # (Meson caches cc.version() in coredata.dat across --reconfigure).
    msvc_cmd = msvc_ref.cmd_array()
    if msvc_cmd.length() == 1 and (msvc_cmd[0].to_lower().endswith('cl') or msvc_cmd[0].to_lower().endswith('cl.exe'))
      cl_probe = run_command(msvc_cmd[0], check: false)
      cl_banner = (cl_probe.stderr() + '\n' + cl_probe.stdout()).strip()
      if cl_banner != '' and not cl_banner.contains(msvc_major_minor + '.')
        cl_first_line = cl_banner.split('\n')[0].strip()
        error(
          'MSVC toolset mismatch: this build directory was configured with MSVC ' + msvc_ref.version()
          + ', but the active compiler is "' + cl_first_line
          + '". Activate the matching Visual Studio environment (or use .vscode/build-release.ps1) '
          + 'or reconfigure cleanly with "meson setup --wipe <builddir>".'
        )
      endif
    endif

    msvc_arch_macro = '_M_X64'
    msvc_arch_name = 'x64'
    if host_machine.cpu_family() == 'x86'
      msvc_arch_macro = '_M_IX86'
      msvc_arch_name = 'x86'
    elif host_machine.cpu_family() == 'aarch64'
      msvc_arch_macro = '_M_ARM64'
      msvc_arch_name = 'arm64'
    elif host_machine.cpu_family() == 'arm'
      msvc_arch_macro = '_M_ARM'
      msvc_arch_name = 'arm'
    endif

    msvc_guard_conf = configuration_data()
    msvc_guard_conf.set('FNTECH2_CONFIGURED_MSC_VER', msvc_msc_ver)
    msvc_guard_conf.set('FNTECH2_CONFIGURED_MSVC_VERSION', msvc_ref.version())
    msvc_guard_conf.set('FNTECH2_CONFIGURED_MSC_ARCH', msvc_arch_name)
    msvc_guard_conf.set('FNTECH2_CONFIGURED_MSC_ARCH_MACRO', msvc_arch_macro)

    configure_file(
      input: 'inc/common/msvc_toolset_guard.h.in',
      output: 'msvc_toolset_guard.h',
      configuration: msvc_guard_conf,
    )
    msvc_guard_arg = '/FI' + (meson.current_build_dir() / 'msvc_toolset_guard.h')
    if cc.get_id() == 'msvc'
      add_project_arguments(msvc_guard_arg, language: 'c')
    endif
    if cpp.get_id() == 'msvc'
      add_project_arguments(msvc_guard_arg, language: 'cpp')
    endif
  endif
endif

bot_cpp_args = ['-DHAVE_CONFIG_H']
if win32
  bot_cpp_args += '-D_USE_MATH_DEFINES'
endif
if cpp.get_id() == 'msvc'
  bot_cpp_args += ['/wd4244', '/wd4305', '/wd4267', '/wd4018', '/D_CRT_SECURE_NO_WARNINGS', '/GR-']
else
  bot_cpp_args += cpp.get_supported_arguments([
    '-fno-exceptions',
    '-fno-rtti',
    '-fno-math-errno',
    '-fno-trapping-math',
  ])
endif

config = configuration_data()

texture_formats = []

fallback_opt = ['default_library=static', 'werror=false']

zlib = dependency('zlib',
  fallback:        'zlib-ng',
  required:        get_option('zlib'),
  default_options: fallback_opt + [ 'tests=disabled', 'zlib-compat=true' ],
)

if not zlib.found()
  warning('zlib not found, client will be unable to connect to protocol 35 servers')
endif

png = dependency('libpng',
  version:         '>= 1.6.11',
  required:        get_option('libpng'),
  default_options: fallback_opt,
)
if png.found()
  texture_formats += 'png'
endif

config.set10('USE_ZLIB', zlib.found())
config.set10('USE_PNG', png.found())

curl = dependency('libcurl',
  version:         '>= 7.68.0',
  required:        get_option('libcurl'),
  default_options: fallback_opt,
)

if curl.found()
  client_src += 'src/client/http.c'
  config.set10('USE_CURL', true)
endif

sdl3 = dependency('sdl3',
  version:         '>= 3.2.0',
  required:        get_option('sdl3'),
  default_options: fallback_opt,
)
if sdl3.found()
  client_src += 'src/unix/video/sdl.c'
  config.set('USE_SDL', 'USE_CLIENT')
endif

common_deps = [zlib]
client_deps = [png, curl, sdl3]
server_deps = []
game_deps = [zlib]

if sdl3.found() and host_machine.system() == 'darwin'
  add_languages('objc', native: false, required: true)
  client_src += 'src/unix/video/sdl_macos_window.m'
  client_deps += dependency('appleframeworks', modules: ['AppKit'])
endif

jpeg = dependency('libjpeg',
  required:        get_option('libjpeg'),
  default_options: fallback_opt + [ 'turbojpeg=disabled', 'tests=disabled' ]
)
if jpeg.found()
  if jpeg.type_name() == 'internal'
    has_rgba = true
  else
    has_rgba = cc.has_header_symbol('jpeglib.h', 'JCS_EXT_RGBA',
      prefix:       '#include <stdio.h>',
      dependencies: jpeg,
      required:     get_option('libjpeg'))
  endif
  if has_rgba
    client_deps += jpeg
    texture_formats += 'jpg'
    config.set10('USE_JPG', true)
  endif
endif

if get_option('tga')
  texture_formats += 'tga'
endif

texture_formats += 'dds'
texture_formats += 'ktx2'

openal = dependency('openal',
  version:         '>= 1.23.1',
  required:        get_option('openal'),
  default_options: fallback_opt,
)
if openal.found()
  client_src += [ 'src/client/sound/al.c', 'src/client/sound/qal.c', 'inc/common/jsmn.h' ]
  client_deps += openal
  config.set10('USE_OPENAL', true)
endif

# require FFmpeg >= 5.1.3
ffmpeg_defaults = [
  'werror=false',
  'tests=disabled',
  'programs=disabled',
  'devices=disabled',
  'network=disabled',

  'avdevice=disabled',
  'avfilter=disabled',
  'postproc=disabled',

  # Start with a very small set of features, and bit by bit add what we need
  'protocols=disabled',
  'file_protocol=enabled',

  'hwaccels=disabled',
  'bsfs=disabled',

  'parsers=disabled',
  'flac_parser=enabled',
  'mpegaudio_parser=enabled',
  'opus_parser=enabled',
  'vp3_parser=enabled',
  'vorbis_parser=enabled',

  'decoders=disabled',
  'flac_decoder=enabled',
  'idcin_decoder=enabled',
  'mp3_decoder=enabled',
  'mp3float_decoder=enabled',
  'opus_decoder=enabled',
  'roq_decoder=enabled',
  'roq_dpcm_decoder=enabled',
  'smacker_decoder=enabled',
  'smackaud_decoder=enabled',
  'theora_decoder=enabled',
  'vorbis_decoder=enabled',
  'pcm_f16le_decoder=enabled',
  'pcm_f24le_decoder=enabled',
  'pcm_f32be_decoder=enabled',
  'pcm_f32le_decoder=enabled',
  'pcm_f64be_decoder=enabled',
  'pcm_f64le_decoder=enabled',
  'pcm_lxf_decoder=enabled',
  'pcm_s8_decoder=enabled',
  'pcm_s8_planar_decoder=enabled',
  'pcm_s16be_decoder=enabled',
  'pcm_s16be_planar_decoder=enabled',
  'pcm_s16le_decoder=enabled',
  'pcm_s16le_planar_decoder=enabled',
  'pcm_s24be_decoder=enabled',
  'pcm_s24daud_decoder=enabled',
  'pcm_s24le_decoder=enabled',
  'pcm_s24le_planar_decoder=enabled',
  'pcm_s32be_decoder=enabled',
  'pcm_s32le_decoder=enabled',
  'pcm_s32le_planar_decoder=enabled',
  'pcm_s64be_decoder=enabled',
  'pcm_s64le_decoder=enabled',
  'pcm_sga_decoder=enabled',
  'pcm_u8_decoder=enabled',
  'pcm_u16be_decoder=enabled',
  'pcm_u16le_decoder=enabled',
  'pcm_u24be_decoder=enabled',
  'pcm_u24le_decoder=enabled',
  'pcm_u32be_decoder=enabled',
  'pcm_u32le_decoder=enabled',
  'pcm_vidc_decoder=enabled',
  'vp3_decoder=enabled',

  'demuxers=disabled',
  'flac_demuxer=enabled',
  'idcin_demuxer=enabled',
  'mp3_demuxer=enabled',
  'roq_demuxer=enabled',
  'smacker_demuxer=enabled',
  'ogg_demuxer=enabled',
  'wav_demuxer=enabled',

  'encoders=disabled',
  'muxers=disabled',
]
avcodec_opt = get_option('avcodec')
avcodec = dependency('libavcodec', version: '>= 59.37.100', default_options: ffmpeg_defaults, required: avcodec_opt)
avformat = dependency('libavformat', version: '>= 59.27.100', default_options: ffmpeg_defaults, required: avcodec_opt)
avutil = dependency('libavutil', version: '>= 57.28.100', default_options: ffmpeg_defaults, required: avcodec_opt)
swresample = dependency('libswresample', version: '>= 4.7.100', default_options: ffmpeg_defaults, required: avcodec_opt)
swscale = dependency('libswscale', version: '>= 6.7.100', default_options: ffmpeg_defaults, required: avcodec_opt)
if avcodec.found() and avformat.found() and avutil.found() and swresample.found() and swscale.found()
  client_src += ['src/client/cin.c', 'src/client/sound/ogg.c']
  client_deps += [avcodec, avformat, avutil, swresample, swscale]
  config.set10('USE_AVCODEC', true)
endif

vulkan_opt = get_option('vulkan')
vulkan_found = false
vulkan_dep = disabler()
if not vulkan_opt.disabled()
  if cc.has_header('vulkan/vulkan.h')
    vulkan_dep = declare_dependency()
    vulkan_found = true
  else
    if win32
      vk_probe_extra = '+ sorted(glob.glob(r"C:\\VulkanSDK\\*\\Include"), reverse=True); '
    elif host_machine.system() == 'darwin' and not meson.is_cross_build()
      vk_probe_extra = '+ ["/opt/homebrew/include", "/usr/local/include", "/usr/include"] + sorted(glob.glob(os.path.expanduser("~/VulkanSDK/*/macOS/include")), reverse=True); '
    elif not meson.is_cross_build()
      vk_probe_extra = '+ ["/usr/include", "/usr/local/include"]; '
    else
      vk_probe_extra = '; '
    endif
    vk_inc_probe = run_command(
      find_program('python3', 'python'),
      '-c',
      'import glob, os; '
      + 'cands = [os.path.join(os.environ[k], d) for k in ("VULKAN_SDK", "VK_SDK_PATH") if k in os.environ for d in ("Include", "include")] '
      + vk_probe_extra
      + 'print(next((c for c in cands if os.path.isfile(os.path.join(c, "vulkan", "vulkan.h"))), ""), end="")',
      check: false,
    )
    vk_inc_dir = vk_inc_probe.stdout().strip()
    if vk_inc_dir != '' and cc.has_header('vulkan/vulkan.h', args: ['-I' + vk_inc_dir])
      vulkan_dep = declare_dependency(compile_args: ['-I' + vk_inc_dir])
      vulkan_found = true
    elif vulkan_opt.enabled()
      error('Vulkan headers (vulkan/vulkan.h) not found; install the Vulkan SDK or set VULKAN_SDK')
    endif
  endif
endif

if vulkan_found
  refresh_src += [
    'src/rend_vk/qvk.c',
    'src/rend_vk/qvk.h',
    'src/rend_vk/vk_alloc.c',
    'src/rend_vk/vk_alloc.h',
    'src/rend_vk/vk_debug.c',
    'src/rend_vk/vk_debug.h',
    'src/rend_vk/vk_entity.c',
    'src/rend_vk/vk_entity.h',
    'src/rend_vk/vk_local.h',
    'src/rend_vk/vk_main.c',
    'src/rend_vk/vk_mesh3d.c',
    'src/rend_vk/vk_mesh3d.h',
    'src/rend_vk/vk_postprocess.c',
    'src/rend_vk/vk_postprocess.h',
    'src/rend_vk/vk_rt.c',
    'src/rend_vk/vk_rt.h',
    'src/rend_vk/vk_rt_bvh.c',
    'src/rend_vk/vk_rt_bvh.h',
    'src/rend_vk/vk_shadow.c',
    'src/rend_vk/vk_shadow.h',
    'src/rend_vk/vk_sky3d.c',
    'src/rend_vk/vk_sky3d.h',
    'src/rend_vk/vk_ui.c',
    'src/rend_vk/vk_ui.h',
    'src/rend_vk/vk_pbr.c',
    'src/rend_vk/vk_volumetrics.c',
    'src/rend_vk/vk_volumetrics.h',
    'src/rend_vk/vk_enhanced_fx.c',
    'src/rend_vk/vk_enhanced_fx.h',
    'src/rend_vk/vk_world.c',
    'src/rend_vk/vk_world.h',
  ]
  client_deps += vulkan_dep
  config.set10('USE_VULKAN', true)
endif

if win32
  subdir('src/windows')
else
  subdir('src/unix')
endif

if get_option('client-gtv')
  client_src += 'src/client/gtv.c'
  config.set10('USE_CLIENT_GTV', true)
endif

if get_option('client-ui')

  # embed q2pro.menu
  prog_embed = find_program('embed.py')

  q2pro_menu_c = custom_target(
      'q2pro.menu.c',
      output : 'q2pro.menu.c',
      input : 'src/client/ui/q2pro.menu',
      command : [prog_embed, '@INPUT@', '@OUTPUT@', 'res_q2pro_menu'],
  )
  client_src += q2pro_menu_c

  client_src += ui_src
  config.set10('USE_UI', true)
endif

prog_pack_icons = find_program('python3', 'python')
game_icon_files = files(
  'src/common/assets/icons/engine.png',
  'src/common/assets/icons/q1.png',
  'src/common/assets/icons/q1re.png',
  'src/common/assets/icons/qw.png',
  'src/common/assets/icons/hexen2.png',
  'src/common/assets/icons/hw.png',
  'src/common/assets/icons/q2.png',
  'src/common/assets/icons/q2re.png',
  'src/common/assets/icons/q2-demo.png',
  'src/common/assets/icons/q2-test.png',
  'src/common/assets/icons/kmq2.png',
  'src/common/assets/icons/sin.png',
  'src/common/assets/icons/heretic2.png',
  'src/common/assets/icons/kingpin.png',
  'src/common/assets/icons/daikatana.png',
  'src/common/assets/icons/sof.png',
  'src/common/assets/icons/anachronox.png',
  'src/common/assets/icons/gravitybone.png',
  'src/common/assets/icons/tfol.png',
  'src/common/assets/icons/aqtion.png',
  'src/common/assets/icons/dday.png',
  'src/common/assets/icons/paintball2.png',
  'src/common/assets/icons/ufoai.png',
)
game_icons_embed_c = custom_target(
  'game_icons_embed.c',
  output:  'game_icons_embed.c',
  input:   game_icon_files,
  command: [prog_pack_icons, meson.current_source_dir() / 'scripts/pack_game_icons.py', '@OUTPUT@', '@INPUT@'],
)
common_src += [game_icons_embed_c]

rmlui_opt = get_option('rmlui')
rmlui_built = false
rmlui_runtime_dep = disabler()
if not rmlui_opt.disabled() and get_option('client-ui')
  rmlui_dep = dependency('rmlui',
    fallback:        ['rmlui', 'rmlui_dep'],
    default_options: fallback_opt,
    required:        rmlui_opt,
  )
  if rmlui_dep.found()
    prog_pack_rmlui = find_program('python3', 'python')
    rmlui_asset_files = files(
      'src/client/ui_rmlui/assets/base.rcss',
      'src/client/ui_rmlui/assets/hud.rcss',
      'src/client/ui_rmlui/assets/hud_editor.rcss',
      'src/client/ui_rmlui/assets/shell.rml',
      'src/client/ui_rmlui/assets/title.rml',
      'src/client/ui_rmlui/assets/blendo.rml',
      'src/client/ui_rmlui/assets/settings.rml',
      'src/client/ui_rmlui/assets/campaigns.rml',
      'src/client/ui_rmlui/assets/multiplayer.rml',
      'src/client/ui_rmlui/assets/saves.rml',
      'src/client/ui_rmlui/assets/demos.rml',
      'src/client/ui_rmlui/assets/mods.rml',
      'src/client/ui_rmlui/assets/player.rml',
      'src/client/ui_rmlui/assets/hud.rml',
      'src/client/ui_rmlui/assets/hud_editor.rml',
      'src/client/ui_rmlui/assets/console.rml',
      'src/client/ui_rmlui/assets/keyboard.rml',
    )
    rmlui_assets_h = custom_target(
      'rml_assets_embed.h',
      output:  'rml_assets_embed.h',
      input:   rmlui_asset_files,
      command: [prog_pack_rmlui, meson.current_source_dir() / 'scripts/pack_rmlui_assets.py', '@OUTPUT@', '@INPUT@'],
    )
    rmlui_logo_files = files(
      'src/client/ui_rmlui/assets/logos/q1.png',
      'src/client/ui_rmlui/assets/logos/q1re.png',
      'src/client/ui_rmlui/assets/logos/qw.png',
      'src/client/ui_rmlui/assets/logos/hexen2.png',
      'src/client/ui_rmlui/assets/logos/hw.png',
      'src/client/ui_rmlui/assets/logos/q2.png',
      'src/client/ui_rmlui/assets/logos/q2re.png',
      'src/client/ui_rmlui/assets/logos/kmq2.png',
      'src/client/ui_rmlui/assets/logos/sin.png',
      'src/client/ui_rmlui/assets/logos/heretic2.png',
      'src/client/ui_rmlui/assets/logos/kingpin.png',
      'src/client/ui_rmlui/assets/logos/daikatana.png',
      'src/client/ui_rmlui/assets/logos/sof.png',
      'src/client/ui_rmlui/assets/logos/anachronox.png',
      'src/client/ui_rmlui/assets/logos/gravitybone.png',
      'src/client/ui_rmlui/assets/logos/tfol.png',
      'src/client/ui_rmlui/assets/logos/aqtion.png',
      'src/client/ui_rmlui/assets/logos/dday.png',
      'src/client/ui_rmlui/assets/logos/paintball2.png',
      'src/client/ui_rmlui/assets/logos/ufoai.png',
    )
    rmlui_logos_c = custom_target(
      'rml_logos_embed.c',
      output:  'rml_logos_embed.c',
      input:   rmlui_logo_files,
      command: [prog_pack_rmlui, meson.current_source_dir() / 'scripts/pack_rmlui_logos.py', '@OUTPUT@', '@INPUT@'],
    )
    rmlui_theme_files = files(
      'src/client/ui_rmlui/assets/themes/gothic_conback.png',
      'src/client/ui_rmlui/assets/themes/gothic_plate.png',
      'src/client/ui_rmlui/assets/themes/industrial_conback.png',
      'src/client/ui_rmlui/assets/themes/industrial_plate.png',
      'src/client/ui_rmlui/assets/themes/noir_cyber_conback.png',
      'src/client/ui_rmlui/assets/themes/noir_cyber_plate.png',
      'src/client/ui_rmlui/assets/themes/tactical_conback.png',
      'src/client/ui_rmlui/assets/themes/tactical_plate.png',
      'src/client/ui_rmlui/assets/themes/arcade_indie_conback.png',
      'src/client/ui_rmlui/assets/themes/arcade_indie_plate.png',
      'src/client/ui_rmlui/assets/themes/engine_conback.png',
      'src/client/ui_rmlui/assets/themes/engine_plate.png',
      'src/client/ui_rmlui/assets/themes/q1_conback.png',
      'src/client/ui_rmlui/assets/themes/q1_plate.png',
      'src/client/ui_rmlui/assets/themes/q1_bar.png',
      'src/client/ui_rmlui/assets/themes/qw_conback.png',
      'src/client/ui_rmlui/assets/themes/qw_plate.png',
      'src/client/ui_rmlui/assets/themes/qw_bar.png',
      'src/client/ui_rmlui/assets/themes/q2_conback.png',
      'src/client/ui_rmlui/assets/themes/q2_plate.png',
      'src/client/ui_rmlui/assets/themes/q2_bar.png',
    )
    rmlui_themes_c = custom_target(
      'rml_themes_embed.c',
      output:  'rml_themes_embed.c',
      input:   rmlui_theme_files,
      command: [prog_pack_rmlui, meson.current_source_dir() / 'scripts/pack_rmlui_themes.py', '@OUTPUT@', '@INPUT@'],
    )
    rmlui_cpp_args = ['-DHAVE_CONFIG_H']
    if win32
      rmlui_cpp_args += '-D_USE_MATH_DEFINES'
    endif
    if cpp.get_id() == 'msvc'
      rmlui_cpp_args += ['/wd4244', '/wd4305', '/wd4267', '/wd4018', '/D_CRT_SECURE_NO_WARNINGS']
    endif
    rmlui_runtime_lib = static_library('fntech2_rmlui',
      [
        'src/client/ui_rmlui/rml_classic_font.cpp',
        'src/client/ui_rmlui/rml_hud_layout.cpp',
        'src/client/ui_rmlui/rml_theme.cpp',
        'src/client/ui_rmlui/rml_interfaces.cpp',
        'src/client/ui_rmlui/rml_settings_catalog.cpp',
        'src/client/ui_rmlui/rml_screens.cpp',
        'src/client/ui_rmlui/rml_runtime.cpp',
        'src/client/ui_rmlui/rml_console_osk.cpp',
        rmlui_assets_h,
      ],
      dependencies:          [rmlui_dep],
      include_directories:   ['inc', 'src/client/ui_rmlui', 'version'],
      gnu_symbol_visibility: 'hidden',
      cpp_args:              rmlui_cpp_args,
      install:               false,
    )
    rmlui_runtime_dep = declare_dependency(
      link_with:           rmlui_runtime_lib,
      include_directories: ['inc', 'src/client/ui_rmlui'],
      dependencies:        [rmlui_dep],
    )
    client_src += [
      'src/client/ui_rmlui/rml_bridge.cpp',
      'src/client/ui_rmlui/rml_host.c',
      rmlui_logos_c,
      rmlui_themes_c,
    ]
    client_deps += [rmlui_runtime_dep]
    config.set10('USE_RMLUI', true)
    rmlui_built = true
  endif
elif rmlui_opt.enabled()
  error('RmlUi modern UI requires -Dclient-ui=true')
endif

if get_option('software-sound').require(win32 or sdl3.found()).allowed()
  client_src += 'src/client/sound/dma.c'
  if sdl3.found()
    client_src += 'src/unix/sound/sdl.c'
  endif
  config.set10('USE_SNDDMA', true)
elif not openal.found()
  warning('Neither software sound nor OpenAL enabled, this is not supported')
endif

if get_option('anticheat-server')
  server_src += 'src/server/ac.c'
  config.set('USE_AC_SERVER', 'USE_SERVER')
endif

if get_option('mvd-server')
  common_src += [
    'src/server/mvd.c',
    'inc/server/mvd/client.h',
    'inc/server/mvd/protocol.h'
  ]
  config.set10('USE_MVD_SERVER', true)
endif

if get_option('mvd-client')
  common_src += [
    'src/server/mvd/client.c',
    'src/server/mvd/game.c',
    'src/server/mvd/parse.c'
  ]
  config.set10('USE_MVD_CLIENT', true)
endif

if get_option('save-games')
  common_src += 'src/server/save.c'
  common_src += 'src/server/save_classic.c'
  config.set10('USE_SAVEGAMES', true)
endif

if get_option('system-console')
  if not win32
    common_src += 'src/unix/tty.c'
  endif
  config.set10('USE_SYSCON', true)
endif

if get_option('tests')
  common_src += 'src/common/tests.c'
  config.set10('USE_TESTS', true)
endif

# debug.c is already in refresh_src

if get_option('game-abi-hack').require(x86 and cc.get_id() == 'gcc' and cc.has_argument('-mstackrealign')).allowed()
  config.set10('USE_GAME_ABI_HACK', true)
  engine_args += '-mstackrealign'
endif

recast_dep = dependency('recastnavigation',
  fallback:        ['recastnavigation', 'recastnavigation_dep'],
  default_options: fallback_opt,
)

bot_lib = static_library('fntech2_bot', bot_src,
  dependencies:          [recast_dep, zlib],
  include_directories:   ['inc', 'src/bot', 'version'],
  gnu_symbol_visibility: 'hidden',
  cpp_args:              bot_cpp_args,
  install:               false,
)
bot_dep = declare_dependency(
  link_with:           bot_lib,
  include_directories: ['inc', 'src/bot'],
  dependencies:        [recast_dep, zlib],
)

subdir('src/ufoai')

if get_option('build-client')
  # OpenGL assembles variants at runtime. Vulkan includes the same GLSL at
  # SPIR-V generation time. Neither backend needs loose shader files at runtime.
  refresh_src += custom_target(
    'blendo_bloom.glsl.c',
    input: 'src/renderer/blendo_bloom.glsl',
    output: 'blendo_bloom.glsl.c',
    command: [find_program('embed.py'), '@INPUT@', '@OUTPUT@', 'gl_blendo_bloom'],
  )
  refresh_src += custom_target(
    'liquid_surface.glsl.c',
    input: 'src/renderer/liquid_surface.glsl',
    output: 'liquid_surface.glsl.c',
    command: [find_program('embed.py'), '@INPUT@', '@OUTPUT@', 'gl_liquid_surface'],
  )
  refresh_src += custom_target(
    'liquid_medium.glsl.c',
    input: 'src/renderer/liquid_medium.glsl',
    output: 'liquid_medium.glsl.c',
    command: [find_program('embed.py'), '@INPUT@', '@OUTPUT@', 'gl_liquid_medium'],
  )
  refresh_src += custom_target(
    'liquid_ripples.glsl.c',
    input: 'src/renderer/liquid_ripples.glsl',
    output: 'liquid_ripples.glsl.c',
    command: [find_program('embed.py'), '@INPUT@', '@OUTPUT@', 'gl_liquid_ripples'],
  )
  executable('fntech2', common_src, client_src, refresh_src,
    dependencies:          common_deps + client_deps + [bot_dep, ufoai_client_dep],
    include_directories:   ['inc', 'q2proto/inc', 'version'],
    gnu_symbol_visibility: 'hidden',
    win_subsystem:         'windows,6.0',
    link_args:             exe_link_args,
    c_args:                ['-DUSE_CLIENT=1', '-DUSE_REF=1', engine_args],
    install:               true,
    install_dir:           bindir,
  )
endif

if get_option('build-server')
  executable('fntech2.ded', common_src, server_src,
    dependencies:          common_deps + server_deps + [bot_dep, ufoai_ded_dep],
    include_directories:   ['inc', 'q2proto/inc', 'version'],
    gnu_symbol_visibility: 'hidden',
    win_subsystem:         'console,6.0',
    link_args:             exe_link_args,
    c_args:                ['-DUSE_SERVER=1', engine_args],
    install:               true,
    install_dir:           bindir,
  )
endif

if win32 and x86
  shared_library('quake2', 'src/common/h2_quake2_shim.c',
    name_prefix:           '',
    include_directories:   ['inc', 'version'],
    link_args:             dll_link_args,
    install:               true,
    install_dir:           bindir,
  )
endif

launcher_core_src = [
  'src/common/game_icon.cpp',
  game_icons_embed_c,
  'src/common/game_profile.cpp',
  'src/common/game_theme_palette.c',
  'src/common/game_ui_spec.c',
  'src/launcher/launcher_catalog.cpp',
  'src/launcher/launcher_discovery.cpp',
  'src/launcher/launcher_fs.cpp',
  'src/launcher/launcher_json.cpp',
  'src/launcher/launcher_launch.cpp',
  'src/launcher/launcher_settings.cpp',
  'src/launcher/launcher_vdf.cpp',
]

launcher_opt = get_option('launcher')
launcher_built = false
if not launcher_opt.disabled() and sdl3.found()
  imgui_dep = dependency('imgui',
    fallback:        ['imgui', 'imgui_dep'],
    default_options: fallback_opt,
    required:        launcher_opt,
  )
  if imgui_dep.found()
    launcher_src = launcher_core_src + [
      'src/launcher/launcher_app.cpp',
      'src/launcher/launcher_fonts.cpp',
      'src/launcher/launcher_icons.cpp',
      'src/launcher/launcher_imgui_sdl.cpp',
      'src/launcher/launcher_main.cpp',
      'src/launcher/launcher_servers.cpp',
      'src/launcher/launcher_widgets.cpp',
    ]
    launcher_deps = [sdl3, imgui_dep]
    launcher_cpp_args = []
    if zlib.found()
      launcher_deps += zlib
      launcher_cpp_args += ['-DFNTECH2_LAUNCHER_HAS_ZLIB=1']
    endif
    if win32
      launcher_src += windows.compile_resources('src/launcher/launcher.rc',
        depend_files:        ['src/windows/res/q2pro.ico', 'src/windows/res/q2pro.exe.manifest', 'version/fntech2_version.h'],
        include_directories: ['version', 'src/windows/res'],
      )
      launcher_deps += [cc.find_library('advapi32'), cc.find_library('ws2_32')]
    else
      launcher_deps += dependency('threads')
    endif
    executable('fntech2-launcher', launcher_src,
      dependencies:          launcher_deps,
      include_directories:   ['inc', 'src/launcher', 'version'],
      cpp_args:              launcher_cpp_args,
      gnu_symbol_visibility: 'hidden',
      win_subsystem:         'windows,6.0',
      install:               true,
      install_dir:           bindir,
    )
    launcher_built = true
  endif
elif launcher_opt.enabled()
  error('fntech2-launcher requires SDL3 (-Dsdl3=enabled)')
endif

if get_option('build-game')
  shared_library('game' + cpu, game_src,
    name_prefix:           '',
    dependencies:          game_deps,
    include_directories:   ['inc', '.', 'version'],
    gnu_symbol_visibility: 'hidden',
    link_args:             dll_link_args,
    build_subdir:          get_option('base-game'),
    install:               true,
    install_dir:           libdir / get_option('base-game'),
    override_options:      get_option('game-build-options'),
  )
endif

if get_option('build-rerelease-game')
  rr_game_subproject = subproject('rerelease-game')
  rr_game_dll = rr_game_subproject.get_variable('game_dll')

  prog_copy_game_dll = find_program('copy-game-dll.py')
  custom_target(
      'copy_game_dll',
      build_by_default: true,
      input : rr_game_dll,
      output: '@PLAINNAME@',
      command : [prog_copy_game_dll, '@OUTPUT@', '@INPUT@'],
      build_subdir: get_option('base-game'),
      install: true,
      install_dir: libdir / get_option('base-game'),
      install_tag: 'runtime',
  )
endif

  if get_option('build-client')
    executable('fntech2-audiozonesc',
      'tools/audiozones/fntech2_audiozonesc.c',
      'src/client/sound/audio_zones.c',
      include_directories: ['inc', 'src', 'version'],
      dependencies: [cc.find_library('m', required: false)],
      install: true,
      install_dir: bindir,
    )
  endif

if get_option('unit-tests')
  aspect_tests = executable('aspect_tests',
    'tests/aspect_tests.c',
    'src/common/aspect.c',
    dependencies: [cc.find_library('m', required: false)],
    include_directories: ['inc', 'version'],
    install: false,
  )
  test('aspect_tests', aspect_tests)

  input_policy_tests = executable('input_policy_tests',
    'tests/input_policy_tests.c',
    'src/client/input_policy.c',
    dependencies: [cc.find_library('m', required: false)],
    include_directories: ['inc', 'version'],
    install: false,
  )
  test('input_policy_tests', input_policy_tests)

  game_profile_tests = executable('game_profile_tests',
    'tests/game_profile_tests.cpp',
    'src/common/game_profile.cpp',
    include_directories: ['inc', 'version'],
    cpp_args: ['-DFNTECH2_GAME_PROFILE_TEST_ONLY=1'],
    install: false,
  )
  test('game_profile_tests', game_profile_tests)

  game_cvar_profile_tests = executable('game_cvar_profile_tests',
    'tests/game_cvar_profile_tests.c',
    'src/common/game_cvar_profile.c',
    'src/common/game_profile.cpp',
    'src/common/game_theme_palette.c',
    'src/common/game_ui_spec.c',
    include_directories: ['inc', 'version'],
    cpp_args: ['-DFNTECH2_GAME_PROFILE_TEST_ONLY=1'],
    install: false,
  )
  test('game_cvar_profile_tests', game_cvar_profile_tests)

  launcher_test_deps = []
  launcher_test_cpp_args = ['-DFNTECH2_GAME_PROFILE_TEST_ONLY=1']
  if zlib.found()
    launcher_test_deps += zlib
    launcher_test_cpp_args += ['-DFNTECH2_LAUNCHER_HAS_ZLIB=1']
  endif
  if win32
    launcher_test_deps += [
      cc.find_library('advapi32'),
      cc.find_library('user32'),
      cc.find_library('gdi32'),
      cc.find_library('shell32'),
    ]
  else
    launcher_test_deps += dependency('threads')
  endif
  launcher_core_tests = executable('launcher_core_tests',
    'tests/launcher_core_tests.cpp',
    launcher_core_src,
    dependencies: launcher_test_deps,
    include_directories: ['inc', 'src/launcher', 'version'],
    cpp_args: launcher_test_cpp_args,
    install: false,
  )
  test('launcher_core_tests', launcher_core_tests)

  kmq2_abi_tests = executable('kmq2_abi_tests',
    'tests/kmq2_abi_tests.c',
    'src/server/kmq2_proxy/kmq2_pmove.c',
    'src/common/kmq2_script.c',
    'src/common/arena.c',
    'src/server/save_kmq2.c',
    'src/shared/shared.c',
    dependencies: [cc.find_library('m', required: false), zlib],
    include_directories: ['inc', 'src'],
    c_args: ['-DKMQ2_SCRIPT_NO_FS=1', '-DARENA_NO_FS=1', '-DKMQ2_SAVE_NO_FS=1',
             zlib.found() ? '-DUSE_ZLIB=1' : '-DUSE_ZLIB=0'],
    install: false,
  )
  test('kmq2_abi_tests', kmq2_abi_tests)

  sin_compat_tests = executable('sin_compat_tests',
    'tests/sin_compat_tests.c',
    'src/common/sin_assets.c',
    'src/common/sin_model.c',
    'src/server/sin_proxy/sin_pmove.c',
    'src/common/math.c',
    'src/shared/shared.c',
    dependencies: [cc.find_library('m', required: false)],
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args + ['-DUSE_SERVER=1'],
    install: false,
  )
  test('sin_compat_tests', sin_compat_tests)

  sin_probe_game = shared_module('sin_probe_game',
    'tests/sin_probe_game.c',
    'src/shared/shared.c',
    name_prefix: '',
    dependencies: [cc.find_library('m', required: false)],
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args,
    install: false,
  )

  q2_classic_compat_tests = executable('q2_classic_compat_tests',
    'tests/q2_classic_compat_tests.c',
    'src/client/demo_q2test.c',
    'src/server/save_classic.c',
    'src/common/math.c',
    'src/common/sizebuf.c',
    'src/common/q2proto_shared.c',
    'src/shared/shared.c',
    'q2proto/src/q2proto_client.c',
    'q2proto/src/q2proto_coords.c',
    'q2proto/src/q2proto_crc.c',
    'q2proto/src/q2proto_error.c',
    'q2proto/src/q2proto_internal_common.c',
    'q2proto/src/q2proto_internal_debug.c',
    'q2proto/src/q2proto_internal_download.c',
    'q2proto/src/q2proto_internal_fmt.c',
    'q2proto/src/q2proto_internal_maybe_zpacket.c',
    'q2proto/src/q2proto_internal_packing.c',
    'q2proto/src/q2proto_multicast.c',
    'q2proto/src/q2proto_proto_kex.c',
    'q2proto/src/q2proto_proto_q2pro_extdemo.c',
    'q2proto/src/q2proto_proto_q2pro.c',
    'q2proto/src/q2proto_proto_q2repro.c',
    'q2proto/src/q2proto_proto_r1q2.c',
    'q2proto/src/q2proto_proto_vanilla.c',
    'q2proto/src/q2proto_protocol.c',
    'q2proto/src/q2proto_server.c',
    'q2proto/src/q2proto_solid.c',
    'q2proto/src/q2proto_sound.c',
    'q2proto/src/q2proto_string.c',
    dependencies: [zlib, cc.find_library('m', required: false)],
    include_directories: ['inc', 'src', 'q2proto/inc', 'version'],
    c_args: common_args,
    install: false,
  )
  test('q2_classic_compat_tests', q2_classic_compat_tests)

  zaero_juggernaut_compat_tests = executable('zaero_juggernaut_compat_tests',
    'tests/zaero_juggernaut_compat_tests.c',
    'src/common/q2_expansions.c',
    'src/common/crc.c',
    'src/shared/shared.c',
    dependencies: [cc.find_library('m', required: false)],
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args,
    install: false,
  )
  test('zaero_juggernaut_compat_tests', zaero_juggernaut_compat_tests)

  skm_tests = executable('skm_tests',
    'tests/skm_tests.c',
    'src/common/skm.c',
    'src/common/math.c',
    'src/shared/shared.c',
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args + ['-DFNTECH2_SKM_NO_VFS=1'],
    dependencies: [cc.find_library('m', required: false)],
    install: false,
  )
  test('skm_tests', skm_tests)

  kingpin_compat_tests = executable('kingpin_compat_tests',
    'tests/kingpin_compat_tests.c',
    'src/common/mdx.c',
    'src/common/kingpin_proto.c',
    'src/server/kingpin_proxy/kingpin_pmove.c',
    'src/common/math.c',
    'src/common/sizebuf.c',
    'src/shared/shared.c',
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args,
    dependencies: [cc.find_library('m', required: false)],
    install: false,
  )
  test('kingpin_compat_tests', kingpin_compat_tests)

  daikatana_compat_tests = executable('daikatana_compat_tests',
    'tests/daikatana_compat_tests.c',
    'src/common/daikatana_assets.c',
    'src/common/dkm.c',
    'src/common/math.c',
    'src/shared/shared.c',
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args + ['-DFNTECH2_DKM_NO_VFS'],
    dependencies: [cc.find_library('m', required: false)],
    install: false,
  )
  test('daikatana_compat_tests', daikatana_compat_tests)

  q1_compat_deps = [zlib, cc.find_library('m', required: false)]
  if win32
    q1_compat_deps += cc.find_library('ws2_32')
  endif
  q1_compat_tests = executable('q1_compat_tests',
    'tests/q1_compat_tests.c',
    'src/q1/q1_bsp.c',
    'src/q1/q1_wad.c',
    'src/q1/q1_model.c',
    'src/q1/q1_net.c',
    'src/q1/q1_progs.c',
    'src/q1/q1_pr_cmds.c',
    'src/q1/q1_world.c',
    'src/q1/q1_sv_phys.c',
    'src/q1/q1_sv_move.c',
    'src/q1/q1_effectinfo.c',
    'src/q1/q1_loc.c',
    'src/q1/q1_csqc.c',
    'src/q1/q1_slist.c',
    'src/q1/h2_strings.c',
    'src/q1/h2_pr_cmds.c',
    'src/common/crc.c',
    'src/common/game_cvar_profile.c',
    'src/common/math.c',
    'src/common/relight.c',
    'src/common/sizebuf.c',
    'src/shared/shared.c',
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args + ['-DUSE_SERVER=1'],
    dependencies: q1_compat_deps,
    install: false,
  )
  test('q1_compat_tests', q1_compat_tests)

  pickup_visibility_tests = executable('pickup_visibility_tests',
    'tests/pickup_visibility_tests.c',
    'src/client/pickup_visibility.c',
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args,
    dependencies: [cc.find_library('m', required: false)],
    install: false,
  )
  test('pickup_visibility_tests', pickup_visibility_tests)

  heretic2_compat_tests = executable('heretic2_compat_tests',
    'tests/heretic2_compat_tests.c',
    'src/common/heretic2_assets.c',
    'src/common/heretic2_proto.c',
    'src/server/save_classic.c',
    'src/server/heretic2_proxy/heretic2_pmove.c',
    'src/common/math.c',
    'src/common/sizebuf.c',
    'src/shared/shared.c',
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args + ['-DUSE_SERVER=1'],
    dependencies: [cc.find_library('m', required: false)],
    install: false,
  )
  test('heretic2_compat_tests', heretic2_compat_tests)

  heretic2_probe_game = shared_module('heretic2_probe_game',
    'tests/heretic2_probe_game.c',
    'src/shared/shared.c',
    name_prefix: '',
    include_directories: ['inc', 'version'],
    c_args: common_args,
    install: false,
  )

  anachronox_compat_tests = executable('anachronox_compat_tests',
    'tests/anachronox_compat_tests.c',
    'src/common/anox_assets.c',
    'src/common/anox_model.c',
    'src/common/math.c',
    'src/shared/shared.c',
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args + ['-DFNTECH2_ANOX_NO_VFS=1'],
    dependencies: [zlib, cc.find_library('m', required: false)],
    install: false,
  )
  test('anachronox_compat_tests', anachronox_compat_tests)

  ufoai_compat_tests = executable('ufoai_compat_tests',
    'tests/ufoai_compat_tests.cpp',
    'src/ufoai/client/cl_i18n.cpp',
    dependencies: [ufoai_ded_dep],
    include_directories: ['inc', 'src/ufoai', 'version'],
    cpp_args: ufoai_cpp_args,
    install: false,
  )
  test('ufoai_compat_tests', ufoai_compat_tests)

  sof_compat_tests = executable('sof_compat_tests',
    'tests/sof_compat_tests.c',
    'src/common/sof_assets.c',
    'src/common/sof_ghoul.c',
    'src/common/math.c',
    'src/shared/shared.c',
    dependencies: [cc.find_library('m', required: false)],
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args + ['-DUSE_SERVER=1'],
    install: false,
  )
  test('sof_compat_tests', sof_compat_tests)

  hexen2_compat_tests = executable('hexen2_compat_tests',
    'tests/hexen2_compat_tests.c',
    'src/q1/q1_bsp.c',
    'src/q1/q1_wad.c',
    'src/q1/q1_model.c',
    'src/q1/q1_net.c',
    'src/q1/q1_progs.c',
    'src/q1/q1_pr_cmds.c',
    'src/q1/q1_world.c',
    'src/q1/q1_sv_phys.c',
    'src/q1/q1_sv_move.c',
    'src/q1/q1_effectinfo.c',
    'src/q1/q1_loc.c',
    'src/q1/h2_strings.c',
    'src/q1/h2_pr_cmds.c',
    'src/common/crc.c',
    'src/common/game_cvar_profile.c',
    'src/common/math.c',
    'src/common/relight.c',
    'src/common/sizebuf.c',
    'src/shared/shared.c',
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args + ['-DUSE_SERVER=1'],
    dependencies: q1_compat_deps,
    install: false,
  )
  test('hexen2_compat_tests', hexen2_compat_tests)

  qw_compat_tests = executable('qw_compat_tests',
    'tests/qw_compat_tests.c',
    'src/q1/q1_bsp.c',
    'src/q1/q1_wad.c',
    'src/q1/q1_model.c',
    'src/q1/q1_net.c',
    'src/q1/q1_progs.c',
    'src/q1/q1_pr_cmds.c',
    'src/q1/q1_world.c',
    'src/q1/q1_sv_phys.c',
    'src/q1/q1_sv_move.c',
    'src/q1/q1_effectinfo.c',
    'src/q1/q1_loc.c',
    'src/q1/h2_pr_cmds.c',
    'src/q1/qw_common.c',
    'src/q1/qw_pmove.c',
    'src/q1/qw_pr_cmds.c',
    'src/common/crc.c',
    'src/common/game_cvar_profile.c',
    'src/common/mdfour.c',
    'src/common/math.c',
    'src/common/relight.c',
    'src/common/sizebuf.c',
    'src/shared/shared.c',
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args + ['-DUSE_SERVER=1'],
    dependencies: q1_compat_deps,
    install: false,
  )
  test('qw_compat_tests', qw_compat_tests)

  hw_compat_tests = executable('hw_compat_tests',
    'tests/hw_compat_tests.c',
    'src/q1/q1_bsp.c',
    'src/q1/q1_wad.c',
    'src/q1/q1_model.c',
    'src/q1/q1_net.c',
    'src/q1/q1_progs.c',
    'src/q1/q1_pr_cmds.c',
    'src/q1/q1_world.c',
    'src/q1/q1_sv_phys.c',
    'src/q1/q1_sv_move.c',
    'src/q1/q1_effectinfo.c',
    'src/q1/q1_loc.c',
    'src/q1/h2_strings.c',
    'src/q1/h2_pr_cmds.c',
    'src/q1/qw_common.c',
    'src/q1/qw_pmove.c',
    'src/q1/hw_common.c',
    'src/q1/hw_pmove.c',
    'src/q1/hw_pr_cmds.c',
    'src/common/crc.c',
    'src/common/game_cvar_profile.c',
    'src/common/mdfour.c',
    'src/common/math.c',
    'src/common/relight.c',
    'src/common/sizebuf.c',
    'src/shared/shared.c',
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args + ['-DUSE_SERVER=1'],
    dependencies: q1_compat_deps,
    install: false,
  )
  test('hw_compat_tests', hw_compat_tests)

  q1_lightgrid_ref_tests = executable('q1_lightgrid_ref_tests',
    'tests/q1_lightgrid_ref_tests.c',
    'src/q1/q1_bsp.c',
    'src/q1/q1_wad.c',
    'src/common/crc.c',
    'src/common/math.c',
    'src/common/relight.c',
    'src/shared/shared.c',
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args + ['-DUSE_CLIENT=1', '-DUSE_REF=1'],
    dependencies: [zlib, cc.find_library('m', required: false)],
    install: false,
  )
  test('q1_lightgrid_ref_tests', q1_lightgrid_ref_tests)

  relight_tests = executable('relight_tests',
    'tests/relight_tests.c',
    'src/common/relight.c',
    'src/common/mdfour.c',
    'src/common/math.c',
    'src/shared/shared.c',
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args + ['-DUSE_CLIENT=1', '-DUSE_REF=1'],
    dependencies: [zlib, cc.find_library('m', required: false)],
    install: false,
  )
  test('relight_tests', relight_tests)

  if sdl3.found()
    sdl3_test_args = sdl3.type_name() == 'internal' ? ['-DFNTECH2_SDL3_INTERNAL=1'] : []
    sdl3_tests = executable('sdl3_tests',
      'tests/sdl3_tests.c',
      dependencies: [sdl3],
      c_args: sdl3_test_args,
      install: false,
    )
    test('sdl3_tests', sdl3_tests)
  endif

  renderer_test_src = [
    'tests/renderer_tests.c',
    'src/common/jobs.c',
    'src/common/math.c',
    'src/renderer/asset_residency.c',
    'src/renderer/blue_noise.c',
    'src/renderer/cvar_sync.c',
    'src/renderer/dds.c',
    'src/renderer/blood_decals.c',
    'src/renderer/decals.c',
    'src/renderer/enhanced_fx.c',
    'src/renderer/enhanced_fx_atlas.c',
    'src/renderer/frame_snapshot.c',
    'src/renderer/fx_atlas.c',
    'src/renderer/gltf_loader.c',
    'src/renderer/player_visibility.c',
    'src/renderer/presentation_fx.c',
    'src/renderer/gpu_driven.c',
    'src/renderer/hw_caps.c',
    'src/renderer/ktx2.c',
    'src/renderer/light_cluster.c',
    'src/renderer/light_cookies.c',
    'src/renderer/liquid_flow.c',
    'src/renderer/liquid_volume.c',
    'src/renderer/liquid_scene.c',
    'src/renderer/liquids.c',
    'src/renderer/map_lights.c',
    'src/renderer/material.c',
    'src/renderer/md5_loader.c',
    'src/renderer/model_subdiv.c',
    'src/renderer/motion_blur.c',
    'src/renderer/portals.c',
    'src/renderer/render_graph.c',
    'src/renderer/shadow_frontend.c',
    'src/renderer/sky3d.c',
    'src/renderer/ssr.c',
    'src/renderer/taa.c',
    'src/renderer/volumetrics.c',
    'src/renderer/view_setup.c',
    'src/rend_vk/vk_rt_bvh.c',
    'src/shared/shared.c',
  ]
  renderer_test_deps = [zlib, cc.find_library('m', required: false)]
  if not win32
    renderer_test_deps += [cc.find_library('dl', required: false), dependency('threads')]
  endif
  if vulkan_found
    renderer_test_src += 'src/rend_vk/qvk.c'
    renderer_test_deps += vulkan_dep
  endif
  renderer_tests = executable('renderer_tests',
    renderer_test_src,
    c_args: ['-DUSE_CLIENT=1', '-DUSE_REF=1', '-DFNTECH2_JOBS_TEST_ONLY=1'],
    dependencies: renderer_test_deps,
    include_directories: ['inc', 'version'],
    install: false,
  )
  test('renderer_tests', renderer_tests)

  sky3d_tests = executable('sky3d_tests',
    'tests/sky3d_tests.c',
    'src/common/math.c',
    'src/renderer/gltf_loader.c',
    'src/renderer/sky3d.c',
    'src/renderer/taa.c',
    'src/shared/shared.c',
    c_args: ['-DUSE_CLIENT=1', '-DUSE_REF=1', '-DFNTECH2_JOBS_TEST_ONLY=1'],
    dependencies: [cc.find_library('m', required: false)],
    include_directories: ['inc', 'version'],
    install: false,
  )
  test('sky3d_tests', sky3d_tests)

  enhanced_effects_tests = executable('enhanced_effects_tests',
    'tests/enhanced_effects_tests.c',
    'src/common/jobs.c',
    'src/common/math.c',
    'src/renderer/blood_decals.c',
    'src/renderer/decals.c',
    'src/renderer/enhanced_fx.c',
    'src/renderer/enhanced_fx_atlas.c',
    'src/client/enhanced_effects.c',
    'src/client/gore.c',
    'src/client/liquid_splash.c',
    'src/q1/q1_muzzle.c',
    'src/shared/shared.c',
    c_args: ['-DUSE_CLIENT=1', '-DUSE_REF=1'],
    dependencies: renderer_test_deps,
    include_directories: ['inc', 'q2proto/inc', 'version'],
    install: false,
  )
  test('enhanced_effects_tests', enhanced_effects_tests)

  jobs_test_deps = []
  if not win32
    jobs_test_deps += dependency('threads')
  endif
  jobs_tests = executable('jobs_tests',
    'tests/jobs_tests.c',
    'src/common/jobs.c',
    dependencies: jobs_test_deps,
    include_directories: ['inc', 'version'],
    c_args: ['-DFNTECH2_JOBS_TEST_ONLY=1'],
    install: false,
  )
  test('jobs_tests', jobs_tests)

  perf_loading_test_deps = [zlib, cc.find_library('m', required: false)]
  if not win32
    perf_loading_test_deps += dependency('threads')
  endif
  perf_loading_tests = executable('perf_loading_tests',
    'tests/perf_loading_tests.c',
    'src/common/fs_index.c',
    'src/common/jobs.c',
    'src/common/math.c',
    'src/renderer/blue_noise.c',
    'src/renderer/dds.c',
    'src/renderer/ktx2.c',
    'src/renderer/load_profiler.c',
    'src/renderer/md5_loader.c',
    'src/renderer/tex_lru.c',
    'src/shared/shared.c',
    dependencies: perf_loading_test_deps,
    include_directories: ['inc', 'version'],
    c_args: ['-DUSE_CLIENT=1', '-DUSE_REF=1', '-DFNTECH2_JOBS_TEST_ONLY=1'],
    install: false,
  )
  test('perf_loading_tests', perf_loading_tests)

  bot_core_tests = executable('bot_core_tests',
    'tests/bot_core_tests.cpp',
    dependencies: [bot_dep],
    include_directories: ['inc', 'src/bot', 'version'],
    cpp_args: bot_cpp_args,
    install: false,
  )
  test('bot_core_tests', bot_core_tests)

  bot_nav_tests = executable('bot_nav_tests',
    'tests/bot_nav_tests.cpp',
    dependencies: [bot_dep],
    include_directories: ['inc', 'src/bot', 'version'],
    cpp_args: bot_cpp_args,
    install: false,
  )
  test('bot_nav_tests', bot_nav_tests)

  bot_combat_tests = executable('bot_combat_tests',
    'tests/bot_combat_tests.cpp',
    dependencies: [bot_dep],
    include_directories: ['inc', 'src/bot', 'version'],
    cpp_args: bot_cpp_args,
    install: false,
  )
  test('bot_combat_tests', bot_combat_tests)

  test_platform_provider = shared_module('fntech2_test_platform_provider',
    'tests/online_fake_providers.c',
    include_directories: ['inc', 'version'],
    c_args: common_args + ['-DFNTECH2_TEST_PROVIDER_KIND=1'],
    install: false,
  )
  test_online_provider = shared_module('fntech2_test_online_provider',
    'tests/online_fake_providers.c',
    include_directories: ['inc', 'version'],
    c_args: common_args + ['-DFNTECH2_TEST_PROVIDER_KIND=2'],
    install: false,
  )
  test_bad_provider = shared_module('fntech2_test_bad_provider',
    'tests/online_fake_providers.c',
    include_directories: ['inc', 'version'],
    c_args: common_args + ['-DFNTECH2_TEST_PROVIDER_KIND=3'],
    install: false,
  )
  online_test_deps = [cc.find_library('m', required: false)]
  if win32
    online_test_deps += cc.find_library('ws2_32')
  else
    online_test_deps += [cc.find_library('dl', required: false), dependency('threads')]
  endif
  online_provider_tests = executable('online_provider_tests',
    'tests/online_provider_tests.c',
    'src/common/game_cvar_profile.c',
    'src/common/online.c',
    'src/q1/q1_net.c',
    'src/q1/q1_online.c',
    'src/common/sizebuf.c',
    'src/shared/shared.c',
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args + ['-DFNTECH2_ONLINE_TEST_ONLY=1', '-DUSE_SERVER=1'],
    dependencies: online_test_deps,
    install: false,
  )
  test('online_provider_tests', online_provider_tests,
    args: [
      test_platform_provider.full_path(),
      test_online_provider.full_path(),
      test_bad_provider.full_path(),
    ],
    depends: [test_platform_provider, test_online_provider, test_bad_provider],
  )

  presets_tests = executable('presets_tests',
    'tests/presets_tests.c',
    'src/client/presets.c',
    'src/common/game_cvar_profile.c',
    include_directories: ['inc', 'version'],
    c_args: ['-DFNTECH2_PRESETS_TEST_ONLY=1'],
    install: false,
  )
  test('presets_tests', presets_tests)

  audio_hotplug_tests = executable('audio_hotplug_tests',
    'tests/audio_hotplug_tests.c',
    'src/client/sound/qal_hotplug.c',
    'src/client/sound/acoustics.c',
    'src/client/sound/audio_zones.c',
    'src/client/sound/budget.c',
    'src/client/sound/stream_async.c',
    'src/client/sound/subtitles.c',
    include_directories: ['inc', 'src', 'version'],
    c_args: ['-DFNTECH2_SUBTITLES_PURE_ONLY=1'],
    dependencies: [cc.find_library('m', required: false), dependency('threads')],
    install: false,
  )
  test('audio_hotplug_tests', audio_hotplug_tests)

  music_compat_tests = executable('music_compat_tests',
    'tests/music_compat_tests.c',
    'src/client/sound/midi_synth.c',
    'src/client/sound/qal_hotplug.c',
    'src/common/sof_assets.c',
    'src/common/daikatana_assets.c',
    'src/common/math.c',
    'src/shared/shared.c',
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args,
    dependencies: [cc.find_library('m', required: false)],
    install: false,
  )
  test('music_compat_tests', music_compat_tests)

  if openal.found()
    audio_dsp_loopback_tests = executable('audio_dsp_loopback_tests',
      'tests/audio_dsp_loopback_tests.c',
      'src/client/sound/qal_hotplug.c',
      'src/client/sound/acoustics.c',
      include_directories: ['inc', 'src', 'version'],
      dependencies: [openal, cc.find_library('m', required: false)],
      install: false,
    )
    test('audio_dsp_loopback_tests', audio_dsp_loopback_tests)
  endif

  gamepad_motion_tests = executable('gamepad_motion_tests',
    'tests/gamepad_motion_tests.c',
    'src/client/gamepad_motion.c',
    'src/client/input_policy.c',
    include_directories: ['inc', 'src', 'version'],
    dependencies: [cc.find_library('m', required: false)],
    install: false,
  )
  test('gamepad_motion_tests', gamepad_motion_tests)

  if sdl3.found()
    gamepad_virtual_tests = executable('gamepad_virtual_tests',
      'tests/gamepad_virtual_tests.c',
      'src/client/input_policy.c',
      include_directories: ['inc', 'src', 'version'],
      dependencies: [sdl3, cc.find_library('m', required: false)],
      install: false,
    )
    test('gamepad_virtual_tests', gamepad_virtual_tests)
  endif

  core_features_deps = [cc.find_library('m', required: false)]
  if win32
    core_features_deps += [
      cc.find_library('user32'),
      cc.find_library('gdi32'),
      cc.find_library('shell32'),
    ]
  endif
  core_features_tests = executable('core_features_tests',
    'tests/core_features_tests.c',
    'src/client/vid_policy.c',
    'src/client/mod_config.c',
    'src/common/cmodel.c',
    'src/common/crc.c',
    'src/common/game_icon.cpp',
    game_icons_embed_c,
    'src/common/game_profile.cpp',
    'src/common/game_theme_palette.c',
    'src/common/math.c',
    'src/common/mem_budget.c',
    'src/common/q2_expansions.c',
    'src/common/storage.c',
    'src/shared/shared.c',
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args + ['-DUSE_CLIENT=1', '-DFNTECH2_STORAGE_TEST_ONLY=1'],
    cpp_args: ['-DFNTECH2_GAME_PROFILE_TEST_ONLY=1'],
    dependencies: core_features_deps,
    install: false,
  )
  test('core_features_tests', core_features_tests)

  prompt_tests = executable('prompt_tests',
    'tests/prompt_tests.c',
    'src/common/console_privacy.c',
    'src/common/prompt.c',
    'src/common/field.c',
    'src/shared/shared.c',
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args + ['-DUSE_SERVER=1'],
    dependencies: [cc.find_library('m', required: false)],
    install: false,
  )
  test('prompt_tests', prompt_tests)

  sidecar_pkg_deps = [cc.find_library('m', required: false)]
  sidecar_pkg_c_args = common_args + ['-DFNTECH2_SIDECAR_TEST_ONLY=1']
  if zlib.found()
    sidecar_pkg_deps += zlib
    sidecar_pkg_c_args += ['-DUSE_ZLIB=1']
  endif
  sidecar_pkg_tests = executable('sidecar_pkg_tests',
    'tests/sidecar_pkg_tests.c',
    'src/common/sidecar_pkg.c',
    include_directories: ['inc', 'src', 'version'],
    c_args: sidecar_pkg_c_args,
    dependencies: sidecar_pkg_deps,
    install: false,
  )
  test('sidecar_pkg_tests', sidecar_pkg_tests)

  window_management_tests = executable('window_management_tests',
    'tests/window_management_tests.c',
    'src/client/vid_policy.c',
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args + ['-DUSE_CLIENT=1'],
    dependencies: [cc.find_library('m', required: false)],
    install: false,
  )
  test('window_management_tests', window_management_tests)

  menu_blur_tests = executable('menu_blur_tests',
    'tests/menu_blur_tests.c',
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args,
    dependencies: [cc.find_library('m', required: false)],
    install: false,
  )
  test('menu_blur_tests', menu_blur_tests)

  q2mp_comp_tests = executable('q2mp_comp_tests',
    'tests/q2mp_comp_tests.c',
    'src/common/comp_policy.c',
    'src/client/comp_mp.c',
    'src/client/mumble_link.c',
    'src/server/antilag.c',
    include_directories: ['inc', 'src', 'version'],
    c_args: common_args + [
      '-DFNTECH2_COMP_MP_PURE_ONLY=1',
      '-DFNTECH2_MUMBLE_LINK_PURE_ONLY=1',
      '-DFNTECH2_ANTILAG_PURE_ONLY=1',
    ],
    dependencies: [cc.find_library('m', required: false)],
    install: false,
  )
  test('q2mp_comp_tests', q2mp_comp_tests)

  if rmlui_built
    rmlui_core_tests = executable('rmlui_core_tests',
      'tests/rmlui_core_tests.cpp',
      'src/client/presets.c',
      'src/common/aspect.c',
      'src/common/game_cvar_profile.c',
      'src/common/game_theme_palette.c',
      'src/common/game_ui_spec.c',
      dependencies: [rmlui_runtime_dep],
      include_directories: ['inc', 'src/client/ui_rmlui', 'version'],
      c_args: ['-DFNTECH2_PRESETS_TEST_ONLY=1'],
      cpp_args: rmlui_cpp_args,
      install: false,
    )
    test('rmlui_core_tests', rmlui_core_tests)

    rmlui_bench = executable('rmlui_bench',
      'tests/rmlui_bench.cpp',
      'src/client/presets.c',
      'src/common/aspect.c',
      'src/common/game_cvar_profile.c',
      'src/common/game_theme_palette.c',
      'src/common/game_ui_spec.c',
      dependencies: [rmlui_runtime_dep],
      include_directories: ['inc', 'src/client/ui_rmlui', 'version'],
      c_args: ['-DFNTECH2_PRESETS_TEST_ONLY=1'],
      cpp_args: rmlui_cpp_args,
      install: false,
    )
  endif
endif

config.set('REVISION',            0)
config.set_quoted('VERSION',      meson.project_version())
config.set_quoted('CPUSTRING',    cpu)
config.set_quoted('BUILDSTRING',  sys)
config.set_quoted('BASEGAME',     get_option('base-game'))
config.set_quoted('DEFGAME',      get_option('default-game'))
if not win32
  config.set_quoted('DATADIR',    datadir)
  config.set_quoted('LIBDIR',     libdir)
  config.set_quoted('HOMEDIR',    homedir)
  if default_prefix != ''
    config.set_quoted('DEFAULT_PREFIX', default_prefix)
  endif
endif
config.set_quoted('R_TEXTURE_FORMATS', ' '.join(texture_formats))
config.set_quoted('VID_GEOMETRY', get_option('vid-geometry'))
config.set_quoted('VID_MODELIST', get_option('vid-modelist'))

config.set10('USE_AUTOREPLY',     get_option('auto-reply'))
config.set10('USE_DEBUG',         get_option('debug'))
config.set10('USE_FPS',           get_option('variable-fps'))
config.set10('USE_GLES',          get_option('opengl-es1'))
config.set10('USE_ICMP',          get_option('icmp-errors').require(win32 or cc.has_header('linux/errqueue.h')).allowed())
config.set10('USE_MD3',           get_option('md3'))
config.set10('USE_MD5',           get_option('md5'))
config.set10('USE_MEMORY_TRACES', get_option('memory-traces'))
config.set10('USE_PACKETDUP',     get_option('packetdup-hack'))
config.set10('USE_TGA',           get_option('tga'))
config.set10('USE_' + host_machine.endian().to_upper() + '_ENDIAN', true)

if host_machine.system() == 'darwin'
  config.set_quoted('DEFGLPROFILE', 'gl3.2')
elif get_option('opengl-es1')
  config.set_quoted('DEFGLPROFILE', 'es1')
else
  config.set_quoted('DEFGLPROFILE', '')
endif

# protocol extensions are always on
config.set10('USE_PROTOCOL_EXTENSIONS', true)

if not win32
  have_backtrace = cc.has_header('execinfo.h') and cc.has_function('backtrace')
  config.set10('HAVE_BACKTRACE',  have_backtrace)
endif
config.set10('HAVE_MALLOC_H', cc.has_header('malloc.h'))
# new game API flag is *always on* for engine,
# and can be enabled here for game as well
if get_option('game-new-api')
  config.set10('USE_NEW_GAME_API', true)
endif

configure_file(output: 'config.h', configuration: config)

if system_wide
  summary({'datadir': datadir, 'libdir': libdir, 'homedir': homedir}, section: 'Directories')
endif

summary({
  'anticheat-server'   : config.get('USE_AC_SERVER', '') != '',
  'auto-reply'         : config.get('USE_AUTOREPLY', 0) != 0,
  'avcodec'            : config.get('USE_AVCODEC', 0) != 0,
  'client-gtv'         : config.get('USE_CLIENT_GTV', 0) != 0,
  'client-ui'          : config.get('USE_UI', 0) != 0,
  'debug'              : config.get('USE_DEBUG', 0) != 0,
  'game-abi-hack'      : config.get('USE_GAME_ABI_HACK', 0) != 0,
  'game-new-api'       : config.get('USE_NEW_GAME_API', 0) != 0,
  'icmp-errors'        : config.get('USE_ICMP', 0) != 0,
  'launcher'           : launcher_built,
  'libcurl'            : config.get('USE_CURL', 0) != 0,
  'libjpeg'            : config.get('USE_JPG', 0) != 0,
  'libpng'             : config.get('USE_PNG', 0) != 0,
  'md3'                : config.get('USE_MD3', 0) != 0,
  'md5'                : config.get('USE_MD5', 0) != 0,
  'memory-traces'      : config.get('USE_MEMORY_TRACES', 0) != 0,
  'mvd-client'         : config.get('USE_MVD_CLIENT', 0) != 0,
  'mvd-server'         : config.get('USE_MVD_SERVER', 0) != 0,
  'openal'             : config.get('USE_OPENAL', 0) != 0,
  'packetdup-hack'     : config.get('USE_PACKETDUP', 0) != 0,
  'rmlui'              : config.get('USE_RMLUI', 0) != 0,
  'save-games'         : config.get('USE_SAVEGAMES', 0) != 0,
  'sdl3'               : config.get('USE_SDL', '') != '',
  'software-sound'     : config.get('USE_SNDDMA', 0) != 0,
  'system-console'     : config.get('USE_SYSCON', 0) != 0,
  'tests'              : config.get('USE_TESTS', 0) != 0,
  'tga'                : config.get('USE_TGA', 0) != 0,
  'variable-fps'       : config.get('USE_FPS', 0) != 0,
  'vulkan'             : config.get('USE_VULKAN', 0) != 0,
  'wayland'            : config.get('USE_WAYLAND', 0) != 0,
  'windows-crash-dumps': config.get('USE_DBGHELP', 0) != 0,
  'windows-egl'        : config.get('USE_WIN32EGL', 0) != 0,
  'windows-service'    : config.get('USE_WINSVC', '') != '',
  'x11'                : config.get('USE_X11', 0) != 0,
  'zlib'               : config.get('USE_ZLIB', 0) != 0,
  }, section: 'Features', bool_yn: true)
