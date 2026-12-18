# Gravity Bone menu comparison · 17 December 2026

The reference was the standalone Steam release of Gravity Bone (App 974090).
The comparison used its own windowed OpenGL screenshots, manual, default
bindings and archive inventory. The [probe record](2026-12-17-gravitybone-menus.json)
identifies the binaries, fixtures, commands and scope. No game art ships
with this change.

## What the player sees

| Area | Retail observation | fnTech2 decision |
| --- | --- | --- |
| Main | The gold Citizen Abel plaque faces Career, Options and Quit. A pistol appears under the plaque on initial focus. The in-game page overlays the level without the pistol. | Both draw the installed plaque and lettering. Modern moves the selected word slightly left, adds Resume during play and uses text when the lettering is missing. Both default to a sharp, dimmed scene on pause. An explicit `cl_menuBlur` setting takes precedence. |
| Career | Start New Game, Load Game, Save Game, Credits, Cancel. No difficulty or level picker. | Both use the shipped `newgame` alias, which starts `parlo1` (*Friendly Mutton Chops*), even with an occupied quicksave. Save Game is unavailable before play. Credits identify Brendon Chung, Blendo Games, the special thanks and the music credit. |
| Options | Sound, Controls, Display and Main Menu. Sound exposes effects and music volume. Controls offers sensitivity, inversion, gamepad and key customization. | Both provide compact Sound and Controls pages, scoped resets and More Options. Modern uses the installed Options banner and links to the full input and audio tabs. Display and Customize Keys use the engine editors. |
| Bindings | 13 actions, from movement through Quick Save and Quick Load. Crouch and Center View have no assigned key in the reference capture. | Use the same order, with additional engine utilities afterward. Mouse 1 uses an item, E interacts, wheel up selects the previous item and wheel down or Mouse 2 selects the next. F6 and F9 bind to `save quick` and `load quick`. |
| Saves | 19 manual rows and Cancel. Load has two more rows above the manual group. | Both expose `save1` through `save19`. Load also shows quick and level-entry slots and any occupied rotation backups. Modern keeps its delete and overwrite confirmations. |
| Quit | A poster asks for Y or N. | Both use the installed poster and offer Y/N and explicit choices with Cancel focused first. Modern adds an in-game warning about unsaved progress. |
| Console | The upper half of the view is shaded with black. White text, a `]` prompt, a green version label and a thin orange line stand out against the scene. The installed `pics/conback.jpg` is solid black. | Retained uses translucent black, shadowed white text, an orange rule and a lighter green fnTech2 version. The profile and renderer stay visible. The local prompt uses `]` and remote mode keeps `#`. Opaque and high-contrast modes remain available. |

The two reserved rows are interpreted as quicksave and level entry using the
engine's slot model. The second and third menu icons follow archive numbering.
These assignments are inferences. The controller layout is an fnTech2 default.
The retail comparison did not involve moving the cursor or pressing keys.

## Comparison captures

Each engine wrote its own windowed captures. The local gallery groups
188 original JPEG and PNG frames into 54 comparisons outside version
control. The first four
groups compare retail, Classic, the retained menu after the content audit
and the revised retained menu. The last two compare the three fnTech2
views at other resolutions.

| Group | Screen coverage | Renderer and size |
| --- | --- | --- |
| Title | Main, Career, Load, Credits, Options, Sound, Controls, Keys, Display, Quit | OpenGL 1280×1024 |
| Friendly Mutton Chops | Saturday Club after the elevator opens, pause, Career, Save, Load, Options, Quit | OpenGL 1280×1024 |
| Bad Finger Boogie | Open elevator facing the lobby, pause, Career, Options, Save, Quit | OpenGL 1280×1024 |
| Console | Title, Saturday Club with the pause menu, Saturday Club with the console alone | OpenGL 1280×1024 |
| Widescreen and compact | 14 views each, including the first elevator ride, the populated Load list and Quit after reload | Vulkan 1280×720 and OpenGL 640×480 |

The game started through `newgame` for the first mission. Each engine also
loaded `hof1` directly. The game views show differences in camera framing,
letterboxing and brightness before any menu opens. Independent timing
also affects animation. Compare the menu artwork against those baselines.
Classic submenus use black backing. Retained keeps the dimmed level behind
the submenus and uses a darker backing for the scrolling slot list.

The console comparison uses the revised menus in both retained columns
to isolate the styling change. Each engine printed the same sample lines
and its own version. The alpha, type size and colors are visual choices
based on the reference frames. Classic retains its separate console.
Both backends center the pause label in the space below the console.
The retained OpenGL checks covered quarter, half and full height, opaque
backing, high contrast and the explicit engine theme. The label disappears
when the level is covered. A separate Vulkan run at 1280×720 confirmed
the revised console over the title, pause menu and game.

## Verification and limits

On Windows x86 the retail module ran from a read-only installation. Engine
captures covered both menu backends. Scripted commands opened the menus,
started the game, saved to `save19` and `quick`, reopened Load Game and
reloaded `save19` in process.
The Classic tree tests check reachability, order and slot names. Retained
tests exercise the action handlers with a mock host and check sibling profiles.
Windows x64 builds and automated tests provide no evidence of loading the
x86 DLL. Sound was disabled during capture, so the effects meter may show
zero when the audio subsystem has not registered its volume setting.

One Windows x86 Vulkan repeat with the revised retained menu raised an
unhandled exception after `load save19`, during the second `parlo1` startup.
The same script completed in a fresh test home. [Subsequent tests](2026-12-17-gravitybone-save-relocation.md)
reproduced the fault with the saved slot on both renderers and verified the
fix for the stale effect callback. The original run had no exception trace.

Physical keyboard, pointer and controller navigation, end-to-end playthrough
and listening checks remain open in the [gate matrix](COMPATIBILITY.md#gravity-bone-gravitybone-gate-matrix).
