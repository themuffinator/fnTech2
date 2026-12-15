/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum fntech2_profile_id_e {
    FNTECH2_PROFILE_INVALID = 0,
    FNTECH2_PROFILE_Q2,
    FNTECH2_PROFILE_Q2_DEMO,
    FNTECH2_PROFILE_Q2_TEST,
    FNTECH2_PROFILE_Q2RE,
    FNTECH2_PROFILE_GRAVITYBONE,
    FNTECH2_PROFILE_TFOL,
    FNTECH2_PROFILE_AQTION,
    FNTECH2_PROFILE_DDAY,
    FNTECH2_PROFILE_PAINTBALL2,
    FNTECH2_PROFILE_KINGPIN,
    FNTECH2_PROFILE_Q1,
    FNTECH2_PROFILE_Q1RE,
    FNTECH2_PROFILE_SIN,
    FNTECH2_PROFILE_HERETIC2,
    FNTECH2_PROFILE_DAIKATANA,
    FNTECH2_PROFILE_ANACHRONOX,
    FNTECH2_PROFILE_UFOAI,
    FNTECH2_PROFILE_SOF,
    FNTECH2_PROFILE_HEXEN2,
    FNTECH2_PROFILE_KMQ2,
    FNTECH2_PROFILE_QW,
    FNTECH2_PROFILE_HEXENWORLD,
    FNTECH2_PROFILE_COUNT
} fntech2_profile_id_t;

typedef enum fntech2_title_id_e {
    FNTECH2_TITLE_INVALID = 0,
    FNTECH2_TITLE_QUAKE2 = 1,
    FNTECH2_TITLE_QUAKE2_RERELEASE,
    FNTECH2_TITLE_GRAVITYBONE,
    FNTECH2_TITLE_TFOL,
    FNTECH2_TITLE_AQTION,
    FNTECH2_TITLE_DDAY,
    FNTECH2_TITLE_PAINTBALL2,
    FNTECH2_TITLE_KINGPIN,
    FNTECH2_TITLE_QUAKE1,
    FNTECH2_TITLE_QUAKE1_RERELEASE,
    FNTECH2_TITLE_SIN,
    FNTECH2_TITLE_HERETIC2,
    FNTECH2_TITLE_DAIKATANA,
    FNTECH2_TITLE_ANACHRONOX,
    FNTECH2_TITLE_UFOAI,
    FNTECH2_TITLE_SOF,
    FNTECH2_TITLE_HEXEN2,
    FNTECH2_TITLE_KMQ2,
    FNTECH2_TITLE_QUAKEWORLD,
    FNTECH2_TITLE_HEXENWORLD
} fntech2_title_id_t;

typedef enum fntech2_module_abi_e {
    FNTECH2_MODULE_ABI_CLASSIC_V3 = 0,
    FNTECH2_MODULE_ABI_Q2TEST,
    FNTECH2_MODULE_ABI_RERELEASE,
    FNTECH2_MODULE_ABI_KMQ2_GB,
    FNTECH2_MODULE_ABI_KMQ2_TFOL,
    FNTECH2_MODULE_ABI_KMQ2,
    FNTECH2_MODULE_ABI_AQTION,
    FNTECH2_MODULE_ABI_DDAY,
    FNTECH2_MODULE_ABI_PAINTBALL2,
    FNTECH2_MODULE_ABI_KINGPIN,
    FNTECH2_MODULE_ABI_SIN,
    FNTECH2_MODULE_ABI_HERETIC2,
    FNTECH2_MODULE_ABI_QUAKEC,
    FNTECH2_MODULE_ABI_QUAKEC_QW,
    FNTECH2_MODULE_ABI_HEXENC,
    FNTECH2_MODULE_ABI_HEXENC_HW,
    FNTECH2_MODULE_ABI_DAIKATANA,
    FNTECH2_MODULE_ABI_ANACHRONOX,
    FNTECH2_MODULE_ABI_UFOAI,
    FNTECH2_MODULE_ABI_SOF
} fntech2_module_abi_t;

typedef enum fntech2_discovery_mode_e {
    FNTECH2_DISCOVERY_EXPLICIT = -1,
    FNTECH2_DISCOVERY_CLASSIC = 0,
    FNTECH2_DISCOVERY_RERELEASE = 1,
    FNTECH2_DISCOVERY_STEAM_APP = 2
} fntech2_discovery_mode_t;

typedef enum fntech2_detection_status_e {
    FNTECH2_DETECTION_OK = 0,
    FNTECH2_DETECTION_NOT_FOUND,
    FNTECH2_DETECTION_AMBIGUOUS,
    FNTECH2_DETECTION_UNKNOWN_REQUEST,
    FNTECH2_DETECTION_UNRECOGNIZED_PAK
} fntech2_detection_status_t;

