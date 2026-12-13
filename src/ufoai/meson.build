# UFO: Alien Invasion 2.5 runtime libraries (GPL-2.0-or-later)
# Adapted for fnTech2 from https://github.com/ufoaiorg/ufoai (branch ufoai_2.5).

ufoai_common_src = [
  'ufoai_host.cpp',
  'common/binaryexpressionparser.cpp',
  'common/bsp.cpp',
  'common/cmd.cpp',
  'common/cmodel.cpp',
  'common/common.cpp',
  'common/cvar.cpp',
  'common/dbuffer.cpp',
  'common/files.cpp',
  'common/grid.cpp',
  'common/http.cpp',
  'common/ioapi.cpp',
  'common/list.cpp',
  'common/md4.cpp',
  'common/md5.cpp',
  'common/mem.cpp',
  'common/msg.cpp',
  'common/net.cpp',
  'common/netpack.cpp',
  'common/pqueue.cpp',
  'common/routing.cpp',
  'common/scripts.cpp',
  'common/sha1.cpp',
  'common/sha2.cpp',
  'common/tracing.cpp',
  'common/unzip.cpp',
  'common/xml.cpp',
  'game/chr_shared.cpp',
  'game/inv_shared.cpp',
  'game/inventory.cpp',
  'game/q_shared.cpp',
  'server/sv_ccmds.cpp',
  'server/sv_game.cpp',
  'server/sv_init.cpp',
  'server/sv_log.cpp',
  'server/sv_main.cpp',
  'server/sv_mapcycle.cpp',
  'server/sv_rma.cpp',
  'server/sv_send.cpp',
  'server/sv_user.cpp',
  'server/sv_world.cpp',
  'shared/aabb.cpp',
  'shared/byte.cpp',
  'shared/entitiesdef.cpp',
  'shared/images.cpp',
  'shared/infostring.cpp',
  'shared/mathlib.cpp',
  'shared/mathlib_extra.cpp',
  'shared/parse.cpp',
  'shared/shared.cpp',
  'shared/stringhunk.cpp',
  'shared/utf8.cpp',
]

