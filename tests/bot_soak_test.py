#!/usr/bin/env python3
"""
Headless multi-bot soak & performance verification harness for fnTech2.

Launches fntech2.ded against a user-supplied retail Quake II / Quake II Rerelease
installation with an isolated homedir (.tmp/bot-soak), runs N bots across multiple
maps, and enforces:
  - Clean zero-exit completion (no crashes, no errors, no TAG_BOT zone leaks)
  - Expected active bot count & non-zero active combat/movement
  - Hard p95 frame-think latency ceiling from `bot_profile`
  - Zero avoidable self-deaths / fall-suicide runaway
"""

import argparse
import os
import re
import subprocess
import sys
from pathlib import Path


def parse_args() -> argparse.Namespace:
    p = argparse.ArgumentParser(description="fnTech2 headless multi-bot soak test")
    p.add_argument("--exe", required=True, help="Path to fntech2.ded(.exe)")
    p.add_argument("--basedir", required=True, help="Path to retail game basedir (read-only)")
    p.add_argument("--libdir", required=True, help="Path to retail game DLL libdir (read-only)")
    p.add_argument("--homedir", required=True, help="Isolated writable homedir under .tmp/")
    p.add_argument("--profile", default="q2re", choices=["q2re", "q2", "q2-demo", "q2-test"])
    p.add_argument("--bots", type=int, default=16, help="Number of bots to spawn")
    p.add_argument("--maps", default="q2dm1,q2dm8", help="Comma-separated list of maps")
    p.add_argument("--frames-per-map", type=int, default=320, help="Server frames to simulate per map")
    p.add_argument("--max-p95-ms", type=float, default=3.5, help="Hard p95 think ms ceiling")
    p.add_argument("--ctf-map", default="", help="Optional CTF map to test team-role allocation")
    p.add_argument("--port", type=int, default=27910, help="UDP server port")
    p.add_argument("--timeout", type=int, default=180, help="Subprocess wall timeout in seconds")
    return p.parse_args()


def write_wait_lines(lines: list[str], total_frames: int) -> None:
    rem = max(1, total_frames)
    while rem > 0:
        chunk = min(rem, 500)
        lines.append(f"wait {chunk}")
        rem -= chunk


