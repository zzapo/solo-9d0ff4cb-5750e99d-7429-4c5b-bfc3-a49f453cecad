#!/usr/bin/env python3
"""End-to-end HTTP check for build/rcserve: starts the server on a test port,
hits the documented routes and validates the published anchors over HTTP.
Uses only the Python standard library."""
from __future__ import annotations

import json
import os
import signal
import subprocess
import sys
import time
import urllib.error
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SERVER = os.path.join(ROOT, "build", "rcserve")
PORT = int(os.environ.get("RC_TEST_PORT", "18080"))
BASE = f"http://127.0.0.1:{PORT}"

failures: list[str] = []


def check(cond: bool, msg: str) -> None:
    print(("PASS " if cond else "FAIL ") + msg)
    if not cond:
        failures.append(msg)


def request(method: str, path: str, body=None, headers=None, timeout=120):
    url = BASE + path
    data = None
    hdrs = {"Accept": "application/json"}
    if body is not None:
        data = json.dumps(body).encode() if not isinstance(body, bytes) else body
        hdrs["Content-Type"] = "application/json"
    if headers:
        hdrs.update(headers)
    req = urllib.request.Request(url, data=data, headers=hdrs, method=method)
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            return resp.status, resp.read().decode(), dict(resp.headers)
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode(), dict(e.headers)


def wait_ready(timeout=20.0) -> None:
    t0 = time.time()
    while time.time() - t0 < timeout:
        try:
            st, body, _ = request("GET", "/healthz", timeout=2)
            if st == 200 and json.loads(body).get("status") == "ok":
                return
        except Exception:
            pass
        time.sleep(0.2)
    raise RuntimeError("server did not become ready")


def phase_by_k(doc: dict, k: int) -> dict:
    for p in doc["phases"]:
        if p["k"] == k:
            return p
    raise AssertionError(f"phase k={k} missing")


