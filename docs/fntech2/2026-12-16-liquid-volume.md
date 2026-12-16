# Subsurface currents, moving obstacles and falling water

This extends the [shallow-water solver](2026-12-16-shallow-water.md) on
High and Ultra. The [run record](2026-12-16-liquid-volume.json) contains
the build and installation identities, launch arguments, camera scripts,
velocity samples and image comparisons.

## Implementation plan and result

1. Sample the bed when a tile is created or moved. The shared surface
   solver uses the shallower of two neighbouring depths for discharge
   across their common face. The active wave layer spans 3 to 12 world
   units to keep the fixed step stable.
2. Resolve flow below the surface on a staggered 32 × 32 × 6 grid. Each
   60 Hz step advects all three velocity components, exchanges horizontal
   momentum with the surface and uses six pressure iterations to reduce
   divergence. Solid and dry neighbours block normal velocity. The wet
   grid reaches at most 96 units below High and 120 below Ultra.
3. Project model bounds onto the waterline. Brush movers use oriented
   rectangles and animated models use ellipses. Coverage is cleared and
   recomputed each frame, so stationary obstructions divert water and
   departing ones leave a free channel. Unresolved models retain a round
   wake. Fully submerged movement injects momentum below the surface.
4. Sample that velocity for spray and suspended particles. Splash drops
   inherit horizontal drift and can kick their original pool once when
   they land. Ultra carries motes and buoyant bubbles with the local
   current. A bubble crossing into air can disturb the surface.
5. Transport flow down an 8 × 8 grid on each nearby waterfall. The
   inlet samples an upstream pool when available. Gravity accelerates
   the falling water. The outlet drives spray, foam and plunging jets.
   Both renderers sample the same four nearest sheets for displacement
   and shading. The original polygon fan remains available to Classic.

These are local rendering effects. The solver allocates storage on demand
and the surface can run without the 3D grid. Coarse cells that overlap
dry land are excluded, so a narrow channel can have surface flow alone.
Depth samples can miss features thinner than their spacing. The simulation
uses bounded velocities, a local pressure approximation and mapped sources.
It does not move the game's waterline, collision hulls, actors or gameplay
objects. Lava retains its thermal material. Medium remains the default.

## Solver evidence

A separate Windows x64 test harness linked the renderer test build's
surface and volume objects. In a flat 512-unit pool, a central source ran
for 144 ticks. In the sampled vertical section the fastest descent was
21.398 units/s and the fastest rise was 6.696 units/s at shutoff. After
96 more ticks they fell to 2.948 and 0.797 units/s. In a separate run a
submerged body moved horizontally and down for 48 ticks, then stopped.
Peak forward velocity in the section declined from 32.133 units/s at
tick 48 to 3.319 units/s at tick 240. These values describe the synthetic
fixture. They are independent of the map captures.

## Runtime evidence

Windows x64 `q2re` used the installed rerelease module. The client wrote
48 Ultra samples and nine High samples per view and renderer with
`screenshotpng` at 1024 × 576. The script advanced three 16 ms frames
between Ultra samples and 16 frames between High samples. All
runs used isolated test homes, windowed headless rendering and disabled
input on one NVIDIA GeForce RTX 4060 Laptop GPU. Independent runs can
differ in actor timing and rendering. The measurements use mean absolute
RGB differences in 8-bit levels across the whole image.

| View | High mean | Ultra mean | Ultra worst frame |
| --- | ---: | ---: | ---: |
| `cool1` surface wake | 1.538 | 1.631 | 2.177 |
| `cool1` submerged pass | 0.773 | 0.817 | 0.906 |
| `waste2` channel | 1.436 | 1.408 | 2.366 |
| `fact1` waterfall | 1.774 | 1.794 | 1.976 |

Every adjacent pair changed in each sequence. Visual checks at different
times showed the wake spreading and fading, foam moving along the channel,
bubbles rising and spray changing at the base of the waterfall. The
channel is dark and looks slightly warmer in OpenGL. The two renderers
agree on motion while retaining small shading differences. The eight
lossless Ultra clips decoded to the original 384 engine captures.

The rerelease logged a missing stable social ID in these offline runs.
The warning did not prevent local play or captures.

A paused Classic → Ultra → Classic cycle restored all pixels for water,
slime, lava and a waterfall on both renderers. During development, using
only the subdivided waterfall mesh changed some Classic pixels by one
level. Keeping the original fan fixed that difference. Relative to the
previous shallow-water build the final waterfall, slime and lava Classic
views matched exactly. The `cool1` view changed above row 280. Every pixel
from that row to the bottom matched.

The original Windows x86 `q2` game module also loaded `cool1` in Classic,
Medium and Ultra on both renderers. A test-home entity override positioned
the camera because the original module treats the scripted teleport as
chat. These six captures are still views. No other profile, GPU vendor or
operating system was exercised in this pass.

A final bounds check covers custom grids with fractional voxel spacing.
The integer depth limit can extend past the last interpolation layer.
After adding the guard and a 33-unit regression fixture, the rebuilt
clients completed another nine Ultra samples per view and renderer plus
the six retail stills. The run record lists these executable hashes and
measurements separately under `boundary_check`.

Both architectures passed `renderer_tests` and `presets_tests`. The
targeted Python suites passed all 48 tests. The Vulkan check validated
106 embedded modules. No compatibility gate changed.
