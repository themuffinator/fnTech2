# REL-03 Closure & REL-01 / REL-02 Release Packaging Qualification (15 December 2026)

> **Scope:** Closes **`REL-03`** (deterministic engine sidecar package `fntech2-pkg.fnz`, six plain-language player guides, and searchable offline HTML player manual `manual/`) and advances **`REL-01`** (`Not started` → `Partial`) and **`REL-02`** (`Partial`) through cross-platform release packaging, PE/ELF runtime auditing, manifest rendering, and fresh-extract live runtime verification.

## 1. Summary of Verdicts

| Roadmap Task | Status | Scope Verified in This Record | Remaining External / Upstream Blockers |
| --- | --- | --- | --- |
| **REL-03** | **Closed (`PASS`)** | Deterministic fixed-timestamp CRC-verified `fntech2-pkg.fnz` + strict `games/<canonical-profile>/<gamedir>/<qpath>` C reader wired into `.azb`, `.lights.json`, `.fog`, opt-in CRC `.ent`, and `captions/*.json` loaders (`sidecar_status` command); 6 plain-language player guides (`DISPLAY.md`, `AUDIO.md`, `CONSOLE.md`, `SCREENSHOTS.md`, `VISUALS.md`, `ENTITY_EDITOR.md`); searchable dark/light offline HTML `manual/` (17 files) bundled inside every release archive and linked from `.install/README.html`; build-time broken-link & retail-asset rejection. | None. |
| **REL-01** | **Partial (`IN PROGRESS`)** | Synchronized `CHANGELOG.md`, `README.md`, `.install/README.html`; audited engine-only release zips/tarballs (`scripts/package_release.py`, `scripts/verify_release_layout.py`); Windows PE runtime-dependency checker (`scripts/windows_pe.py`, `scripts/check_windows_runtime_deps.py`); Linux ELF GLIBC checker (`scripts/check_elf_glibc.py`); hardened `.github/workflows/release.yml` (`draft: true`, `prerelease: false`, zero-retail audit, PE/ELF/layout gates); fresh-extracted Win64, Win32, and Linux x64 live boot verification. | Open 1.0 compatibility gates (`Q2CL-01`, `Q2DT-02`, `Q2RE-01`, `REND-05`, `INP-01`, `PLAT-01`; `17 / 24` closed) and publishing a tagged ordinary GitHub release (`git tag -a vX.Y.Z`). |
| **REL-02** | **Partial (`IN PROGRESS`)** | All `packaging/` channels (`Flatpak`, `AppImage`, `Arch AUR`, `macOS .app`, `Homebrew`, `Scoop`, `Winget`) updated to all 22 profiles across 19 titles and bundling `fntech2-pkg.fnz` + `manual/`; `scripts/render_packaging_manifests.py` validating rendered JSON/YAML/PKGBUILD/Formula manifests; WSL2 Linux AppDir staging + `desktop-file-validate` + `appstreamcli validate` + `./AppRun --dedicated` live boot; macOS `.app` bundle layout & `Info.plist` XML verification; updated `docs/MIGRATION.md`. | Physical macOS `.app` execution, physical Steam Deck / Flatpak installation smoke test, first tagged CI release, and external store submissions (Flathub, AUR, Winget, Scoop, Homebrew). |

## 2. Deterministic Engine Sidecar Package (`fntech2-pkg.fnz`)

- **Specification:** [`docs/fntech2/PACKAGES.md`](PACKAGES.md).
- **C Runtime & Loaders:**
  - [`inc/common/sidecar_pkg.h`](../../inc/common/sidecar_pkg.h) & [`src/common/sidecar_pkg.c`](../../src/common/sidecar_pkg.c): self-contained ZIP central-directory reader with CRC-32 verification, canonical 22-profile allowlist, engine-sidecar-only qpath allowlist (`maps/*.azb`, `maps/*.lights.json`, `maps/*.fog`, `maps/*.ent`, `captions/*.json`, `hud/*.json`), symlink/traversal/duplicate rejection, unified Windows parent-directory (`../fntech2-pkg.fnz`) discovery, and `sidecar_status` console command. Never mounted into `fs_searchpaths`.
  - Wired cleanly into [`src/common/files.c`](../../src/common/files.c), [`src/common/cmodel.c`](../../src/common/cmodel.c) (`sv_map_fixes`), [`src/client/sound/al.c`](../../src/client/sound/al.c) (`.azb`), [`src/client/sound/subtitles.c`](../../src/client/sound/subtitles.c) (`captions/<profile>.json`), [`src/renderer/presentation_fx.c`](../../src/renderer/presentation_fx.c) (`.lights.json`), and [`src/renderer/volumetrics.c`](../../src/renderer/volumetrics.c) (`maps/<map>.fog`).
