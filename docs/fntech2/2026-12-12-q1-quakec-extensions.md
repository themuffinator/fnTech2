# 2026-12-12 — Quake 1 (`q1`) extended QuakeC VM, community builtins (`Q1-04`), and shared audio/GL fixes

## Scope and base commit

- **Base commit**: `8680b2ed` (`main`), `q2proto` pinned at `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`.
- **Roadmap task closed**: `Q1-04` ([`roadmap/quake1.md`](roadmap/quake1.md)).
- **Shared unrelated issues resolved prior to `Q1-04`**:
  1. **Wide-range WAV/OGG sample rates (`src/client/sound/mem.c`, `src/client/sound/dma.c`)**: Raised sample-rate bounds in `OGG_Load` and `GetWavinfo` from `6000..48000 Hz` to `4000..192000 Hz` so valid high-rate (`96000 Hz` `sound/swampling/pain3.wav`, `spit4.wav`, `ladmetal1..4.wav`) and low-rate (`5500 Hz`) community WAVs load cleanly while corrupt rates remain rejected; upgraded `DMA_UploadSfx` resampling to 64-bit fixed-point (`int64_t` + `double stepscale`) with bounds clamping so 32-bit and 64-bit DMA backends resample overflow-safely.
  2. **OpenGL dead-uniform warning (`src/refresh/shader.c`)**: Added `shader_normalize_bits()` in `shader_use_program()` to strip `GLS_DYNAMIC_LIGHT_MASK` from sky, post-process, blur, bloom, DOF, CRT, and non-lightmapped `GLS_TEXTURE_REPLACE` / item-colorize shaders, eliminating `Texture u_shadowmap_cmp not found` on Intel Iris Xe OpenGL (`r_scale 2 + r_dither 1`) and avoiding redundant program permutations.

## Observed `Q1-04` implementation summary

1. **FTE v7 16/32-bit `progs.dat` (`PR_EXT_QC_32BIT`) and extended FTEQCC opcodes (`inc/q1/q1_defs.h`, `inc/q1/q1_progs.h`, `src/q1/q1_progs.c`)**:
   - Normalized VM statements (`q1_dstatement32_t`) and global/field definitions (`q1_ddef32_t`) to 32-bit internal representations supporting classic v6 (`Q1_PROG_VERSION = 6`) as well as FTE v7 (`Q1_PROG_EXTENDEDVERSION = 7`, `Q1_PROG_SECONDARYVERSION16` and `Q1_PROG_SECONDARYVERSION32`) with strict header/bounds validation and rejection of malformed or unsupported compressed blocks.
   - Implemented canonical FTEQCC/DP extended opcodes (`MULSTORE_*`, `DIVSTORE_*`, `ADDSTORE_*`, `SUBSTORE_*`, `THINKTIME`, `BITSETSTORE*`, `BITCLRSTORE*`, `RAND*`, `SWITCH_*`/`CASE`/`CASERANGE`, integer/unsigned arithmetic & shifts, `CONV_ITOF`/`FTOI`, `LOAD_I`, `STOREP_I/IF/FI`, integer/mixed comparisons, `IF_S`/`IFNOT_S`, `IF_F`/`IFNOT_F`, `BOUNDCHECK`).
   - Added a zero-allocation rotating 64×1024 B temp-string ring (`Q1_PR_TempString`) and reusable zoned-string table (`Q1_PR_ZoneString`/`Q1_PR_UnzoneString`), probed mod fields (`colormod`, `glow_size`, `glow_color`, `gravity`, `modelflags`), and `SV_ParseClientCommand` callback discovery.