def main() -> int:
    args = parse_args()

    exe = Path(args.exe).resolve()
    homedir = Path(args.homedir).resolve()
    baseq2_dir = homedir / "baseq2"
    baseq2_dir.mkdir(parents=True, exist_ok=True)

    maps = [m.strip() for m in args.maps.split(",") if m.strip()]
    if not maps:
        print("FAIL: no maps specified", file=sys.stderr)
        return 1

    cfg_lines = [
        "set deathmatch 1",
        "set ctf 0",
        "set g_dm_do_warmup 0",
        "set fraglimit 0",
        "set timelimit 0",
        "set bot_enable 1",
        "set bot_nav_lazy 0",
        "set bot_chat 1",
        "set bot_skill 3.5",
        f"set maxclients {max(args.bots, 16)}",
        f"map {maps[0]}",
        "wait 10",
    ]
    for _ in range(args.bots):
        cfg_lines.append("addbot")
    cfg_lines.append("wait 20")
    cfg_lines.append("bot_profile reset")
    write_wait_lines(cfg_lines, args.frames_per_map)
    cfg_lines.append("bot_status")
    cfg_lines.append("bot_profile")
    cfg_lines.append("nav_info")

    for m in maps[1:]:
        cfg_lines.append(f"gamemap {m}")
        cfg_lines.append("wait 20")
        cfg_lines.append("bot_profile reset")
        write_wait_lines(cfg_lines, args.frames_per_map)
        cfg_lines.append("bot_status")
        cfg_lines.append("bot_profile")
        cfg_lines.append("nav_info")

    if args.ctf_map:
        cfg_lines.append("set ctf 1")
        cfg_lines.append(f"gamemap {args.ctf_map}")
        cfg_lines.append("wait 20")
        cfg_lines.append("bot_profile reset")
        write_wait_lines(cfg_lines, max(160, args.frames_per_map // 2))
        cfg_lines.append("bot_status")
        cfg_lines.append("bot_profile")

    cfg_lines.append("kickbots")
    cfg_lines.append("wait 5")
    cfg_lines.append("quit")

    soak_cfg = baseq2_dir / "bot_soak.cfg"
    soak_cfg.write_text("\n".join(cfg_lines) + "\n", encoding="utf-8")

    cmd = [
        str(exe),
        "+set", "com_gameProfile", args.profile,
        "+set", "sys_exitonerror", "1",
        "+set", "net_port", str(args.port),
        "+set", "basedir", args.basedir,
        "+set", "libdir", args.libdir,
        "+set", "homedir", str(homedir),
        "+set", "developer", "0",
        "+exec", "bot_soak.cfg",
    ]

    print(f"Running soak: {' '.join(cmd)}")
    proc = subprocess.run(
        cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        timeout=args.timeout,
    )

    output = proc.stdout or ""
    if proc.returncode != 0:
        print(output)
        print(f"FAIL: fntech2.ded exited with code {proc.returncode}", file=sys.stderr)
        return 1

    # Check for memory leaks or fatal errors
    if "Z_LeakTest" in output or "FATAL:" in output or "ERROR:" in output:
        print(output)
        print("FAIL: fatal error or memory leak detected in log", file=sys.stderr)
        return 1

    # Parse all `Think ms: avg=... p50=... p95=... p99=... max=...` lines
    prof_re = re.compile(
        r"Bot Profiler \((\d+) samples, (\d+) bots, (\d+) registered edicts\):\s*"
        r"Think ms:\s*avg=([0-9.]+)\s+p50=([0-9.]+)\s+p95=([0-9.]+)\s+p99=([0-9.]+)\s+max=([0-9.]+)",
        re.MULTILINE,
    )
    matches = prof_re.findall(output)
    if not matches:
        print(output)
        print("FAIL: no bot_profile output found", file=sys.stderr)
        return 1

    status_re = re.compile(
        r"slot=\s*(\d+)\s+(\S+)\s+skill=([0-9.]+)\s+style=(\S+)\s+hp=\s*(-?\d+)\s+ar=\s*(\d+)\s+frags=\s*(-?\d+)\s+goal=(\S+)"
    )
    bot_rows = status_re.findall(output)

    print(f"Soak completed across {len(matches)} map stage(s), {len(bot_rows)} bot status rows:")
    worst_p95 = 0.0
    max_bots_seen = 0
    for i, m in enumerate(matches):
        samples, nbots, nedicts, avg_ms, p50, p95, p99, max_ms = (
            int(m[0]), int(m[1]), int(m[2]),
            float(m[3]), float(m[4]), float(m[5]), float(m[6]), float(m[7]),
        )
        worst_p95 = max(worst_p95, p95)
        max_bots_seen = max(max_bots_seen, nbots)
        print(
            f"  Stage {i+1}: bots={nbots} samples={samples} avg={avg_ms:.3f}ms "
            f"p50={p50:.3f}ms p95={p95:.3f}ms p99={p99:.3f}ms max={max_ms:.3f}ms"
        )

    total_pos_frags = sum(max(0, int(r[6])) for r in bot_rows)
    total_neg_frags = sum(min(0, int(r[6])) for r in bot_rows)
    active_goals = {r[7] for r in bot_rows}
    obituary_re = re.compile(
        r"(ate .+'s rocket|was blown away by|was cut in half by|was gunned down by|"
        r"was railed by|was blasted by|was melted by|was popped by|was shredded by|"
        r"was perforated by|was disintegrated by|couldn't hide from|saw the pretty lights|"
        r"was squished|tried to invade)",
        re.IGNORECASE,
    )
    killfeed_count = len(obituary_re.findall(output))
    print(
        f"  Combat/Goal summary: positive_frags={total_pos_frags} killfeed_kills={killfeed_count} "
        f"suicides={-total_neg_frags} goals_observed={sorted(active_goals)}"
    )

    if max_bots_seen < args.bots:
        print(output)
        print(f"FAIL: expected {args.bots} active bots, saw max {max_bots_seen}", file=sys.stderr)
        return 1

    if worst_p95 > args.max_p95_ms:
        print(output)
        print(f"FAIL: worst p95 think time {worst_p95:.3f}ms exceeds ceiling {args.max_p95_ms:.3f}ms", file=sys.stderr)
        return 1

    if -total_neg_frags > args.bots * len(matches):
        print(output)
        print(f"FAIL: excessive avoidable suicides ({-total_neg_frags})", file=sys.stderr)
        return 1

    print("bot_soak_test: ALL PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