def main() -> int:
    if not os.path.exists(SERVER):
        print(f"ERROR: {SERVER} not built; run `make`", file=sys.stderr)
        return 2
    proc = subprocess.Popen([SERVER, "--port", str(PORT), "--host", "127.0.0.1"],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        wait_ready()

        st, body, _ = request("GET", "/healthz")
        h = json.loads(body)
        check(st == 200 and h["ok"] and h["rss_limit_kb"] == 16384,
              f"GET /healthz -> {st} vmhwm={h.get('vmhwm_kb')}KiB")
        check((h.get("vmhwm_kb") or h.get("peak_rss_kb") or 0) <= 16384,
              "server peak RSS <= 16 MiB at health time")

        st, body, _ = request("GET", "/")
        info = json.loads(body)
        check(st == 200 and info["service"] == "rc-phase-scan" and "endpoints" in info,
              "GET / returns service description")

        st, body, _ = request("GET", "/selftest")
        stj = json.loads(body)
        check(st == 200 and stj["ok"] and all(c["ok"] for c in stj["checks"]),
              f"GET /selftest all anchors pass ({len(stj['checks'])} checks)")

        # Canonical POST /scan with all 64 phases and the three anchors.
        st, body, _ = request("POST", "/scan", {"bits": "101011", "T": 0.5})
        doc = json.loads(body)
        check(st == 200 and doc["ok"] and len(doc["phases"]) == 64,
              "POST /scan returns 64 phases")
        p32 = phase_by_k(doc, 32)
        check(p32["first_error"] == 1 and p32["correct"] is False,
              f"k=32 first_error=1 (got {p32['first_error']})")
        p40 = phase_by_k(doc, 40)
        check(abs(p40["last_voltage"] - 0.86690456) <= 1e-6,
              f"k=40 last_voltage={p40['last_voltage']:.10f} ~ 0.86690456")
        check(p40["cascade_length"] == 5 and p40["cascade_start"] == 1,
              f"k=40 cascade=({p40['cascade_length']},{p40['cascade_start']})")
        p56 = phase_by_k(doc, 56)
        check(p56["cascade_length"] == 1 and p56["cascade_start"] == 1,
              f"k=56 cascade=({p56['cascade_length']},{p56['cascade_start']})")

        # GET query single-gear path with flattened fields.
        st, body, _ = request("GET", "/scan?bits=101011&T=0.5&k=40")
        doc = json.loads(body)
        check(st == 200 and doc["k"] == 40 and abs(doc["last_voltage"] - 0.86690456) <= 1e-6
              and doc["cascade_length"] == 5,
              "GET /scan?...&k=40 flattened envelope")

        # Dedicated /phase POST plus prefix alias.
        st, body, _ = request("POST", "/phase", {"bits": "101011", "T": "0.5", "k": 56})
        doc = json.loads(body)
        check(st == 200 and doc["phase"]["cascade_length"] == 1,
              "POST /phase accepts string T and nests phase")
        st, body, _ = request("POST", "/api/v1/scan", {"bits": "101011", "T": 0.5})
        check(st == 200 and len(json.loads(body)["phases"]) == 64,
              "POST /api/v1/scan alias works")
        st, body, _ = request("GET", "/api/phase?bits=101011&T=0.6&k=1")
        check(st == 200 and json.loads(body)["phase"]["k"] == 1,
              "GET /api/phase T=0.6 alias works")

        # Field aliases (array bits, alternate key names).
        st, body, _ = request("POST", "/scan", {"bitstring": [1, 0, 1, 0, 1, 1],
                                                "bit_width": 0.5, "gear": 40})
        doc = json.loads(body)
        check(st == 200 and abs(doc["last_voltage"] - 0.86690456) <= 1e-6,
              "alternate field names + array bits accepted")

        # Batch.
        st, body, _ = request("POST", "/batch", {"requests": [
            {"bits": "101011", "T": 0.5, "k": 40},
            {"bits": "000", "T": 0.6},
        ]})
        batch = json.loads(body)
        check(st == 200 and batch["ok"] and len(batch["results"]) == 2,
              "POST /batch returns two results")

        # Error handling.
        st, body, _ = request("POST", "/scan", {"bits": "102", "T": 0.5})
        check(st == 400 and not json.loads(body)["ok"], "invalid bit char -> 400")
        st, body, _ = request("POST", "/scan", {"bits": "101", "T": 0.7})
        check(st == 400, "invalid T -> 400")
        st, body, _ = request("POST", "/phase", {"bits": "101", "T": 0.5})
        check(st == 400, "/phase without k -> 400")
        st, body, _ = request("POST", "/scan", b"{not json", )
        check(st == 400, "malformed JSON -> 400")
        st, body, _ = request("GET", "/nope")
        check(st == 404, "unknown route -> 404")

        # CORS preflight.
        st, _, hdrs = request("OPTIONS", "/scan")
        check(st == 204 and hdrs.get("Access-Control-Allow-Origin") == "*",
              "OPTIONS preflight -> 204 with CORS")

        # Maximum-length request over HTTP (all 64 gears).
        big = "10" * 32768
        t0 = time.time()
        st, body, _ = request("POST", "/scan", {"bits": big, "T": 0.5}, timeout=300)
        dt = time.time() - t0
        doc = json.loads(body)
        check(st == 200 and len(doc["phases"]) == 64 and doc["n"] == 65536,
              f"max-length 65536 POST /scan ok in {dt:.2f}s")
        if st == 200:
            p40 = phase_by_k(doc, 40)
            check(0.0 <= p40["last_voltage"] <= 1.0, "max-length voltages in [0,1]")

        # Authoritative RSS straight from /proc of the server process.
        proc_hwm = 0
        try:
            with open(f"/proc/{proc.pid}/status", encoding="ascii") as f:
                for line in f:
                    if line.startswith("VmHWM:"):
                        proc_hwm = int(line.split()[1])
                        break
        except OSError:
            pass
        st, body, _ = request("GET", "/healthz")
        h = json.loads(body)
        reported_hwm = h.get("vmhwm_kb") or h.get("peak_rss_kb") or 0
        rss_for_gate = proc_hwm or reported_hwm
        check(rss_for_gate <= 16384,
              f"server peak RSS after max request: /proc VmHWM={proc_hwm} KiB, "
              f"service-reported={reported_hwm} KiB (limit 16384 KiB)")

    finally:
        proc.send_signal(signal.SIGTERM)
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
        err = proc.stderr.read() if proc.stderr else ""
        if err.strip():
            print("--- server stderr (tail) ---")
            print("\n".join(err.strip().splitlines()[-8:]))

    print(f"\nhttp_check: {len(failures)} failure(s)")
    if failures:
        for f in failures:
            print("FAIL:", f)
        return 1
    print("http_check: ALL CHECKS PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
