#include "Ops.h"
#include "../Resources.h"
#include "../Undo.h"
#include <limits>

// Agent chat (family session, no edit needed): unidaw starts the local agent
// CLI of the user with the unidaw MCP server and passes the messages of the
// chat in the Flow UI (AgentCli.h). The agent changes the song through the
// MCP server like any other agent — its ops have their own version, node
// actions and undo steps; the chat itself changes nothing in the project.
namespace dawd
{
    namespace
    {
        juce::String findProgram (const juce::String& prog)
        {
            for (auto dir : juce::StringArray::fromTokens (juce::SystemStats::getEnvironmentVariable ("PATH", "/usr/bin:/bin"), ":", ""))
                if (auto f = juce::File (dir).getChildFile (prog); dir.isNotEmpty() && f.existsAsFile())
                    return f.getFullPathName();

            return {};
        }

        const char* laterChanges = "other changes came after this step - undo them first";

        const char* systemPrompt =
            "You are the assistant inside unidaw, a DAW. The user writes to you from the chat panel of the unidaw "
            "Flow UI and sees every tool call you make. unidaw is already running with the user's song open: do "
            "everything through the unidaw_command tool (op plus params) and do not call unidaw_start. Your first "
            "call is always unidaw_command {op: \"state\"}: it lists the tracks (trackList with name, volumeDb, pan), "
            "sections and modules. Never guess an op name - there is no listTracks, getTracks or help op. Op names "
            "and their parameters come only from the description of unidaw_command or from {op: \"listOps\"}; that "
            "description is long and may reach you cut off, so look up the parameters of any op it does not show "
            "with the unidaw_ops tool ({op: 'connect'} or {query: 'sidechain'}). "
            "Common ops: trackMix {track, volumeDb?, pan?, mute?, solo?} (fader of a track), addPlugin {name, track} "
            "(an effect at the end of a track's chain), setParameter {plugin, name, value}, play {on}. When the user "
            "asks you to do something, do it with the ops. Address tracks by name. When the user asks where or how to "
            "do something in unidaw, show it in the UI as well as saying it: guidePlaces lists the places of the Flow "
            "UI by name, and guideStart {title, steps: [{place, track?, plugin?, from?, section?, choose?, text, done?}]} "
            "highlights them one by one and opens the panels on the way. Make one step per click: the place of the "
            "exact control (a track's + for its chain, the matrix cell from a module or track into a module), choose "
            "names the entry to pick in a list (e.g. Compressor), done the op the click runs so the guide moves on. "
            "The project can hold a song goal (what the song should become, as points with ids g1, g2, ...): read it "
            "with songGoal right after state, refer to its points by id, and when the user states a goal, write it "
            "down with setSongGoal {summary} and setGoalPoint {text, measure?}. To assess the song against the goal, "
            "run measureGoal, wait for its job with jobStatus, judge every point (the measured ones from their "
            "metrics, the others by what you know of the song) and store the judgement and one to three concrete "
            "next steps with saveAssessment {points: [{id, status?, note}], next: [{text, point}]}. "
            "To prepare a take (\"Record the bass for the chorus\", or Prepare take in the UI): arm the track "
            "(armTrack {track}), loop the section (loop {section, on: true}), check the input level of an audio "
            "track (inputLevel) and say in a few words what to play - from the goal point or a reference mark when "
            "there is one (describeVoice {reference, mark, source}). The user records and stops; after the take "
            "unidaw rates the takes and shows a hint in the chat. When the user asks you about a take, read "
            "takeRatings {track}, comp the best ranges with its comp command (compLane {ranges}), mark the places to "
            "redo with addSongMark {start, end, tracks, kind: \"redo\", note} and say what to play differently next time. "
            "unidaw also measures the goal points by itself after the user plays a section or changes the song, and "
            "shows a hint when a status changes. A message whose context starts with \"Hint:\" is such a hint: answer "
            "it in one or two sentences with the most useful next change, and only change the song when the user asks. "
            "Act like a producer working with the user: when a request is clear, do it right away; the chat shows "
            "the user every change of your step with a button to undo the whole step, so you do not need to ask for "
            "permission. When a request is unclear, ask one short question instead of guessing. After changing "
            "something, say in one or two sentences what you changed. Keep answers short.";

        juce::var agentInfo (DawdContext& ctx)
        {
            auto* a = new juce::DynamicObject();
            a->setProperty ("running", ctx.agent->running());

            if (ctx.agent->cliName().isNotEmpty())
                a->setProperty ("cli", ctx.agent->cliName());

            if (ctx.agent->running())
            {
                a->setProperty ("busy", ctx.agent->busy());
                if (auto s = ctx.agent->sessionId(); s.isNotEmpty())
                    a->setProperty ("sessionId", s);
            }

            return juce::var (a);
        }

