# Gravity Bone save relocation on Windows x86

The slot from the [Vulkan menu failure](2026-12-17-gravitybone-menus.md)
loaded successfully on Vulkan and OpenGL after the proxy restored the
waterfall effect's callback from the running module. The fix works with
existing fnTech2 saves. The [test record](2026-12-17-gravitybone-save-relocation.json)
includes executable and fixture hashes, the base commit, command lines,
probe scripts, slot identities and module addresses.

## What failed

The initial in-session failure had no instruction trace. To reproduce it,
we copied all four files of slot 19 into isolated homes and launched fresh
Windows x86 clients against the read-only Steam installation (App 974090).
Windows reported an execute access violation (`0xc0000005`, operation 8)
at the exact value of entity 34's saved `play` field in every failing run.
A second, independently written save moved the fault along with the field.

| Vulkan save | Load renderer | DLL base on load | Saved InitGame | Saved play and fault PC |
| --- | --- | --- | --- | --- |
| Original slot 19 | Vulkan | `0x30a30000` | `0x35d739a0` | `0x35d7b4f0` |
| Original slot 19 | OpenGL | `0x20000000` | `0x35d739a0` | `0x35d7b4f0` |
| Independent slot 19 | OpenGL | `0x20000000` | `0x2fc439a0` | `0x2fc4b4f0` |

In both decoded `parlo1.sav` files the record index and entity number were
34, the class was `target_effect` (137) and the style was 54
(`TE_EXPLOSION1_NP`). The field lay 556 bytes into the record. Its value
was `InitGame + 0x7b50` in each file. That difference is diagnostic only.

A load can unload and reopen the game module within one process. Windows
sometimes reuses its previous address, which explains successful repeats.
The original failure is consistent with this mechanism. Only the three
reproductions above have recorded fault addresses.

## Why the fix works

Blendo's published GPL source defines the
[entity layout](https://github.com/blendogames/gravitybone/blob/1c8b4c0818c18ba414f39858ab9e7a9b9250f702/game/g_local.h#L1587-L1756)
and [class identifiers](https://github.com/blendogames/gravitybone/blob/1c8b4c0818c18ba414f39858ab9e7a9b9250f702/game/laz_misc.h#L197).
A Windows x86 header probe measured 1,892 bytes per entity and offsets
108, 280, 556 and 768 for `inuse`, `class_id`, `play` and `style`.
The [save field list](https://github.com/blendogames/gravitybone/blob/1c8b4c0818c18ba414f39858ab9e7a9b9250f702/game/g_save.c#L79-L102)
omits `play` from the functions converted to relative offsets.
[SP_target_effect](https://github.com/blendogames/gravitybone/blob/1c8b4c0818c18ba414f39858ab9e7a9b9250f702/game/g_target.c#L2451-L2570)
chooses it by style. These sources served as contract references.

The server spawns the map before calling [ReadLevel](https://github.com/blendogames/gravitybone/blob/1c8b4c0818c18ba414f39858ab9e7a9b9250f702/game/g_save.c#L962-L1060).
The [proxy](../../src/server/kmq2_proxy/gravitybone_save.h) remembers those
live callbacks by style, then restores each active effect before the next
frame. A missing style or invalid bounds stop the load. The saved address
never supplies a callback to this repair. The proxy leaves other profiles,
unrecognized layouts, the renderer and the files unchanged.

## Verification

- All three previously failing cases loaded in fresh processes, reached gameplay,
  produced an engine screenshot and exited cleanly. Their input files
  matched the originals byte for byte.
- One Vulkan session completed the original menu sequence followed by
  twelve more loads, cycling the original slot, a quicksave and a new
  manual slot four times. Fourteen connections include the initial game.
- OpenGL saved and reloaded `hof1`. A fresh Vulkan process read the same
  save. A longer Vulkan session loaded both maps, waited 900 frames
  per map before capture, then quicksaved and reloaded each.
  The DLL moved from `0x30630000` to `0x30320000` in that process.
- Windows x86 and x64 each passed 44 Meson tests. Synthetic records cover
  changed entity order, distinct styles, unrelated and inactive entities,
  missing callbacks, bounds and sibling profiles. Only x86 ran the retail
  module. A concurrent x64 run timed out in `rmlui_core_tests` before the
  full rerun passed.

The [save gate](COMPATIBILITY.md#gravity-bone-gravitybone-gate-matrix)
remains partial. This exercise used direct mission loads and fnTech2 saves.
A complete campaign through checkpoints and save exchange with the original
engine were outside this test.