ufoai_client_src = [
  'client/battlescape/cl_actor.cpp',
  'client/battlescape/cl_battlescape.cpp',
  'client/battlescape/cl_camera.cpp',
  'client/battlescape/cl_hud.cpp',
  'client/battlescape/cl_hud_callbacks.cpp',
  'client/battlescape/cl_localentity.cpp',
  'client/battlescape/cl_parse.cpp',
  'client/battlescape/cl_particle.cpp',
  'client/battlescape/cl_radar.cpp',
  'client/battlescape/cl_spawn.cpp',
  'client/battlescape/cl_ugv.cpp',
  'client/battlescape/cl_view.cpp',
  'client/battlescape/events/e_main.cpp',
  'client/battlescape/events/e_parse.cpp',
  'client/battlescape/events/e_server.cpp',
  'client/battlescape/events/event/actor/e_event_actoradd.cpp',
  'client/battlescape/events/event/actor/e_event_actorappear.cpp',
  'client/battlescape/events/event/actor/e_event_actorclientaction.cpp',
  'client/battlescape/events/event/actor/e_event_actordie.cpp',
  'client/battlescape/events/event/actor/e_event_actorendshot.cpp',
  'client/battlescape/events/event/actor/e_event_actormove.cpp',
  'client/battlescape/events/event/actor/e_event_actorreactionfireaddtarget.cpp',
  'client/battlescape/events/event/actor/e_event_actorreactionfirechange.cpp',
  'client/battlescape/events/event/actor/e_event_actorreactionfireremovetarget.cpp',
  'client/battlescape/events/event/actor/e_event_actorreactionfiretargetupdate.cpp',
  'client/battlescape/events/event/actor/e_event_actorreservationchange.cpp',
  'client/battlescape/events/event/actor/e_event_actorresetclientaction.cpp',
  'client/battlescape/events/event/actor/e_event_actorrevitalised.cpp',
  'client/battlescape/events/event/actor/e_event_actorshoot.cpp',
  'client/battlescape/events/event/actor/e_event_actorshoothidden.cpp',
  'client/battlescape/events/event/actor/e_event_actorstartshoot.cpp',
  'client/battlescape/events/event/actor/e_event_actorstatechange.cpp',
  'client/battlescape/events/event/actor/e_event_actorstats.cpp',
  'client/battlescape/events/event/actor/e_event_actorthrow.cpp',
  'client/battlescape/events/event/actor/e_event_actorturn.cpp',
  'client/battlescape/events/event/actor/e_event_actorwound.cpp',
  'client/battlescape/events/event/inventory/e_event_invadd.cpp',
  'client/battlescape/events/event/inventory/e_event_invammo.cpp',
  'client/battlescape/events/event/inventory/e_event_invdel.cpp',
  'client/battlescape/events/event/inventory/e_event_invreload.cpp',
  'client/battlescape/events/event/player/e_event_centerview.cpp',
  'client/battlescape/events/event/player/e_event_doendround.cpp',
  'client/battlescape/events/event/player/e_event_endroundannounce.cpp',
  'client/battlescape/events/event/player/e_event_reset.cpp',
  'client/battlescape/events/event/player/e_event_results.cpp',
  'client/battlescape/events/event/player/e_event_startgame.cpp',
  'client/battlescape/events/event/world/e_event_addbrushmodel.cpp',
  'client/battlescape/events/event/world/e_event_addedict.cpp',
  'client/battlescape/events/event/world/e_event_cameraappear.cpp',
  'client/battlescape/events/event/world/e_event_doorclose.cpp',
  'client/battlescape/events/event/world/e_event_dooropen.cpp',
  'client/battlescape/events/event/world/e_event_entappear.cpp',
  'client/battlescape/events/event/world/e_event_entdestroy.cpp',
  'client/battlescape/events/event/world/e_event_entperish.cpp',
  'client/battlescape/events/event/world/e_event_explode.cpp',
  'client/battlescape/events/event/world/e_event_particleappear.cpp',
  'client/battlescape/events/event/world/e_event_particlespawn.cpp',
  'client/battlescape/events/event/world/e_event_sound.cpp',
  'client/cgame/campaign/aliencargo.cpp',
  'client/cgame/campaign/aliencontainment.cpp',
  'client/cgame/campaign/cl_game_campaign.cpp',
  'client/cgame/campaign/cp_aircraft.cpp',
  'client/cgame/campaign/cp_aircraft_callbacks.cpp',
  'client/cgame/campaign/cp_airfight.cpp',
  'client/cgame/campaign/cp_alien_interest.cpp',
  'client/cgame/campaign/cp_alienbase.cpp',
  'client/cgame/campaign/cp_aliencont.cpp',
  'client/cgame/campaign/cp_aliencont_callbacks.cpp',
  'client/cgame/campaign/cp_auto_mission.cpp',
  'client/cgame/campaign/cp_base.cpp',
  'client/cgame/campaign/cp_base_callbacks.cpp',
  'client/cgame/campaign/cp_basedefence_callbacks.cpp',
  'client/cgame/campaign/cp_building.cpp',
  'client/cgame/campaign/cp_campaign.cpp',
  'client/cgame/campaign/cp_capacity.cpp',
  'client/cgame/campaign/cp_cgame_callbacks.cpp',
  'client/cgame/campaign/cp_employee.cpp',
  'client/cgame/campaign/cp_employee_callbacks.cpp',
  'client/cgame/campaign/cp_event.cpp',
  'client/cgame/campaign/cp_event_callbacks.cpp',
  'client/cgame/campaign/cp_fightequip_callbacks.cpp',
  'client/cgame/campaign/cp_geoscape.cpp',
  'client/cgame/campaign/cp_hospital.cpp',
  'client/cgame/campaign/cp_hospital_callbacks.cpp',
  'client/cgame/campaign/cp_installation.cpp',
  'client/cgame/campaign/cp_installation_callbacks.cpp',
  'client/cgame/campaign/cp_mapfightequip.cpp',
  'client/cgame/campaign/cp_market.cpp',
  'client/cgame/campaign/cp_market_callbacks.cpp',
  'client/cgame/campaign/cp_messageoptions.cpp',
  'client/cgame/campaign/cp_messageoptions_callbacks.cpp',
  'client/cgame/campaign/cp_messages.cpp',
  'client/cgame/campaign/cp_mission_callbacks.cpp',
  'client/cgame/campaign/cp_mission_triggers.cpp',
  'client/cgame/campaign/cp_missions.cpp',
  'client/cgame/campaign/cp_nation.cpp',
  'client/cgame/campaign/cp_overlay.cpp',
  'client/cgame/campaign/cp_parse.cpp',
  'client/cgame/campaign/cp_popup.cpp',
  'client/cgame/campaign/cp_produce.cpp',
  'client/cgame/campaign/cp_produce_callbacks.cpp',
  'client/cgame/campaign/cp_radar.cpp',
  'client/cgame/campaign/cp_rank.cpp',
  'client/cgame/campaign/cp_research.cpp',
  'client/cgame/campaign/cp_research_callbacks.cpp',
  'client/cgame/campaign/cp_save.cpp',
  'client/cgame/campaign/cp_statistics.cpp',
  'client/cgame/campaign/cp_team.cpp',
  'client/cgame/campaign/cp_team_callbacks.cpp',
  'client/cgame/campaign/cp_time.cpp',
  'client/cgame/campaign/cp_transfer.cpp',
  'client/cgame/campaign/cp_transfer_callbacks.cpp',
  'client/cgame/campaign/cp_ufo.cpp',
  'client/cgame/campaign/cp_ufopedia.cpp',
  'client/cgame/campaign/cp_uforecovery.cpp',
  'client/cgame/campaign/cp_uforecovery_callbacks.cpp',
  'client/cgame/campaign/cp_xvi.cpp',
  'client/cgame/campaign/missions/cp_mission_baseattack.cpp',
  'client/cgame/campaign/missions/cp_mission_buildbase.cpp',
  'client/cgame/campaign/missions/cp_mission_harvest.cpp',
  'client/cgame/campaign/missions/cp_mission_intercept.cpp',
  'client/cgame/campaign/missions/cp_mission_recon.cpp',
  'client/cgame/campaign/missions/cp_mission_rescue.cpp',
  'client/cgame/campaign/missions/cp_mission_supply.cpp',
  'client/cgame/campaign/missions/cp_mission_terror.cpp',
  'client/cgame/campaign/missions/cp_mission_ufocarrier.cpp',
  'client/cgame/campaign/missions/cp_mission_xvi.cpp',
  'client/cgame/cl_game.cpp',
  'client/cgame/cl_game_team.cpp',
  'client/cgame/multiplayer/cl_game_multiplayer.cpp',
  'client/cgame/multiplayer/mp_callbacks.cpp',
  'client/cgame/multiplayer/mp_serverlist.cpp',
  'client/cgame/skirmish/cl_game_skirmish.cpp',
  'client/cinematic/cl_cinematic.cpp',
  'client/cinematic/cl_cinematic_roq.cpp',
  'client/cinematic/cl_sequence.cpp',
  'client/cl_console.cpp',
  'client/cl_i18n.cpp',
  'client/cl_inventory.cpp',
  'client/cl_inventory_callbacks.cpp',
  'client/cl_language.cpp',
  'client/cl_main.cpp',
  'client/cl_menu.cpp',
  'client/cl_screen.cpp',
  'client/cl_stubs_fntech2.cpp',
  'client/cl_team.cpp',
  'client/cl_tip.cpp',
  'client/cl_tutorials.cpp',
  'client/input/cl_input.cpp',
  'client/input/cl_keys.cpp',
  'client/renderer/r_entity.cpp',
  'client/renderer/r_fntech2.cpp',
  'client/renderer/r_font_ft2.cpp',
  'client/renderer/r_light.cpp',
  'client/renderer/r_material.cpp',
  'client/renderer/r_mesh_anim.cpp',
  'client/renderer/r_model.cpp',
  'client/renderer/r_model_alias.cpp',
  'client/renderer/r_model_brush.cpp',
  'client/renderer/r_model_md2.cpp',
  'client/renderer/r_model_md3.cpp',
  'client/renderer/r_model_obj.cpp',
  'client/sound/s_fntech2.cpp',
  'client/ui/node/ui_node_abstractnode.cpp',
  'client/ui/node/ui_node_abstractoption.cpp',
  'client/ui/node/ui_node_abstractscrollable.cpp',
  'client/ui/node/ui_node_abstractscrollbar.cpp',
  'client/ui/node/ui_node_abstractvalue.cpp',
  'client/ui/node/ui_node_bar.cpp',
  'client/ui/node/ui_node_base.cpp',
  'client/ui/node/ui_node_baseinventory.cpp',
  'client/ui/node/ui_node_battlescape.cpp',
  'client/ui/node/ui_node_button.cpp',
  'client/ui/node/ui_node_checkbox.cpp',
  'client/ui/node/ui_node_container.cpp',
  'client/ui/node/ui_node_controls.cpp',
  'client/ui/node/ui_node_data.cpp',
  'client/ui/node/ui_node_editor.cpp',
  'client/ui/node/ui_node_ekg.cpp',
  'client/ui/node/ui_node_geoscape.cpp',
  'client/ui/node/ui_node_image.cpp',
  'client/ui/node/ui_node_item.cpp',
  'client/ui/node/ui_node_linechart.cpp',
  'client/ui/node/ui_node_material_editor.cpp',
  'client/ui/node/ui_node_messagelist.cpp',
  'client/ui/node/ui_node_model.cpp',
  'client/ui/node/ui_node_option.cpp',
  'client/ui/node/ui_node_optionlist.cpp',
  'client/ui/node/ui_node_optiontree.cpp',
  'client/ui/node/ui_node_panel.cpp',
  'client/ui/node/ui_node_radar.cpp',
  'client/ui/node/ui_node_radiobutton.cpp',
  'client/ui/node/ui_node_rows.cpp',
  'client/ui/node/ui_node_selectbox.cpp',
  'client/ui/node/ui_node_sequence.cpp',
  'client/ui/node/ui_node_special.cpp',
  'client/ui/node/ui_node_spinner.cpp',
  'client/ui/node/ui_node_string.cpp',
  'client/ui/node/ui_node_tab.cpp',
  'client/ui/node/ui_node_tbar.cpp',
  'client/ui/node/ui_node_text.cpp',
  'client/ui/node/ui_node_text2.cpp',
  'client/ui/node/ui_node_textentry.cpp',
  'client/ui/node/ui_node_textlist.cpp',
  'client/ui/node/ui_node_texture.cpp',
  'client/ui/node/ui_node_timer.cpp',
  'client/ui/node/ui_node_todo.cpp',
  'client/ui/node/ui_node_video.cpp',
  'client/ui/node/ui_node_vscrollbar.cpp',
  'client/ui/node/ui_node_window.cpp',
  'client/ui/node/ui_node_zone.cpp',
  'client/ui/ui_actions.cpp',
  'client/ui/ui_behaviour.cpp',
  'client/ui/ui_components.cpp',
  'client/ui/ui_data.cpp',
  'client/ui/ui_dragndrop.cpp',
  'client/ui/ui_draw.cpp',
  'client/ui/ui_expression.cpp',
  'client/ui/ui_font.cpp',
  'client/ui/ui_input.cpp',
  'client/ui/ui_main.cpp',
  'client/ui/ui_node.cpp',
  'client/ui/ui_nodes.cpp',
  'client/ui/ui_parse.cpp',
  'client/ui/ui_popup.cpp',
  'client/ui/ui_render.cpp',
  'client/ui/ui_sound.cpp',
  'client/ui/ui_sprite.cpp',
  'client/ui/ui_timer.cpp',
  'client/ui/ui_tooltip.cpp',
  'client/ui/ui_windows.cpp',
  'client/web/web_cgame.cpp',
  'client/web/web_main.cpp',
]

