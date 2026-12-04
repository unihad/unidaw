#include "HttpServer.h"
#include "Dawd.h"
#include "OpRegistry.h"
#include "Interface.h"
#include "PluginWindows.h"
#include "PluginSandbox.h"
#include "Osc.h"
#include "Resources.h"

#include <atomic>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace dawd;

namespace
{
    // SIGTERM/SIGINT (systemctl stop/restart, Ctrl-C): do not die hard,
    // but end the dispatch loop; after that main writes the
    // pending autosave. The handler only sets the flag (signal-safe).
    std::atomic<bool> stopRequested { false };

    extern "C" void onStopSignal (int) { stopRequested = true; }

    struct StopSignalTimer : public juce::Timer
    {
        void timerCallback() override
        {
            if (stopRequested)
            {
                stopTimer();
                juce::MessageManager::getInstance()->stopDispatchLoop();
            }
        }
    };

    // Token of the session (securing the localhost API, ARCHITECTURE.md): from
    // UNIDAW_TOKEN (starter, test suite) or 32 random bytes from /dev/urandom
    std::string sessionToken()
    {
        if (auto* fromEnv = std::getenv ("UNIDAW_TOKEN"); fromEnv != nullptr && *fromEnv != 0)
            return fromEnv;

        unsigned char bytes[32] = {};
        juce::FileInputStream in (juce::File ("/dev/urandom"));

        if (! in.openedOk() || in.read (bytes, sizeof (bytes)) != (int) sizeof (bytes))
            return {};

        return juce::String::toHexString (bytes, sizeof (bytes), 0).toStdString();
    }

    // file readable only for the user (0600), even if it already existed
    bool writeTokenFile (const juce::File& f, const std::string& token)
    {
        f.getParentDirectory().createDirectory();
        const int fd = ::open (f.getFullPathName().toRawUTF8(), O_WRONLY | O_CREAT | O_TRUNC, 0600);

        if (fd < 0)
            return false;

        const bool ok = ::fchmod (fd, 0600) == 0
                     && ::write (fd, token.data(), token.size()) == (ssize_t) token.size();
        ::close (fd);
        return ok;
    }
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;

    // before the first window, also for host and scan child (PluginWindows.h)
    installXErrorHandler();

    // Host process of the plugin sandbox (PluginSandbox.h): dawd starts
    // itself like this, with the shared memory as fd and its own PID
    if (argc >= 5 && juce::String (argv[1]) == "--plugin-host" && juce::String (argv[3]) == "--parent")
        return runPluginHost (juce::String (argv[2]).getIntValue(), juce::String (argv[4]).getIntValue());

    // Plugin scan in a child process (plugin sandbox): if a plugin crashes during
    // the scan, only this child is hit
    if (argc >= 4 && juce::String (argv[1]) == "--plugin-scan")
    {
        juce::StringArray files;

        for (int i = 4; i < argc; ++i)
            files.add (juce::String::fromUTF8 (argv[i]));

        return runPluginScan (juce::String (argv[2]).getIntValue(), juce::String (argv[3]), files);
    }

    int port = 7400;
    juce::String logPath = "events.jsonl";
    // UI and checked recipes sit next to the binary (Resources.h); --ui and
    // --recipes point to another place for development and the suite
    juce::String uiPath = resourceDir ("ui").getChildFile ("flow.html").getFullPathName();
    juce::String sessionPath;
    bool interfaceSim = false;   // simulated Fireface UC (test suite)
    bool windowSim = false;      // plugin windows without a screen (test suite)
    bool noAudio = false;        // no audio/MIDI device (offline render only)
    // User settings (sample libraries with index); the test suite
    // passes its own folder. If only the folder from the time before
    // the name unidaw (~/.config/dawd) exists, it stays in use.
    const auto home = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
    auto configDefault = home.getChildFile (".config/unidaw");
    if (! configDefault.isDirectory() && home.getChildFile (".config/dawd").isDirectory())
        configDefault = home.getChildFile (".config/dawd");
    juce::String configPath = configDefault.getFullPathName();
    // Checked recipes (repo recipes/); the test suite passes its own
    // folder so that it does not write to the repo
    juce::String recipesPath = resourceDir ("recipes").getFullPathName();

