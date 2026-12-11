#!/usr/bin/env python3
"""Repeatable OpenGL/Vulkan frame-time benchmark harness (PERF-01).

Runs windowed (+set vid_fullscreen 0) isolated (+set homedir .tmp/perf_bench/...)
probes across stock Quake II and Quake II Rerelease scenes, collects unified
FNTECH2_PERF_JSON telemetry lines, computes median/mean/p95/p99 CPU and GPU
phase timings, and writes a JSON summary for before/after comparisons.
"""
from __future__ import annotations

import argparse
import json
import os
import statistics
import subprocess
import sys
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parents[1]


def percentile(values: list[float], pct: float) -> float:
    if not values:
        return 0.0
    ordered = sorted(values)
    idx = (len(ordered) - 1) * (pct / 100.0)
    lo = int(idx)
    hi = min(lo + 1, len(ordered) - 1)
    frac = idx - lo
    return ordered[lo] * (1.0 - frac) + ordered[hi] * frac


def summarize(samples: list[dict[str, Any]]) -> dict[str, Any]:
    if not samples:
        return {"sample_count": 0}

    cpu_frame = [float(s["cpu_ms"]["frame"]) for s in samples]
    cpu_shadow = [float(s["cpu_ms"].get("shadows", 0.0)) for s in samples]
    cpu_world = [float(s["cpu_ms"].get("world", 0.0)) for s in samples]
    cpu_entity = [float(s["cpu_ms"].get("entities", 0.0)) for s in samples]
    cpu_sync = [float(s["cpu_ms"].get("sync_wait", 0.0)) for s in samples]

    valid_gpu = [s for s in samples if s["gpu_ms"].get("valid")]
    gpu_frame = [float(s["gpu_ms"]["frame"]) for s in valid_gpu]
    gpu_shadow = [float(s["gpu_ms"].get("shadows", 0.0)) for s in valid_gpu]
    gpu_world = [float(s["gpu_ms"].get("world_opaque", 0.0)) for s in valid_gpu]
    gpu_entity = [float(s["gpu_ms"].get("entities", 0.0)) for s in valid_gpu]
    gpu_post = [float(s["gpu_ms"].get("postfx", 0.0)) for s in valid_gpu]
    gpu_upload = [float(s["gpu_ms"].get("uploads", 0.0)) for s in valid_gpu]

    draws = [int(s["counts"].get("draws", 0)) for s in samples]
    tris = [int(s["counts"].get("tris", 0)) for s in samples]
    qwi = [int(s["counts"].get("queue_wait_idles", 0)) for s in samples]
    dwi = [int(s["counts"].get("device_wait_idles", 0)) for s in samples]

    last = samples[-1]
    return {
        "backend": last["backend"],
        "device": last["device"],
        "resolution": f"{last['width']}x{last['height']}",
        "sample_count": len(samples),
        "gpu_valid_samples": len(valid_gpu),
        "cpu_frame_ms": {
            "median": round(statistics.median(cpu_frame), 3),
            "mean": round(statistics.mean(cpu_frame), 3),
            "p95": round(percentile(cpu_frame, 95), 3),
            "p99": round(percentile(cpu_frame, 99), 3),
        },
        "cpu_phases_median_ms": {
            "shadows": round(statistics.median(cpu_shadow), 3),
            "world": round(statistics.median(cpu_world), 3),
            "entities": round(statistics.median(cpu_entity), 3),
            "sync_wait": round(statistics.median(cpu_sync), 3),
        },
        "gpu_frame_ms": {
            "median": round(statistics.median(gpu_frame), 3) if gpu_frame else 0.0,
            "mean": round(statistics.mean(gpu_frame), 3) if gpu_frame else 0.0,
            "p95": round(percentile(gpu_frame, 95), 3) if gpu_frame else 0.0,
            "p99": round(percentile(gpu_frame, 99), 3) if gpu_frame else 0.0,
        },
        "gpu_phases_median_ms": {
            "uploads": round(statistics.median(gpu_upload), 3) if gpu_upload else 0.0,
            "shadows": round(statistics.median(gpu_shadow), 3) if gpu_shadow else 0.0,
            "world_opaque": round(statistics.median(gpu_world), 3) if gpu_world else 0.0,
            "entities": round(statistics.median(gpu_entity), 3) if gpu_entity else 0.0,
            "postfx": round(statistics.median(gpu_post), 3) if gpu_post else 0.0,
        },
        "counts_median": {
            "draws": int(statistics.median(draws)),
            "tris": int(statistics.median(tris)),
            "queue_wait_idles_sum": sum(qwi),
            "device_wait_idles_sum": sum(dwi),
            "vk_allocs": int(last["counts"].get("vk_allocs", 0)),
        },
    }


