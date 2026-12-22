from __future__ import annotations

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def _read_rmlui_cpp() -> str:
    return "\n".join(
        (ROOT / "src" / "client" / "ui_rmlui" / name).read_text(encoding="utf-8")
        for name in ("rml_runtime.cpp", "rml_screens.cpp", "rml_settings_catalog.cpp")
    )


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


def test_aud02_openal_hotplug_spatial_and_soundtrack_contracts() -> None:
    qal_c = (ROOT / "src" / "client" / "sound" / "qal.c").read_text(encoding="utf-8")
    al_c = (ROOT / "src" / "client" / "sound" / "al.c").read_text(encoding="utf-8")
    ogg_c = (ROOT / "src" / "client" / "sound" / "ogg.c").read_text(encoding="utf-8")
    entities_c = (ROOT / "src" / "client" / "entities.c").read_text(encoding="utf-8")
    menu = (ROOT / "src" / "client" / "ui" / "q2pro.menu").read_text(encoding="utf-8")
    rml_cpp = _read_rmlui_cpp()

    # Live hotplug extensions and clean unregister on shutdown
    assert "ALC_SOFT_system_events" in qal_c
    assert "ALC_EXT_disconnect" in qal_c
    assert "alcReopenDeviceSOFT" in qal_c
    assert "alcResetDeviceSOFT" in qal_c
    assert "qal_unregister_system_events();" in qal_c
    assert "QAL_PollHotplug(" in al_c

    # Spatial controls: Doppler + classic BSP nearest-point sound origin
    assert 's_doppler = Cvar_Get("s_doppler"' in al_c
    assert "qalDopplerFactor(" in al_c
    assert "S_ComputeBModelSoundOrigin(" in entities_c
    assert "S_UseNearestBspSoundOrigin()" in entities_c

    # Soundtrack ergonomics: ogg_ignoretrack0, ogg_showtrack, prev/next/list, Now Playing
    assert 'ogg_ignoretrack0 = Cvar_Get("ogg_ignoretrack0"' in ogg_c
    assert 'ogg_showtrack = Cvar_Get("ogg_showtrack"' in ogg_c
    assert "OGG_GetNowPlaying(" in ogg_c
    assert '"prev"' in ogg_c and '"list"' in ogg_c

    # Exposed in both Classic and Modern Settings UIs
    for token in ('audiodevice "output device" al_device', "al_hrtf", "al_reverb", "s_doppler", "s_bsp_soundpos", "ogg_ignoretrack0", "ogg_showtrack"):
        assert token in menu, f"Classic Sound Setup missing {token}"
    for token in ('"al_device"', '"al_hrtf"', '"al_reverb"', '"s_doppler"', '"s_bsp_soundpos"', '"ogg_ignoretrack0"', '"ogg_showtrack"'):
        assert token in rml_cpp, f"Modern RmlUi Settings missing {token}"


def test_aud03_spatial_acoustics_speaker_modes_and_audio_zones_contracts() -> None:
    qal_c = (ROOT / "src" / "client" / "sound" / "qal.c").read_text(encoding="utf-8")
    al_c = (ROOT / "src" / "client" / "sound" / "al.c").read_text(encoding="utf-8")
    dma_c = (ROOT / "src" / "client" / "sound" / "dma.c").read_text(encoding="utf-8")
    presets_c = (ROOT / "src" / "client" / "presets.c").read_text(encoding="utf-8")
    menu = (ROOT / "src" / "client" / "ui" / "q2pro.menu").read_text(encoding="utf-8")
    rml_cpp = _read_rmlui_cpp()
    compiler_c = (ROOT / "tools" / "audiozones" / "fntech2_audiozonesc.c").read_text(encoding="utf-8")

    # Speaker output modes & named HRTF profiles
    assert 's_alOutputMode = Cvar_Get("s_alOutputMode"' in qal_c
    assert 's_alHrtfId = Cvar_Get("s_alHrtfId"' in qal_c
    assert "ALC_SOFT_output_mode" in qal_c
    assert "alcGetStringiSOFT" in qal_c
    assert "s_alListHrtfs" in al_c

    # Wall/door/liquid occlusion, air absorption, Doppler aliases, .azb zones & UI dry bus
    for token in (
        'Cvar_Get("s_alOcclusion"',
        'Cvar_Get("s_alOcclusionStrength"',
        'Cvar_Get("s_alAirAbsorption"',
        'Cvar_Get("s_alAudioZones"',
        'Cvar_Get("s_alDopplerFactor"',
        'Cvar_Get("s_alDopplerSpeed"',
        "AL_AIR_ABSORPTION_FACTOR",
        "AL_METERS_PER_UNIT",
        "SND_BUS_UI_DRY",
        "AZB_Evaluate(",
        "s_alZoneInfo",
        "S_Acoustics_ComputeFilter(",
    ):
        assert token in al_c, f"al.c missing AUD-03 token: {token}"

    assert "SND_BUS_UI_DRY" in dma_c
    assert '"s_alOcclusion"' in presets_c
    assert '"s_alAirAbsorption"' in presets_c

    # Offline BSP acoustic zone compiler supports Q2 IBSP, Q2RE QBSP, Q1 BSP29/BSP2, audit & dump
    for token in ("--from-bsp", "--audit", "--dump", "--merge", "AZB_SerializeBinary", "AZB_Audit"):
        assert token in compiler_c, f"fntech2_audiozonesc.c missing {token}"

    # UI exposure
    for token in ("s_alOutputMode", "s_alOcclusion", "s_alOcclusionStrength", "s_alAirAbsorption", "s_alAudioZones"):
        assert token in menu, f"Classic Sound Setup missing AUD-03 {token}"
        assert f'"{token}"' in rml_cpp, f"Modern RmlUi Settings missing AUD-03 {token}"


