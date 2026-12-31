#!/usr/bin/env python3
"""Stand-in for the OpenCode CLI in agent_cli_flow (no account needed).

One process per message, like `opencode run --standalone --format json
[--session <id>] <message>`: reads the configuration from OPENCODE_CONFIG,
calls unidaw through the MCP server named there and writes the JSON events
of opencode run (step_start, tool_use, text, step_finish; sessionID in
every event). The first message of a session must carry the instructions
of unidaw, a later one comes with --session. A message that is a JSON
object {op, params} becomes one unidaw_command call; "sleep" answers after
1.5 s, "What did I ask before?" names the earlier messages of the session, "fail" exits with code 1 and a line on stderr; anything else is
echoed.
"""
import json
import os
import subprocess
import sys
import time

SESSION = "ses_stub"


def need(cond, why):
    if not cond:
        print("agent stub: " + why, file=sys.stderr)
        sys.exit(2)


def out(type_, part):
    sys.stdout.write(json.dumps({"type": type_, "timestamp": int(time.time() * 1000), "sessionID": SESSION,
                                 "part": {"sessionID": SESSION, **part}}) + "\n")
    sys.stdout.flush()


args = sys.argv[1:]


def value(flag):
    return args[args.index(flag) + 1] if flag in args else None


need(args[:1] == ["run"], f"no run: {args}")
need("--standalone" in args, "no --standalone")
need(value("--format") == "json", "no --format json")
need(sys.stdin.read() == "", "input on stdin")
config = json.load(open(os.environ["OPENCODE_CONFIG"]))
server = config["mcp"]["servers"]["unidaw"]
need(server.get("type") == "local" and server.get("codemode") is False, f"MCP server: {server}")
rules = config.get("permissions", [])
need(rules[:1] == [{"action": "*", "resource": "*", "effect": "deny"}]
     and rules[1:] == [{"action": "unidaw_unidaw_command", "resource": "*", "effect": "allow"},
                       {"action": "unidaw_unidaw_ops", "resource": "*", "effect": "allow"}], f"rules: {rules}")

message = args[-1]
if value("--session") is None:
    need(message.startswith("You are the assistant inside unidaw") and "\n\n" in message, "no instructions")
    text = message.split("\n\n", 1)[1]
else:
    need(value("--session") == SESSION, "unknown session")
    need("You are the assistant inside unidaw" not in message, "instructions again")
    text = message

# The conversation on disk, like opencode keeps it: --session goes on with it
before = json.load(open(SESSION + ".json")) if value("--session") else []
with open(SESSION + ".json", "w") as f:
    json.dump(before + [text], f)
if text == "What did I ask before?":
    text = "you asked " + " | ".join(before) if before else "you asked nothing before"

if text == "fail":
    out("step_start", {"type": "step-start"})
    print("agent stub: model not reachable", file=sys.stderr)
    sys.exit(1)
if text == "sleep":
    time.sleep(1.5)

if text.startswith("{"):
    cmd = json.loads(text)
    mcp = subprocess.Popen(server["command"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                           env={**os.environ, **server.get("environment", {})}, text=True)
    rpc_id = 0

    def rpc(method, params, notify=False):
        global rpc_id
        msg = {"jsonrpc": "2.0", "method": method, "params": params}
        if not notify:
            rpc_id += 1
            msg["id"] = rpc_id
        mcp.stdin.write(json.dumps(msg) + "\n")
        mcp.stdin.flush()
        return None if notify else json.loads(mcp.stdout.readline())

    rpc("initialize", {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "stub", "version": "0"}})
    rpc("notifications/initialized", {}, notify=True)
    tools = [t["name"] for t in rpc("tools/list", {})["result"]["tools"]]
    need({"unidaw_command", "unidaw_ops"} <= set(tools), f"MCP tools: {tools}")

    out("step_start", {"type": "step-start"})
    out("text", {"type": "text", "text": f"Running {cmd['op']}."})
    res = rpc("tools/call", {"name": "unidaw_command", "arguments": cmd})["result"]
    mcp.stdin.close()
    mcp.wait()
    output = res["content"][0]["text"]
    out("tool_use", {"partID": "prt_1", "type": "tool", "id": "call_1", "tool": "unidaw_unidaw_command",
                     "state": {"status": "completed", "input": cmd, "output": output, "title": "unidaw_unidaw_command"}})
    out("step_finish", {"type": "step-finish", "reason": "tool-calls"})
    out("step_start", {"type": "step-start"})
    out("text", {"type": "text", "text": f"Done: {cmd['op']} ok={json.loads(output).get('ok')}"})
else:
    out("step_start", {"type": "step-start"})
    out("text", {"type": "text", "text": "stub: " + text})
out("step_finish", {"type": "step-finish", "reason": "stop"})
