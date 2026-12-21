# fnTech2 3D Portal Sky Format (`fntech2.sky3d` v1.0)

`fntech2.sky3d` is fnTech2's open, versioned format for replacing classic id Tech 2
6-face skybox cubemaps (Quake II, Quake II Rerelease, SiN, Heretic II, Kingpin,
Daikatana, Soldier of Fortune, Anachronox, KMQuake2, Blendo titles, AQtion,
D-Day, Paintball 2) and 2-layer scrolling cloud skies (Quake 1, Quake Rerelease,
QuakeWorld, Hexen II, HexenWorld) with full 3D parallax portal skyboxes.

Every 3D portal sky works identically across the **OpenGL** and **Vulkan**
backends, preserves authentic purist rollback (`r_sky3d 0` = zero passes, zero
VRAM), supports Low Power static HDR cubemap baking (`r_sky3d 1`), and couples
seamlessly into fnTech2's PBR IBL (`REND-10`), unified Sun CSM (`REND-11`),
world fog, Bloom MRT, and TAA jitter.

---

## 1. File Format & Packaging

A 3D portal sky consists of:

1. **Versioned descriptor (`.sky.json`)** — human-readable declarative metadata
   specifying schema version, required/optional features, parallax camera
   mapping, analytic Rayleigh/Mie atmosphere, procedural/layered clouds, sun
   coupling, sky fog, and inheritance (`extends`).
2. **Optional 3D geometry container (`.glb` / `.gltf`)** — industry-standard
   **glTF 2.0** (single-file binary `.glb` recommended for zero-dependency
   distribution) authored in Blender, Maya, TrenchBroom→OBJ→glTF, etc.
3. **Optional textures** — standard PNG / JPG / TGA / WebP or **KTX2**
   (`KHR_texture_basisu`, GPU-compressed BC7 SDR / BC6H HDR).

> **Self-contained single-file `.glb` option:** You may omit the sidecar
> `.sky.json` entirely by embedding the descriptor JSON inside the glTF root
> object under `extras.fntech2_sky`. When both `<name>.sky.json` and
> `<name>.glb` exist, the sidecar `.sky.json` takes precedence (so modders and
> mappers can override camera, lighting, or atmosphere parameters without
> re-exporting geometry).

Standard `.pk3` / `.pkz` packs and sidecar packages (`skies/*.sky.json`,
`skies/*.glb`) are supported natively across all 22 game profiles.

---

## 2. Semantic Versioning Contract

Every `fntech2.sky3d` descriptor carries an explicit semantic version contract
enforced strictly by `R_Sky3D_ParseDescriptorJson()`:

```json
{
  "schema": "fntech2.sky3d",
  "format_version": "1.0",
  "min_reader_version": "1.0",
  "required_features": ["parallax_camera", "atmosphere"],
  "optional_features": ["cloud_dome", "hdr_emissive"]
}
```

### Versioning Rules

| Field | Required | Format | Reader Behavior |
| --- | --- | --- | --- |
| `schema` | **Yes** | `"fntech2.sky3d"` (or `"fntech2.sky3d.v1"` shorthand for `1.0`) | Unknown/missing schema → rejected (`BAD_SCHEMA`) |
| `format_version` | Yes (implied `"1.0"` for `.v1` alias) | `"MAJOR.MINOR"` (or `version_major` / `version_minor` integers) | `major != 1` → rejected (`UNSUPPORTED_MAJOR`). Minor > reader minor (`1.0`) is accepted if `min_reader_version` & `required_features` pass |
| `min_reader_version` | No (default `"1.0"`) | `"MAJOR.MINOR"` | If `min_reader > (1.0)` → rejected (`READER_TOO_OLD`) with actionable upgrade diagnostic |
| `required_features` | No | String array of capability tokens | Any unknown token → rejected (`UNSUPPORTED_FEATURE`) so a future asset never silently mis-renders |
| `optional_features` | No | String array of capability tokens | Unknown tokens are counted and safely ignored for forward compatibility |
| `extends` | No | Relative VFS path (max depth `4`, cycle-checked) | Inherits unspecified fields from a parent `.sky.json` |

### Compatibility Guarantees

- **Minor bumps (`1.0 → 1.x`)** are strictly additive: new optional JSON keys
  and new feature tokens. A `1.0` reader ignores unrecognized JSON keys and
  unrecognized `optional_features` as long as `min_reader_version <= "1.0"` and
  every token in `required_features` is known.
- **Major bumps (`2.0`)** are reserved for breaking coordinate, schema, or
  rendering contract changes and are rejected cleanly with stock skybox fallback.
- **Security & Robustness:** Path traversal (`..`, drive letters, backslashes,
  control characters), NaN/Inf floats, inverted clamp bounds, and degenerate
  clip planes are rejected before any GPU upload occurs.

