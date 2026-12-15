# Player Guide (Offline HTML Edition)

Release packages include all fnTech2 player guides as a self-contained set of
offline web pages in their `manual/` folder, styled in fnTech2's amber-and-steel
dark and light themes. Players open `manual/index.html` directly from disk or
follow the link in the package's `README.html` with no network access required.

The Markdown guides in [`docs/`](../README.md#player-guides) remain the single
source of truth. [`scripts/player_manual.py`](../../scripts/player_manual.py)
renders them with the static assets kept in this folder:

- [`manual.css`](manual.css) — dark (default) and light themes, responsive
  desktop/mobile layouts, code blocks, callouts, tables, and print styles.
- [`manual.js`](manual.js) — theme switcher, narrow-screen navigation drawer,
  clipboard copy buttons on examples, "On this page" scroll spy, and instant
  heading/cvar search (`/` shortcut). Every page reads cleanly even without
  JavaScript enabled.
- [`fntech2-logo.svg`](fntech2-logo.svg) and [`favicon.svg`](favicon.svg) —
  vector fnTech2 emblems bundled offline.

## Building a local preview

```sh
python scripts/player_manual.py --output .tmp/manual
```

`scripts/package_release.py` invokes the same builder for every release archive
and fails the build if any guide contains a broken internal link or renamed
section anchor.