    for (int i = 1; i < argc; ++i)
    {
        juce::String a (argv[i]);

        if (a == "--port" && i + 1 < argc)
            port = juce::String (argv[++i]).getIntValue();
        else if (a == "--log" && i + 1 < argc)
            logPath = juce::String (argv[++i]);
        else if (a == "--ui" && i + 1 < argc)
            uiPath = juce::String (argv[++i]);
        else if (a == "--session" && i + 1 < argc)
            sessionPath = juce::String (argv[++i]);
        else if (a == "--config" && i + 1 < argc)
            configPath = juce::String (argv[++i]);
        else if (a == "--recipes" && i + 1 < argc)
            recipesPath = juce::String (argv[++i]);
        else if (a == "--interface-sim")
            interfaceSim = true;
        else if (a == "--window-sim")
            windowSim = true;
        else if (a == "--no-audio")
            noAudio = true;
    }

    const auto configDir = juce::File::getCurrentWorkingDirectory().getChildFile (configPath);
    // Tracktion's audio workers with low realtime priority (dawd/patches/
    // tracktion-linux-worker-priority.patch): below the PipeWire daemon (20),
    // above everything normal, otherwise dropouts under CPU load. Can be overridden from outside.
    setenv ("TRACKTION_RT_PRIORITY", "10", 0);

    DawdContext ctx ("dawd", ! noAudio, configDir);
    ctx.logFile = juce::File::getCurrentWorkingDirectory().getChildFile (logPath);
    ctx.configDir = configDir;
    // Grouping of the plugin sandbox per plugin (pluginHosting)
    setPluginHostingFile (configDir.getChildFile ("plugin-hosting.json"));
    ctx.recipesDir = juce::File::getCurrentWorkingDirectory().getChildFile (recipesPath);
    ctx.library = std::make_unique<SampleLibrary> (ctx.configDir, kitsDirectory());

    // Audio interface: real device via ALSA, with --interface-sim a
    // simulation (the suite never touches the device); the timer loads the
    // project mix when the device appears
    ctx.iface = interfaceSim ? makeSimInterface() : makeAlsaInterface();
    // Plugin windows (pluginWindow): real via X11/XWayland or, with
    // --window-sim, without a screen (the suite never opens a window)
    ctx.windows = std::make_shared<PluginWindows> (windowSim);
    audioStartup (ctx);   // buffer size from audio.json (--config)
    oscStartup (ctx);     // OSC remote control from osc.json (--config), off by default
    ctx.ifaceTimer = std::make_unique<InterfaceTimer>();
    ctx.ifaceTimer->ctx = &ctx;
    ctx.ifaceTimer->startTimer (2000);

    // With --session: open the last open project again (restart after
    // a crash or service restart). Runs as the first command through executeOp,
    // so it is in the event log; posted before the server, so no request comes before it.
    if (sessionPath.isNotEmpty())
    {
        ctx.sessionFile = juce::File::getCurrentWorkingDirectory().getChildFile (sessionPath);
        auto dir = readSessionDir (ctx.sessionFile);

        if (dir.isNotEmpty())
            juce::MessageManager::callAsync ([&ctx, dir]
            {
                auto o = new juce::DynamicObject();
                o->setProperty ("op", "treeOpen");
                o->setProperty ("dir", dir);
                o->setProperty ("restored", true);
                auto r = executeOp (ctx, "treeOpen", juce::var (o));
                std::cerr << "[main] session restore " << dir << ": " << jsonText (r) << "\n";
            });
    }

    std::signal (SIGTERM, onStopSignal);
    std::signal (SIGINT, onStopSignal);
    // If a client aborts while its command is running (page reloaded,
    // tab closed, agent timeout), the reply was written to a closed
    // socket: SIGPIPE ended dawd. Without the signal only the write fails.
    std::signal (SIGPIPE, SIG_IGN);
    StopSignalTimer stopSignalTimer;
    stopSignalTimer.startTimer (100);

    HttpServer server;