- **Starter Assets (`pkg/`):** 7 clean-room engine-owned files across `q1`, `q1re`, `q2`, and `q2re` (`captions/*.json` and `hud/fntech2-hud.json`).
- **Cross-OS Reproducibility:** Building `fntech2-pkg.fnz` independently on Windows (Python 3) and WSL2 Ubuntu Linux (Python 3) produced the exact same byte-identical archive:
  - `SHA256 = e4116007e9be22a7013caa88d98dfaee9b7e579ca767bbc1288accab552d4542` (7 valid entries).

## 3. Plain-Language Player Guides & Offline HTML Player Manual (`manual/`)

- **New Player Guides:** [`docs/DISPLAY.md`](../DISPLAY.md), [`docs/AUDIO.md`](../AUDIO.md), [`docs/CONSOLE.md`](../CONSOLE.md), [`docs/SCREENSHOTS.md`](../SCREENSHOTS.md), [`docs/VISUALS.md`](../VISUALS.md), [`docs/ENTITY_EDITOR.md`](../ENTITY_EDITOR.md).
- **Offline HTML Generator:** [`scripts/player_manual.py`](../../scripts/player_manual.py) and static theme assets under [`docs/manual/`](../manual/) (`manual.css`, `manual.js`, `fntech2-logo.svg`, `favicon.svg`) render 11 guides + 22 profile tiles into 17 self-contained offline files (`manual/index.html` + per-guide pages + client-side search index) with dark/light toggle and build-time broken-link/anchor rejection.
- **Visual & Documentation Checks:** Verified rendered Dark theme, Light theme, Display guide page, and regenerated `.install/README.html` in headless Edge; all 6 new player guides added to `tests/online_provider_source_tests.py` (`USER_FACING_DOCS`) to enforce silence on optional online bridge libraries.

## 4. Automated Tests & Build Matrix

| Target / Suite | Host / Compiler | Result |
| --- | --- | --- |
| `fntech2.ded.exe`, `fntech2-launcher.exe`, `sidecar_pkg_tests.exe`, `core_features_tests.exe`, `presentation_fx.c.obj`, `volumetrics.c.obj` | Windows x64 (`meson/build/win64-dev`, MSVC 19.50) | **PASS** (`2/2` C suites OK) |
| `fntech2.ded.exe`, `fntech2-launcher.exe`, `sidecar_pkg_tests.exe`, `core_features_tests.exe`, `presentation_fx.c.obj`, `volumetrics.c.obj` | Windows x86 (`meson/build/win32-dev`, MSVC 19.44, `-Dwerror=true`) | **PASS** (`2/2` C suites OK) |
| `fntech2.ded`, `sidecar_pkg_tests`, `core_features_tests` | WSL2 Ubuntu Linux x64 (`/var/tmp/fntech2-linux-build`, GCC 13.3) | **PASS** (`2/2` C suites OK) |
| `tests/sidecar_pkg_tests.py` | Windows Python 3 | **PASS** (`4/4`) |
| `tests/player_manual_tests.py` | Windows Python 3 | **PASS** (`2/2`) |
| `tests/package_release_tests.py` | Windows Python 3 | **PASS** (`6/6`) |
| `tests/online_provider_source_tests.py`, `tests/generate_docs_tests.py`, `tests/docs_links_tests.py`, `tests/roadmap_contract_tests.py` | Windows Python 3 | **PASS** |

*Note on `fntech2.exe` / `al.c` / `subtitles.c` during this verification pass:* An unrelated concurrent working-tree edit in `inc/client/pickup_visibility.h(68)` (outside `REL-*` scope) prevented linking a fresh `fntech2.exe` binary in the shared workspace; all `REL-*` common/dedicated/renderer objects compiled cleanly on Win64, Win32 (`-Dwerror=true`), and Linux x64, and `al.c`/`subtitles.c` additions were audited line-by-line against `inc/common/sidecar_pkg.h`.

