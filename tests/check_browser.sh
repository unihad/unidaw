#!/usr/bin/env bash
# The browser checks of the suite (headless Chromium through playwright)
# must run in a full run: without playwright every one of them prints
# "skip Browser" and the run still counts as green — the walk through all
# guides and places and every other check of the Flow UI would never run
# before a push. tests/run.sh calls this script for a full run and for
# UNIDAW_TESTS=…,ui; partial runs while developing still skip.
#
# playwright comes from tests/node_modules (version pinned in
# tests/package.json, tests/run.sh puts it on NODE_PATH); if it is missing,
# this script installs it with npm ci. Chromium itself lives in the
# playwright cache (~/.cache/ms-playwright): if it does not start, the
# script names the command that installs it. Exit 1 = the run stops before
# the build.
set -e
cd "$(dirname "$0")/.."
if ! command -v node >/dev/null || ! command -v npm >/dev/null; then
    echo "check_browser: node and npm are needed for the browser checks of a full run" >&2
    exit 1
fi
if [ ! -f tests/node_modules/playwright/package.json ] ||
   [ "$(node -p "require('./tests/node_modules/playwright/package.json').version")" != \
     "$(node -p "require('./tests/package.json').dependencies.playwright")" ]; then
    echo "check_browser: installing playwright into tests/node_modules"
    npm ci --prefix tests --prefer-offline --no-audit --no-fund --loglevel=error >&2 || {
        echo "check_browser: npm ci --prefix tests failed" >&2
        exit 1
    }
fi
if ! NODE_PATH="$PWD/tests/node_modules" node -e "
    require('playwright').chromium.launch().then(b => b.close()).catch(e => { console.error(e.message.split('\n')[0]); process.exit(1); });
" >&2; then
    echo "check_browser: headless Chromium does not start — install it with: npx --prefix tests playwright install chromium" >&2
    exit 1
fi
