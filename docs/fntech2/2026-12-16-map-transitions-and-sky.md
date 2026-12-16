# Local map transitions and sky color on `cool1`

Windows live checks on 2026-12-16 used the supplied Quake II x86 and Quake II
Rerelease x64 modules with matching fnTech2 clients. Both clients and
dedicated servers built incrementally. Only local client sessions were run.
No gate status changes or retail-peer comparisons are implied.

## Map transitions

Before the fix the x64 OpenGL client reached `base1` after `q2dm1`. It was
active at frame 1134 with no queued commands or pending wait. The log also
showed that the first map saved only 1,023 of 1,528 pending command bytes.

Two paths lost commands. The restart packet from the previous local server
cleared commands already deferred for its replacement. Preserving them on a
live loopback reconnect let the run reach `waste1`, where the truncated
script ended. Saving the entire queued text until activation restored the
remaining map and `quit`. Individual line and total queue limits still apply.

| Profile | Map order | OpenGL | Vulkan |
| --- | --- | --- | --- |
| `q2re` x64 | `q2dm1 → base1 → waste1 → q2dm3` | 18 captures, exit 0 | 18 captures, exit 0 |
| `q2` x86 | `q2dm1 → base1 → cool1 → q2dm1` | 4 captures, exit 0 | 4 captures, exit 0 |

Additional x64 OpenGL runs completed a 60,275-byte config with all 90
padding markers, four loads without intervening waits, a 12-load cycle
and three `gamemap` changes.

## Sky color

Vulkan copied encoded sky faces into a UNORM array even when the source
textures used sRGB. Keeping the face format for both the array and its
view restores the same decoding as OpenGL. Incompatible faces retain the
six-face fallback. Fog equations and exposure settings are unchanged.

At `teleport 166 -712 9 -60 90 0` on `cool1`, the mean green channel of
the sky was 99.96 in OpenGL and 157.90 in Vulkan before the fix, in linear
mode with fog on. The table gives the largest absolute difference between
the two renderers' mean RGB channels after the fix, on a 0–255 scale.

| Color pipeline | Fog on | Fog off |
| --- | ---: | ---: |
| Linear | 0.00 | 0.05 |
| Legacy | 0.15 | 0.28 |

Measurements use 1024×576 engine PNGs, pixels x = 200–379 and y = 20–144
from the upper left, rounded to two decimals. These are region means.
The runs also captured the pool at pitch 15 with Classic and Ultra liquids.

## Reproduction

The [companion JSON](2026-12-16-map-transitions-and-sky.json) gives binary
and module hashes, the launch template and each config. For each run use
a fresh home under `.tmp/`, write the selected `audit_cfg` lines to
`<home>/baseq2/audit.cfg`, and use the matching installation as the read-only
base directory. Check `baseq2/logs/trace.log` for the ordered map loads and
completion marker, then inspect `baseq2/screenshots/`. No game files or
screenshots are included in the repository.
