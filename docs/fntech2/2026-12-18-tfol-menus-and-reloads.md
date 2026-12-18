# Thirty Flights of Loving menus and reloads

On 18 December 2026 the Windows x86 client ran the Steam release's
`kmq2gamex86.dll` on OpenGL and Vulkan. The [machine-readable record](2026-12-18-tfol-menus-and-reloads.json)
identifies the inputs, commands, builds and outcomes. The
[gate matrix](COMPATIBILITY.md#thirty-flights-of-loving-tfol-gate-matrix)
remains partial.

## Retail observations and implementation

The reference was a private copy of Steam App 214700. Its console reported
KMQ2 0.20u8 x86 Win32 RELEASE May 28 2026. The installed Windows build
supplied only the x86 game DLL. All runs were windowed. The engines wrote
the screenshots. The originals, saves, DLLs and game art stay local.

| Screen | Retail observation | fnTech2 |
| --- | --- | --- |
| Title and pause | Three Roman-numbered actions on a printed sleeve. A smaller card occupies the lower right during play. | Classic and Modern load the mounted backgrounds and wordmarks. Both darken the live scene. Modern adds Resume. |
| Career | Thirty Flights of Loving and Gravity Bone each have a Developer Commentary row. Load Game, Save Game, Credits and Cancel follow. | Both paths set skill 1 and choose commentary before running the shipped alias. The title starts a fresh game even with an occupied quicksave. Save Game requires a running level. |
| Options | Sound, Controls, Display and Done. The bindings page starts with 13 movement, item, action and save commands. | These categories come first. Extended engine controls remain under More Options and the dedicated settings pages. |
| Saves | 23 manual rows. Load shows level entry and autosave above the manual list. | Save exposes `save2` through `save24`. Load includes `save0`, `save1` and fnTech2's quicksave and rotation history. Modern keeps overwrite and delete confirmations. The retail thumbnail layout differs. |
| Credits and quit | Credits include Brendon Chung, Chris Remo, audio contributors, special thanks and port credits. Quit uses two graphics with Y/N captions. | Both options use the game's own credits and quit art. Cancel starts focused. Modern adds buttons and an unsaved-progress warning during play. |
| Console | Black half-height backing, white text, bracket prompt, orange line and orange version text. The pause label sits below the console. | Classic and retained follow these cues. Retained also identifies the renderer and keeps the scroll and keyboard controls. |

The menu commands used the desktop graphics. The installed `default.cfg`
defines `newgame` as a single-player start on `bar1` and
`gravitybonegame` on `parlo1`. The supplied `defaultgamepad.cfg` maps
jump, action, previous and next item and use item. The TFoL profile remains
active for both stories. Neither the former `airport` placeholder nor an
unlisted third campaign is offered. `lob1` was opened directly for an
additional visual check.

In the retail `lob1` frames the average grayscale level in a fixed area
of the corridor fell from 130.74 to 52.29 on pause. This supports the
60% black overlay. Lighting, camera position, timing, framing and the
appearance of the first-person model vary across engines. The comparison
uses full frames. The local gallery includes 44 views and 144 captures,
including 11 Classic versus Modern checks at 640 × 480. Previous retained
screens are included only when a matching route existed. A separate page
shows 36 OpenGL and Vulkan frames after load.

## Save and commentary checks

- With the retail module on Vulkan, started `bar1` with commentary, bundled
  `parlo1` normally, `parlo1` with commentary and `bar1` normally. Each
  start wrote a distinct manual slot and a quicksave. All four manual loads
  restored the expected map and commentary value.
- Reopened byte-identical copies of these four slots, the latest quicksave
  and OpenGL slot 24 in fresh test homes. The final Windows x86 build loaded
  that six-slot sequence twice on each renderer. All 24 connections completed,
  restored the expected commentary values and exited normally. Neither
  renderer reproduced the standalone Gravity Bone reload fault.
- Classic and Modern also wrote a manual save and quicksave and reloaded
  slot 24 during the opening hallway sequence on OpenGL. Rechecked the
  standalone Gravity Bone menus separately with both front ends.
- Windows x86 and x64 passed all 44 Meson tests per architecture. The
  Python suite passed all 185 tests. The x64 suite exercises the menu logic and the synthetic ABI. Its result does
  not establish retail x64 execution.

The [published Career flow](https://github.com/blendogames/thirtyflightsofloving/blob/245e73bb183396319d75d4ca79e4421670a73be3/ui/menu_game.c#L142-L213),
[save row numbering](https://github.com/blendogames/thirtyflightsofloving/blob/245e73bb183396319d75d4ca79e4421670a73be3/ui/menu_game_saveload.c#L276-L291)
and [checkpoint command](https://github.com/blendogames/thirtyflightsofloving/blob/245e73bb183396319d75d4ca79e4421670a73be3/tfol/g_target.c#L4577)
corroborate the cvar choices and slot assignments. The published
[TFoL save fields](https://github.com/blendogames/thirtyflightsofloving/blob/245e73bb183396319d75d4ca79e4421670a73be3/tfol/g_save.c#L79-L93)
include `play` among the function fields. The standalone Gravity Bone
callback repair remains isolated to its original ABI. These GPL sources
served as references. No external implementation text was imported.

## Scope and limitations

The retail client exited with an access violation during the first menu
probe with sound initialization disabled. Subsequent reference runs
initialized sound with both volume settings at zero and music disabled.
fnTech2 used disabled sound. Commentary selection was checked by command
and cvar state. Audio playback, full campaign and automatic checkpoint
progression, exchange with original-engine saves, alternate releases,
physical controls and controller-specific artwork remain unverified.
The client logged missing generic Quake II HUD images while loading the
game. The captures did not require those resources.
