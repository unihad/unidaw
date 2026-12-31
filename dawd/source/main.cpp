#include "HttpServer.h"
#include "Dawd.h"
#include "OpRegistry.h"
#include "Interface.h"
#include "PluginWindows.h"
#include "PluginSandbox.h"
#include "Osc.h"
#include "Link.h"
#include "Push2.h"
#include "MidiLearn.h"
#include "ExternalMidi.h"
#include "RecordedExpression.h"
#include "Mackie.h"
#include "Resources.h"
#include "DawdAbout.h"   // generated (CMakeLists.txt): version

#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <execinfo.h>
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

    // An end with a code other than 0 names itself in stderr with the calls
    // that led to it: an exit (1) deep in a library ended a test instance
    // without a line in unidaw.err (2026-12-11). _exit and signals bypass it.
    extern "C" void onExitStatus (int status, void*)
    {
        if (status == 0)
            return;

        std::fprintf (stderr, "[main] exit with code %d, called from:\n", status);
        void* frames[48];
        backtrace_symbols_fd (frames, backtrace (frames, 48), 2);
    }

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

    // --help; a new option in main() gets its line here
    const char* const helpText =
        "unidaw " UNIDAW_VERSION " - DAW daemon with an HTTP API and a browser UI\n"
        "\n"
        "Usage: unidaw [options]\n"
        "\n"
        "  --port <n>          port on 127.0.0.1 (default 7400)\n"
        "  --config <folder>   user settings (default ~/.config/unidaw)\n"
        "  --session <file>    remember the open project in this file and open it again at the start\n"
        "  --log <file>        event log (default events.jsonl in the working folder)\n"
        "  --ui <file>         page of the browser UI (default: the one next to the binary)\n"
        "  --recipes <folder>  checked recipes (default: the ones next to the binary)\n"
        "  --no-audio          open no audio or MIDI device, only offline render and analysis\n"
        "  --interface-sim     simulate the audio interface, no real MIDI ports (tests)\n"
        "  --window-sim        simulate plugin windows (tests)\n"
        "  -h, --help          show this text and quit\n"
        "  --version           show the version and quit\n"
        "\n"
        "The UI is on http://127.0.0.1:<port>/ui once unidaw runs. unidaw-start starts\n"
        "unidaw in the background and opens the UI in the browser.\n";
}

