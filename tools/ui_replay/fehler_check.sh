#!/bin/bash
# Cross-check of the UI errors from replay run 1 (fehler_check.js) with
# its own dawd instance: fresh --config, no audio device, song in tmpfs.
#   tools/ui_replay/fehler_check.sh <port> [further fehler_check.js arguments]
# Environment: DAWD (binary, default: build of this checkout), UI_FILE (Flow UI,
# default: this checkout), WORK (work folder, default: /tmp/…), NODE_PATH.
set -uo pipefail
PORT=$1; shift
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
DAWD=${DAWD:-$REPO/dawd/build/unidaw_artefacts/Release/unidaw}
WORK=${WORK:-/tmp/dawd-fehler-check-$PORT}
UI=${UI_FILE:-$REPO/dawd/ui/flow.html}
# unidaw serves /vendor/ from the folder of the UI file. Without it the page
# loads unstyled and checks D/M fail with no clear cause, so stop here.
if [ ! -f "$UI" ]; then echo "fehler_check: UI_FILE $UI not found" >&2; exit 2; fi
if [ ! -d "$(dirname "$UI")/vendor/webawesome" ]; then
  echo "fehler_check: $(dirname "$UI")/vendor is missing — unidaw serves /vendor/ from the folder of UI_FILE." >&2
  echo "  Fix: ln -s $REPO/dawd/ui/vendor $(dirname "$UI")/vendor" >&2
  exit 2
fi
# One run per port: a second run at the same time would otherwise delete the
# first one's media files via rm -rf (clips then show "⚠", checks from F6 on
# red). It waits here until the first one is done.
exec 9>"/tmp/dawd-fehler-check-$PORT.lock"
flock -w 1200 9 || { echo "fehler_check: Port $PORT seit 20 min von einem anderen Lauf belegt" >&2; exit 3; }
if curl -s -m 2 "127.0.0.1:$PORT/health" >/dev/null; then
  echo "fehler_check: auf Port $PORT antwortet schon ein Server — anderen Port nehmen" >&2; exit 3
fi
rm -rf "$WORK"; mkdir -p "$WORK/config" "$WORK/recipes"
# Token of the localhost API: the instance inherits it, curl and node send it
export UNIDAW_TOKEN="${UNIDAW_TOKEN:-$(head -c 32 /dev/urandom | od -An -tx1 | tr -d ' \n')}"
"$DAWD" --port "$PORT" --config "$WORK/config" --recipes "$WORK/recipes" --log "$WORK/events.jsonl" \
  --session "$WORK/session.json" --ui "$UI" --interface-sim --no-audio > "$WORK/dawd.log" 2>&1 9>&- &
PID=$!
for i in $(seq 1 60); do curl -s -m 2 -X POST -H "Authorization: Bearer $UNIDAW_TOKEN" "127.0.0.1:$PORT/command" -d '{"op":"ping"}' >/dev/null && break; sleep 1; done
NODE_PATH=${NODE_PATH:-$HOME/dev/unspill/node_modules} node "$HERE/fehler_check.js" --port "$PORT" --dir "$WORK/song" "$@"
RC=$?
curl -s -m 5 -X POST -H "Authorization: Bearer $UNIDAW_TOKEN" "127.0.0.1:$PORT/command" -d '{"op":"quit"}' >/dev/null
sleep 2; kill "$PID" 2>/dev/null
rm -rf "$WORK"
exit $RC