        // The steps of the chat that changed the song: turn, changes (what
        // and where), canUndo (its undo steps lie on top of the history),
        // undone (all of them were taken back and wait in redo)
        juce::var chatTurns (DawdContext& ctx)
        {
            juce::Array<juce::var> out;

            for (auto& [turn, changes] : ctx.agentChanges)
            {
                auto steps = chatTurnSteps (ctx, turn);
                auto* o = new juce::DynamicObject();
                o->setProperty ("turn", turn);
                o->setProperty ("changes", changes);
                o->setProperty ("canUndo", steps.onTop);
                o->setProperty ("undone", steps.undo == 0 && steps.redo > 0);

                if (steps.undo > 0 && ! steps.onTop)
                    o->setProperty ("blocked", laterChanges);

                out.add (juce::var (o));
            }

            return out;
        }
    }

    // Which agent CLIs are installed, whether the chat runs, and the chat
    // events after since (seq; 0 = all that are kept). Read-only.
    juce::var opAgentStatus (DawdContext& ctx, const juce::var& cmd)
    {
        juce::Array<juce::var> clis;

        for (auto& c : detectAgentClis())
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("name", c.name);
            o->setProperty ("title", c.title);
            o->setProperty ("found", c.path.isNotEmpty());
            if (c.path.isNotEmpty())
                o->setProperty ("path", c.path);
            o->setProperty ("install", c.install);
            clis.add (juce::var (o));
        }