ufoai_cpp_args = []
if avcodec.found() and avformat.found() and avutil.found() and swresample.found() and swscale.found()
  ufoai_cpp_args += '-DFNTECH2_USE_AVCODEC=1'
else
  ufoai_cpp_args += '-DFNTECH2_USE_AVCODEC=0'
endif

if cpp.get_id() == 'msvc'
  ufoai_cpp_args += [
    '/D_CRT_SECURE_NO_WARNINGS',
    '/D_CRT_NONSTDC_NO_WARNINGS',
    '/D_WINSOCK_DEPRECATED_NO_WARNINGS',
    '/DNOMINMAX',
    '/wd4018', # signed/unsigned mismatch
    '/wd4100', # unreferenced formal parameter
    '/wd4101', # unreferenced local variable
    '/wd4146', # unary minus on unsigned
    '/wd4200', # zero-sized array
    '/wd4244', # narrowing conversion
    '/wd4267', # size_t narrowing
    '/wd4297', # noexcept/throw mismatch
    '/wd4305', # truncation from double to float
    '/wd4309', # truncation of constant value
    '/wd4389', # signed/unsigned ==
    '/wd4456', # declaration hides previous local
    '/wd4457', # declaration hides function parameter
    '/wd4458', # declaration hides class member
    '/wd4459', # declaration hides global
    '/wd4701', # potentially uninitialized local
    '/wd4702', # unreachable code
    '/wd4706', # assignment within conditional
    '/wd4805', # unsafe bool/int mix
    '/wd4996', # deprecated POSIX names
  ]