    // Replies without a command (UI, files, upload) run on the
    // reply thread of the connection (HttpServer.h)
    auto serveFile = [&] (const juce::String& method, const juce::String& path, const std::string& body) -> HttpReply
    {

        auto pathOnly = path.upToFirstOccurrenceOf ("?", false, false);

        if (method == "GET" && (pathOnly == "/" || pathOnly == "/ui"))
        {
            // read the UI from the file on every request, so changes need no build and no restart
            auto f = juce::File (uiPath);

            if (! juce::File::isAbsolutePath (uiPath))
                f = juce::File::getCurrentWorkingDirectory().getChildFile (uiPath);

            if (! f.existsAsFile())
                return { "text/html; charset=utf-8",
                         "<html><body><h1>unidaw flow</h1><p>UI not found: "
                             + f.getFullPathName().toStdString()
                             + " (start with --ui &lt;flow.html&gt;)</p></body></html>" };

            // Token for the commands of the page (fetch reads the meta tag);
            // a foreign page does not read the reply (same origin, host)
            auto html = f.loadFileAsString().toStdString();
            auto head = html.find ("<head>");

            if (head != std::string::npos)
                html.insert (head + 6, "\n<meta name=\"dawd-token\" content=\"" + server.token + "\">");

            return { "text/html; charset=utf-8", html };
        }

        if (method == "GET" && pathOnly.startsWith ("/vendor/"))
        {
            // vendor files (Web Awesome) from the UI folder; changes need no build and no restart
            auto rel = juce::URL::removeEscapeChars (
                        pathOnly.fromFirstOccurrenceOf ("/vendor/", false, false));

            if (rel.isEmpty() || rel.contains (".."))
                return { "application/json", jsonText (resultObj (false, { { "error", "not found" } })).toStdString() };

            auto uiFile = juce::File (uiPath);

            if (! juce::File::isAbsolutePath (uiPath))
                uiFile = juce::File::getCurrentWorkingDirectory().getChildFile (uiPath);

            auto f = uiFile.getParentDirectory().getChildFile ("vendor/" + rel);

            if (! f.existsAsFile())
                return { "application/json", jsonText (resultObj (false, { { "error", "not found" } })).toStdString() };

            auto ext = f.getFileExtension().toLowerCase();
            auto contentType = ext == ".js"   ? "text/javascript; charset=utf-8"
                             : ext == ".css"  ? "text/css; charset=utf-8"
                             : ext == ".json" ? "application/json"
                             : ext == ".svg"  ? "image/svg+xml"
                             : ext == ".woff2" ? "font/woff2"
                             : "application/octet-stream";

            juce::MemoryBlock mb;
            f.loadFileAsData (mb);
            return { contentType, std::string ((const char*) mb.getData(), mb.getSize()) };
        }

        if (method == "GET" && pathOnly == "/health")
            return { "application/json", jsonText (resultObj (true)).toStdString() };

        if (method == "GET" && path.startsWith ("/audio?"))
        {
            auto f = juce::File (juce::URL::removeEscapeChars (
                        path.fromFirstOccurrenceOf ("path=", false, false)));

            if (! f.existsAsFile())
                return { "application/json", jsonText (resultObj (false, { { "error", "not found" } })).toStdString() };

            auto ext = f.getFileExtension().toLowerCase();
            auto contentType = ext == ".wav" ? "audio/wav"
                             : ext == ".mp3" ? "audio/mpeg"
                             : ext == ".ogg" ? "audio/ogg"
                             : ext == ".flac" ? "audio/flac"
                             : ext == ".aif" || ext == ".aiff" ? "audio/aiff"
                             : "application/octet-stream";

            juce::MemoryBlock mb;
            f.loadFileAsData (mb);
            return { contentType, std::string ((const char*) mb.getData(), mb.getSize()) };
        }

        if (method == "POST" && pathOnly == "/upload")
        {
            // read the project folder on the message thread (ctx.tree belongs to it)
            auto dirPromise = std::make_shared<std::promise<juce::File>>();
            auto dirFuture = dirPromise->get_future();
            juce::MessageManager::callAsync ([&ctx, dirPromise] { dirPromise->set_value (ctx.tree ? ctx.tree->projectDir : juce::File()); });

            if (dirFuture.wait_for (std::chrono::seconds (600)) != std::future_status::ready)
                return { "application/json", jsonText (resultObj (false, { { "error", "timeout" } })).toStdString() };

            auto projectDir = dirFuture.get();

            auto name = juce::File::createLegalFileName (juce::URL::removeEscapeChars (
                            path.fromFirstOccurrenceOf ("name=", false, false)));

            if (name.isEmpty())
                return { "application/json", jsonText (resultObj (false, { { "error", "no file name" } })).toStdString() };

            // Without a project only a reference (UI: analysis before the first
            // song); it sits with the capture songs, <config>/references/
            auto mediaDir = projectDir == juce::File() ? ctx.configDir.getChildFile ("references")
                                                       : projectDir.getChildFile ("media");

            if (! mediaDir.isDirectory() && ! mediaDir.createDirectory().wasOk())
                return { "application/json", jsonText (resultObj (false, { { "error", "cannot create " + mediaDir.getFileName() + " dir" } })).toStdString() };

            // The same file again (same name, same content): take the
            // existing one instead of creating "-2" (UI replay run 1,
            // remix-1 #1151 "vocals-2")
            auto sameContent = [&body] (const juce::File& f)
            {
                juce::MemoryBlock mb;
                return f.getSize() == (juce::int64) body.size() && f.loadFileAsData (mb)
                    && std::memcmp (mb.getData(), body.data(), body.size()) == 0;
            };

            auto target = mediaDir.getChildFile (name);
            auto stem = target.getFileNameWithoutExtension();
            auto ext = target.getFileExtension();
            int n = 2;

            while (target.existsAsFile() && ! sameContent (target))
                target = mediaDir.getChildFile (stem + "-" + juce::String (n++) + ext);

            if (target.existsAsFile())
                return { "application/json", jsonText (resultObj (true, { { "file", target.getFullPathName() },
                                                                           { "bytes", (juce::int64) body.size() },
                                                                           { "existing", true } })).toStdString() };

            juce::FileOutputStream out (target);

            if (! out.openedOk())
                return { "application/json", jsonText (resultObj (false, { { "error", "cannot write " + target.getFileName() } })).toStdString() };

            out.write (body.data(), body.size());
            out.flush();

            if (out.getStatus().failed())
                return { "application/json", jsonText (resultObj (false, { { "error", "cannot write " + target.getFileName() } })).toStdString() };

            return { "application/json", jsonText (resultObj (true, { { "file", target.getFullPathName() },
                                                                       { "bytes", (juce::int64) body.size() } })).toStdString() };
        }

        return { "application/json", jsonText (resultObj (false, { { "error", "not found" } })).toStdString() };
    };