typedef enum fntech2_detection_evidence_e {
    FNTECH2_EVIDENCE_NONE = 0,
    FNTECH2_EVIDENCE_EXPLICIT,
    FNTECH2_EVIDENCE_BASE_PATH,
    FNTECH2_EVIDENCE_APP_PATH,
    FNTECH2_EVIDENCE_STORE_PATH
} fntech2_detection_evidence_t;

enum {
    FNTECH2_MARKER_NONE             = 0u,
    FNTECH2_MARKER_Q2               = 1u << 0,
    FNTECH2_MARKER_Q2_DEMO          = 1u << 1,
    FNTECH2_MARKER_Q2_TEST          = 1u << 2,
    FNTECH2_MARKER_Q2RE             = 1u << 3,
    FNTECH2_MARKER_GRAVITYBONE      = 1u << 4,
    FNTECH2_MARKER_TFOL             = 1u << 5,
    FNTECH2_MARKER_AQTION           = 1u << 6,
    FNTECH2_MARKER_DDAY             = 1u << 7,
    FNTECH2_MARKER_PAINTBALL2       = 1u << 8,
    FNTECH2_MARKER_Q1               = 1u << 9,
    FNTECH2_MARKER_Q1RE             = 1u << 10,
    FNTECH2_MARKER_KINGPIN          = 1u << 11,
    FNTECH2_MARKER_SIN              = 1u << 12,
    FNTECH2_MARKER_HERETIC2         = 1u << 13,
    FNTECH2_MARKER_DAIKATANA        = 1u << 14,
    FNTECH2_MARKER_ANACHRONOX       = 1u << 15,
    FNTECH2_MARKER_UFOAI            = 1u << 16,
    FNTECH2_MARKER_SOF              = 1u << 17,
    FNTECH2_MARKER_HEXEN2           = 1u << 18,
    FNTECH2_MARKER_KMQ2             = 1u << 19,
    FNTECH2_MARKER_QW               = 1u << 20,
    FNTECH2_MARKER_HEXENWORLD       = 1u << 21,
    FNTECH2_MARKER_UNRECOGNIZED_PAK = 1u << 22
};

enum {
    FNTECH2_ARCHIVE_PAK   = 1u << 0,
    FNTECH2_ARCHIVE_PKZ   = 1u << 1,
    FNTECH2_ARCHIVE_PK3   = 1u << 2,
    FNTECH2_ARCHIVE_KPF   = 1u << 3,
    FNTECH2_ARCHIVE_SIN   = 1u << 4,
    FNTECH2_ARCHIVE_DKPAK = 1u << 5,
    FNTECH2_ARCHIVE_ADAT  = 1u << 6
};

enum {
    FNTECH2_PROTO_FAMILY_Q2_CLASSIC = 1u << 0,
    FNTECH2_PROTO_FAMILY_Q2_DEMO    = 1u << 1,
    FNTECH2_PROTO_FAMILY_Q2_TEST    = 1u << 2,
    FNTECH2_PROTO_FAMILY_Q2RE       = 1u << 3,
    FNTECH2_PROTO_FAMILY_KMQ2_GB    = 1u << 4,
    FNTECH2_PROTO_FAMILY_KMQ2_TFOL  = 1u << 5,
    FNTECH2_PROTO_FAMILY_AQTION     = 1u << 6,
    FNTECH2_PROTO_FAMILY_DDAY       = 1u << 7,
    FNTECH2_PROTO_FAMILY_PAINTBALL2 = 1u << 8,
    FNTECH2_PROTO_FAMILY_Q1         = 1u << 9,
    FNTECH2_PROTO_FAMILY_KINGPIN    = 1u << 10,
    FNTECH2_PROTO_FAMILY_SIN        = 1u << 11,
    FNTECH2_PROTO_FAMILY_HERETIC2   = 1u << 12,
    FNTECH2_PROTO_FAMILY_DAIKATANA  = 1u << 13,
    FNTECH2_PROTO_FAMILY_ANACHRONOX = 1u << 14,
    FNTECH2_PROTO_FAMILY_UFOAI      = 1u << 15,
    FNTECH2_PROTO_FAMILY_SOF        = 1u << 16,
    FNTECH2_PROTO_FAMILY_HEXEN2     = 1u << 17,
    FNTECH2_PROTO_FAMILY_KMQ2       = 1u << 18,
    FNTECH2_PROTO_FAMILY_QW         = 1u << 19,
    FNTECH2_PROTO_FAMILY_HW         = 1u << 20
};

#define FNTECH2_MAX_PROFILE_ALIASES 4