else
  ufoai_cpp_args += cpp.get_supported_arguments([
    '-Wno-unused-parameter',
    '-Wno-unused-variable',
    '-Wno-sign-compare',
    '-Wno-format-truncation',
    '-Wno-format-overflow',
    '-Wno-missing-field-initializers',
    '-Wno-deprecated-declarations',
    '-Wno-strict-aliasing',
  ])
endif

ufoai_common_deps = [zlib]
if png.found()
  ufoai_common_deps += png
  ufoai_cpp_args += '-DHAVE_LIBPNG=1'
else
  ufoai_cpp_args += '-DHAVE_LIBPNG=0'
endif
if jpeg.found()
  ufoai_common_deps += jpeg
  ufoai_cpp_args += '-DHAVE_LIBJPEG=1'
else
  ufoai_cpp_args += '-DHAVE_LIBJPEG=0'
endif
if win32
  ufoai_common_deps += [
    cc.find_library('ws2_32'),
    cc.find_library('shell32'),
  ]
else
  ufoai_common_deps += [
    cc.find_library('m', required: false),
    cc.find_library('dl', required: false),
    dependency('threads'),
  ]
endif

ufoai_inc = include_directories('.', '../../inc', '../../version')

ufoai_common_lib = static_library('fntech2_ufoai_common',
  ufoai_common_src,
  dependencies:          ufoai_common_deps,
  include_directories:   ufoai_inc,
  gnu_symbol_visibility: 'hidden',
  cpp_args:              ufoai_cpp_args,
  install:               false,
)

