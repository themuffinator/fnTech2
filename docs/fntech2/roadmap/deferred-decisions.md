# Deferred design decisions

> **Development status:** This document describes the current source tree (`0.1.0` development) and its recorded evidence, not a finished compatibility release. See the [compatibility ledger](../COMPATIBILITY.md).

Part of the [fnTech2 development roadmap](../ROADMAP.md), which carries the summary and the open-task list. This document records deferred ambitions without presenting them as promised features, release commitments, or compatibility defects. Promote a decision into a scored task with explicit scope, clean-room provenance, hardware targets, rollback, and acceptance conditions before implementation.

## OPT decision checkpoints

**Not scored: five deferred decisions.** Existing prototypes, third-party ports, or related renderer subsystems do not establish an accepted delivery scope for these ambitions. To promote any `OPT` item:

1. **Establish the need and architectural boundary**: define target profiles, hardware/API requirements, exact rollback to the default path, and clean-room `GPL-2.0-or-later` provenance.
2. **Prove prerequisites**: verify that the relevant `PERF`, `REND`, or `PROF` foundations are closed and measured so new complexity does not regress default play.
3. **Move into a scored category**: assign a stable category task ID and place it in [`version-1.md`](version-1.md#after-10) before landing code.

| ID | Deferred scope and prerequisites |
| --- | --- |
| **OPT-01** | **Optional unified Vulkan path-tracing mode (`r_rt_mode 0\|1`)**: informed by sister-engine [fnTech3's merged Vulkan path tracer](../2026-12-13-fntech3-advancements-review.md#f8-unified-vulkan-path-tracing-blueprint-update-opt-01-refinement-kept-deferred) rather than a separate duplicated renderer module. Built inside `rend_vk` with zero extensions, memory, or frame overhead when `r_rt_mode 0`; pairs hardware ray tracing (`VK_KHR_ray_tracing_pipeline` / `VK_KHR_ray_query`) with a compute-shader binned-SAH BVH fallback (`r_rt_backend 0\|1\|2`, enabling path tracing on Win32 x86 builds where drivers omit x86 RT extensions as well as non-RT Vulkan GPUs); supports PBR companion material packs (`_n`/`_nh` parallax, `_rmo`/`_orm`/`_specGloss`, `_emissive`/`_luma`), animated emissive lights, traced liquids, Q2RTX-style adaptive exposure, and variance-guided denoising with unbiased still accumulation. Requires `PERF-01`–`PERF-07` (closed), explicit hardware/frame-budget targets, clean-room `GPL-2.0-or-later` shader provenance, and zero regression when disabled (`r_renderer vulkan` raster and `opengl` remain unchanged). |
| **OPT-02** | **Additional id Tech 2 titles beyond the initial four profiles** (for example *Heretic II*, *SiN*, *Kingpin*, *Daikatana*, *Anachronox*): fnTech2's immutable profile architecture is designed to host future id Tech 2 games, but no fifth profile enters scope until `q2`, `q2-demo`, `q2-test`, and `q2re` close their 1.0 compatibility gates and each additional title receives an explicit retail-contract, module-ABI, and maintenance decision. |
| **OPT-03** | **Promoted to [`ONL-01` / `ONL-02`](online-services.md)** — Optional online services boundary (`q1re` and `q2re`): clean-room `GPL-2.0-or-later` dual-slot C ABI (`inc/common/online_provider_api.h`), hardened quiet optional loader with zero synthesized state and zero user-doc mentions of external bridge libraries ([`ONLINE_SERVICES_ABI.md`](../ONLINE_SERVICES_ABI.md)). |
| **OPT-04** | **Higher-than-stock server simulation tick rates or modified game physics**: high-refresh rendering (`CORE-02`) decouples visual frame rate from network/game ticks without altering retail 10 Hz / 40 Hz simulation timing. Any future higher-tick option requires a separate protocol, demo, and mod-compatibility design that never breaks retail peer interoperability. |
| **OPT-05** | **Weighted Blended Order-Independent Transparency (WBOIT) / advanced transparency pipelines**: evaluate only after `PERF-04` and `PERF-05` establish baseline sorting, refraction, and fill-rate budgets across classic and `q2re` maps, preserving classic sorted alpha blending as an exact default rollback. |
