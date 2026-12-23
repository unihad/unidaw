#include "AgentCli.h"

#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace dawd
{
    namespace
    {
        constexpr size_t maxEvents = 500;      // older chat events drop out
        constexpr int maxResultChars = 2000;   // tool results are cut for the chat

        juce::String findInPath (const juce::String& prog)
        {
            auto dirs = juce::StringArray::fromTokens (juce::SystemStats::getEnvironmentVariable ("PATH", "/usr/bin:/bin"), ":", "");
            // A unidaw started from the desktop or as a service often lacks
            // ~/.local/bin in PATH, where the CLI installers put their link
            dirs.add (juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile (".local/bin").getFullPathName());

            for (auto& dir : dirs)
                if (auto f = juce::File (dir).getChildFile (prog); dir.isNotEmpty() && f.existsAsFile() && access (f.getFullPathName().toRawUTF8(), X_OK) == 0)
                    return f.getFullPathName();

            return {};
        }

        juce::String shortName (const juce::String& tool)
        {
            // Claude Code names MCP tools mcp__<server>__<tool>, opencode
            // <server>_<tool>; every tool of the unidaw server starts with unidaw_
            if (tool.startsWith ("mcp__unidaw__"))
                return tool.fromFirstOccurrenceOf ("mcp__unidaw__", false, false);
            if (tool.startsWith ("unidaw_unidaw_"))
                return tool.fromFirstOccurrenceOf ("unidaw_", false, false);
            return tool;
        }

        // op of a tool event: only a unidaw_command call runs one (unidaw_ops
        // {op} only looks it up)
        bool isCommand (const juce::var& name)
        {
            return name.toString() == "unidaw_command";
        }

        // toolResult event; unidaw_command returns the reply of unidaw: its ok counts
        juce::DynamicObject* toolResultEvent (const juce::var& id, const juce::String& text, bool ok)
        {
            auto* ev = new juce::DynamicObject();
            auto reply = juce::JSON::parse (text);
            if (reply.hasProperty ("ok"))
                ok = ok && (bool) reply.getProperty ("ok", false);
            if (! ok && reply.hasProperty ("error"))
                ev->setProperty ("error", reply.getProperty ("error", {}));
            ev->setProperty ("type", "toolResult");
            ev->setProperty ("id", id);
            ev->setProperty ("ok", ok);
            ev->setProperty ("text", text.length() > maxResultChars ? text.substring (0, maxResultChars) + juce::String::fromUTF8 (" …") : text);
            return ev;
        }

        juce::String contentText (const juce::var& content)
        {
            if (content.isString())
                return content.toString();

            juce::StringArray parts;

            if (auto* arr = content.getArray())
                for (auto& c : *arr)
                    if (c.getProperty ("type", {}).toString() == "text")
                        parts.add (c.getProperty ("text", {}).toString());

            return parts.joinIntoString ("\n");
        }
    }

    std::vector<AgentCliInfo> detectAgentClis()
    {
        std::vector<AgentCliInfo> out;

        AgentCliInfo claude;
        claude.name = "claude";
        claude.title = "Claude Code";
        claude.path = findInPath ("claude");
        claude.install = "Install Claude Code (https://claude.com/claude-code), run claude once in a terminal to sign in, then click Refresh.";
        out.push_back (claude);

        AgentCliInfo opencode;
        opencode.name = "opencode";
        opencode.title = "OpenCode";
        opencode.path = findInPath ("opencode");
        opencode.install = "Install OpenCode (https://opencode.ai), run opencode once in a terminal to set up a model, then click Refresh.";
        out.push_back (opencode);
        // Another agent CLI needs its own adapter: stream format in
        // handleLine/send, MCP configuration in opAgentStart
        return out;
    }

    AgentCli::~AgentCli()
    {
        stop();
    }

    juce::String AgentCli::start (const AgentLaunch& l)
    {
        if (running())
            return "agent already running";

        stop();   // reaps a process that ended by itself, joins its reader

        launch = l;
        perMessage = l.perMessage;
        name = l.cli;
        errLog = l.errFile;
        isBusy = false;
        stopping = false;

        {
            const juce::ScopedLock sl (lock);
            session = {};
        }

        if (! perMessage)
            if (auto err = spawn (l.argv); err.isNotEmpty())
                return err;

        active = perMessage;

        auto* ev = new juce::DynamicObject();
        ev->setProperty ("type", "start");
        ev->setProperty ("cli", name);
        addEvent (ev);

        if (! perMessage)
            reader = std::thread ([this] { readLoop(); });

        return {};
    }

    juce::String AgentCli::spawn (const juce::StringArray& argv)
    {
        int toChild[2], fromChild[2];

        if (pipe2 (toChild, O_CLOEXEC) != 0)
            return "cannot start " + name;

        if (pipe2 (fromChild, O_CLOEXEC) != 0)
        {
            close (toChild[0]);
            close (toChild[1]);
            return "cannot start " + name;
        }

        // Everything the child needs before the fork: there only async-signal-safe calls
        std::vector<std::string> args;
        for (auto& a : argv)
            args.push_back (a.toStdString());
        std::vector<char*> cargv;
        for (auto& a : args)
            cargv.push_back (a.data());
        cargv.push_back (nullptr);

        // Environment of unidaw plus the variables of the launch
        std::vector<std::string> envs;
        for (char** e = environ; *e != nullptr; ++e)
        {
            auto key = juce::String::fromUTF8 (*e).upToFirstOccurrenceOf ("=", false, false);
            if (! launch.env.getAllKeys().contains (key))
                envs.push_back (*e);
        }
        for (int i = 0; i < launch.env.size(); ++i)
            envs.push_back ((launch.env.getAllKeys()[i] + "=" + launch.env.getAllValues()[i]).toStdString());
        std::vector<char*> cenv;
        for (auto& e : envs)
            cenv.push_back (e.data());
        cenv.push_back (nullptr);

        auto dir = launch.workDir.getFullPathName().toStdString();
        auto errPath = errLog.getFullPathName().toStdString();
        auto parent = getpid();

        auto child = fork();

        if (child < 0)
        {
            for (int fd : { toChild[0], toChild[1], fromChild[0], fromChild[1] })
                close (fd);
            return "cannot start " + name;
        }

        if (child == 0)
        {
            // Own process group: agentStop ends the CLI with its MCP server;
            // if unidaw dies, the CLI ends too
            setpgid (0, 0);
            prctl (PR_SET_PDEATHSIG, SIGTERM);

            if (getppid() != parent)
                _exit (127);

            dup2 (toChild[0], 0);
            dup2 (fromChild[1], 1);

            int fd = open (errPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
            if (fd >= 0)
                dup2 (fd, 2);

            if (chdir (dir.c_str()) != 0)
                _exit (127);

            execve (cargv[0], cargv.data(), cenv.data());
            _exit (127);
        }

        close (toChild[0]);
        close (fromChild[1]);
        pid = child;
        inFd = toChild[1];
        outFd = fromChild[0];
        ended = false;
        return {};
    }

    juce::String AgentCli::send (const juce::String& text, const juce::String& context)
    {
        const auto body = context.isEmpty() ? text : "[" + context + "]\n" + text;

        if (! running())
            return "no agent running";

        if (isBusy)
            return "agent busy";

        if (perMessage)
        {
            // One process per message (opencode run): the session continues
            // with --session, the first message carries the instructions
            reap();   // the process of the last message has ended
            auto s = sessionId();
            auto message = s.isEmpty() && launch.firstPrefix.isNotEmpty() ? launch.firstPrefix + "\n\n" + body : body;
            if (message.startsWithChar ('-'))
                message = " " + message;   // a message, not a flag

            auto argv = launch.argv;
            if (s.isNotEmpty())
                argv.addArray ({ "--session", s });
            argv.add (message);

            isBusy = true;
            stopping = false;
            ++turnNo;
            auto* ev = new juce::DynamicObject();
            ev->setProperty ("type", "user");
            ev->setProperty ("text", text);
            if (context.isNotEmpty())
                ev->setProperty ("context", context);
            addEvent (ev);

            if (auto err = spawn (argv); err.isNotEmpty())
            {
                isBusy = false;
                return err;
            }

            close (inFd);   // no input: the message is an argument
            inFd = -1;
            reader = std::thread ([this] { readLoop(); });
            return {};
        }

        // Claude Code, --input-format stream-json: one user message per line
        auto* content = new juce::DynamicObject();
        content->setProperty ("role", "user");
        content->setProperty ("content", body);
        auto* msg = new juce::DynamicObject();
        msg->setProperty ("type", "user");
        msg->setProperty ("message", juce::var (content));
        auto line = (juce::JSON::toString (juce::var (msg), true) + "\n").toStdString();

        isBusy = true;
        ++turnNo;
        auto* ev = new juce::DynamicObject();
        ev->setProperty ("type", "user");
        ev->setProperty ("text", text);
        if (context.isNotEmpty())
            ev->setProperty ("context", context);
        addEvent (ev);

        size_t done = 0;

        while (done < line.size())
        {
            auto n = ::write (inFd, line.data() + done, line.size() - done);

            if (n <= 0)
            {
                isBusy = false;
                return "agent not reachable";
            }

            done += (size_t) n;
        }

        return {};
    }

    void AgentCli::stop()
    {
        stopping = true;

        if (pid > 0 && ! ended)
            ::kill (-pid, SIGTERM);

        reap();

        // One process per message: no process ends with the chat, stop ends it
        if (perMessage && active)
        {
            active = false;
            auto* ev = new juce::DynamicObject();
            ev->setProperty ("type", "exit");
            ev->setProperty ("code", 0);
            addEvent (ev);
        }

        isBusy = false;
    }

    void AgentCli::reap()
    {
        if (inFd >= 0)
            close (inFd);
        inFd = -1;

        if (reader.joinable())
            reader.join();

        if (outFd >= 0)
            close (outFd);
        outFd = -1;
        pid = -1;
    }

    juce::String AgentCli::sessionId()
    {
        const juce::ScopedLock sl (lock);
        return session;
    }

    juce::var AgentCli::eventsSince (int since, int& next)
    {
        const juce::ScopedLock sl (lock);
        juce::Array<juce::var> out;

        for (auto& e : events)
            if ((int) e.getProperty ("seq", 0) > since)
                out.add (e);

        next = seq;
        return out;
    }

    void AgentCli::hint (juce::DynamicObject* ev)
    {
        ev->setProperty ("type", "hint");
        addEvent (ev);
        hintSeqNo = (int) ev->getProperty ("seq");
    }

    void AgentCli::addEvent (juce::DynamicObject* ev)
    {
        const juce::ScopedLock sl (lock);
        ev->setProperty ("seq", ++seq);

        // The step of the chat: from the message to the end of its answer
        if (auto type = ev->getProperty ("type").toString(); turnNo > 0 && (type == "user" || type == "done" || type == "exit"))
            ev->setProperty ("turn", turnNo.load());
        events.push_back (juce::var (ev));

        if (events.size() > maxEvents)
            events.erase (events.begin(), events.begin() + (long) (events.size() - maxEvents));
    }

    void AgentCli::readLoop()
    {
        std::string buffer;
        char chunk[4096];
        auto deadline = juce::Time::getMillisecondCounter();

        for (;;)
        {
            pollfd p { outFd, POLLIN, 0 };
            auto r = ::poll (&p, 1, 200);

            if (r < 0 && errno == EINTR)
                continue;

            if (r == 0)
            {
                // After SIGTERM: at most 2 s, then SIGKILL for the whole group
                if (stopping && juce::Time::getMillisecondCounter() - deadline > 2000)
                    ::kill (-pid, SIGKILL);

                if (! stopping)
                    deadline = juce::Time::getMillisecondCounter();

                continue;
            }

            auto n = ::read (outFd, chunk, sizeof (chunk));

            if (n <= 0)
                break;

            buffer.append (chunk, (size_t) n);
            size_t nl;

            while ((nl = buffer.find ('\n')) != std::string::npos)
            {
                auto line = juce::String::fromUTF8 (buffer.data(), (int) nl).trim();
                buffer.erase (0, nl + 1);

                if (line.isNotEmpty())
                    handleLine (line);
            }
        }

        int status = 0;
        ::kill (-pid, SIGTERM);   // the MCP server of the CLI, if it lingers
        waitpid (pid, &status, 0);
        auto code = WIFEXITED (status) ? WEXITSTATUS (status) : -1;

        auto* ev = new juce::DynamicObject();
        // One process per message: its end is the end of the turn (the stream
        // has no result event); stop reports the end of the chat
        ev->setProperty ("type", perMessage ? "done" : "exit");

        if (perMessage)
            ev->setProperty ("ok", code == 0);
        else
            ev->setProperty ("code", code);

        if (code != 0 && ! stopping)
        {
            auto lines = juce::StringArray::fromLines (errLog.loadFileAsString().trim());
            ev->setProperty ("error", code == 127 ? "cannot run " + name
                                     : lines.isEmpty() ? name + " ended with code " + juce::String (code)
                                                       : lines[lines.size() - 1].trim());
        }

        if (perMessage && stopping)
            delete ev;
        else
            addEvent (ev);

        isBusy = false;
        ended = true;
    }

    // Claude Code stream-json → chat events. Only what the chat shows:
    // system init (session), assistant text and tool calls, tool results,
    // the end of a turn (result). Hooks, rate limits and the rest stay out.
    void AgentCli::handleLine (const juce::String& line)
    {
        auto j = juce::JSON::parse (line);

        if (name == "opencode")
            return handleRunJson (j);

        auto type = j.getProperty ("type", {}).toString();

        if (type == "system" && j.getProperty ("subtype", {}).toString() == "init")
        {
            const juce::ScopedLock sl (lock);
            session = j.getProperty ("session_id", {}).toString();
            return;
        }

        if (type == "assistant" || type == "user")
        {
            auto content = j.getProperty ("message", {}).getProperty ("content", {});

            if (auto* arr = content.getArray())
            {
                for (auto& c : *arr)
                {
                    auto ct = c.getProperty ("type", {}).toString();
                    auto* ev = new juce::DynamicObject();

                    if (type == "assistant" && ct == "text")
                    {
                        auto text = c.getProperty ("text", {}).toString();
                        if (text.trim().isEmpty())
                        {
                            delete ev;
                            continue;
                        }
                        ev->setProperty ("type", "text");
                        ev->setProperty ("text", text);
                    }
                    else if (type == "assistant" && ct == "tool_use")
                    {
                        auto input = c.getProperty ("input", {});
                        ev->setProperty ("type", "tool");
                        ev->setProperty ("id", c.getProperty ("id", {}));
                        ev->setProperty ("name", shortName (c.getProperty ("name", {}).toString()));
                        ev->setProperty ("input", input);
                        if (isCommand (ev->getProperty ("name")) && input.hasProperty ("op"))
                            ev->setProperty ("op", input.getProperty ("op", {}));
                    }
                    else if (type == "user" && ct == "tool_result")
                    {
                        delete ev;
                        ev = toolResultEvent (c.getProperty ("tool_use_id", {}), contentText (c.getProperty ("content", {})),
                                              ! (bool) c.getProperty ("is_error", false));
                    }
                    else
                    {
                        delete ev;
                        continue;
                    }

                    addEvent (ev);
                }
            }

            return;
        }

        if (type == "result")
        {
            auto* ev = new juce::DynamicObject();
            auto ok = j.getProperty ("subtype", {}).toString() == "success" && ! (bool) j.getProperty ("is_error", false);
            ev->setProperty ("type", "done");
            ev->setProperty ("ok", ok);
            if (! ok)
                ev->setProperty ("error", j.getProperty ("result", j.getProperty ("subtype", {})).toString());

            // What the turn cost, as far as the CLI reports it (Claude Code:
            // duration_ms and usage in its result event)
            if (j.hasProperty ("duration_ms"))
                ev->setProperty ("durationMs", j.getProperty ("duration_ms", {}));

            if (auto u = j.getProperty ("usage", {}); u.isObject())
            {
                auto* t = new juce::DynamicObject();
                t->setProperty ("input", u.getProperty ("input_tokens", 0));
                t->setProperty ("cacheRead", u.getProperty ("cache_read_input_tokens", 0));
                t->setProperty ("cacheWrite", u.getProperty ("cache_creation_input_tokens", 0));
                t->setProperty ("output", u.getProperty ("output_tokens", 0));
                ev->setProperty ("tokens", juce::var (t));
            }
            addEvent (ev);
            isBusy = false;
        }
    }

    // opencode run --format json → chat events. One JSON object per line with
    // type, sessionID and part: text (part.text), tool_use (part.tool,
    // part.state with status, input, output). step_start/step_finish stay out;
    // the end of the process is the end of the turn (readLoop).
    void AgentCli::handleRunJson (const juce::var& j)
    {
        if (auto s = j.getProperty ("sessionID", {}).toString(); s.isNotEmpty())
        {
            const juce::ScopedLock sl (lock);
            session = s;
        }

        auto type = j.getProperty ("type", {}).toString();
        auto part = j.getProperty ("part", {});

        if (type == "text")
        {
            auto text = part.getProperty ("text", {}).toString();

            if (text.trim().isEmpty())
                return;

            auto* ev = new juce::DynamicObject();
            ev->setProperty ("type", "text");
            ev->setProperty ("text", text);
            addEvent (ev);
            return;
        }

        if (type == "tool_use")
        {
            // The call comes once, finished: input and output in one event
            auto state = part.getProperty ("state", {});
            auto status = state.getProperty ("status", {}).toString();

            if (status != "completed" && status != "error")
                return;

            auto id = part.getProperty ("id", part.getProperty ("partID", {}));
            auto input = state.getProperty ("input", {});
            auto* ev = new juce::DynamicObject();
            ev->setProperty ("type", "tool");
            ev->setProperty ("id", id);
            ev->setProperty ("name", shortName (part.getProperty ("tool", {}).toString()));
            ev->setProperty ("input", input);
            if (isCommand (ev->getProperty ("name")) && input.hasProperty ("op"))
                ev->setProperty ("op", input.getProperty ("op", {}));
            addEvent (ev);

            auto output = state.getProperty ("output", state.getProperty ("error", {}));
            addEvent (toolResultEvent (id, output.isString() ? output.toString() : juce::JSON::toString (output, true),
                                       status == "completed"));
        }
    }
}
