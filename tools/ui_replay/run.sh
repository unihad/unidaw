#!/bin/bash
# One replay run: fresh dawd instance (own port, own --config,
# no audio device), replay through the Flow UI, stop the instance.
#   tools/ui_replay/run.sh <run> <WxH> <port> [further replay.js arguments]
# Environment: OPS_DIR (output of extract.py), RESULTS (results folder),
# MATERIAL (folder of material.py), BASE_CONFIG (template for --config,
# default: $MATERIAL/config), DAWD (binary), RUNS (run folders as in the
# log), UI_FILE (Flow UI, default: this checkout), WORK (scratch for --config).
set -euo pipefail
RUN=$1; SIZE=$2; PORT=$3; shift 3
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
DAWD=${DAWD:-$HOME/dev/agent-daw/dawd/build/unidaw_artefacts/Release/unidaw}
RUNS=${RUNS:-$HOME/dev/agent-daw-runs}
RESULTS=${RESULTS:-$HOME/dev/agent-daw-runs/ui-replay-1}
OUT="$RESULTS/$RUN-$SIZE"
CFG="${WORK:-/tmp}/ui-replay-config-$RUN-$SIZE"
rm -rf "$OUT" "$CFG"; mkdir -p "$OUT"
# links stay links (references, stems); the recipes are real copies
cp -r "${BASE_CONFIG:-$MATERIAL/config}" "$CFG"
# Token of the localhost API: the instance inherits it, curl and node send it
export UNIDAW_TOKEN="${UNIDAW_TOKEN:-$(head -c 32 /dev/urandom | od -An -tx1 | tr -d ' \n')}"
"$DAWD" --port "$PORT" --config "$CFG" --recipes "$CFG/recipes-repo" --log "$OUT/events.jsonl" \
  --session "$OUT/session.json" --ui "${UI_FILE:-$REPO/dawd/ui/flow.html}" --interface-sim --no-audio > "$OUT/dawd.log" 2>&1 &
PID=$!
for i in $(seq 1 60); do curl -s -m 2 -X POST -H "Authorization: Bearer $UNIDAW_TOKEN" "127.0.0.1:$PORT/command" -d '{"op":"ping"}' >/dev/null && break; sleep 1; done
set +e
NODE_PATH=${NODE_PATH:-$REPO/tests/node_modules} node "$HERE/replay.js" --ops "$OPS_DIR/$RUN.ops.jsonl" --run "$RUN" \
  --orig "$RUNS/$RUN/projekt" --out "$OUT" --port "$PORT" --size "$SIZE" \
  --config "$CFG" ${MATERIAL:+--material "$MATERIAL"} "$@" 2>&1 | tee "$OUT/replay.log"
RC=${PIPESTATUS[0]}
curl -s -m 5 -X POST -H "Authorization: Bearer $UNIDAW_TOKEN" "127.0.0.1:$PORT/command" -d '{"op":"quit"}' >/dev/null
sleep 3; kill "$PID" 2>/dev/null
rm -rf "$CFG"
exit $RC