def test_aud04_memory_budget_async_stream_and_subtitles_contracts() -> None:
    main_c = (ROOT / "src" / "client" / "sound" / "main.c").read_text(encoding="utf-8")
    ogg_c = (ROOT / "src" / "client" / "sound" / "ogg.c").read_text(encoding="utf-8")
    sub_c = (ROOT / "src" / "client" / "sound" / "subtitles.c").read_text(encoding="utf-8")
    sdl_c = (ROOT / "src" / "unix" / "video" / "sdl.c").read_text(encoding="utf-8")
    screen_c = (ROOT / "src" / "client" / "screen.c").read_text(encoding="utf-8")
    hud_rml = (ROOT / "src" / "client" / "ui_rmlui" / "assets" / "hud.rml").read_text(encoding="utf-8")
    menu = (ROOT / "src" / "client" / "ui" / "q2pro.menu").read_text(encoding="utf-8")
    rml_cpp = _read_rmlui_cpp()

    # Audio memory budget, listSounds, snd_trim, S_TrimMemory, SDL_EVENT_LOW_MEMORY
    for token in ('Cvar_Get("s_memoryBudgetMB"', 'Cvar_Get("s_dialogueVolume"', '"listSounds"', '"snd_trim"', "S_TrimMemory("):
        assert token in main_c, f"sound/main.c missing AUD-04 token: {token}"
    assert "SDL_EVENT_LOW_MEMORY" in sdl_c
    assert "S_TrimMemory(" in sdl_c

    # Worker-thread async Ogg/Vorbis stream decoding (upgraded to zero-copy Peek/Consume in AUD-05)
    for token in ('Cvar_Get("s_asyncStreamDecode"', "S_AsyncStream_Create(", "Jobs_SubmitList(", "S_AsyncStream_Push(", "S_AsyncStream_Peek(", "S_AsyncStream_Consume("):
        assert token in ogg_c, f"sound/ogg.c missing AUD-04/AUD-05 token: {token}"

    # Universal playback-driven dialogue subtitles
    for token in ('Cvar_Get("cl_subtitles"', 'Cvar_Get("cl_subtitles_hold"', 'Cvar_Get("cl_subtitles_scale"', "levelmsg.txt", "Loc_Localize("):
        assert token in sub_c, f"sound/subtitles.c missing AUD-04 token: {token}"
    assert "SCR_DrawSubtitles(" in screen_c
    assert 'id="hud-subtitles"' in hud_rml
    assert 'GetElementById("hud-subtitles")' in rml_cpp

    # UI exposure
    for token in ("s_dialogueVolume", "cl_subtitles", "s_asyncStreamDecode", "s_memoryBudgetMB"):
        assert token in menu, f"Classic Sound Setup missing AUD-04 {token}"
        assert f'"{token}"' in rml_cpp, f"Modern RmlUi Settings missing AUD-04 {token}"