ufoai_common_dep = declare_dependency(
  link_with:           ufoai_common_lib,
  include_directories: ufoai_inc,
  dependencies:        ufoai_common_deps,
)

ufoai_ded_stub_lib = static_library('fntech2_ufoai_ded_stub',
  ['server/sv_clientstub.cpp'],
  dependencies:          ufoai_common_deps,
  include_directories:   ufoai_inc,
  gnu_symbol_visibility: 'hidden',
  cpp_args:              ufoai_cpp_args,
  install:               false,
)

ufoai_ded_dep = declare_dependency(
  link_with:           [ufoai_common_lib, ufoai_ded_stub_lib],
  include_directories: ufoai_inc,
  dependencies:        ufoai_common_deps,
)

ufoai_freetype_dep = dependency('freetype2',
  default_options: fallback_opt + [
    'warning_level=0',
    'bzip2=disabled',
    'brotli=disabled',
    'harfbuzz=disabled',
    'png=disabled',
    'zlib=disabled',
    'tests=disabled',
  ],
  required:        get_option('build-client'),
)

ufoai_client_dep = disabler()
if get_option('build-client')
  ufoai_client_deps = ufoai_common_deps + [ufoai_freetype_dep]
  ufoai_client_lib = static_library('fntech2_ufoai_client',
    ufoai_client_src,
    dependencies:          ufoai_client_deps,
    include_directories:   ufoai_inc,
    gnu_symbol_visibility: 'hidden',
    cpp_args:              ufoai_cpp_args,
    install:               false,
  )
  ufoai_client_dep = declare_dependency(
    link_with:           [ufoai_common_lib, ufoai_client_lib],
    include_directories: ufoai_inc,
    dependencies:        ufoai_client_deps,
  )
endif
