# fnTech2 manual releases

The first fnTech2 version is **0.1.0**, tagged **v0.1.0**. Following fnTech3's
release policy, GitHub releases are always created as **ordinary draft
releases** for human review and published as **ordinary releases** — never
marked as prereleases. Compatibility evidence and known limitations live
independently in [`COMPATIBILITY.md`](COMPATIBILITY.md).

## Version policy

[`version/fntech2_version.h`](../../version/fntech2_version.h) is the single
source of truth for project identity and version numbers (`MAJOR.MINOR.PATCH`,
tags prefixed with `v`). All numeric components, `FNTECH2_VERSION_STRING`, and
Windows resource macros (`FNTECH2_WINDOWS_FILE_VERSION`,
`FNTECH2_WINDOWS_PRODUCT_VERSION`) must agree. `TWEAK` stays zero for versioned
releases; commit hashes and CI run IDs belong in a release manifest rather than
a fourth version component.

- **Patch**: bug fixes and compatibility improvements within the current minor
  series.
- **Minor**: new functionality or new game-profile milestones during `0.x`.
- **Major**: `1.0.0` requires passing the unified compatibility gates and
  release sign-off in [`COMPATIBILITY.md`](COMPATIBILITY.md) for the `1.0`
  core Quake II milestone (`q2`, `q2-demo`, `q2-test`, `q2re`), while all
  nineteen registered id Tech 2 profiles remain included in every release build
  with their honest status recorded in the ledger.

Once published, never reuse a version or move a published tag.

## Maintaining the changelog

Record reviewed, user-visible changes under `## [Unreleased]` in the root
[`CHANGELOG.md`](../../CHANGELOG.md) as work lands. Keep profile scope exact
and separate observed behavior from inference. Planned work belongs in
[`ROADMAP.md`](ROADMAP.md), not the changelog.

## Preparing a release

1. Update `version/fntech2_version.h` and freeze `CHANGELOG.md`'s
   `[Unreleased]` entries into a dated `## [X.Y.Z] - YYYY-MM-DD` section.
2. Regenerate landing docs:
   ```sh
   python scripts/generate_docs.py
   ```
3. Run the full build and test suites across supported targets (`meson test`,
   `python -m pytest`).
4. Commit the prepared changes on `main`, create an annotated tag
   (`git tag -a vX.Y.Z -m "fnTech2 X.Y.Z"`), and push. The
   [release workflow](../../.github/workflows/release.yml) builds Windows x64,
   Windows x86, Linux x64, Linux ARM64, and macOS ARM64, bundles and audits the
   archives via [`scripts/package_release.py`](../../scripts/package_release.py)
   (producing the unified Windows x64+x86 ZIP, per-platform tarballs, and
   `SHA256SUMS.txt`), and creates an **ordinary draft GitHub release**
   (`draft: true`, `prerelease: false`).
5. Publish only engine-only packages — never include retail assets, retail game
   DLLs, `Q2Game.kpf`, or proprietary runtimes. Packaging manifests for
   Flatpak, AppImage, AUR, Winget, Scoop, and Homebrew live under
   `packaging/`.