def run_case(
    exe: Path,
    fmt_dir: Path,
    profile: str,
    basedir: Path,
    homedir: Path,
    renderer: str,
    mapname: str,
    vk_device: str,
    geometry: str,
    warmup_waits: int,
    sample_waits: int,
    extra_args: list[str],
    screenshot_name: str | None = None,
) -> dict[str, Any]:
    homedir.mkdir(parents=True, exist_ok=True)
    log_path = homedir / "baseq2" / "logs" / "console.log"
    if log_path.exists():
        log_path.unlink()

    env = os.environ.copy()
    if fmt_dir.is_dir():
        env["PATH"] = str(fmt_dir) + os.pathsep + env.get("PATH", "")

    cmd = [
        str(exe),
        "+set", "sys_exitonerror", "1",
        "+set", "com_gameProfile", profile,
        "+set", "basedir", str(basedir),
        "+set", "homedir", str(homedir),
        "+set", "vid_fullscreen", "0",
        "+set", "vid_geometry", geometry,
        "+set", "r_renderer", renderer,
        "+set", "r_vsync", "0",
        "+set", "r_maxfps", "0",
        "+set", "cl_async", "1",
        "+set", "logfile", "2",
        "+set", "gl_cpu_timers", "1",
        "+set", "gl_gpu_timers", "1",
        "+set", "r_perf_log", "1",
    ]
    if renderer == "vulkan" and vk_device:
        cmd += ["+set", "r_vk_device", vk_device]
    cmd += extra_args
    cmd += ["+map", mapname]
    if warmup_waits > 0:
        cmd += ["+wait", str(warmup_waits)]
    if screenshot_name:
        cmd += ["+screenshot", screenshot_name, "+wait", "4"]
    cmd += ["+wait", str(sample_waits), "+quit"]

    proc = subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=120)
    samples: list[dict[str, Any]] = []
    if log_path.exists():
        for line in log_path.read_text(encoding="utf-8", errors="replace").splitlines():
            idx = line.find("FNTECH2_PERF_JSON ")
            if idx != -1:
                payload = line[idx + len("FNTECH2_PERF_JSON "):].strip()
                try:
                    samples.append(json.loads(payload))
                except json.JSONDecodeError:
                    pass

    # Drop early warmup frames (first 25% of collected samples) so level-load hitch
    # and initial GPU query ramp-up do not skew steady-state medians.
    steady = samples[max(10, len(samples) // 4):] if len(samples) > 15 else samples
    res = summarize(steady)
    res["exit_code"] = proc.returncode
    res["total_samples_captured"] = len(samples)
    res["profile"] = profile
    res["map"] = mapname
    res["vk_device_requested"] = vk_device or "auto"
    return res


def main() -> int:
    parser = argparse.ArgumentParser(description="fnTech2 cross-backend renderer benchmark harness")
    parser.add_argument("--out", type=Path, required=True, help="Output JSON summary path")
    parser.add_argument("--tag", default="baseline", help="Label for this benchmark run")
    parser.add_argument("--geometry", default="1280x720", help="Windowed resolution WxH")
    parser.add_argument("--q2re-dir", type=Path, default=Path(r"C:\Program Files (x86)\Steam\steamapps\common\Quake 2\rerelease"))
    parser.add_argument("--q2-dir", type=Path, default=Path(r"C:\Program Files (x86)\Steam\steamapps\common\Quake 2"))
    parser.add_argument("--vk-devices", default="nvidia,intel", help="Comma-separated r_vk_device selectors")
    parser.add_argument("--maps-q2re", default="base1,mine1,mgu2m2", help="Comma-separated q2re maps")
    parser.add_argument("--maps-q2", default="base1", help="Comma-separated classic q2 maps")
    parser.add_argument("--warmup", type=int, default=30)
    parser.add_argument("--samples", type=int, default=90)
    args = parser.parse_args()

    win64 = ROOT / "meson" / "build" / "win64-dev"
    win32 = ROOT / "meson" / "build" / "win32-dev"
    work_root = ROOT / ".tmp" / f"perf_bench_{args.tag}"

    results: list[dict[str, Any]] = []
    vk_devs = [d.strip() for d in args.vk_devices.split(",") if d.strip()]

    if args.q2re_dir.is_dir() and (win64 / "fntech2.exe").is_file():
        for mp in [m.strip() for m in args.maps_q2re.split(",") if m.strip()]:
            # OpenGL
            results.append(run_case(
                win64 / "fntech2.exe", win64 / "subprojects" / "fmt-12.0.0",
                "q2re", args.q2re_dir, work_root / f"q2re_gl_{mp}",
                "opengl", mp, "", args.geometry, args.warmup, args.samples, [],
            ))
            # Vulkan per requested GPU
            for dev in vk_devs:
                results.append(run_case(
                    win64 / "fntech2.exe", win64 / "subprojects" / "fmt-12.0.0",
                    "q2re", args.q2re_dir, work_root / f"q2re_vk_{dev}_{mp}",
                    "vulkan", mp, dev, args.geometry, args.warmup, args.samples, [],
                ))

    if args.q2_dir.is_dir() and (win32 / "fntech2.exe").is_file():
        for mp in [m.strip() for m in args.maps_q2.split(",") if m.strip()]:
            results.append(run_case(
                win32 / "fntech2.exe", win32 / "subprojects" / "fmt-12.0.0",
                "q2", args.q2_dir, work_root / f"q2_gl_{mp}",
                "opengl", mp, "", args.geometry, args.warmup, args.samples, [],
            ))
            for dev in vk_devs:
                results.append(run_case(
                    win32 / "fntech2.exe", win32 / "subprojects" / "fmt-12.0.0",
                    "q2", args.q2_dir, work_root / f"q2_vk_{dev}_{mp}",
                    "vulkan", mp, dev, args.geometry, args.warmup, args.samples, [],
                ))

    payload = {"tag": args.tag, "geometry": args.geometry, "results": results}
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")

    for r in results:
        print(
            f"{r['profile']:4s} {r['map']:6s} {r['backend']:6s} [{r.get('device','?'):30.30s}] "
            f"cpu={r.get('cpu_frame_ms',{}).get('median',0):6.2f}ms (p95={r.get('cpu_frame_ms',{}).get('p95',0):6.2f}) "
            f"gpu={r.get('gpu_frame_ms',{}).get('median',0):6.2f}ms (p95={r.get('gpu_frame_ms',{}).get('p95',0):6.2f}) "
            f"draws={r.get('counts_median',{}).get('draws',0):5d} "
            f"qwi={r.get('counts_median',{}).get('queue_wait_idles_sum',0)} exit={r['exit_code']}"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