## 5. Real Release Archive Audits & Fresh-Extract Live Probes

Two engine-only archives were built into `.tmp/rel-verify/dist/` and audited end-to-end:

- **Windows Unified Archive:** `fntech2-0.1.0-windows-unified.zip`
  - `SHA256 = 4325f5c76f62127ad3e84c0b6dcbe980973e99d6604cc7522d637293e2a1b2b1`
  - `package_release.py audit`: **PASS** (engine-only + nested `fntech2-pkg.fnz` verified).
  - `verify_release_layout.py`: **PASS** (`41 files`, `manual/` + `fntech2-pkg.fnz` + Win64/Win32 PE architecture verified).
  - `check_windows_runtime_deps.py --require-pe`: **PASS** (`8 PE file(s)` validated; zero non-system/unbundled DLL imports).
  - **Fresh-Extract Live Probes (`.tmp/rel-verify/extract-win/`):**
    - `win64\fntech2.ded.exe +set com_gameProfile q2re ... +sidecar_status +quit` → `rc=0`, auto-discovered root `../fntech2-pkg.fnz`, reported `Active profile : q2re (2 scoped entries of 7 total, 0 ignored)` with `fntech2-pkg.fnz` absent from `fs_searchpaths`.
    - `win32\fntech2.ded.exe +set com_gameProfile q2 ... +sidecar_status +quit` → `rc=0`, auto-discovered root `../fntech2-pkg.fnz`, reported `Active profile : q2 (2 scoped entries of 7 total, 0 ignored)`.
    - `fntech2-launcher.exe --no-system-scan --search-folder "<Steam Q2>" --size 1280x760 --screenshot ...` → `rc=0`, verified visually (`fnTech2 0.1.0 · x64 + x86 auto-dispatch`, discovered both classic `Quake II` x86 and `Quake II Rerelease` x64).
- **Linux x86_64 Archive:** `fntech2-0.1.0-linux-x86_64.tar.gz`
  - `SHA256 = 47d04e67fa91c72980e6d70277d8f15b7a3fa2b90805dadd4fa9b3a8d67a7be1` (reproducible normalized POSIX tar/gzip; caught and fixed a cross-host packaging bug where ELF executables archived from Windows lost `+x` `0755` permissions, plus normalized CRLF → LF across Linux/macOS packaging scripts).
  - `package_release.py audit`: **PASS**.
  - `verify_release_layout.py`: **PASS** (`25 files`, `manual/` + `fntech2-pkg.fnz` verified).
  - `check_elf_glibc.py --require-elf --max-glibc 2.39`: **PASS** (`2 ELF file(s)`, highest symbol `GLIBC_2.38`).
  - **Fresh-Extract Live Probes (WSL2 Ubuntu, non-root `nobody`):**
    - Extracted `fntech2.ded +set com_gameProfile q2re ... +sidecar_status +quit` → `rc=0`, loaded sibling `fntech2-pkg.fnz` (`2 scoped entries of 7 total, 0 ignored`).
    - `packaging/linux/build-appimage.sh ... --appdir-only /tmp/fntech2-appdir` → **PASS** (`AUDIT PASSED`, `desktop-file-validate` OK, `appstreamcli validate --no-net` pedantic PASS), and `/tmp/fntech2-appdir/AppRun --dedicated ... +sidecar_status +quit` → `rc=0`, loaded `/tmp/fntech2-appdir/usr/bin/fntech2-pkg.fnz` (`2 scoped entries of 7 total, 0 ignored`).
    - `packaging/macos/build-app-bundle.sh ... /tmp/fnTech2.app 0.1.0` → **PASS** (`AUDIT PASSED`, valid `Contents/Info.plist` XML via `plistlib`, bundled `Contents/MacOS/fntech2-pkg.fnz` and `Contents/Resources/manual/index.html`).
- **Downstream Manifests (`scripts/render_packaging_manifests.py`):**
  - Rendered and schema-validated 4 manifests from `SHA256SUMS.txt` (Scoop JSON, Winget YAML, Arch AUR `PKGBUILD`, Homebrew Formula) → **PASS**.