def test_multigame_music_contracts() -> None:
    ogg_c = (ROOT / "src" / "client" / "sound" / "ogg.c").read_text(encoding="utf-8")
    al_c = (ROOT / "src" / "client" / "sound" / "al.c").read_text(encoding="utf-8")
    dma_c = (ROOT / "src" / "client" / "sound" / "dma.c").read_text(encoding="utf-8")
    cl_main_c = (ROOT / "src" / "client" / "main.c").read_text(encoding="utf-8")
    q1_cl_c = (ROOT / "src" / "q1" / "q1_cl_main.c").read_text(encoding="utf-8")
    qw_cl_c = (ROOT / "src" / "q1" / "qw_cl.c").read_text(encoding="utf-8")
    hw_cl_c = (ROOT / "src" / "q1" / "hw_cl.c").read_text(encoding="utf-8")
    hw_sv_c = (ROOT / "src" / "q1" / "hw_sv.c").read_text(encoding="utf-8")
    sof_c = (ROOT / "src" / "sof" / "sof_game.c").read_text(encoding="utf-8")
    sin_c = (ROOT / "src" / "server" / "sin_proxy" / "sin_proxy.c").read_text(encoding="utf-8")
    dk_c = (ROOT / "src" / "daikatana" / "dk_game.c").read_text(encoding="utf-8")
    anox_c = (ROOT / "src" / "anachronox" / "anox_rpg.c").read_text(encoding="utf-8")
    ufo_cpp = (ROOT / "src" / "ufoai" / "client" / "sound" / "s_fntech2.cpp").read_text(encoding="utf-8")

    # Instant volume control across OpenAL Soft & Software DMA
    assert "AL_StreamSetVolume" in al_c
    assert "DMA_SetRawVolume" in dma_c
    assert "S_SetRawVolume(" in ogg_c

    # Multi-format & multi-game backends in ogg.c
    for token in (
        "OGG_BACKEND_MIDI",
        "OGG_BACKEND_SOF_ADP",
        "S_MidiSynth_Create(",
        "SoF_ParseDMS(",
        "SoF_ADPStream_DecodeStereo(",
        "ogg_play_sin_mus(",
        "ogg_play_kmq2_vfs(",
        "add_rerelease_sibling_music_fallback(",
        "OGG_TryPlayTrackByName(",
        "OGG_PlayChainedTrack(",
        "OGG_OnSoundShutdown(",
        "OGG_SyncVolumeFromLegacy(",
        '"cd"',
        '"music"',
    ):
        assert token in ogg_c, f"ogg.c missing multi-game music token: {token}"

    # CL_RestartFilesystem reloads tracklist before starting music
    fs_restart_pos = cl_main_c.index("FS_Restart(total);")
    load_tl_pos = cl_main_c.index("OGG_LoadTrackList();", fs_restart_pos)
    prep_pos = cl_main_c.index("CL_PrepRefresh();", fs_restart_pos)
    assert load_tl_pos < prep_pos, "OGG_LoadTrackList must run before CL_PrepRefresh after FS_Restart"

    # Q1 / QW / Hexen II / HexenWorld disconnect stop, bgmtype, and worldspawn midi
    assert "Q1_CL_StopCDTrack();" in q1_cl_c
    assert "Q1_CL_StopCDTrack();" in qw_cl_c
    assert "Q1_CL_StopCDTrack();" in hw_cl_c
    assert "worldspawn.midi" in hw_sv_c
    assert "H2_BgmType_Changed" in q1_cl_c

    # SoF, SiN, Daikatana, Anachronox, and UFO:AI game integrations
    assert "g_sof.gi.configstring(CS_CDTRACK, g_sof.musicset)" in sof_c
    assert "gps->current_music_mood" in sin_c
    assert "DK_LookupMapMusicFromVsc(" in dk_c
    assert "anox_level.battle_music" in anox_c
    assert "OGG_SyncVolumeFromLegacy(" in ufo_cpp

    meson_src = (ROOT / "meson.build").read_text(encoding="utf-8")
    for opt in (
        "'flac_decoder=enabled'",
        "'flac_demuxer=enabled'",
        "'flac_parser=enabled'",
        "'mp3_decoder=enabled'",
        "'mp3float_decoder=enabled'",
        "'mp3_demuxer=enabled'",
        "'mpegaudio_parser=enabled'",
        "'opus_decoder=enabled'",
        "'opus_parser=enabled'",
        "'vorbis_decoder=enabled'",
        "'ogg_demuxer=enabled'",
        "'wav_demuxer=enabled'",
    ):
        assert opt in meson_src, f"Missing FFmpeg soundtrack codec option in meson.build: {opt}"