typedef struct fntech2_game_profile_s {
    fntech2_profile_id_t        id;
    fntech2_title_id_t          title_id;
    const char                  *key;
    const char                  *aliases[FNTECH2_MAX_PROFILE_ALIASES];
    const char                  *title;
    const char                  *base_game;
    const char                  *config_file;
    const char                  *server_config_file;
    const char                  *steam_app_id;
    const char                  *steam_install_dir;
    const char                  *steam_subdir;
    fntech2_discovery_mode_t    discovery_mode;
    fntech2_module_abi_t        module_abi;
    unsigned                    install_marker;
    unsigned                    archive_flags;
    unsigned                    allowed_protocol_families;
    int                         preferred_protocol;
    int                         max_clients;
    int                         max_edicts;
    int                         max_models;
    int                         max_sounds;
    int                         max_images;
    int                         max_stats;
    bool                        single_player_only;
    bool                        supports_mods;
    bool                        supports_dialogue_ducking;
    const char                  *retail_win_module;
    const char                  *retail_win_arch;
    const char                  *protocols_summary;
    const char                  *status_summary;
} fntech2_game_profile_t;

typedef struct fntech2_marker_inputs_s {
    const char  *requested_profile;
    unsigned    base_path_markers;
    unsigned    app_path_markers;
    unsigned    store_path_markers;
} fntech2_marker_inputs_t;

typedef struct fntech2_detection_inputs_s {
    const char  *requested_profile;
    const char  *base_path;
    const char  *app_path;
    /* Indexed by fntech2_profile_id_t; initialize unused entries to NULL. */
    const char  *store_paths[FNTECH2_PROFILE_COUNT];
} fntech2_detection_inputs_t;

typedef struct fntech2_detection_result_s {
    fntech2_detection_status_t      status;
    fntech2_detection_evidence_t    evidence;
    const fntech2_game_profile_t    *profile;
    unsigned                        matched_markers;
} fntech2_detection_result_t;

size_t Com_GameProfileCount(void);
const fntech2_game_profile_t *Com_GameProfileByIndex(size_t index);
const fntech2_game_profile_t *Com_GameProfileById(fntech2_profile_id_t id);
const fntech2_game_profile_t *Com_FindGameProfile(const char *name);

/* Pure decision layer used by unit tests and startup probing. */
fntech2_detection_result_t Com_DetectGameProfileMarkers(
    const fntech2_marker_inputs_t *inputs);

/* Probe retail installation archive markers below the supplied root directory. */
unsigned Com_ProbeGameProfileMarkers(const char *root_path);

/* Detect without mutating the process-wide active profile. */
fntech2_detection_result_t Com_DetectGameProfile(
    const fntech2_detection_inputs_t *inputs);

bool Com_ResolveGameProfileRequest(const char *requested,
                                   int legacy_rerelease_mode,
                                   bool legacy_rerelease_explicit,
                                   const fntech2_game_profile_t **out_profile,
                                   char *err_buf,
                                   size_t err_size);

bool Com_ActivateGameProfileId(fntech2_profile_id_t id,
                               char *err_buf,
                               size_t err_size);

bool Com_GameProfileIsActivated(void);
const fntech2_game_profile_t *Com_ActiveGameProfile(void);
fntech2_profile_id_t Com_ActiveGameProfileId(void);

bool Com_GameIsQ2(void);
bool Com_GameIsQ2Demo(void);
bool Com_GameIsQ2Test(void);
bool Com_GameIsQ2RE(void);
bool Com_GameIsGravityBone(void);
bool Com_GameIsTFOL(void);
bool Com_GameIsBlendo(void);
bool Com_GameIsKMQ2(void);
bool Com_GameIsKMQ2Standard(void);
bool Com_GameIsAQtion(void);
bool Com_GameIsDDay(void);
bool Com_GameIsPaintball2(void);
bool Com_GameIsKingpin(void);
bool Com_GameIsQ1(void);
bool Com_GameIsQ1RE(void);
bool Com_GameIsQW(void);
bool Com_GameIsSiN(void);
bool Com_GameIsHeretic2(void);
bool Com_GameIsDaikatana(void);
bool Com_GameIsAnachronox(void);
bool Com_GameIsUfoAI(void);
bool Com_GameIsSoF(void);
bool Com_GameIsHexen2(void);
bool Com_GameIsHexenWorld(void);
bool Com_GameIsHexen2Family(void);
bool Com_GameUsesQ1Runtime(void);
bool Com_GameSupportsDialogueDucking(void);

unsigned Com_ProtocolFamilyForVersion(int protocol);
bool Com_GameProfileAllowsProtocol(const fntech2_game_profile_t *profile, int protocol);

const char *Com_GameDetectionStatusName(fntech2_detection_status_t status);
const char *Com_GameDetectionEvidenceName(fntech2_detection_evidence_t evidence);

#ifdef FNTECH2_GAME_PROFILE_TEST_ONLY
void Com_ResetGameProfileForTests(void);
#else
void Com_InitGameProfile(void);
void Com_LockGameProfileCvars(void);
#endif

#ifdef __cplusplus
}
#endif