### Feature Tokens (`v1.0`)

| Token | Meaning |
| --- | --- |
| `parallax_camera` | Non-uniform parallax scaling & clamp box |
| `pbr_materials` | glTF metallic-roughness PBR materials + normal/occlusion maps |
| `unlit_materials` | `KHR_materials_unlit` emissive/painted sky geometry |
| `hdr_emissive` | `KHR_materials_emissive_strength` (> 1.0 HDR bloom emissives) |
| `animated_nodes` | Looping glTF TRS node animations (orbiting ships, clouds, beacons) |
| `instancing` | `EXT_mesh_gpu_instancing` batched sky props (asteroids, towers, ships) |
| `atmosphere` | Analytic Rayleigh/Mie sky scattering, solar disk, and stars |
| `cloud_dome` | Procedural / layered animated cloud canopy |
| `hdr_ibl` | Automated 6-face cubemap bake into PBR IBL (`REND-10`) |
| `sun_sync` | Coupled directional sun feeding unified world CSM (`REND-11`) |
| `world_fog_couple` | World fog blending onto the 3D sky |
| `ktx2_textures` | `KHR_texture_basisu` / KTX2 compressed textures |
| `extends` | Descriptor inheritance chain |

---

## 3. Multi-Profile Asset Lookup Precedence

When a map loads or `R_SetSky` changes the active sky, fnTech2 resolves the
highest-priority replacement using `O(1)` VFS probes (zero overhead when no
3D sky assets exist):

1. Explicit override: `r_sky3d_override <path_or_stem>`
2. Map-checksum specific: `skies/maps/<map>@<bsp_crc4>.{sky.json,glb,gltf}`
3. Map-name specific: `skies/maps/<map>.{sky.json,glb,gltf}`
4. Profile-scoped env cubemap replacement: `skies/<profile>/env/<skyname>.{sky.json,glb,gltf}`
5. Shared env cubemap replacement: `skies/env/<skyname>.{sky.json,glb,gltf}`
6. Profile-scoped cloud sky replacement (Q1/Q1RE/QW/H2/HW): `skies/<profile>/cloud/<skytex>.{sky.json,glb,gltf}`
7. Shared cloud sky replacement: `skies/cloud/<skytex>.{sky.json,glb,gltf}`
8. Stock retail skybox / scrolling cloud sky (zero-regression fallback)

> **Tip:** Quake II maps often end sky names with `_` (e.g. `unit1_`). fnTech2
> checks both exact (`unit1_`) and trimmed (`unit1`) stems automatically.

---

## 4. Complete Descriptor Schema Reference (`v1.0`)

```json
{
  "schema": "fntech2.sky3d",
  "format_version": "1.0",
  "min_reader_version": "1.0",
  "required_features": ["parallax_camera", "atmosphere", "pbr_materials"],
  "optional_features": ["animated_nodes", "cloud_dome", "hdr_emissive"],

  "extends": "skies/env/stroggos_base.sky.json",
  "scene": "skies/env/unit1_.glb",
  "fallback_cubemap": "unit1_",
  "up_axis": "y",
  "unit_scale": 1.0,

  "camera": {
    "anchor_node": "SkyAnchor",
    "anchor_offset": [0.0, 0.0, 0.0],
    "world_reference": [0.0, 0.0, 0.0],
    "use_map_center_ref": true,
    "parallax_scale": [0.03125, 0.03125, 0.015625],
    "clamp_mins": [-2048.0, -2048.0, -512.0],
    "clamp_maxs": [2048.0, 2048.0, 1024.0],
    "yaw_offset_deg": 0.0,
    "inherit_skyrotate": true,
    "near": 2.0,
    "far": 65536.0
  },

  "backdrop": {
    "type": "atmosphere",
    "zenith_color": [0.16, 0.06, 0.04],
    "horizon_color": [0.85, 0.34, 0.14],
    "nadir_color": [0.09, 0.04, 0.03],
    "turbidity": 3.5,
    "mie_strength": 1.2,
    "mie_g": 0.78,
    "exposure": 1.0,
    "sun_disk_size": 0.028,
    "sun_disk_intensity": 14.0,
    "stars_intensity": 0.15,
    "clouds": {
      "mode": "volumetric",
      "color_lit": [1.0, 0.72, 0.48],
      "color_shadow": [0.22, 0.10, 0.09],
      "coverage": 0.48,
      "density": 0.85,
      "altitude": 1400.0,
      "thickness": 350.0,
      "scale": 1.0,
      "wind": [0.015, 0.008],
      "silver_lining_g": 0.72
    }
  },

  "lighting": {
    "sun_sync": "auto",
    "sun_node": "SunLight",
    "sun_dir": [0.45, -0.35, 0.82],
    "sun_color": [1.0, 0.78, 0.56],
    "sun_intensity": 3.2,
    "ambient_sky": [0.22, 0.12, 0.10],
    "ambient_ground": [0.08, 0.05, 0.04],
    "sky_fog": {
      "enabled": true,
      "color": [0.55, 0.24, 0.12],
      "start": 400.0,
      "density": 0.00025
    },
    "world_fog_influence": 0.65,
    "ibl": {
      "resolution": 128,
      "exposure_scale": 1.0
    }
  }
}
```

