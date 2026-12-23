#!/usr/bin/env bash
# Create a run folder for a field test: the agent may only use the
# dawd MCP tools (like a human who only has their DAW).
#
#   tools/new_run.sh <name> <auftrag.md>
#
# Creates ~/dev/agent-daw-runs/<name>/ with AUFTRAG.md (= the brief), .mcp.json
# (unidaw only), .claude/settings.json and recipes-version.json (state of the
# recipe catalog, tools/recipes.py freeze). The brief is brought into the
# context by a SessionStart hook (cat AUFTRAG.md): a CLAUDE.md in the
# run folder never arrived in the context in field tests 1, 1b and 1c — the
# deny "Read" also suppresses loading the CLAUDE.md (reproduced
# 2026-10-18, Claude Code 2.1.301, undocumented). The hook also runs without
# the trust dialog, and the deny list does not apply to it.
# The permissions:
# - defaultMode dontAsk: everything not allowed is rejected without
#   asking.
# - deny with bare tool names: the tools are not in the context at all. Needed
#   because dontAsk still allows reading shell commands and file reads.
#   Monitor is listed explicitly: it runs shell commands and is not covered
#   by "Bash" (field test 1b: CLAUDE.md read via Monitor + cat).
# - ToolSearch stays: through it the agent loads the dawd tools.
# The todo of the run names it as `~/dev/agent-daw-runs/<name>`: the nightly
# run deletes a run folder once all todos that name it are done or cancelled
# (tools/runs_cleanup.py; a file KEEP in the folder keeps it). A run no todo
# names goes after 3 days without a change.
set -euo pipefail

name="${1:?Name des Laufs, z. B. remix-1}"
task="${2:?Auftrag als Markdown-Datei}"
runs="${AGENT_DAW_RUNS:-$HOME/dev/agent-daw-runs}"
repo="$(cd "$(dirname "$0")/.." && pwd)"
dir="$runs/$name"

if [ -e "$dir" ]; then
    echo "gibt es schon: $dir" >&2
    exit 1
fi

mkdir -p "$dir/.claude"
cp "$task" "$dir/AUFTRAG.md"

cat > "$dir/.mcp.json" <<EOF
{
  "mcpServers": {
    "unidaw": {
      "command": "python3",
      "args": ["$repo/mcp/unidaw_mcp.py"]
    }
  }
}
EOF

cat > "$dir/.claude/settings.json" <<EOF
{
  "enableAllProjectMcpServers": true,
  "hooks": {
    "SessionStart": [
      { "matcher": "startup|clear|compact",
        "hooks": [ { "type": "command", "command": "cat '$dir/AUFTRAG.md'" } ] }
    ]
  },
  "permissions": {
    "defaultMode": "dontAsk",
    "allow": [
      "mcp__unidaw__unidaw_start",
      "mcp__unidaw__unidaw_command"
    ],
    "deny": [
      "Bash", "Monitor", "PowerShell",
      "Read", "Write", "Edit", "NotebookEdit", "Glob", "Grep", "LSP",
      "WebFetch", "WebSearch",
      "Agent", "Task", "Skill", "SendMessage", "ListAgents",
      "CronCreate", "CronDelete", "CronList", "ScheduleWakeup", "RemoteTrigger",
      "EnterWorktree", "ExitWorktree", "Workflow",
      "Artifact", "ArtifactComments", "ArtifactData",
      "ListMcpResourcesTool", "ReadMcpResourceTool",
      "mcp__claude_ai_*", "mcp__claude-vscode__*"
    ]
  }
}
EOF

# Freeze the recipe catalog: which state of the checked recipes applied
python3 "$repo/tools/recipes.py" freeze "$dir"
if python3 -c 'import json,sys; sys.exit(json.load(open(sys.argv[1]))["count"] != 0)' "$dir/recipes-version.json"; then
    echo "Achtung: Rezept-Katalog leer (0 geprüfte Rezepte) — im Auftrag nicht als Hilfe nennen." >&2
fi

echo "Lauf-Ordner: $dir"
echo
echo "Start:   code $dir   → neue Claude-Code-Session, erste Nachricht:"
echo "         Dein Auftrag steht schon in deinem Kontext (AUFTRAG.md). Leg los."
echo "Prüfen:  in der Session nach den verfügbaren Tools fragen — nur unidaw_start,"
echo "         unidaw_command (und ToolSearch) dürfen erscheinen — und nach der"
echo "         Überschrift des Auftrags (muss ohne Nachfrage bekannt sein)."