def test_aud05_optimizations_mix_quality_and_subtitle_hrtf_contracts() -> None:
    import json

    qal_c = (ROOT / "src" / "client" / "sound" / "qal.c").read_text(encoding="utf-8")
    al_c = (ROOT / "src" / "client" / "sound" / "al.c").read_text(encoding="utf-8")
    ogg_c = (ROOT / "src" / "client" / "sound" / "ogg.c").read_text(encoding="utf-8")
    mem_c = (ROOT / "src" / "client" / "sound" / "mem.c").read_text(encoding="utf-8")
    main_c = (ROOT / "src" / "client" / "sound" / "main.c").read_text(encoding="utf-8")
    sub_c = (ROOT / "src" / "client" / "sound" / "subtitles.c").read_text(encoding="utf-8")
    az_c = (ROOT / "src" / "client" / "sound" / "audio_zones.c").read_text(encoding="utf-8")
    compiler_c = (ROOT / "tools" / "audiozones" / "fntech2_audiozonesc.c").read_text(encoding="utf-8")
    hud_rml = (ROOT / "src" / "client" / "ui_rmlui" / "assets" / "hud.rml").read_text(encoding="utf-8")
    menu = (ROOT / "src" / "client" / "ui" / "q2pro.menu").read_text(encoding="utf-8")
    rml_cpp = _read_rmlui_cpp()
    ci_yml = (ROOT / ".github" / "workflows" / "build.yml").read_text(encoding="utf-8")
    build_md = (ROOT / "BUILD.md").read_text(encoding="utf-8")

    # 1. Occlusion smoothing fix, trace budgeting, EFX state cache, merged autosound acoustics
    for token in (
        'Cvar_Get("s_alOcclusionBudget"',
        "AL_PlanOcclusionBudget(",
        "AL_ApplyCachedEfxAndAir(",
        "AL_ApplyMergedAutosoundAcoustics(",
        "AL_BeginReverbTransition(",
        "AL_EXT_SOURCE_RADIUS",
        "S_Acoustics_SmoothVelocity(",
        "Q1_CL_GetEntitySnapshotVelocity(",
    ):
        assert token in al_c, f"al.c missing AUD-05 token: {token}"

    # 2. Zero-copy streaming, worker track open, fades, loop tags, parallel SFX preload
    assert "ogg_async_pop_buf" not in ogg_c, "ogg.c must remove intermediate ogg_async_pop_buf copy"
    for token in ("ogg_open_worker_fn", 'Cvar_Get("s_musicFadeMs"', "S_Acoustics_ParseMusicLoopTags("):
        assert token in ogg_c, f"ogg.c missing AUD-05 token: {token}"
    for token in ("S_PreloadRegisteredSounds(", "sfx_preload_worker_fn"):
        assert token in mem_c, f"mem.c missing AUD-05 token: {token}"

    # 3. Output limiter, priority stealing, dialogue ducking, live residency sync
    for token in ("ALC_SOFT_output_limiter", 'Cvar_Get("s_alOutputLimiter"', "ALC_MAX_AUXILIARY_SENDS"):
        assert token in qal_c, f"qal.c missing AUD-05 token: {token}"
    for token in ('Cvar_Get("s_dialogueDucking"', 'Cvar_Get("s_asyncSfxPreload"', "S_PickChannelForBus(", "S_SyncResidencyToRenderer(", "Com_GameSupportsDialogueDucking()"):
        assert token in main_c, f"main.c missing AUD-05 token: {token}"
    duck_fn = main_c.split("float S_GetDialogueDuckGain(void)", 1)[1].split("}", 1)[0]
    assert "if (!Com_GameSupportsDialogueDucking())" in duck_fn and "return 1.0f;" in duck_fn
    assert "if (!Com_GameSupportsDialogueDucking()) {" in main_c
    assert "SETTINGS_DEP_DIALOGUE_DUCKING" in rml_cpp

    # 4. Multi-line RmlUi subtitles, directional captions, named HRTF UI, playable-leaf AZB audit, Linux deps
    assert 'Cvar_Get("cl_subtitles_directional"' in sub_c
    assert "S_Subtitle_ComputeDirectionHint(" in sub_c
    # The retained HUD writes plain text into fixed rows, including literal < and > cues.
    assert re.findall(r'id="hud-sub-(\d+)"', hud_rml) == ["0", "1", "2", "3"]
    assert '"hud-sub-%d"' in rml_cpp
    assert "set_plain_text(hd.sub_line[i]" in rml_cpp
    assert 'audiohrtf "HRTF profile" s_alHrtfId' in menu
    for token in ('"s_alHrtfId"', '"s_alOutputLimiter"', '"s_dialogueDucking"', '"cl_subtitles_directional"', '"s_musicFadeMs"', '"s_asyncSfxPreload"'):
        assert token in rml_cpp, f"Modern RmlUi Settings missing AUD-05 {token}"
    assert "AZB_AuditWithPoints(" in az_c
    assert "playable_leaf_coverage" in compiler_c
    assert "libpulse-dev" in ci_yml and "libasound2-dev" in ci_yml
    assert "libpulse-dev" in build_md and "libasound2-dev" in build_md

    # Starter clean-room caption templates parse cleanly
    for fname in ("q2.json", "q1.json"):
        p = ROOT / "docs" / "fntech2" / "captions" / fname
        assert p.exists(), f"missing clean-room starter caption pack {p}"
        parsed = json.loads(p.read_text(encoding="utf-8"))
        assert isinstance(parsed.get("entries"), dict) and len(parsed["entries"]) >= 10


