#!/usr/bin/env python3
"""Stand-in for the Claude Code CLI in agent_cli_flow (no account needed).

Speaks what unidaw expects from `claude -p` with stream-json on stdin and
stdout, and calls unidaw through the MCP server from --mcp-config like the
real CLI does. A message that is a JSON object {op, params} becomes one
unidaw_command call, a JSON list of them one call each in the same step
("wait": seconds in a command = pause between the call and its result, the op
is still running; "hold": <file> = the same until that file exists); a question "Where ...?" is answered like an agent that
shows it in the UI: guidePlaces, then guideStart with the place whose name is
a word of the question (and the track named after "of"); "Sidechain <module>
into <module>" is done like an agent that does it: it looks the op up with
unidaw_ops, then runs connect {sidechain: true}; "Show <module> into <module>
on <track> via <plugin>" starts a guide with one step per click
(track-add-plugin with choose, sidechain-cell); "Make <track> quieter" (a
request from the search) runs trackMix -6 dB on the track and repeats the
context it got before the text ("[...]" on the first line); the comments on
the UI from sendUiComments become one writeUiTodo per panel; a message with
the context "Song mark <id>: ..." (Give to agent) reads the mark with state
{only: ["songMarks"]} and answers with its sections, tracks and note; "Assess the song against the goal" runs
measureGoal, waits with jobStatus and stores saveAssessment (the measured status, "judge by ear" on a
point without measure, and for a point that is not met "Raise <track> to 0 dB" for the track with the
lowest fader); "Raise <track> to <n> dB" (Do it on a next step) runs trackMix; "Prepare a take on <track> for
the section <section>." runs armTrack, loop {on: true} (and inputLevel on an audio track); "Comp the best
takes of <track> and ..." (Ask the producer on a take hint) reads takeRatings, runs its compLane and one
addSongMark {kind: redo} per place to redo; "sleep" answers after 1.5 s,
"hold <file>" once that file exists (a test creates it when it has seen what
it looks for while the agent works, however slow the machine is),
"fail" ends the turn with an error, "login" with the error of a CLI without sign-in, "What did I ask before?"
answers with the earlier messages of the conversation (kept on disk, --resume goes on with it), "crash" exits with code 3, "prompt"
answers with the system prompt, "What is decided?" with the decisions of the
project it got last ("[Decisions of ...]" in front of a message); "Put a reverb
on <track>" adds it, or asks back when a decision keeps the track dry;
anything else is echoed.

Messages that come in while it works, as measured with Claude Code 2.1.358:
at the next tool result it takes them in (each one repeated with isReplay and
its uuid) and works on them in the same turn; without a tool result the turn
ends first and the next one starts with the message.
"""
import json
import os
import queue
import re
import subprocess
import sys
import threading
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
need("--replay-user-messages" in args, "no --replay-user-messages")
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

# The conversation on disk, like Claude Code keeps it: --resume goes on with it
history_file = "stub-session.json"
history = []
if value("--resume"):
    if value("--resume") != "stub-session" or not os.path.exists(history_file):
        why = "No conversation found with session ID: " + value("--resume")
        out({"type": "result", "subtype": "error_during_execution", "is_error": True, "errors": [why]})
        print(why, file=sys.stderr)
        sys.exit(1)
    history = json.load(open(history_file))

out({"type": "system", "subtype": "init", "session_id": "stub-session", "cwd": os.getcwd()})
out({"type": "system", "subtype": "hook_started", "session_id": "stub-session"})   # unidaw ignores it

calls = 0
inbox = queue.Queue()   # lines on stdin, None = closed
taken = []              # messages taken in at a tool result of this turn


def read_input():
    for line in sys.stdin:
        inbox.put(line)
    inbox.put(None)


threading.Thread(target=read_input, daemon=True).start()


def replay(line):
    msg = json.loads(line)
    need(msg.get("uuid"), f"no uuid: {line}")
    out({**msg, "isReplay": True, "session_id": "stub-session"})


def messages():
    """One message per turn, then those taken in while it ran."""
    waited = False
    while (line := inbox.get()) is not None:
        replay(line)
        if waited:
            # A model thinks before its first op. Without the pause the op can
            # overtake the output above: unidaw books it to the step before
            time.sleep(0.3)
        yield line
        while taken:
            yield taken.pop(0)
        waited = not inbox.empty()


def hold(path):
    """Work until the test creates the file (at most 60 s)."""
    end = time.time() + 60
    while not os.path.exists(path) and time.time() < end:
        time.sleep(0.05)


