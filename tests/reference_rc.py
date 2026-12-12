#!/usr/bin/env python3
"""Independent Python reference for the RC phase-scan task.

This is the executable specification used by tests/diff_check.py to cross-check
the C++ solver.  It implements the analytic eigen-series step response and the
same adaptive-threshold / cascade rules described in README.md.

Run directly to print the anchor results:
    python3 -I tests/reference_rc.py
"""
from __future__ import annotations

import math
from dataclasses import dataclass

PI = math.pi
PHASES = 64
MAX_BITS = 65536
TH_LOW = 0.35
TH_HIGH = 0.65
MEMORY_LAGS = 48
MODAL_TERMS = 200


def step_response(t: float, nterms: int = MODAL_TERMS) -> float:
    """Far-end unit step response g(t) for u(0,t)=1, u_x(1,t)=0, u(x,0)=0."""
    if t <= 0.0:
        return 0.0
    q = 0.0
    for n in range(nterms):
        m = 2 * n + 1
        beta = m * m * PI * PI / 4.0
        term = (4.0 / PI) * ((-1) ** n) / m * math.exp(-beta * t)
        q += term
        if n > 30 and abs(term) < 1e-18:
            break
    g = 1.0 - q
    if -1e-12 < g < 0.0:
        g = 0.0
    if 1.0 < g < 1.0 + 1e-12:
        g = 1.0
    return g


def weights(T: float, k: int, memory: int = MEMORY_LAGS):
    delta = k * T / PHASES
    w = [0.0] * (memory + 1)
    g_prev = step_response(delta)
    w[0] = g_prev
    for r in range(1, memory + 1):
        g_cur = step_response(r * T + delta)
        w[r] = g_cur - g_prev
        g_prev = g_cur
    return delta, w


def voltages(bits: str, T: float, k: int, memory: int = MEMORY_LAGS):
    b = [int(c) for c in bits]
    delta, w = weights(T, k, memory)
    n = len(b)
    v = [0.0] * n
    for j in range(n):
        s = 0.0
        for r in range(min(memory, j) + 1):
            s += b[j - r] * w[r]
        v[j] = s
    return delta, v


@dataclass
class PhaseResult:
    k: int
    T: float
    sample_offset: float
    last_voltage: float
    first_error: int          # 1-based; 0 if all correct
    correct: bool
    cascade_length: int
    cascade_start: int        # 1-based earliest start


def scan_phase(bits: str, T: float, k: int, memory: int = MEMORY_LAGS) -> PhaseResult:
    assert 1 <= len(bits) <= MAX_BITS
    assert T in (0.5, 0.6) or abs(T - 0.5) < 1e-9 or abs(T - 0.6) < 1e-9
    assert 1 <= k <= PHASES
    b = [int(c) for c in bits]
    n = len(b)
    delta, v = voltages(bits, T, k, memory)

    # Normal adaptive decision chain.
    decisions = [0] * n
    th = TH_LOW
    first_error = 0
    for j in range(n):
        dj = 1 if v[j] >= th else 0
        decisions[j] = dj
        if first_error == 0 and dj != b[j]:
            first_error = j + 1
        th = TH_HIGH if dj == 1 else TH_LOW

    cascade_length = 0
    cascade_start = 0
    if first_error == 0:
        # p[j]: bit j wrong when the previous verdict is the flipped bit.
        p = bytearray(n)
        for j in range(1, n):
            wrong_prev = 1 - b[j - 1]
            th2 = TH_HIGH if wrong_prev == 1 else TH_LOW
            dj = 1 if v[j] >= th2 else 0
            p[j] = 1 if dj != b[j] else 0
        # Longest run of 1s in p; earliest start of the earliest longest run.
        best_run = 0
        best_start = -1
        cur = 0
        run_start = -1
        for j in range(1, n):
            if p[j]:
                if cur == 0:
                    run_start = j
                cur += 1
                if cur > best_run:
                    best_run = cur
                    best_start = run_start
            else:
                cur = 0
        cascade_length = 1 + best_run
        cascade_start = 1 if best_run == 0 else best_start

    return PhaseResult(k, T, delta, v[-1], first_error, first_error == 0,
                      cascade_length, cascade_start)


def scan_all(bits: str, T: float) -> list[PhaseResult]:
    return [scan_phase(bits, T, k) for k in range(1, PHASES + 1)]


ANCHORS = [
    ("101011", 0.5, 32, dict(first_error=1)),
    ("101011", 0.5, 40, dict(last_voltage=0.86690456, cascade_length=5, cascade_start=1)),
    ("101011", 0.5, 56, dict(cascade_length=1, cascade_start=1)),
]


def main() -> int:
    ok = True
    for bits, T, k, want in ANCHORS:
        r = scan_phase(bits, T, k)
        print(f"k={k}: last={r.last_voltage:.12f} first_error={r.first_error} "
              f"cascade=({r.cascade_length},{r.cascade_start})")
        if "first_error" in want and r.first_error != want["first_error"]:
            ok = False
        if "last_voltage" in want and abs(r.last_voltage - want["last_voltage"]) > 1e-6:
            ok = False
        if "cascade_length" in want and (r.cascade_length != want["cascade_length"]
                                          or r.cascade_start != want["cascade_start"]):
            ok = False
    print("ANCHORS", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
