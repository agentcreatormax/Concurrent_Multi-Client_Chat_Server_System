#!/usr/bin/env bash
# run_tests.sh — Build, test, plot.
# Usage:
#   ./scripts/run_tests.sh           # full (ROUNDS = 15)
#   ./scripts/run_tests.sh --quick   # fast (ROUNDS = 4)
set -euo pipefail
cd "$(dirname "$0")/.."
QUICK=""; [[ "${1:-}" == "--quick" ]] && QUICK="--quick"

echo "==> Building ..."
make all -j"$(nproc)" 2>&1 | tail -8; echo ""

echo "==> Running benchmark ..."
python3 scripts/latency_mem_test.py $QUICK; echo ""

echo "==> Generating plots ..."
python3 scripts/plot_results.py; echo ""
echo "Done. Plots → metrics/plots/"