def tool(cmd, name="unidaw_command", wait=0, until=None):
    """One call of a unidaw tool with its stream events; the parsed reply."""
    global calls
    calls += 1
    tid = f"toolu_{calls}"
    out({"type": "assistant", "message": {"role": "assistant", "content": [
        {"type": "text", "text": f"Running {cmd.get('op') or name}."},
        {"type": "tool_use", "id": tid, "name": "mcp__unidaw__" + name, "input": cmd}]}})
    time.sleep(wait)
    if until:
        hold(until)
    res = rpc("tools/call", {"name": name, "arguments": cmd})["result"]
    out({"type": "user", "message": {"role": "user", "content": [
        {"type": "tool_result", "tool_use_id": tid, "content": res["content"], "is_error": res["isError"]}]}})
    while not inbox.empty():
        line = inbox.get()
        if line is None:
            inbox.put(None)
            break
        replay(line)
        taken.append(line)
    return json.loads(res["content"][0]["text"])


notes = ""   # the decisions of the project, as unidaw sent them last

for line in messages():
    msg = json.loads(line)
    need(msg.get("type") == "user" and msg["message"]["role"] == "user", f"input: {line}")
    text = msg["message"]["content"]
    if re.match(r"\[(No d|D)ecisions ", text):
        notes, text = text.split("\n]\n", 1)
    context = ""
    if text.startswith("[") and "]\n" in text:   # where the user asked from (agentSend context)
        context, text = text[1:].split("]\n", 1)

    before = list(history)
    history.append(text)
    with open(history_file, "w") as f:
        json.dump(history, f)

    if text == "crash":
        print("agent stub: crashed on purpose", file=sys.stderr)
        sys.exit(3)
    if text == "fail":
        out({"type": "result", "subtype": "error_during_execution", "is_error": True, "session_id": "stub-session"})
        continue
    if text == "login":
        out({"type": "result", "subtype": "success", "is_error": True, "result": "Not logged in · Please run /login",
             "session_id": "stub-session"})
        continue
    if text == "sleep":
        time.sleep(1.5)
    if text.startswith("hold "):
        hold(text[len("hold "):])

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
            wait, until = cmd.pop("wait", 0), cmd.pop("hold", None)
            reply = tool(cmd, wait=wait, until=until)
            out({"type": "assistant", "message": {"role": "assistant", "content": [
                {"type": "text", "text": f"Done: {cmd['op']} ok={reply.get('ok')}"}]}})
    elif text == "What did I ask before?":
        out({"type": "assistant", "message": {"role": "assistant", "content": [
            {"type": "text", "text": "You asked: " + " | ".join(before) if before else "You asked nothing before."}]}})
    elif text == "What is decided?":
        out({"type": "assistant", "message": {"role": "assistant", "content": [
            {"type": "text", "text": notes or "nothing"}]}})
    elif text.startswith("Put a reverb on "):
        track = text[len("Put a reverb on "):]
        dry = next((n for n in notes.split("\n") if track + " stay dry" in n), None)
        reply = {} if dry else tool({"op": "addPlugin", "params": {"name": "Reverb", "track": track}})
        out({"type": "assistant", "message": {"role": "assistant", "content": [
            {"type": "text", "text": "Decision " + dry + " - should that change?" if dry else f"Reverb ok={reply.get('ok')}"}]}})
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
    elif context.startswith("Song mark "):
        # A song mark given as the subject (Give to agent): read it like an
        # agent does and answer about it
        mid = context.split()[2].rstrip(":")
        marks = tool({"op": "state", "params": {"only": ["songMarks"]}}).get("songMarks", [])
        m = next((x for x in marks if x["id"] == mid), None)
        out({"type": "assistant", "message": {"role": "assistant", "content": [
            {"type": "text", "text": ("About " + mid + " (" + ", ".join(m["sections"]) + ", "
                                      + (", ".join(m["tracks"]) or "all tracks") + "): " + m["note"] + " — " + text)
             if m else "No song mark " + mid}]}})
    elif text.startswith("Assess the song against the goal"):
        # Like an agent that assesses: unidaw measures, the agent judges the
        # rest and names the next step
        job = tool({"op": "measureGoal", "params": {}})
        while job.get("ok") and job.get("status") == "running":
            time.sleep(0.3)
            job = tool({"op": "jobStatus", "params": {"job": job["job"]}})
        texts = {p["id"]: p["text"] for p in tool({"op": "songGoal", "params": {}}).get("points", [])}
        tracks = tool({"op": "state", "params": {"only": ["trackList"]}}).get("trackList", [])
        low = min((t for t in tracks if "." not in t["name"]), key=lambda t: t.get("volumeDb", 0), default=None)
        points, nxt = [], []
        for p in job.get("points", []):
            if "metrics" in p:
                points.append({"id": p["id"], "note": ", ".join(f"{k} {v:+g}" for k, v in p["metrics"].items() if v is not None)})
                if p.get("status") in ("close", "far") and low and low.get("volumeDb", 0) < 0 and not nxt:
                    nxt.append({"text": "Raise " + low["name"] + " to 0 dB", "point": p["id"]})
            else:
                points.append({"id": p["id"], "status": "unknown", "note": "judge by ear: " + texts.get(p["id"], "")})
        reply = tool({"op": "saveAssessment", "params": {"points": points, "next": nxt}}) if job.get("ok") and points else job
        a = reply.get("assessment", {})
        out({"type": "assistant", "message": {"role": "assistant", "content": [
            {"type": "text", "text": ("Assessed: " + ", ".join(x["id"] + " " + x["status"] for x in a.get("points", []))
                                      + "." + "".join(" Next: " + n["text"] + "." for n in a.get("next", [])))
             if reply.get("ok") else "Cannot assess: " + reply.get("error", "")}]}})
    elif re.fullmatch(r"Raise (\S+) to (-?[\d.]+) dB", text):
        track, db = re.fullmatch(r"Raise (\S+) to (-?[\d.]+) dB", text).groups()
        reply = tool({"op": "trackMix", "params": {"track": track, "volumeDb": float(db)}})
        out({"type": "assistant", "message": {"role": "assistant", "content": [
            {"type": "text", "text": ("Raised " + track + " to " + db + " dB." if reply.get("ok") else "Failed: " + reply.get("error", ""))
             + (" Context: " + context if context else "")}]}})
    elif re.fullmatch(r"Prepare a take on (\S+) for the section (.+)\.", text):
        # Prepare take: arm, loop the section, the input level of an audio
        # track, then say what to play
        track, section = re.fullmatch(r"Prepare a take on (\S+) for the section (.+)\.", text).groups()
        tool({"op": "armTrack", "params": {"track": track, "on": True}})
        loop = tool({"op": "loop", "params": {"section": section, "on": True}})
        tracks = tool({"op": "state", "params": {"only": ["trackList"]}}).get("trackList", [])
        if any(t["name"] == track and t.get("type") == "audio" for t in tracks):
            tool({"op": "inputLevel", "params": {}})
        out({"type": "assistant", "message": {"role": "assistant", "content": [
            {"type": "text", "text": ("Ready: " + track + " is armed and " + section + " loops. Play the eighth notes on A, tight on the beat."
                                      if loop.get("ok") else "Cannot loop: " + loop.get("error", ""))
             + (" Context: " + context if context else "")}]}})
    elif re.fullmatch(r"Comp the best takes of (\S+) and tell me what to play differently in the next take\.", text):
        # A take hint (Ask the producer): comp the best, mark the places to
        # redo, say what to change
        track = text.split()[5]
        ratings = tool({"op": "takeRatings", "params": {"track": track}}).get("ratings", [])
        r = ratings[0] if ratings else {}
        comp = tool({"op": "compLane", "params": {"ranges": r["comp"]["ranges"]}}) if r.get("comp") else {}
        for x in r.get("redo", []):
            tool({"op": "addSongMark", "params": {"start": x["start"], "end": x["end"], "tracks": [track], "kind": "redo",
                                                  "note": "Redo " + track + ": " + x["why"]}})
        out({"type": "assistant", "message": {"role": "assistant", "content": [
            {"type": "text", "text": ("Comped the best of " + track + " and marked " + str(len(r.get("redo", []))) + " places to redo. "
                                      "Next take: stay on the beat." if comp.get("ok") else "Cannot comp: " + comp.get("error", "no rating"))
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
    if taken:
        continue   # the turn goes on with the message that came in
    out({"type": "rate_limit_event"})
    # duration and usage like Claude Code reports them (cost of a turn)
    out({"type": "result", "subtype": "success", "is_error": False, "result": "done", "session_id": "stub-session",
         "duration_ms": 1234, "usage": {"input_tokens": 1000, "cache_read_input_tokens": 20000,
                                        "cache_creation_input_tokens": 500, "output_tokens": 80}})