    // Runs on the server thread, request by request (arrival order):
    // commands go into the message queue here, the reply waits on the
    // thread of the connection
    server.handle = [&] (const juce::String& method, const juce::String& path, const std::string& body) -> HttpServer::Reply
    {
        auto pathOnly = path.upToFirstOccurrenceOf ("?", false, false);

        // Load status (LoadStatus.h): without the message thread, answers also while
        // a long command runs; the UI polls it, so no log line
        if (method == "GET" && pathOnly == "/progress")
            return [&ctx] { return HttpReply { "application/json", jsonText (ctx.load.snapshot()).toStdString() }; };

        std::cerr << "[server] request " << method << " " << path << "\n";

        if (method == "POST" && pathOnly == "/command")
        {
            auto cmd = juce::JSON::parse (juce::String::fromUTF8 (body.data(), (int) body.size()));
            auto op = cmd.getProperty ("op", {}).toString();

            // display polls (position, input level): dampen the cerr output,
            // otherwise it spams at ~10 Hz
            const bool quiet = op == "position" || op == "inputLevel" || op == "levels";

            if (! quiet)
                std::cerr << "[server] posting callAsync for " << op << "\n";

            // jobStatus {wait}: wait here on the thread of the connection and
            // query the state every 100 ms on the message thread; jobs in
            // steps on the message thread (matchSound, tuneSound) would not
            // continue while waiting, and commands of the UI
            // would pile up
            if (op == "jobStatus" && (double) cmd.getProperty ("wait", 0.0) > 0.0)
            {
                const auto waitMs = (juce::uint32) (juce::jlimit (0.0, 60.0, (double) cmd.getProperty ("wait", 0.0)) * 1000.0);
                auto once = juce::JSON::parse (juce::JSON::toString (cmd));
                once.getDynamicObject()->removeProperty ("wait");
                // Only the last query goes into the log (executeOp, waitPoll), otherwise
                // ~10 lines/s (field test remix-1: 1123 in 2 min)
                once.getDynamicObject()->setProperty ("waitPoll", cmd.getProperty ("wait", 0.0));

                return [&ctx, once, waitMs]
                {
                    auto ask = [&ctx] (const juce::var& c)
                    {
                        auto p = std::make_shared<std::promise<juce::String>>();
                        auto f = p->get_future();
                        juce::MessageManager::callAsync ([&ctx, p, c] { p->set_value (jsonText (executeOp (ctx, "jobStatus", c))); });

                        if (f.wait_for (std::chrono::seconds (600)) != std::future_status::ready)
                            return jsonText (resultObj (false, { { "error", "timeout" } }));

                        return f.get();
                    };

                    auto c = once;
                    const auto end = juce::Time::getMillisecondCounter() + waitMs;

                    for (;;)
                    {
                        const bool last = juce::Time::getMillisecondCounter() >= end;

                        if (last)
                        {
                            c = juce::JSON::parse (juce::JSON::toString (c));
                            c.getDynamicObject()->setProperty ("waitLast", true);
                        }

                        auto text = ask (c);
                        auto r = juce::JSON::parse (text);

                        if (! (bool) r.getProperty ("ok", false) || r.hasProperty ("jobs") || r.getProperty ("status", {}).toString() != "running"
                            || last)
                            return HttpReply { "application/json", text.toStdString() };

                        if (c.hasProperty ("cancel"))
                        {
                            c = juce::JSON::parse (juce::JSON::toString (c));
                            c.getDynamicObject()->removeProperty ("cancel");
                        }

                        std::this_thread::sleep_for (std::chrono::milliseconds (100));
                    }
                };
            }

            // JSON on the message thread: results can share objects of the
            // context (action params) that the next command changes
            auto promise = std::make_shared<std::promise<std::string>>();
            auto future = std::make_shared<std::future<std::string>> (promise->get_future());

            juce::MessageManager::callAsync ([&ctx, promise, op, cmd]
                                             { promise->set_value (jsonText (executeOp (ctx, op, cmd)).toStdString()); });

            return [future, op, quiet]
            {
                if (future->wait_for (std::chrono::seconds (600)) != std::future_status::ready)
                    return HttpReply { "application/json", jsonText (resultObj (false, { { "error", "timeout" } })).toStdString() };

                if (! quiet)
                    std::cerr << "[server] future ready for " << op << "\n";

                return HttpReply { "application/json", future->get() };
            };
        }

        return [=] { return serveFile (method, path, body); };
    };