def test_unfocused_audio_silencing_contracts() -> None:
    main_c = (ROOT / "src" / "client" / "sound" / "main.c").read_text(encoding="utf-8")
    al_c = (ROOT / "src" / "client" / "sound" / "al.c").read_text(encoding="utf-8")
    dma_c = (ROOT / "src" / "client" / "sound" / "dma.c").read_text(encoding="utf-8")
    sdl_snd_c = (ROOT / "src" / "unix" / "sound" / "sdl.c").read_text(encoding="utf-8")
    dsound_c = (ROOT / "src" / "windows" / "dsound.c").read_text(encoding="utf-8")
    wave_c = (ROOT / "src" / "windows" / "wave.c").read_text(encoding="utf-8")
    win_client_c = (ROOT / "src" / "windows" / "client.c").read_text(encoding="utf-8")
    menu = (ROOT / "src" / "client" / "ui" / "q2pro.menu").read_text(encoding="utf-8")
    rml_cpp = _read_rmlui_cpp()
    q1_menu_c = (ROOT / "src" / "q1" / "q1_menu.c").read_text(encoding="utf-8")
    h2_menu_c = (ROOT / "src" / "q1" / "h2_menu.c").read_text(encoding="utf-8")
    cvars_md = (ROOT / "docs" / "CVARS.md").read_text(encoding="utf-8")

    # Enabled by default (s_auto_focus="2", s_muteWhenUnfocused="1") and enforced at S_Init even when unfocused
    assert 's_auto_focus = Cvar_Get("s_auto_focus", "2", CVAR_ARCHIVE);' in main_c
    assert 's_muteWhenUnfocused = Cvar_Get("s_muteWhenUnfocused", "1", CVAR_NOARCHIVE);' in main_c
    assert "S_InitFocusPolicyCvars();" in main_c
    assert "S_ApplyActivation(true);" in main_c
    assert "S_ShouldAudioBeActive(cls.active, level)" in main_c
    assert "Sound focus policy:" in main_c

    # OpenAL silences listener gain (including EFX reverb tails) whenever unfocused
    assert "AL_UpdateListenerGain(" in al_c
    assert "(s_active && s_volume)" in al_c

    # Software DMA backends stop/pause cleanly on focus loss
    assert "S_StopAllSounds();" in dma_c.split("static void DMA_Activate(void)", 1)[1].split("}", 1)[0]
    assert "SDL_ClearAudioStream(audio_stream);" in sdl_snd_c
    assert "if (!pDSBuf && !DS_CreateBuffers())" in dsound_c
    assert "waveOutPause(hWaveOut);" in wave_c and "waveOutRestart(hWaveOut);" in wave_c

    # Win32 updates focus state if minimized while already unfocused
    assert "if (IsIconic(wnd)) {" in win_client_c and "CL_Activate(ACT_MINIMIZED);" in win_client_c

    # Exposed cleanly across Classic UI, Modern RmlUi, Q1, Hexen II, and CVar docs
    assert 'values "silence on unfocus" s_auto_focus "off" "minimized only" "on"' in menu
    assert '"Silence When Unfocused"' in rml_cpp
    assert "s_muteWhenUnfocused" in rml_cpp
    assert '"Silence Unfocused"' in q1_menu_c
    assert '"MUTE UNFOCUSED: %s"' in h2_menu_c
    assert "`s_muteWhenUnfocused` / `s_auto_focus`" in cvars_md
