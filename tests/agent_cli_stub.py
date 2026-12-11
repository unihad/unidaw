#!/usr/bin/env python3
"""Stand-in for the Claude Code CLI in agent_cli_flow (no account needed).

Speaks what unidaw expects from `claude -p` with stream-json on stdin and
stdout, and calls unidaw through the MCP server from --mcp-config like the
real CLI does. A message that is a JSON object {op, params} becomes one
unidaw_command call, a JSON list of them one call each in the same step
("wait": seconds in a command = pause between the call and its result, the op
is still running); a question "Where ...?" is answered like an agent that
shows it in the UI: guidePlaces, then guideStart with the place whose name is
a word of the question (and the track named after "of"); "Sidechain <module>
into <module>" is done like an agent that does it: it looks the op up with
unidaw_ops, then runs connect {sidechain: true}; "Show <module> into <module>
on <track> via <plugin>" starts a guide with one step per click
(track-add-plugin with choose, sidechain-cell); "Make <track> quieter" (a
request from the search) runs trackMix -6 dB on the track and repeats the
context it got before the text ("[...]" on the first line); the comments on
the UI from sendUiComments become one writeUiTodo per panel; "sleep" answers after 1.5 s,
"fail" ends the turn with an error, "crash" exits with code 3, "prompt"
answers with the system prompt;
anything else is echoed.
"""
import json
import os
import re
import subprocess
import sys
import time


def need(cond, why):
    if not cond:
        print("agent stub: " + why, file=sys.stderr)
        sys.exit(2)


def out(obj):
    sys.stdout.write(json.dumps(obj) + "\n")
    sys.stdout.flush()


args = sys.argv[1:]


def value(flag):
    return args[args.index(flag) + 1] if flag in args else None


need("-p" in args, "no -p")
need(value("--input-format") == "stream-json" and value("--output-format") == "stream-json", "no stream-json")
need("--strict-mcp-config" in args, "no --strict-mcp-config")
need(value("--tools") == "", "built-in tools not off")
need(value("--allowedTools") == "mcp__unidaw__unidaw_command,mcp__unidaw__unidaw_ops", "unidaw tools not allowed")
need(value("--permission-mode") == "dontAsk", "permission mode")
need(value("--append-system-prompt"), "no system prompt")
config = json.load(open(value("--mcp-config")))
server = config["mcpServers"]["unidaw"]

mcp = subprocess.Popen([server["command"], *server["args"]], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                       env={**os.environ, **server.get("env", {})}, text=True)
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

out({"type": "system", "subtype": "init", "session_id": "stub-session", "cwd": os.getcwd()})
out({"type": "system", "subtype": "hook_started", "session_id": "stub-session"})   # unidaw ignores it

calls = 0


def tool(cmd, name="unidaw_command", wait=0):
    """One call of a unidaw tool with its stream events; the parsed reply."""
    global calls
    calls += 1
    tid = f"toolu_{calls}"
    out({"type": "assistant", "message": {"role": "assistant", "content": [
        {"type": "text", "text": f"Running {cmd.get('op') or name}."},
        {"type": "tool_use", "id": tid, "name": "mcp__unidaw__" + name, "input": cmd}]}})
    time.sleep(wait)
    res = rpc("tools/call", {"name": name, "arguments": cmd})["result"]
    out({"type": "user", "message": {"role": "user", "content": [
        {"type": "tool_result", "tool_use_id": tid, "content": res["content"], "is_error": res["isError"]}]}})
    return json.loads(res["content"][0]["text"])