### Coordinate System Conversion

- **`"up_axis": "y"` (default, glTF 2.0 / Blender standard, default `unit_scale: 32.0` Quake units per meter):** Converted to Quake
  right-handed Z-up via a proper SO(3) rotation (`det = +1`, zero triangle
  winding flip):
  `quake.x = -gltf.z * unit_scale`, `quake.y = -gltf.x * unit_scale`,
  `quake.z = +gltf.y * unit_scale`.
- **`"up_axis": "z"` (default `unit_scale: 1.0`):** Uniform scaling `unit_scale` in Quake Z-up directly.

### Supported glTF 2.0 Features & Extensions

- Full scene node hierarchy (parent/child transforms, named `anchor_node` and `sun_node`)
- Looping TRS node animations (`translation`, `rotation`, `scale` channels)
- `KHR_materials_pbrMetallicRoughness` (albedo, normal, metallic-roughness, occlusion, emissive)
- `KHR_materials_unlit` (zero-lighting stylized/painted backdrops and glowing energy domes)
- `KHR_materials_emissive_strength` (HDR bloom emissives `> 1.0`)
- `KHR_texture_transform` (UV offset, scale, rotation)
- `KHR_texture_basisu` (KTX2 compressed textures)
- `KHR_lights_punctual` (directional sun + up to 4 sky-local point/spot lights)
- `EXT_mesh_gpu_instancing` (up to `4096` instanced sky props)
- Alpha modes: `OPAQUE`, `MASK` (alpha cutout), `BLEND` (sorted back-to-front per frame)
- Embedded `extras.fntech2_sky` descriptor block inside `.glb` / `.gltf`

---

## 5. Runtime Controls & Experience Presets

| Cvar / Command | Default | Description |
| --- | --- | --- |
| `r_sky3d` | `2` (Balanced–Ultra), `1` (Low Power), `0` (Vanilla / Retro / Competitive) | `0` = Off (stock sky, zero VRAM), `1` = Low Power baked HDR cubemap, `2` = Live 3D portal sky |
| `r_sky3d_parallax` | `1.0` | Global parallax strength multiplier (`0.0`–`2.0`) |
| `r_sky3d_anim` | `1` | Toggle glTF sky node animations |
| `r_sky3d_clouds` | `2` | Max procedural cloud quality (`0` = off, `1` = dual dome, `2` = volumetric) |
| `r_sky3d_reflections` | `1` | Render live 3D sky inside planar water/mirror reflections |
| `r_sky3d_override` | `""` | Force a specific 3D sky descriptor/GLB for testing or previewing |
| `r_sky3d_debug` | `0` | `1` = highlight visible sky portal mask |
| `sky3dinfo` | command | Print active 3D sky descriptor version, match source, draw/tri counts, IBL state, and VRAM |
| `sky3d_reload` | command | Hot-reload the active `.sky.json` / `.glb` from disk without restarting the map |

---

## 6. Authoring Quickstart (Blender → fnTech2)

1. Build your distant vistas (towers, mountains, orbital rings, clouds,
   dropships) around the Blender world origin (`+Y` forward or `-Z` forward;
   glTF exporter automatically writes right-handed `+Y` up).
2. Place an empty object named `SkyAnchor` where the map center should sit
   (optional; defaults to `(0, 0, 0)`).
3. Author PBR or Unlit materials. For HDR beacons/windows that bloom cleanly,
   increase Blender's **Emission Strength** (`> 1.0`, exported as
   `KHR_materials_emissive_strength`).
4. Optional: animate orbiting ships, rotating spires, or flickering beacons
   using standard object Location/Rotation/Scale keyframes (loops automatically).
5. Export as **glTF Binary (`.glb`)** with **+Y Up**, **Apply Modifiers**,
   **Punctual Lights**, and **Animations** enabled.
6. Drop `<skyname>.glb` and `<skyname>.sky.json` into `<gamedir>/skies/env/`
   (or `<gamedir>/skies/maps/<mapname>.sky.json`), then run `sky3d_reload` and
   `sky3dinfo` live in the fnTech2 console.