    if (! server.start (port))
    {
        std::cerr << "cannot listen on port " << port << "\n";
        return 1;
    }

    // Token per session, for scripts and MCP in <config>/api-token-<port>;
    // written only after listening (a second start on a busy port
    // does not overwrite the file of the running instance), before the first
    // accepted request (server.run)
    const auto tokenFile = configDir.getChildFile ("api-token-" + juce::String (port));
    server.token = sessionToken();
    server.tokenFile = tokenFile.getFullPathName();

    if (server.token.empty() || ! writeTokenFile (tokenFile, server.token))
    {
        std::cerr << "cannot write the API token " << tokenFile.getFullPathName() << "\n";
        return 1;
    }

    std::thread serverThread ([&] { server.run(); });

    std::cout << "unidaw listening on 127.0.0.1:" << port << ", log: "
              << ctx.logFile.getFullPathName() << ", token: " << tokenFile.getFullPathName() << "\n" << std::flush;

    std::cerr << "[main] entering runDispatchLoop\n";
    juce::MessageManager::getInstance()->runDispatchLoop();
    std::cerr << "[main] runDispatchLoop returned\n";

    oscShutdown();   // no OSC command after the dispatch loop

    // Save pending mutations (signal stop; quit has already flushed)
    flushAutosave (ctx);
    clearMeters (ctx);
    audioShutdown (ctx);   // release PipeWire settings (force-rate/-quantum)

    server.stop();
    serverThread.join();
    tokenFile.deleteFile();   // the token is valid for this session only

    ctx.edit.reset();

    return 0;
}
