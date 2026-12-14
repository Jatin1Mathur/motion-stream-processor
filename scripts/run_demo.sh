#!/usr/bin/env bash
# End-to-end demo on the host, without containers:
#   broker -> C++ processor -> PostgreSQL, fed by simulated wearables, then the classifier.
#
#   MSP_DB=postgresql://msp:msp@localhost/msp scripts/run_demo.sh [--repeat N] [--devices N]
#
# Needs: a built processor (build/msp_processor), mosquitto, a reachable PostgreSQL,
# and the Python package (pip install -e .).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DB="${MSP_DB:-postgresql://msp:msp@localhost/msp}"
DATASET="${MSP_DATASET:-basicmotions}"
REPEAT=1
DEVICES=8
while [[ $# -gt 0 ]]; do
  case "$1" in
    --repeat)  REPEAT="$2"; shift 2 ;;
    --devices) DEVICES="$2"; shift 2 ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
  esac
done

PROC="$ROOT/build/msp_processor"
[[ -x "$PROC" ]] || { echo "build first: cmake -S . -B build && cmake --build build" >&2; exit 1; }

LOG_DIR="$(mktemp -d)"
PIDS=()

cleanup() {
  # Stop everything this script started, newest first, and wait for each.
  for (( i=${#PIDS[@]}-1; i>=0; i-- )); do
    [[ -n "${PIDS[$i]}" ]] || continue
    kill -TERM "${PIDS[$i]}" 2>/dev/null || true
    wait "${PIDS[$i]}" 2>/dev/null || true
  done
}
trap cleanup EXIT INT TERM

# 1. broker (only if nothing listens on 1883 yet)
if ! (exec 3<>/dev/tcp/127.0.0.1/1883) 2>/dev/null; then
  mosquitto -c "$ROOT/deploy/mosquitto.conf" > "$LOG_DIR/mosquitto.log" 2>&1 &
  PIDS+=("$!")
  sleep 0.5
fi

# 2. processor; settings come from the dataset description
read -r WINDOW HOP THRESHOLD < <(python3 - "$DATASET" <<'PY'
import sys
from msp_tools.datasets import DATASETS
d = DATASETS[sys.argv[1]]
print(d.window, d.hop, d.step_threshold)
PY
)
"$PROC" --storage "$DB" --window "$WINDOW" --hop "$HOP" --step-threshold "$THRESHOLD" \
        --metrics-interval 5 > "$LOG_DIR/processor.log" 2>&1 &
PROC_PID=$!
PIDS+=("$PROC_PID")
sleep 1
kill -0 "$PROC_PID" 2>/dev/null || { cat "$LOG_DIR/processor.log"; exit 1; }

# 3. replay the dataset as fast as possible
python3 -m msp_tools.publisher --dataset "$DATASET" --devices "$DEVICES" \
        --speed 0 --repeat "$REPEAT" | tee "$LOG_DIR/publisher.json"

# 4. let the processor drain, then stop it with SIGTERM and wait for its exit code
sleep 2
kill -TERM "$PROC_PID"
set +e; wait "$PROC_PID"; RC=$?; set -e
# already stopped: remove it from the cleanup list
KEEP=(); for p in "${PIDS[@]}"; do [[ "$p" == "$PROC_PID" ]] || KEEP+=("$p"); done
PIDS=("${KEEP[@]}")
grep '\[final\]' "$LOG_DIR/processor.log"
[[ $RC -eq 0 ]] || { echo "processor exited with $RC" >&2; exit "$RC"; }

# 5. classifier on the stored features
python3 -m msp_tools.train --db "$DB" --dataset "$DATASET" --out "$ROOT/results"
echo "logs: $LOG_DIR"
