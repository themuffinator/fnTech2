# Map Entity Overrides and Planned Entity Editor

fnTech2 supports safe, non-destructive entity overrides (`maps/<map>.ent`) and
CRC-verified map fixes so classic campaign softlocks and custom server entity
tweaks work cleanly without ever modifying retail `.pak` or `.bsp` files.

## Opt-in CRC-verified classic map fixes (`sv_map_fixes`)

Retail Quake and Quake II maps contain a handful of well-known entity bugs
(such as broken triggers, missing music tracks, or progression softlocks in
commercial expansions like *Juggernaut*).

- Keep `sv_map_fixes 1` enabled (default) to allow CRC-verified fixes, or set
  `sv_map_fixes 0` for strict unmodified retail behavior.
- CRC-verified fixes strictly match the exact 16-bit entity-string checksum of
  the loaded map (`maps/<map>@<crc>.ent`), so a fix authored for one edition of
  a map can never accidentally apply to a remastered or custom version with the
  same filename.
- Engine-owned CRC-verified fixes can also be supplied by the profile-scoped
  sidecar package `fntech2-pkg.fnz` (`games/<profile>/<gamedir>/maps/<map>@<crc>.ent`);
  any matching file you place in your own `homedir` always takes priority.

## Custom external `.ent` files

Server administrators and modders can supply custom `.ent` entity files inside
`homedir/<gamedir>/maps/`:

| Profile family | Setting | Behavior |
| --- | --- | --- |
| Quake II classic (`q2`, `kmq2`, standalones) | `sv_entfile 1` or `map_override_path` | Checks `maps/<map>@<crc>.ent` first, then `maps/<map>.ent` (mod-isolated so base overrides never leak into mod maps) |
| Quake 1 & Quake Rerelease (`q1`, `q1re`) | `external_ents 1` | Loads `maps/<map>.ent` with mod isolation and validates every inline submodel index (`*N`) before accepting |

fnTech2 validates every external `.ent` file before applying it: malformed
braces, missing quotes, oversized buffers, or out-of-range brush submodel
references (`*N`) are rejected cleanly with a console warning while falling back
to the original embedded BSP entity string.

## Authoring map sidecars

In addition to `.ent` overrides, mappers and visual tuners can place optional
per-map sidecars inside `homedir/<gamedir>/maps/`:

- **`maps/<map>.lights.json`** — static point/spot lights for classic maps
  without modifying BSP lightmaps (see [Visuals, Presets, and HUD](VISUALS.md)).
- **`maps/<map>.fog`** — optional global fog color and density preset for maps
  without native fog entities.
- **`maps/<map>.azb`** — precompiled room-by-room BSP acoustic zones generated
  with `fntech2-audiozonesc` (see [Audio, Spatial Acoustics, and Subtitles](AUDIO.md)).

For engine sidecar packaging rules, see
[Engine Sidecar Package](fntech2/PACKAGES.md).

## Planned in-game 3D Entity, Lookdev & Profiler Editor

> [!NOTE]
> The interactive in-game 3D Dear ImGui **Entity, Lookdev & Live Profiler
> Editor** (`entityeditor` — free-fly camera, 3D gizmos, multi-select, undo/redo,
> validated `.ent` saving, and live `.lights.json`/fog-volume authoring) is
> planned under **`UXLN-09`** on the
> [Development Roadmap](fntech2/ROADMAP.md) and is not yet implemented in this
> build. Until `UXLN-09` lands, author `.ent`, `.lights.json`, and `.fog` files
> in a text editor inside your writable `homedir` and reload the map with
> `map <mapname>`.