2. **Community QuakeC builtins & truthful `checkextension()` (`src/q1/q1_pr_cmds.c`, `src/q1/q1_sv_main.c`)**:
   - Registered read-only `pr_checkextension = "1"` (`CVAR_ROM`) in `Q1_SV_Init()` so community mods discover `#99 checkextension()` and switch into advanced-engine mode (`[ENGINE] Advanced Engine` in Arcane Dimensions 1.80).
   - Populated canonical DP/FTE builtin slots in `q1_pr_builtins[640]`: math/trig/bitwise (`sin`/`cos`/`sqrt`/`pow`, `asin`/`acos`/`atan`/`atan2`/`tan`, `min`/`max`/`bound`, `randomvec`, `changepitch`, `vectorvectors`, `bitshift`, `log`, `crc16`), strings/formatting/tokenizing (`stof`, `stov`, `strlen`, `strcat`, `substring`, `strzone`/`strunzone`, `strstrofs`, `str2chr`, `chr2str`, `strconv`, `strpad`, `infoadd`/`infoget`, `strncmp`/`strcasecmp`/`strncasecmp`, `strtolower`/`strtoupper`, `strdecolorize`/`strlennocol`, `strreplace`/`strireplace`, `tokenize`/`tokenize_console`/`tokenizebyseparator`/`argv`/`argv_start_index`/`argv_end_index`, `sprintf`), entity & reflection (`tracebox`, `tracetoss`, `findfloat`, `findchain`, `findchainfloat`, `findflags`, `findchainflags`, `copyentity`, `wasfreed`, `edict_num`, `num_for_edict`, `numentityfields`/`entityfieldname`/`entityfieldtype`/`getentityfieldstring`/`putentityfieldstring`, `setmodelindex`, `modelnameforindex`, `setcolor`, `dropclient`, `clienttype`, `gettime`, `isfunction`, `callfunction`, `setpause`, `whichpack`), console/cvar (`registercvar`, `cvar_string`, `cvar_defstring`, `cvar_type`, `checkcommand`, `clientcommand`), `DP_QC_GETSURFACE` / `GETSURFACEPOINTATTRIBUTE` / `GETSURFACETRIANGLE`, `DP_TE_*` / `DP_SV_POINTPARTICLES` / `FTE_SV_POINTPARTICLES`, `FTE_QC_CHECKPVS`, safe no-op `#232 addstat` (without advertising `EXT_CSQC`), and strictly `homedir/<gamedir>/data/`-sandboxed `FRIK_FILE` (`fopen`/`fclose`/`fgets`/`fputs`).
   - `Q1_PR_HasExtension()` advertises only implemented, unit-tested extensions and strictly returns `0` for unimplemented ones (`EXT_CSQC`, `DP_PHYSICS_ODE`, etc.).
3. **Rotating bmodels, spatial `getsurfacenearpoint`, mega-map PVS bounds, and client entity/weather FX (`src/q1/q1_world.c`, `src/q1/q1_sv_phys.c`, `src/q1/q1_bsp.c`, `src/q1/q1_cl_parse.c`, `src/q1/q1_cl_main.c`)**:
   - Implemented `DP_SV_ROTATINGBMODEL` (bounding-sphere AABB expansion in `Q1_SV_LinkEdict`, orthonormal local-space trace & world-space normal transform in `Q1_SV_ClipMoveToEntity`, angular pushing + CCW orbiting + rollback with dynamic heap allocation in `Q1_SV_PushMove`, and per-entity `gravity` multiplier in `Q1_SV_AddGravity`).
   - Added exact $O(\log N)$ BSP AABB branch-and-bound traversal for `getsurfacenearpoint` across both client (`USE_REF=1`) and headless dedicated/test (`!USE_REF` via `q1_ded_surface_t` / `q1_ded_node_t`) builds, dropping dedicated `ad_sepulcher` (197,573 faces) runtime from >20s timeout to 2.4s.
   - Bounded eager dense `pvs_matrix` (`<= 16 MiB`) and 2-hop `pvs2_matrix` (`<= 4096` clusters) allocation in `BSP_LoadQ1` with on-demand `BSP_ClusterVis` fallback in `checkclient`/`checkpvs`, preventing 300+ MiB allocations and multi-minute stalls on mega-maps with 35k+ clusters (such as `ad_azad` with 35,172 leafs, which now loads in <1s).
   - Plumbed RMQ `Q1_U_EFFECTS2`/`Q1_U_COLORMOD`/`Q1_U_GLOW`, `Q1_EF_FULLBRIGHT`/`ADDITIVE`/`NOSHADOW`/`NODEPTHTEST`/`NODRAW`/`RED`/`BLUE`, `r_part_rain`, and client weather/flash/particle temp-entities (`Q1_CL_ParticleRain`, `ParticleCube`, `BloodEffect`, `SparkEffect`, `ExplosionRGB`, `CustomFlash`, `PointParticles`, `TrailParticles`).

## Verification results

### Automated builds & unit tests

- **Windows x64 (`meson/build/win64-dev`, MSVC 19.50 x64)**: Clean compile (`fntech2.exe`, `fntech2.ded.exe`, `q1_compat_tests.exe`); `q1_compat_tests` and all 13/13 in-scope Meson tests `PASS` (`14/14` prior to concurrent unrelated working-tree `game_profile` edits by another session; see below).
- **Windows x86 (`meson/build/win32-dev`, MSVC 19.44 x86)**: Clean compile; `q1_compat_tests` and all 13/13 in-scope Meson tests `PASS` (`14/14` prior to concurrent unrelated working-tree edits).
- **Python suite (`python -m pytest`)**: `71 / 71` `PASS` (including `roadmap_contract_tests.py` and `docs_links_tests.py`).
- **`tests/q1_compat_tests.c`**: Now links real `src/q1/q1_pr_cmds.c`, `src/q1/q1_world.c`, `src/q1/q1_sv_phys.c`, and `src/q1/q1_sv_move.c`, directly testing:
  - FTE v7 32-bit `progs.dat` loader, extended opcodes (`OP_*_I`, `OP_*STORE_F`, `OP_SWITCH_I`/`CASERANGE`, `OP_BOUNDCHECK` valid + OOB `RunError` trap), and malformed/compressed v7 header rejection;
  - Truthful `#99 checkextension` for 45 implemented extensions (`1.0`) and 5 unimplemented extensions (`0.0`);
  - Math/trig/bitwise, strings/`sprintf`/tokenizers/zoned-string reuse, entity/find*/reflection, cvars/`checkcommand`/`clientcommand`, and RMQ `999` weather/flash/pointparticles framing;
  - Strictly sandboxed `FRIK_FILE` write/append/read round-trip confined under `data/` plus rejection (`-1`) of 10 path-traversal, absolute, drive-letter, ADS, and empty paths;
  - `DP_QC_GETSURFACE` (CW floor quad interior projection, exterior edge clamping, texture/normal/triangle/point-attribute queries) and `DP_SV_ROTATINGBMODEL` (90° yaw AABB expansion, rotated collision traces along both axes, and `Q1_SV_Physics` CCW angular rider orbiting).

