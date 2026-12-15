# Engine Sidecar Package (`fntech2-pkg.fnz`)

`fntech2-pkg.fnz` is a single deterministic, fixed-timestamp, CRC-verified ZIP
archive shipped beside the shared fnTech2 executables. Its source tree is
`pkg/`, and archive members mirror that tree under strict profile-scoped paths:

```text
fntech2-pkg.fnz
└── games/
    ├── q1/id1/
    │   ├── captions/q1.json
    │   ├── hud/fntech2-hud.json
    │   └── maps/{*.azb, *.lights.json, *.fog, *@<crc>.ent}
    ├── q1re/id1/
    │   └── captions/q1re.json
    ├── q2/baseq2/
    │   ├── captions/q2.json
    │   ├── hud/fntech2-hud.json
    │   └── maps/{*.azb, *.lights.json, *.fog, *@<crc>.ent}
    └── q2re/baseq2/
        ├── captions/q2re.json
        └── hud/fntech2-hud.json
```

`<profile>` is always a canonical immutable profile key from
[`src/common/game_profile.cpp`](../../src/common/game_profile.cpp) (`q1`, `q1re`,
`qw`, `hexen2`, `hw`, `q2`, `q2-demo`, `q2-test`, `q2re`, `kmq2`, `sin`,
`heretic2`, `kingpin`, `daikatana`, `sof`, `anachronox`, `gravitybone`, `tfol`,
`aqtion`, `dday`, `paintball2`, `ufoai`). Startup aliases (`quake`, `quake2`,
`rerelease`, etc.) are never valid package directory names.

## Lookup and isolation contract

1. **Profile selected first:** `FS_SidecarPkg_Init()` runs after immutable
   profile selection. Without an active canonical profile, the archive
   contributes nothing.
2. **Never mounted as a general pak:** `fntech2-pkg.fnz` is never placed in
   `fs_searchpaths`. It cannot supply BSPs, models, textures, sounds, music,
   retail game modules, configs, or network pure/download identities.
3. **User overrides always win:** Loose files and mods in `homedir`/`gamedir`
   are always checked first; `FS_SidecarPkg_LoadFile()` acts strictly as an
   engine-owned sidecar fallback scoped to `games/<profile>/<gamedir>/<qpath>`
   (active mod directory first, then the profile's base game directory).
4. **Strict sidecar allowlist:** Only engine-owned sidecar paths are permitted:
   - `maps/<map>.azb` — precompiled BSP acoustic zones (`AUD-03`, `FQAZ` v1–v3)
   - `maps/<map>.lights.json` — static map light sidecars (`REND-08`, v1 JSON)
   - `maps/<map>.fog` — map fog volume/haze presets (`REND-12`)
   - `maps/<map>@<4-hex-crc>.ent` — opt-in CRC-verified map fixes (`CORE-03`,
     `sv_map_fixes 1`; unhashed `.ent` files are rejected)
   - `captions/<name>.json` — universal closed-caption packs (`AUD-04`)
   - `hud/<name>.json` and `fntech2-hud.json` — HUD anchoring/layout presets
5. **Integrity & safety:** Every read verifies ZIP CRC-32 against the central
   directory and enforces bounded reads (`<= 16 MiB`), rejecting traversal (`..`),
   backslashes, drive prefixes, control characters, symlinks, overlong paths
   (`>= 256` bytes), and case-insensitive duplicate keys.

## Building and auditing

```sh
python scripts/build_sidecar_pkg.py --output .tmp/fntech2-pkg.fnz
python scripts/verify_release_layout.py .tmp/fntech2-pkg.fnz
```

`scripts/package_release.py` builds and audits `fntech2-pkg.fnz` automatically
into every release package (unified Windows ZIP and single-architecture
tarballs). Run `sidecar_status` in the engine console to inspect the active
archive path and scoped entry count.
