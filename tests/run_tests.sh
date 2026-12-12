#!/usr/bin/env bash
# Full local verification: build C++ solver, anchor self-test, differential
# test against the Python reference, and end-to-end HTTP checks.
set -euo pipefail
cd "$(dirname "$0")/.."

echo "== make all (static release binaries, same flags as Docker) =="
make -j"$(nproc)" all STATIC=1

echo "== rcscan selftest (C++ anchors + RSS) =="
./build/rcscan selftest

echo "== Python reference anchors =="
python3 -I tests/reference_rc.py

echo "== C++ vs Python differential =="
python3 -I tests/diff_check.py

echo "== HTTP end-to-end =="
python3 -I tests/http_check.py

echo
echo "ALL VERIFICATION STAGES PASSED"