### Live runtime probes (Windows 11, Intel Iris Xe OpenGL + NVIDIA RTX 4060 Vulkan, windowed `1280x720`)

| Probe | Binary / Arch | Renderer | Profile / Map | Key outcome |
| --- | --- | --- | --- | --- |
| `id1_scale2_gl` | `fntech2.exe` x64 | OpenGL (`r_scale 2`, `r_dither 1`) | `q1` / `id1` `start` | `exit=0`, `badShad=0` (`u_shadowmap_cmp` fixed), crisp screenshot |
| `ad_sepulcher_gl` | `fntech2.exe` x64 | OpenGL | `q1` / `ad` `ad_sepulcher` | `exit=0`, `badRate=0` (96 kHz WAVs fixed), `qcErr=0`, `[ENGINE] Advanced Engine`, `+ Weather System enabled` |
| `ad_sepulcher_vk` | `fntech2.exe` x64 | Vulkan | `q1` / `ad` `ad_sepulcher` | `exit=0`, `badRate=0`, `qcErr=0`, `[ENGINE] Advanced Engine`, `+ Weather System enabled`, GL/VK visual parity |
| `ad_azad_gl` | `fntech2.exe` x64 | OpenGL | `q1` / `ad` `ad_azad` (35,172 leafs) | `exit=0` (`6.87s`), `badRate=0`, `qcErr=0`, `[ENGINE] Advanced Engine`, `+ Weather System enabled` |
| `ad_azad_vk` | `fntech2.exe` x64 | Vulkan | `q1` / `ad` `ad_azad` (35,172 leafs) | `exit=0` (`6.95s`), `badRate=0`, `qcErr=0`, `[ENGINE] Advanced Engine`, `+ Weather System enabled`, visible rain particles |
| `ad_tears_vk` | `fntech2.exe` x64 | Vulkan | `q1` / `ad` `ad_tears` | `exit=0`, `badRate=0`, `qcErr=0`, `[ENGINE] Advanced Engine`, `+ Weather System enabled` |
| `ad_start_gl` | `fntech2.exe` x64 | OpenGL | `q1` / `ad` `start` | `exit=0`, `badRate=0`, `qcErr=0`, `[ENGINE] Advanced Engine`, `+ Weather System enabled` |
| `ad_azad_win32_gl` | `fntech2.exe` x86 | OpenGL | `q1` / `ad` `ad_azad` | `exit=0`, `png=True`, `errs=0` (32-bit mega-map & `Q1-04` verified) |
| `ded_ad_sepulcher` | `fntech2.ded.exe` x64 | Headless | `q1` / `ad` `ad_sepulcher` | `exit=0` (`2.43s` with $O(\log N)$ `getsurfacenearpoint`), `[ENGINE] Advanced Engine` |
| `ded_ad_azad` | `fntech2.ded.exe` x64 | Headless | `q1` / `ad` `ad_azad` | `exit=0`, `errs=0` |
| `nonreg_ded` | `fntech2.ded.exe` x64/x86 | Headless | `q1` `id1`, `q2` `base1`, `q2-test` `demo1`, `q2re` `base1` | `exit=0` across all 4 profiles |

## Notes and unrelated issues observed

- Arcane Dimensions reports `- Particle System disabled` because it gates its custom `effectinfo.txt` particle namespaces on `FTE_PART_NAMESPACE_EFFECTINFO` (not yet implemented, so truthfully omitted from `checkextension()`); AD's weather system (`DP_TE_PARTICLERAIN`/`SNOW`) and all `Q1-04` extensions activate cleanly.
- Concurrent unrelated working-tree changes present in the workspace outside this task (`inc/common/game_profile.h`, `src/common/game_profile.cpp`, `src/launcher/launcher_icons.cpp`, etc.) caused `launcher_core_tests` to fail at `tests/launcher_core_tests.cpp:241` (`Com_GameManagerProfileCount() == 10`); those files were left untouched and excluded from this task's commit.