for line in sys.stdin:
    msg = json.loads(line)
    need(msg.get("type") == "user" and msg["message"]["role"] == "user", f"input: {line}")
    text = msg["message"]["content"]
    context = ""
    if text.startswith("[") and "]\n" in text:   # where the user asked from (agentSend context)
        context, text = text[1:].split("]\n", 1)

    if text == "crash":
        print("agent stub: crashed on purpose", file=sys.stderr)
        sys.exit(3)
    if text == "fail":
        out({"type": "result", "subtype": "error_during_execution", "is_error": True, "session_id": "stub-session"})
        continue
    if text == "sleep":
        time.sleep(1.5)

    if text == "prompt":
        text = value("--append-system-prompt")
        out({"type": "assistant", "message": {"role": "assistant", "content": [{"type": "text", "text": text}]}})
    elif text.startswith("Turn these comments on the unidaw Flow UI into todos."):
        # Comments on the UI (sendUiComments): one JSON per line after the
        # first; comments on the same panel make one todo, like an agent that
        # groups them by issue
        comments = [json.loads(line) for line in text.split("\n")[1:]]
        files = []
        for comp in dict.fromkeys(c["component"] for c in comments):
            mine = [c for c in comments if c["component"] == comp]
            title = (mine[0].get("title") or comp) + ": " + mine[0]["text"].split("\n")[0][:60]
            reply = tool({"op": "writeUiTodo", "params": {
                "title": title, "component": comp, "comments": [c["id"] for c in mine],
                "description": "\n".join("- " + c["text"] + (" (view " + c["view"] + ")" if c.get("view") else "") for c in mine),
                "done": "The user can do what the comments ask for in " + (mine[0].get("title") or comp) + "."}})
            files.append(reply.get("file") or "failed: " + reply.get("error", ""))
        out({"type": "assistant", "message": {"role": "assistant", "content": [
            {"type": "text", "text": "Wrote " + str(len(files)) + " todos: " + ", ".join(files)}]}})
    elif text.startswith("{") or text.startswith("[{"):
        cmds = json.loads(text)
        for cmd in cmds if isinstance(cmds, list) else [cmds]:
            wait = cmd.pop("wait", 0)
            reply = tool(cmd, wait=wait)
            out({"type": "assistant", "message": {"role": "assistant", "content": [
                {"type": "text", "text": f"Done: {cmd['op']} ok={reply.get('ok')}"}]}})
    elif text.startswith("Where "):
        words = text.rstrip("?").split()
        places = tool({"op": "guidePlaces", "params": {}}).get("places", [])
        place = next((p for p in places if p["name"] in words), None)
        step = {"place": place["name"] if place else "none", "text": "Here: " + (place["title"] if place else "?")}
        if place and place.get("track") and "of" in words:
            step["track"] = words[words.index("of") + 1]
        reply = tool({"op": "guideStart", "params": {"title": "Where: " + step["place"], "steps": [step]}})
        out({"type": "assistant", "message": {"role": "assistant", "content": [
            {"type": "text", "text": "Look at the highlight." if reply.get("ok") else "Cannot show it: " + reply.get("error", "")}]}})
    elif text.startswith("Sidechain "):
        key, module = text[len("Sidechain "):].split(" into ")
        ref = tool({"query": "sidechain"}, "unidaw_ops").get("text", "")
        need("connect {from, to" in ref and "sidechain: true" in ref, f"unidaw_ops: {ref[:300]}")
        reply = tool({"op": "connect", "params": {"from": key, "to": module, "sidechain": True}})
        out({"type": "assistant", "message": {"role": "assistant", "content": [
            {"type": "text", "text": "Done: " + key + " ducks " + module + "." if reply.get("ok") else "Failed: " + reply.get("error", "")}]}})
    elif re.fullmatch(r"(?i)make (\S+) quieter", text):
        track = text.split()[1]
        reply = tool({"op": "trackMix", "params": {"track": track, "volumeDb": -6}})
        out({"type": "assistant", "message": {"role": "assistant", "content": [
            {"type": "text", "text": ("Made " + track + " 6 dB quieter." if reply.get("ok") else "Failed: " + reply.get("error", ""))
             + (" Context: " + context if context else "")}]}})
    elif text.startswith("Show "):
        key, module, track, plugin = re.match(r"Show (.+) into (.+) on (.+) via (.+)", text).groups()
        reply = tool({"op": "guideStart", "params": {"title": "Sidechain: " + key + " ducks " + track, "steps": [
            {"place": "track-add-plugin", "track": track, "choose": plugin, "text": "Add a " + plugin + " to " + track + "."},
            {"place": "sidechain-cell", "from": key, "plugin": module, "text": "Ctrl- or Alt-click this cell."}]}})
        out({"type": "assistant", "message": {"role": "assistant", "content": [
            {"type": "text", "text": "Follow the steps." if reply.get("ok") else "Cannot show it: " + reply.get("error", "")}]}})
    else:
        out({"type": "assistant", "message": {"role": "assistant", "content": [{"type": "text", "text": "stub: " + text}]}})
    out({"type": "rate_limit_event"})
    out({"type": "result", "subtype": "success", "is_error": False, "result": "done", "session_id": "stub-session"})