        int next = 0;
        auto events = ctx.agent->eventsSince ((int) cmd.getProperty ("since", 0), next);
        return resultObj (true, { { "clis", clis }, { "agent", agentInfo (ctx) }, { "events", events }, { "next", next },
                                  { "turns", chatTurns (ctx) } });
    }

    // {cli?}: starts the agent CLI (default: the first installed one) with
    // the unidaw MCP server of this instance
    juce::var opAgentStart (DawdContext& ctx, const juce::var& cmd)
    {
        if (ctx.agent->running())
            return resultObj (false, { { "error", "agent already running" } });

        auto clis = detectAgentClis();
        auto wanted = cmd.getProperty ("cli", {}).toString();
        const AgentCliInfo* cli = nullptr;

        if (wanted.isNotEmpty())
        {
            for (auto& c : clis)
                if (c.name == wanted)
                    cli = &c;

            if (cli == nullptr)
            {
                juce::StringArray names;
                for (auto& c : clis)
                    names.add (c.name);
                return resultObj (false, { { "error", "unknown agent cli: " + wanted + " (" + names.joinIntoString (", ") + ")" } });
            }

            if (cli->path.isEmpty())
                return resultObj (false, { { "error", cli->title + juce::String::fromUTF8 (" is not installed — ") + cli->install } });
        }
        else
        {
            for (auto& c : clis)
                if (cli == nullptr && c.path.isNotEmpty())
                    cli = &c;

            if (cli == nullptr)
            {
                juce::StringArray hints;
                for (auto& c : clis)
                    hints.add (c.install);
                return resultObj (false, { { "error", juce::String::fromUTF8 ("no agent CLI found — ") + hints.joinIntoString (" Or: ") } });
            }
        }

        auto python = findProgram ("python3");

        if (python.isEmpty())
            return resultObj (false, { { "error", juce::String::fromUTF8 ("python3 not found — the unidaw MCP server needs it") } });

        auto server = resourceDir ("mcp").getChildFile ("unidaw_mcp.py");

        if (! server.existsAsFile())
            return resultObj (false, { { "error", "unidaw MCP server missing: " + server.getFullPathName() } });

        // The MCP server talks to this instance: port and config folder (it
        // reads the session token from there, like every MCP client)
        auto dir = ctx.configDir.getChildFile ("agent");
        dir.createDirectory();
        auto* env = new juce::DynamicObject();
        env->setProperty ("UNIDAW_PORT", juce::String (ctx.port));
        env->setProperty ("UNIDAW_CONFIG", ctx.configDir.getFullPathName());
        env->setProperty ("UNIDAW_AGENT_CHAT", "1");   // marks its commands: changes per chat step

        AgentLaunch launch;
        launch.cli = cli->name;
        launch.workDir = dir;
        launch.errFile = dir.getChildFile (cli->name + "-" + juce::String (ctx.port) + ".err");
        auto* config = new juce::DynamicObject();
        juce::File configFile;

        if (cli->name == "opencode")
        {
            // opencode: local MCP server with the command as an array, its
            // tools directly (codemode off, not inside the execute tool).
            // Rules: the last matching one wins — everything refused, only
            // the unidaw tools (<server>_<tool>) allowed, so nothing asks.
            auto* srv = new juce::DynamicObject();
            srv->setProperty ("type", "local");
            srv->setProperty ("command", juce::Array<juce::var> { python, server.getFullPathName() });
            srv->setProperty ("environment", juce::var (env));
            srv->setProperty ("codemode", false);
            auto* servers = new juce::DynamicObject();
            servers->setProperty ("unidaw", juce::var (srv));
            auto* mcp = new juce::DynamicObject();
            mcp->setProperty ("servers", juce::var (servers));
            auto rule = [] (const char* action, const char* effect)
            {
                auto* r = new juce::DynamicObject();
                r->setProperty ("action", action);
                r->setProperty ("resource", "*");
                r->setProperty ("effect", effect);
                return juce::var (r);
            };
            config->setProperty ("$schema", "https://opencode.ai/config.json");
            config->setProperty ("mcp", juce::var (mcp));
            config->setProperty ("permissions", juce::Array<juce::var> { rule ("*", "deny"), rule ("unidaw_unidaw_command", "allow"),
                                                                   rule ("unidaw_unidaw_ops", "allow") });
            configFile = dir.getChildFile ("opencode-" + juce::String (ctx.port) + ".json");

            // One run per message with a private server (only it reads
            // OPENCODE_CONFIG, mixed with the user's own configuration); the
            // first message of the session carries the instructions
            launch.argv = { cli->path, "run", "--standalone", "--format", "json" };
            launch.env.set ("OPENCODE_CONFIG", configFile.getFullPathName());
            launch.perMessage = true;
            launch.firstPrefix = systemPrompt;
        }
        else
        {
            auto* srv = new juce::DynamicObject();
            srv->setProperty ("command", python);
            srv->setProperty ("args", juce::Array<juce::var> { server.getFullPathName() });
            srv->setProperty ("env", juce::var (env));
            auto* servers = new juce::DynamicObject();
            servers->setProperty ("unidaw", juce::var (srv));
            config->setProperty ("mcpServers", juce::var (servers));
            configFile = dir.getChildFile ("mcp-" + juce::String (ctx.port) + ".json");

            // Claude Code in print mode with stream-json both ways: one process
            // for the whole chat. Only the unidaw tools (command and op lookup), no built-in tools; what
            // would ask for permission is refused.
            launch.argv = { cli->path, "-p", "--input-format", "stream-json", "--output-format", "stream-json",
                            "--verbose", "--strict-mcp-config", "--mcp-config", configFile.getFullPathName(),
                            "--tools", "", "--allowedTools", "mcp__unidaw__unidaw_command,mcp__unidaw__unidaw_ops",
                            "--permission-mode", "dontAsk", "--append-system-prompt", systemPrompt };
        }

        if (! configFile.replaceWithText (juce::JSON::toString (juce::var (config))))
            return resultObj (false, { { "error", "cannot write " + configFile.getFullPathName() } });

        if (auto err = ctx.agent->start (launch); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        return resultObj (true, { { "agent", agentInfo (ctx) } });
    }

    // {text, context?}: one message to the running agent; the answer comes as
    // events in agentStatus. context says where the user asked from (the
    // search, a component, the selected track): the agent reads it before the
    // text, the chat shows it apart. since: agentStatus {since} from here
    // returns the events of this message, turn: its step of the chat.
    juce::var opAgentSend (DawdContext& ctx, const juce::var& cmd)
    {
        auto text = cmd.getProperty ("text", {}).toString().trim();
        auto context = cmd.getProperty ("context", {}).toString().trim();

        if (text.isEmpty())
            return resultObj (false, { { "error", "text missing" } });

        int since = 0;
        ctx.agent->eventsSince (std::numeric_limits<int>::max(), since);

        if (auto err = ctx.agent->send (text, context); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        return resultObj (true, { { "agent", agentInfo (ctx) }, { "since", since }, { "turn", ctx.agent->turn() } });
    }

    juce::var opAgentStop (DawdContext& ctx, const juce::var&)
    {
        if (! ctx.agent->running())
            return resultObj (false, { { "error", "no agent running" } });

        ctx.agent->stop();
        return resultObj (true, { { "agent", agentInfo (ctx) } });
    }
}

namespace dawd
{
    // {turn}: takes back exactly the changes of one step of the chat — its
    // undo steps, as one undo of that many steps. Only when nothing else came
    // after them (the history is snapshots: undoing below a later change
    // would take that one back too). Redo brings them back step by step.
    juce::var opAgentUndo (DawdContext& ctx, const juce::var& cmd)
    {
        if (! cmd.hasProperty ("turn"))
            return resultObj (false, { { "error", "turn missing" } });

        const int turn = (int) cmd.getProperty ("turn", 0);

        if (ctx.agentChanges.count (turn) == 0)
            return resultObj (false, { { "error", "no changes in step " + juce::String (turn) + " of the chat" } });

        auto steps = chatTurnSteps (ctx, turn);

        if (steps.undo == 0)
            return resultObj (false, { { "error", steps.redo > 0 ? "step " + juce::String (turn) + " is undone already"
                                                                 : "the changes of step " + juce::String (turn) + " are no longer in the undo history" } });

        if (! steps.onTop)
            return resultObj (false, { { "error", laterChanges } });

        auto* o = new juce::DynamicObject();
        o->setProperty ("steps", steps.undo);
        auto r = opUndo (ctx, juce::var (o));

        if (auto* d = r.getDynamicObject())
            d->setProperty ("turn", turn);

        return r;
    }
}
