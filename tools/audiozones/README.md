# fnTech2 BSP Acoustic Zone Compiler (`fntech2-audiozonesc`)

`fntech2-audiozonesc` is fnTech2's offline BSP acoustic zone compiler and
auditor (`AUD-03`), adapted cleanly to the id Tech 2 / Quake 1 BSP ecosystem
from sister engine [fnTech3](https://github.com/themuffinator/fnTech3)
(`GPL-2.0-or-later`).

It produces validated binary `FQAZ` v3 `.azb` sidecars (`maps/<map>.azb`, or
profile-namespaced `games/<profile>/<gamedir>/maps/<map>.azb` inside
`fntech2-pkg.fnz`) loaded automatically by OpenAL Soft when `s_alAudioZones 1`.
Missing or malformed `.azb` files are safely rejected with automatic fallback
to fnTech2's runtime ray-probe EFX heuristics.

## Supported inputs

- **Hand-authored `.audiozones` scripts** (room boxes, presets, material
  classes, `outdoor`/`underwater` flags, reverb/occlusion/filter biases, and
  explicit inter-room portal blend hints).
- **Direct BSP analysis (`--from-bsp`)**:
  - **Quake II** `IBSP` v38 (`q2`, `q2-demo`, `q2-test`, `kmq2`, `kingpin`, `heretic2`, `anachronox`, etc.)
  - **Quake II Rerelease** `QBSP` (`q2re`)
  - **Quake 1 / Hexen II** `BSP29`, `2PSB`, and `BSP2` (`q1`, `q1re`, `qw`, `hexen2`, `hw`)

## Usage

```powershell
# Compile a hand-authored zone file
fntech2-audiozonesc -o baseq2/maps/base1.azb base1.audiozones

# Generate acoustic zones directly from a Quake II, Q2RE, or Quake 1 BSP
fntech2-audiozonesc --from-bsp --max-zones 128 -o baseq2/maps/base1.azb base1.bsp

# Merge manual overrides on top of BSP-generated zones
fntech2-audiozonesc --from-bsp --merge base1.audiozones -o baseq2/maps/base1.azb base1.bsp

# Inspect or audit a compiled .azb sidecar
fntech2-audiozonesc --dump baseq2/maps/base1.azb
fntech2-audiozonesc --audit --strict --samples 4096 baseq2/maps/base1.azb
```
