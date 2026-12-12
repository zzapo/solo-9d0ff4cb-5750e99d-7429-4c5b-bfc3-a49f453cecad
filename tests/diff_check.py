#!/usr/bin/env python3
"""Differential test: C++ rcscan CLI vs the Python analytic reference.

Runs the built binary at build/rcscan (build with `make`) and compares every
reported field for anchors, edge lengths and deterministic random strings.
Also runs the 65536-bit stress case and enforces the 16 MiB RSS limit.
"""
from __future__ import annotations

import json
import os
import random
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
CLI = os.path.join(ROOT, "build", "rcscan")
sys.path.insert(0, HERE)

from reference_rc import scan_phase, scan_all, ANCHORS  # noqa: E402

VOL_TOL = 1e-9
RSS_LIMIT_KB = 16 * 1024


def run_cli(bits: str, T: float, k: int | None = None) -> dict:
    args = [CLI, "scan", bits, repr(T)]
    if k is not None:
        args += ["--k", str(k)]
    p = subprocess.run(args, capture_output=True, text=True, timeout=120)
    if p.returncode != 0:
        raise AssertionError(f"rcscan failed rc={p.returncode}\nstderr={p.stderr}\nstdout={p.stdout}")
    return json.loads(p.stdout)


def cmp_phase(cpp: dict, ref, where: str, failures: list[str]) -> None:
    if cpp["k"] != ref.k:
        failures.append(f"{where}: k {cpp['k']} != {ref.k}")
    if abs(cpp["T"] - ref.T) > 1e-12:
        failures.append(f"{where}: T {cpp['T']} != {ref.T}")
    if abs(cpp["sample_offset"] - ref.sample_offset) > 1e-12:
        failures.append(f"{where}: offset mismatch")
    if abs(cpp["last_voltage"] - ref.last_voltage) > VOL_TOL:
        failures.append(
            f"{where}: last_voltage cpp={cpp['last_voltage']!r} ref={ref.last_voltage!r} "
            f"d={abs(cpp['last_voltage'] - ref.last_voltage):.3e}")
    cpp_fe = cpp["first_error"]
    ref_fe = ref.first_error if ref.first_error else None
    if cpp_fe != ref_fe:
        failures.append(f"{where}: first_error cpp={cpp_fe} ref={ref_fe}")
    if cpp["correct"] != ref.correct:
        failures.append(f"{where}: correct cpp={cpp['correct']} ref={ref.correct}")
    if ref.correct:
        if cpp["cascade_length"] != ref.cascade_length:
            failures.append(f"{where}: cascade_length cpp={cpp['cascade_length']} "
                             f"ref={ref.cascade_length}")
        if cpp["cascade_start"] != ref.cascade_start:
            failures.append(f"{where}: cascade_start cpp={cpp['cascade_start']} "
                             f"ref={ref.cascade_start}")
        cas = cpp.get("cascade") or {}
        if cas.get("length") != ref.cascade_length or cas.get("start") != ref.cascade_start:
            failures.append(f"{where}: nested cascade alias wrong: {cas}")
    else:
        if cpp["cascade"] is not None:
            failures.append(f"{where}: expected cascade=null on error phase")


def main() -> int:
    if not os.path.exists(CLI):
        print(f"ERROR: {CLI} not built; run `make` first", file=sys.stderr)
        return 2
    failures: list[str] = []
    checks = 0

    # 1) Published anchors through the CLI (single-gear path).
    for bits, T, k, _want in ANCHORS:
        data = run_cli(bits, T, k)
        cmp_phase(data["phases"][0], scan_phase(bits, T, k), f"anchor {bits} k={k}", failures)
        checks += 1

    # 2) Edge lengths and deterministic random strings, selected gears.
    rng = random.Random(20261212)
    cases: list[tuple[str, float]] = []
    for n in (1, 2, 3, 4, 7, 8, 63, 64, 65, 127, 128, 255, 256, 1000):
        cases.append(("".join(rng.choice("01") for _ in range(n)), 0.5))
        cases.append(("".join(rng.choice("01") for _ in range(n)), 0.6))
    # Hand-built patterns that stress threshold crossings / long cascades.
    cases += [
        ("0", 0.5), ("1", 0.5), ("0", 0.6), ("1", 0.6),
        ("101011", 0.5), ("000000", 0.5), ("111111", 0.5),
        ("010101" * 20, 0.5), ("101010" * 20, 0.6),
        ("1" * 500 + "0" * 500, 0.5), ("0" * 500 + "1" * 500, 0.6),
    ]
    gear_pick = [1, 2, 3, 7, 8, 15, 16, 24, 31, 32, 33, 40, 48, 55, 56, 63, 64]
    for ci, (bits, T) in enumerate(cases):
        for k in gear_pick:
            data = run_cli(bits, T, k)
            ref = scan_phase(bits, T, k)
            cmp_phase(data["phases"][0], ref, f"case#{ci} n={len(bits)} T={T} k={k}", failures)
            checks += 1

    # 3) Full 64-gear sweep for a handful of strings (all fields, all gears).
    for bits, T in [("101011", 0.5), ("101011", 0.6), ("00101101", 0.5),
                    ("11001100" * 8, 0.6), ("01" * 128, 0.5)]:
        data = run_cli(bits, T)
        if data.get("phase_count") != 64 or len(data["phases"]) != 64:
            failures.append(f"full sweep {bits[:16]}: expected 64 phases")
            continue
        refs = scan_all(bits, T)
        for k, (cpp, ref) in enumerate(zip(data["phases"], refs), start=1):
            cmp_phase(cpp, ref, f"full {bits[:16]} T={T} k={k}", failures)
            checks += 1

    # 4) Maximum-length differential at one gear + RSS enforcement.
    n = 65536
    big = ("10" * (n // 2))
    data = run_cli(big, 0.5, 40)
    ref = scan_phase(big, 0.5, 40)
    cmp_phase(data["phases"][0], ref, f"maxlen n={n} k=40", failures)
    checks += 1

    p = subprocess.run([CLI, "stress", "--n", str(n)], capture_output=True, text=True, timeout=300)
    print(p.stdout.strip())
    if p.returncode != 0:
        failures.append(f"stress exited {p.returncode}: {p.stderr}")
    else:
        stress = json.loads(p.stdout)
        rss_kb = stress.get("vmhwm_kb") or stress.get("peak_rss_kb") or 0
        if not stress.get("rss_ok") or rss_kb > RSS_LIMIT_KB:
            failures.append(f"RSS limit violated: vmhwm={stress.get('vmhwm_kb')} "
                            f"getrusage={stress.get('peak_rss_kb')} KB")
        print(f"stress peak RSS: /proc VmHWM={stress.get('vmhwm_kb')} KiB, "
              f"getrusage={stress.get('peak_rss_kb')} KiB (limit {RSS_LIMIT_KB} KiB)")

    print(f"\ndiff_check: {checks} phase comparisons, {len(failures)} failure(s)")
    if failures:
        for f in failures[:40]:
            print("FAIL:", f)
        if len(failures) > 40:
            print(f"... and {len(failures) - 40} more")
        return 1
    print("diff_check: ALL MATCH")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
