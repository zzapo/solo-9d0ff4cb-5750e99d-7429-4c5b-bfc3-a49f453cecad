#!/usr/bin/env python3
"""Example client for the rc-phase-scan HTTP service (stdlib only).

Usage:
    python3 examples/client.py [base_url] [bits] [T]
Defaults: http://127.0.0.1:8080  101011  0.5
"""
import json
import sys
import urllib.request


def scan(base: str, bits: str, T: float, k: int | None = None):
    payload = {"bits": bits, "T": T}
    if k is not None:
        payload["k"] = k
    req = urllib.request.Request(
        base.rstrip("/") + "/scan",
        data=json.dumps(payload).encode(),
        headers={"Content-Type": "application/json"},
        method="POST",
    )
    with urllib.request.urlopen(req, timeout=300) as resp:
        return json.loads(resp.read().decode())


def main() -> int:
    base = sys.argv[1] if len(sys.argv) > 1 else "http://127.0.0.1:8080"
    bits = sys.argv[2] if len(sys.argv) > 2 else "101011"
    T = float(sys.argv[3]) if len(sys.argv) > 3 else 0.5

    doc = scan(base, bits, T)
    print(f"bits={bits} T={T}  {len(doc['phases'])} phases")
    for p in doc["phases"]:
        if p["first_error"] is not None:
            verdict = f"FIRST_ERROR@{p['first_error']}"
        else:
            c = p["cascade"]
            verdict = f"OK cascade=({c['length']},start={c['start']})"
        print(f"  k={p['k']:2d} last_v={p['last_voltage']:.10f}  {verdict}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