// A file for <audio>/<video>: a Range header gets 206 with at most 8 MB per
// answer (the browser asks for the rest), one behind the end 416. Without
// ranges Chromium cannot seek and starts at 0 again. Without the header the
// whole file comes; alwaysPartial cuts a large one then too.
static HttpReply serveFileRange (const juce::File& f, const std::string& contentType,
                                 const std::string& headers, bool alwaysPartial)
{
    const auto size = f.getSize();
    const juce::int64 maxChunk = 8 * 1024 * 1024;
    juce::int64 from = 0, to = size - 1;
    bool partial = false;

    if (auto range = HttpServer::header (headers, "range"); range && range->rfind ("bytes=", 0) == 0)
    {
        auto spec = juce::String (range->substr (6)).upToFirstOccurrenceOf (",", false, false).trim();
        auto a = spec.upToFirstOccurrenceOf ("-", false, false).trim();
        auto b = spec.fromFirstOccurrenceOf ("-", false, false).trim();
        partial = true;

        if (a.isEmpty())   // suffix: the last b bytes
            from = juce::jmax ((juce::int64) 0, size - b.getLargeIntValue());
        else
        {
            from = a.getLargeIntValue();

            if (b.isNotEmpty())
                to = juce::jmin (size - 1, b.getLargeIntValue());
        }

        if (from >= size || from > to)
            return { contentType, {}, 416, "Content-Range: bytes */" + std::to_string (size) + "\r\n" };
    }

    if ((partial || alwaysPartial) && to - from + 1 > maxChunk)
    {
        to = from + maxChunk - 1;
        partial = true;
    }

    std::string data ((size_t) juce::jmax ((juce::int64) 0, to - from + 1), '\0');
    juce::FileInputStream in (f);

    bool ok = in.openedOk() && in.setPosition (from);

    // in pieces: read() counts in int, a whole file can be larger than 2 GB
    for (size_t done = 0; ok && done < data.size();)
    {
        const auto n = (int) juce::jmin (data.size() - done, (size_t) maxChunk);
        ok = in.read (data.data() + done, n) == n;
        done += (size_t) n;
    }

    if (! ok)
        return { "application/json", jsonText (resultObj (false, { { "error", "cannot read " + f.getFileName() } })).toStdString() };

    auto extra = std::string ("Accept-Ranges: bytes\r\n");

    if (partial)
        extra += "Content-Range: bytes " + std::to_string (from) + "-" + std::to_string (to) + "/" + std::to_string (size) + "\r\n";

    return { contentType, std::move (data), partial ? 206 : 200, extra };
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

    // Which binary runs: after a rebuild without a restart, /health,
    // /progress and state report binaryReplaced (Resources.h)
    rememberBinary();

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

    // Before anything is opened or written: --help and --version only print,
    // an option unidaw does not know or without its value is an error
    for (int i = 1; i < argc; ++i)
    {
        juce::String a (argv[i]);
        juce::String* text = a == "--log"     ? &logPath
                           : a == "--ui"      ? &uiPath
                           : a == "--session" ? &sessionPath
                           : a == "--config"  ? &configPath
                           : a == "--recipes" ? &recipesPath
                           : nullptr;

        if (text != nullptr || a == "--port")
        {
            if (i + 1 >= argc || juce::String (argv[i + 1]).startsWith ("--"))
            {
                std::cerr << "unidaw: option " << a << " needs a value (unidaw --help)\n";
                return 2;
            }

            juce::String value (argv[++i]);

            if (text != nullptr)
                *text = value;
            else
                port = value.getIntValue();
        }
        else if (a == "--interface-sim")
            interfaceSim = true;
        else if (a == "--window-sim")
            windowSim = true;
        else if (a == "--no-audio")
            noAudio = true;
        else if (a == "--help" || a == "-h")
        {
            std::cout << helpText;
            return 0;
        }
        else if (a == "--version")
        {
            std::cout << "unidaw " UNIDAW_VERSION "\n";
            return 0;
        }
        else
        {
            std::cerr << "unidaw: unknown option " << a << " (unidaw --help)\n";
            return 2;
        }
    }

    const auto configDir = juce::File::getCurrentWorkingDirectory().getChildFile (configPath);
    // Tracktion's audio workers with low realtime priority (dawd/patches/
    // tracktion-linux-worker-priority.patch): below the PipeWire daemon (20),
    // above everything normal, otherwise dropouts under CPU load. Can be overridden from outside.
    setenv ("TRACKTION_RT_PRIORITY", "10", 0);

    // --interface-sim (test suite): also no real MIDI port, only the loopback
    DawdContext ctx ("dawd", ! noAudio, configDir, interfaceSim);
    ctx.logFile = juce::File::getCurrentWorkingDirectory().getChildFile (logPath);
    ctx.configDir = configDir;
    ctx.port = port;
    // Grouping of the plugin sandbox per plugin (pluginHosting)
    setPluginHostingFile (configDir.getChildFile ("plugin-hosting.json"));
    ctx.recipesDir = juce::File::getCurrentWorkingDirectory().getChildFile (recipesPath);
    // guideStart checks the #id targets of an agent's guide against the page
    ctx.uiFile = juce::File::getCurrentWorkingDirectory().getChildFile (uiPath);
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
    linkStartup (ctx);    // Ableton Link from link.json (--config), off by default
    push2Startup (ctx);   // Push 2 controller from push2.json (--config), looks for the device
    externalMidiStartup (ctx); // External MIDI modules: the ports they may play
    recordedExpressionStartup (ctx); // expression per note of MPE and MIDI 2.0 keyboards
    midiLearnStartup (ctx);   // MIDI-Learn: CCs onto parameters, assignments per song
    mackieStartup (ctx);   // Mackie Control: engine profile, ports from Settings.xml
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

    on_exit (onExitStatus, nullptr);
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
    auto serveFile = [&] (const juce::String& method, const juce::String& path, const std::string& body,
                          const std::string& headers) -> HttpReply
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
            return { "application/json", jsonText (resultObj (true, { { "binaryReplaced", binaryReplaced() } })).toStdString() };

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

            return serveFileRange (f, contentType, headers, false);
        }

        // Video of the timeline (ops/Video.cpp): the browser plays it and
        // seeks with byte ranges, the file is never read whole
        if (method == "GET" && path.startsWith ("/video?"))
        {
            auto f = juce::File (juce::URL::removeEscapeChars (
                        path.fromFirstOccurrenceOf ("path=", false, false)));

            if (! juce::File::isAbsolutePath (f.getFullPathName()) || ! f.existsAsFile())
                return { "application/json", jsonText (resultObj (false, { { "error", "not found" } })).toStdString() };

            auto ext = f.getFileExtension().toLowerCase();
            auto contentType = ext == ".webm" ? "video/webm"
                             : ext == ".mp4" || ext == ".m4v" ? "video/mp4"
                             : ext == ".mov" ? "video/quicktime"
                             : ext == ".mkv" ? "video/x-matroska"
                             : ext == ".ogv" ? "video/ogg"
                             : "application/octet-stream";
            return serveFileRange (f, contentType, headers, true);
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
    server.handle = [&] (const juce::String& method, const juce::String& path, const std::string& body,
                         const std::string& headers) -> HttpServer::Reply
    {
        auto pathOnly = path.upToFirstOccurrenceOf ("?", false, false);

        // Load status (LoadStatus.h): without the message thread, answers also while
        // a long command runs; the UI polls it, so no log line
        if (method == "GET" && pathOnly == "/progress")
            return [&ctx]
            {
                // The UI shows the hint "unidaw was rebuilt" from it
                auto s = ctx.load.snapshot();
                s.getDynamicObject()->setProperty ("binaryReplaced", binaryReplaced());
                return HttpReply { "application/json", jsonText (s).toStdString() };
            };

        std::cerr << "[server] request " << method << " " << path << "\n";

        if (method == "POST" && pathOnly == "/command")
        {
            auto cmd = juce::JSON::parse (juce::String::fromUTF8 (body.data(), (int) body.size()));
            auto op = cmd.getProperty ("op", {}).toString();

            // display polls (position, input level): dampen the cerr output,
            // otherwise it spams at ~10 Hz
            const bool quiet = op == "position" || op == "inputLevel" || op == "levels" || op == "liveAnalyzer";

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
                        callWhenSwappedBack (ctx, [&ctx, p, c] { p->set_value (jsonText (executeOp (ctx, "jobStatus", c))); });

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

            // agentSend: a message to the chat agent does not wait behind a long
            // command. Guide (a step may wait for it) and event log follow on
            // the message thread, before any command that arrives after the reply
            if (op == "agentSend" && cmd.isObject() && ! cmd.hasProperty ("project") && ! cmd.hasProperty ("agentChat"))
                return [&ctx, cmd]
                {
                    auto r = agentSendDirect (ctx, cmd);
                    auto text = jsonText (r).toStdString();
                    juce::MessageManager::callAsync ([&ctx, cmd, r] { afterAgentSend (ctx, cmd, r); });
                    return HttpReply { "application/json", std::move (text) };
                };

            // JSON on the message thread: results can share objects of the
            // context (action params) that the next command changes
            auto promise = std::make_shared<std::promise<std::string>>();
            auto future = std::make_shared<std::future<std::string>> (promise->get_future());

            auto post = [&ctx, promise, op, cmd]
            {
                runCommandWhenFree (ctx, op, cmd, [&ctx, promise, op, cmd]
                                    { promise->set_value (jsonText (executeOp (ctx, op, cmd)).toStdString()); });
            };

            // listPlugins: the plugin scan first, here on the thread of the
            // connection — the message thread stays free for other commands
            const bool prescan = op == "listPlugins";

            if (! prescan)
                post();

            return [&ctx, future, op, quiet, prescan, post]
            {
                if (prescan)
                {
                    prescanPlugins (ctx);
                    post();
                }

                if (future->wait_for (std::chrono::seconds (600)) != std::future_status::ready)
                    return HttpReply { "application/json", jsonText (resultObj (false, { { "error", "timeout" } })).toStdString() };

                if (! quiet)
                    std::cerr << "[server] future ready for " << op << "\n";

                return HttpReply { "application/json", future->get() };
            };
        }

        return [=] { return serveFile (method, path, body, headers); };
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

    // Plugin catalogue in the background right after the start: the scan
    // child runs off the message thread (prescanPlugins), the first
    // listPlugins (instrument and effect lists of the Flow UI, agents) then
    // comes from the cache. A listPlugins during the scan waits for it, no
    // second scan. The same without sandbox: the scan runs in the child.
    // UNIDAW_PLUGIN_PRESCAN=0 turns it off (the suite, except its test).
    if (juce::SystemStats::getEnvironmentVariable ("UNIDAW_PLUGIN_PRESCAN", {}) != "0")
        std::thread ([&ctx]
        {
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            std::cerr << "[plugins] scan after the start\n";
            prescanPlugins (ctx);
            std::cerr << "[plugins] scan after the start done in "
                      << juce::String ((juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0, 1) << " s\n";
        }).detach();

    std::cout << "unidaw listening on 127.0.0.1:" << port << ", log: "
              << ctx.logFile.getFullPathName() << ", token: " << tokenFile.getFullPathName() << "\n" << std::flush;

    std::cerr << "[main] entering runDispatchLoop\n";
    juce::MessageManager::getInstance()->runDispatchLoop();
    std::cerr << "[main] runDispatchLoop returned\n";

    linkShutdown();  // leave the Link session
    oscShutdown();   // no OSC command after the dispatch loop
    push2Shutdown(); // no Push 2 command after the dispatch loop
    midiLearnShutdown(); // no MIDI-Learn command after the dispatch loop
    mackieShutdown (ctx); // no Mackie command after the dispatch loop

    // Save pending mutations (signal stop; quit has already flushed)
    flushAutosave (ctx);
    clearMeters (ctx);
    audioShutdown (ctx);   // release PipeWire settings (force-rate/-quantum)

    server.stop();
    serverThread.join();
    tokenFile.deleteFile();   // the token is valid for this session only

    ctx.edit.reset();
    recordedExpressionShutdown();
    externalMidiShutdown();   // note-offs to the devices, ports closed

    return 0;
}
