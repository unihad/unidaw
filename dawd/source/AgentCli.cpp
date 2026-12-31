#include "AgentCli.h"

#include <csignal>
#include <fcntl.h>
#include <future>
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
        const juce::ScopedLock call (callLock);

        if (running())
            return "agent already running";

        stop();   // reaps a process that ended by itself, joins its reader

        launch = l;
        perMessage = l.perMessage;
        errLog = l.errFile;
        isBusy = false;
        stopping = false;

        auto argv = l.argv;
        const bool resumed = l.resume && canResume (l.cli);

        {
            const juce::ScopedLock sl (lock);

            if (! resumed)
            {
                session = {};
                talked = false;
            }
            else if (! perMessage)
                argv.addArray ({ "--resume", session });   // perMessage: spawnMessage passes --session

            name = l.cli;
            resumeUnproven = resumed;
            waiting.clear();
        }

        if (! perMessage)
            if (auto err = spawn (argv); err.isNotEmpty())
                return err;

        active = perMessage.load();

        auto* ev = new juce::DynamicObject();
        ev->setProperty ("type", "start");
        ev->setProperty ("cli", name);
        ev->setProperty ("resumed", resumed);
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

    AgentCli::Sent AgentCli::send (const juce::String& text, const juce::String& context, const juce::String& notes,
                                   const juce::String& sendId)
    {
        const juce::ScopedLock call (callLock);

        if (sendId.isNotEmpty())
            for (auto& [id, sent] : sentIds)
                if (id == sendId)
                    return sent;

        if (! running())
            return { "no agent running" };

        Sent sent;
        auto accepted = [&]
        {
            if (sendId.isNotEmpty())
            {
                sentIds.emplace_back (sendId, sent);

                if (sentIds.size() > 50)
                    sentIds.pop_front();
            }

            return sent;
        };

        Message m;
        m.body = (notes.isEmpty() ? juce::String() : notes + "\n")
               + (context.isEmpty() ? juce::String() : "[" + context + "]\n") + text;
        m.uuid = juce::Uuid().toDashedString();

        bool waits = false;
        auto* ev = new juce::DynamicObject();
        ev->setProperty ("type", "user");
        ev->setProperty ("text", text);
        if (context.isNotEmpty())
            ev->setProperty ("context", context);
        if (notes.isNotEmpty())
            ev->setProperty ("notes", notes);
        if (sendId.isNotEmpty())
            ev->setProperty ("sendId", sendId);

        {
            // The step must not end between the look at isBusy and the entry in waiting
            const juce::ScopedLock sl (lock);
            m.id = ++messageNo;
            talked = true;
            waits = isBusy;
            ev->setProperty ("message", m.id);

            if (waits)
            {
                ev->setProperty ("waiting", true);
                waiting.push_back (m);
            }
            else
            {
                beginStep();
                stepMessages.add (m.id);
            }

            sent.message = m.id;
            sent.waiting = waits;
            sent.since = seq;
            sent.turn = waits ? 0 : turnNo.load();
            addEvent (ev);
        }

        if (perMessage)
        {
            if (waits)
                return accepted();   // readProcess starts the next process with it

            reap();   // the process of the last message has ended

            // The reader thread starts the process: PR_SET_PDEATHSIG ends the
            // CLI with the thread that forked it, and the one here is the
            // thread of a connection, gone after the reply
            std::promise<juce::String> started;
            auto result = started.get_future();
            reader = std::thread ([this, body = m.body, p = std::move (started)]() mutable
            {
                auto err = spawnMessage (body);
                const bool ok = err.isEmpty();
                p.set_value (err);

                if (ok)
                    readLoop();
            });

            if (auto err = result.get(); err.isNotEmpty())
            {
                isBusy = false;
                return { err };
            }

            return accepted();
        }

        if (! writeMessage (m))
        {
            const juce::ScopedLock sl (lock);

            if (waits)
                std::erase_if (waiting, [&m] (const Message& w) { return w.id == m.id; });
            else
                isBusy = false;

            return { "agent not reachable" };
        }

        return accepted();
    }

    // Claude Code, --input-format stream-json: one user message per line
    bool AgentCli::writeMessage (const Message& m)
    {
        auto* content = new juce::DynamicObject();
        content->setProperty ("role", "user");
        content->setProperty ("content", m.body);
        auto* msg = new juce::DynamicObject();
        msg->setProperty ("type", "user");
        msg->setProperty ("uuid", m.uuid);
        msg->setProperty ("message", juce::var (content));
        auto line = (juce::JSON::toString (juce::var (msg), true) + "\n").toStdString();
        size_t done = 0;

        while (done < line.size())
        {
            auto n = ::write (inFd, line.data() + done, line.size() - done);

            if (n <= 0)
                return false;

            done += (size_t) n;
        }

        return true;
    }

    // One process per message (opencode run): the session continues with
    // --session, the first message carries the instructions
    juce::String AgentCli::spawnMessage (const juce::String& body)
    {
        auto s = sessionId();
        auto message = s.isEmpty() && launch.firstPrefix.isNotEmpty() ? launch.firstPrefix + "\n\n" + body : body;
        if (message.startsWithChar ('-'))
            message = " " + message;   // a message, not a flag

        auto argv = launch.argv;
        if (s.isNotEmpty())
            argv.addArray ({ "--session", s });
        argv.add (message);
        stopping = false;

        if (auto err = spawn (argv); err.isNotEmpty())
            return err;

        close (inFd);   // no input: the message is an argument
        inFd = -1;
        return {};
    }

    void AgentCli::beginStep()
    {
        const juce::ScopedLock sl (lock);
        ++turnNo;
        stepMessages.clear();
        isBusy = true;
    }

    void AgentCli::deliver (const Message& m)
    {
        const juce::ScopedLock sl (lock);
        stepMessages.add (m.id);
        auto* ev = new juce::DynamicObject();
        ev->setProperty ("type", "delivered");
        ev->setProperty ("message", m.id);
        addEvent (ev);
    }

    // With messages still waiting the agent goes on with them: it stays busy
    void AgentCli::endStep (juce::DynamicObject* done)
    {
        const juce::ScopedLock sl (lock);
        done->setProperty ("messages", stepMessages);
        addEvent (done);
        isBusy = ! waiting.empty();
    }

    void AgentCli::stop()
    {
        auto end = [this]
        {
            // Not while readProcess starts the process of a waiting message
            const juce::ScopedLock sl (lock);
            stopping = true;
            waiting.clear();

            if (pid > 0 && ! ended)
                ::kill (-pid, SIGTERM);
        };

        // Before callLock: a send that hangs on a full pipe ends with the CLI.
        // Again under it: a send in between may have started a process
        end();
        const juce::ScopedLock call (callLock);
        end();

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

    bool AgentCli::canResume (const juce::String& cli)
    {
        const juce::ScopedLock sl (lock);
        return talked && session.isNotEmpty() && name == cli;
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

    bool AgentCli::dismissHint (int hintSeq)
    {
        const juce::ScopedLock sl (lock);
        auto it = std::find_if (events.begin(), events.end(), [hintSeq] (const juce::var& e)
        {
            return (int) e.getProperty ("seq", 0) == hintSeq && e.getProperty ("type", {}).toString() == "hint";
        });

        if (it == events.end())
            return false;

        events.erase (it);
        return true;
    }

    void AgentCli::addEvent (juce::DynamicObject* ev)
    {
        const juce::ScopedLock sl (lock);
        ev->setProperty ("seq", ++seq);

        // The step of the chat: from the message to the end of its answer (a
        // waiting message gets it with its delivered event)
        if (auto type = ev->getProperty ("type").toString();
            turnNo > 0 && (type == "delivered" || type == "done" || type == "exit" || (type == "user" && ! ev->hasProperty ("waiting"))))
            ev->setProperty ("turn", turnNo.load());
        events.push_back (juce::var (ev));

        if (events.size() > maxEvents)
            events.erase (events.begin(), events.begin() + (long) (events.size() - maxEvents));
    }

    void AgentCli::readLoop()
    {
        while (readProcess()) {}
    }

    // Reads one process to its end. true: the process of the messages that
    // waited runs now (perMessage), read on.
    bool AgentCli::readProcess()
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

        const juce::ScopedLock sl (lock);
        ended = true;
        juce::String error;

        if (code != 0 && ! stopping)
        {
            auto lines = juce::StringArray::fromLines (errLog.loadFileAsString().trim());
            error = code == 127 ? "cannot run " + name
                  : lines.isEmpty() ? name + " ended with code " + juce::String (code)
                                    : lines[lines.size() - 1].trim();

            // The CLI does not have the conversation any more (deleted, or
            // stopped before it was saved): do not try it again
            if (! perMessage && resumeUnproven)
            {
                session = {};
                talked = false;
                error << juce::String::fromUTF8 (" — Start begins a new conversation");
            }
        }

        if (! perMessage)
        {
            auto* ev = new juce::DynamicObject();
            ev->setProperty ("type", "exit");
            ev->setProperty ("code", code);
            if (error.isNotEmpty())
                ev->setProperty ("error", error);
            waiting.clear();
            addEvent (ev);
            isBusy = false;
            return false;
        }

        // stop reports the end of the chat
        if (stopping)
        {
            isBusy = false;
            return false;
        }

        // One process per message: its end is the end of the step (the stream
        // has no result event)
        auto finish = [this] (const juce::String& why, bool ok)
        {
            auto* ev = new juce::DynamicObject();
            ev->setProperty ("type", "done");
            ev->setProperty ("ok", ok);
            if (why.isNotEmpty())
                ev->setProperty ("error", why);
            endStep (ev);
        };

        finish (error, code == 0);

        if (waiting.empty())
            return false;

        // What came in meanwhile goes out now, as one message
        juce::StringArray bodies;
        beginStep();

        for (auto& m : waiting)
        {
            bodies.add (m.body);
            deliver (m);
        }

        waiting.clear();
        close (outFd);
        outFd = -1;

        if (auto err = spawnMessage (bodies.joinIntoString ("\n\n")); err.isNotEmpty())
        {
            finish (err, false);
            return false;
        }

        return true;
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

        // --replay-user-messages: the CLI repeats a message when the agent gets it
        if (type == "user" && (bool) j.getProperty ("isReplay", false))
        {
            const juce::ScopedLock sl (lock);
            auto uuid = j.getProperty ("uuid", {}).toString();

            for (auto it = waiting.begin(); it != waiting.end(); ++it)
                if (it->uuid == uuid)
                {
                    deliver (*it);
                    waiting.erase (it);
                    break;
                }

            return;
        }

        if (type == "system" && j.getProperty ("subtype", {}).toString() == "init")
        {
            const juce::ScopedLock sl (lock);
            session = j.getProperty ("session_id", {}).toString();
            resumeUnproven = false;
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
            // The session to continue does not exist: no step, the exit event says why
            if (const juce::ScopedLock sl (lock); resumeUnproven)
                return;

            auto* ev = new juce::DynamicObject();
            auto ok = j.getProperty ("subtype", {}).toString() == "success" && ! (bool) j.getProperty ("is_error", false);
            ev->setProperty ("type", "done");
            ev->setProperty ("ok", ok);
            if (! ok)
            {
                auto error = j.getProperty ("result", j.getProperty ("subtype", {})).toString();

                // "Not logged in · Please run /login": there is no /login in this chat
                if (error.contains ("/login"))
                    error << juce::String::fromUTF8 (" — in a terminal: run claude, sign in there, then click Stop and Start here");

                ev->setProperty ("error", error);
            }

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

            const juce::ScopedLock sl (lock);
            endStep (ev);

            // A message that came too late for this step: the CLI goes on with it
            if (! waiting.empty())
                beginStep();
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
