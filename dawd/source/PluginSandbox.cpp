#include "PluginSandbox.h"
#include "PluginSandboxShared.h"

#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <mutex>
#include <poll.h>
#include <set>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>

extern char** environ;

// Proxy in dawd (phase 1–4, LV2 since phase 4). The host process is in
// PluginHost.cpp, the memory layout in PluginSandboxShared.h.
//
// Phase 3: one host process can hold several instances (grouping,
// default "per plugin"); if it dies or hangs, each proxy reloads
// its plugin with the last state in a new host — unless the plugin
// crashed too often (block list), then it stays silent until reloadPlugin.
namespace dawd
{
    using namespace sandbox;

    namespace
    {
        // Deadlines. Loading may take time (large instruments). Heavy control calls
        // (state, prepare, window) must get through: after 10 s the host counts
        // as hung and is terminated. Light ones (texts, names, editor query)
        // give up after 2 s and return a fallback; the host may deliver the answer
        // later, if it hangs 10 s, the watchdog terminates it. A render
        // waits long, real time at most one block (at least 5 ms, for
        // very short blocks); a block from the message thread without a render
        // (passPendingValuesToPlugin) like a heavy call. If a
        // real-time block stays 5 s in the host, the watchdog terminates it.
        constexpr int loadTimeoutMs = 60000;
        constexpr int heavyTimeoutMs = 10000;
        constexpr int lightTimeoutMs = 2000;
        constexpr int quitTimeoutMs = 2000;
        constexpr int64_t pendingKillNs = 10LL * 1000000000LL;
        constexpr int64_t rtStuckNs = 5LL * 1000000000LL;
        constexpr int64_t renderDeadlineNs = 30LL * 1000000000LL;
        constexpr int64_t minLiveDeadlineNs = 5LL * 1000000LL;

        // Block list: if a plugin crashes this often within this time, dawd no
        // longer reloads it by itself (until reloadPlugin)
        constexpr int crashLimit = 2;
        constexpr int64_t crashWindowNs = 60LL * 1000000000LL;

        enum class Wait { light, heavy, load, quit };

        int timeoutMs (Wait w)
        {
            switch (w)
            {
                case Wait::light: return lightTimeoutMs;
                case Wait::heavy: return heavyTimeoutMs;
                case Wait::load:  return loadTimeoutMs;
                case Wait::quit:  return quitTimeoutMs;
            }

            return heavyTimeoutMs;
        }

        // One host process (dawd --plugin-host). Belongs to all instances in it
        // (shared_ptr); the last channel closes the socket, then it ends.
        struct HostProcess
        {
            pid_t pid = -1;
            int pidfd = -1;
            int sock = -1;                          // memfd per instance via SCM_RIGHTS
            juce::String identity, group;           // plugin, "plugin" | "single"
            std::atomic<bool> dead { false };
            std::atomic<bool> crashNoted { false }; // crash counted once per process
            std::mutex endLock;
            bool reaped = false;
            juce::String killReason, endText;

            ~HostProcess()
            {
                if (sock >= 0)
                    ::close (sock);   // the host ends as soon as it sees this

                if (pid > 0 && ! reaped)
                {
                    // wait at most 2 s for the end, then hard
                    for (int i = 0; i < 200 && ! exited (0); ++i)
                        ::usleep (10000);

                    if (! exited (0))
                        ::kill (pid, SIGKILL);

                    ::waitpid (pid, nullptr, 0);
                    reaped = true;
                }

                if (pidfd >= 0)
                    ::close (pidfd);
            }

            // Process ended? (pidfd becomes readable; the zombie stays until waitpid)
            bool exited (int ms) const
            {
                if (pidfd < 0)
                    return true;

                pollfd p { pidfd, POLLIN, 0 };
                return ::poll (&p, 1, ms) > 0;
            }

            void markDead (const juce::String& why)
            {
                if (! dead.exchange (true))
                    std::cerr << "[sandbox] plugin host " << pid << " failed: " << why << "\n";
            }

            // Hangs (missed deadline): terminate instead of talking on
            void kill (const juce::String& why)
            {
                {
                    const std::lock_guard<std::mutex> l (endLock);

                    if (killReason.isEmpty())
                        killReason = why;
                }

                markDead (why);

                if (pid > 0)
                    ::kill (pid, SIGKILL);
            }

            // Terminated by dawd after a missed deadline?
            bool wasKilled()
            {
                const std::lock_guard<std::mutex> l (endLock);
                return killReason.isNotEmpty();
            }

            // Why the host is gone (reaps the zombie as soon as it has ended)
            juce::String reap()
            {
                const std::lock_guard<std::mutex> l (endLock);

                if (! reaped && pid > 0)
                {
                    int status = 0;

                    if (::waitpid (pid, &status, WNOHANG) == pid)
                    {
                        reaped = true;

                        if (WIFSIGNALED (status))
                            endText = "crashed: signal " + juce::String (WTERMSIG (status))
                                    + " (" + juce::String (::strsignal (WTERMSIG (status))) + ")";
                        else
                            endText = "exited with code " + juce::String (WEXITSTATUS (status));
                    }
                }

                if (killReason.isNotEmpty())
                    return killReason;

                return endText.isNotEmpty() ? endText : juce::String ("stopped");
            }

            bool launch (juce::String& error)
            {
                int sv[2];

                if (::socketpair (AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) != 0)
                {
                    error = "plugin sandbox: no socket (" + juce::String (std::strerror (errno)) + ")";
                    return false;
                }

                sock = sv[0];

                // Host = this binary; the socket as fd 3, all other fds
                // (HTTP socket, files) stay closed
                auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName().toStdString();
                auto parent = std::to_string (::getpid());
                std::vector<char*> argv { exe.data(), const_cast<char*> ("--plugin-host"), const_cast<char*> ("3"),
                                          const_cast<char*> ("--parent"), parent.data(), nullptr };

                posix_spawn_file_actions_t fa;
                posix_spawn_file_actions_init (&fa);
                posix_spawn_file_actions_adddup2 (&fa, sv[1], 3);
                posix_spawn_file_actions_addclosefrom_np (&fa, 4);
                auto rc = ::posix_spawn (&pid, exe.c_str(), &fa, nullptr, argv.data(), environ);
                posix_spawn_file_actions_destroy (&fa);
                ::close (sv[1]);

                if (rc != 0)
                {
                    pid = -1;
                    dead = true;
                    error = "plugin sandbox: cannot start host (" + juce::String (std::strerror (rc)) + ")";
                    return false;
                }

                pidfd = (int) ::syscall (SYS_pidfd_open, pid, 0);
                return true;
            }

            bool sendFd (int fd)
            {
                char byte = 'a';
                iovec io { &byte, 1 };
                alignas (cmsghdr) char ctrl[CMSG_SPACE (sizeof (int))] {};
                msghdr msg {};
                msg.msg_iov = &io;
                msg.msg_iovlen = 1;
                msg.msg_control = ctrl;
                msg.msg_controllen = sizeof (ctrl);
                auto* c = CMSG_FIRSTHDR (&msg);
                c->cmsg_level = SOL_SOCKET;
                c->cmsg_type = SCM_RIGHTS;
                c->cmsg_len = CMSG_LEN (sizeof (int));
                std::memcpy (CMSG_DATA (c), &fd, sizeof (int));
                return ::sendmsg (sock, &msg, MSG_NOSIGNAL) == 1;
            }
        };

        // One instance in the host: its memory (RT channel, control channel, return path)
        struct Channel
        {
            std::shared_ptr<HostProcess> host;
            int fd = -1;
            Shm* shm = nullptr;
            std::mutex controlLock;
            std::atomic<uint32_t> ctlSeq { 0 };
            std::atomic<int64_t> sentNs { 0 };      // control request open since (0 = none)
            std::atomic<bool> inCall { false };      // someone is currently waiting with a deadline themselves
            std::atomic<uint32_t> rtSeq { 0 };       // only the audio thread writes (under the engine's processMutex)
            std::atomic<int64_t> rtSentNs { 0 };     // block sent at (watchdog)
            std::atomic<bool> rtSentNonRealtime { false };
            bool lost = false;                       // message thread: failure booked

            ~Channel()
            {
                if (shm != nullptr && ! dead())
                {
                    // only this instance; the process ends with the last channel
                    juce::var reply;
                    juce::String err;
                    call (Op::quit, {}, nullptr, 0, reply, nullptr, Wait::quit, err);
                }

                if (shm != nullptr)
                    ::munmap (shm, shmSize);

                if (fd >= 0)
                    ::close (fd);
            }

            bool dead() const   { return host == nullptr || host->dead.load(); }

            bool open (std::shared_ptr<HostProcess> h, juce::String& error)
            {
                host = std::move (h);
                fd = ::memfd_create ("dawd-plugin-sandbox", MFD_CLOEXEC);

                if (fd < 0 || ::ftruncate (fd, (off_t) shmSize) != 0)
                {
                    error = "plugin sandbox: no shared memory (" + juce::String (std::strerror (errno)) + ")";
                    return false;
                }

                auto* mem = ::mmap (nullptr, shmSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);

                if (mem == MAP_FAILED)
                {
                    error = "plugin sandbox: mmap failed (" + juce::String (std::strerror (errno)) + ")";
                    return false;
                }

                shm = new (mem) Shm();
                shm->magic = shmMagic;
                shm->version = shmVersion;

                if (! host->sendFd (fd))
                {
                    if (host->exited (0))
                        host->markDead ("exited");

                    error = "plugin sandbox: host does not take the instance (" + juce::String (std::strerror (errno)) + ")";
                    return false;
                }

                // host reports as soon as it has the memory
                auto deadline = nowNs() + 10LL * 1000000000LL;

                while (shm->hostReady.load (std::memory_order_acquire) == 0)
                {
                    if (host->exited (0))
                    {
                        host->markDead ("exited during start");
                        error = "plugin sandbox: host exited during start";
                        return false;
                    }

                    if (nowNs() > deadline)
                    {
                        host->kill ("not responding: no start within 10 s");
                        error = "plugin sandbox: host did not start within 10 s";
                        return false;
                    }

                    futexWait (shm->hostReady, 0, 50LL * 1000000LL);
                }

                return true;
            }

            // Control call, synchronous, from any thread (not the audio thread)
            bool call (Op op, const juce::var& args, const void* blob, size_t blobBytes,
                       juce::var& reply, juce::MemoryBlock* blobOut, Wait w, juce::String& error)
            {
                std::lock_guard<std::mutex> l (controlLock);

                if (dead())
                {
                    error = "plugin host is not running";
                    return false;
                }

                struct InCall
                {
                    explicit InCall (std::atomic<bool>& f) : flag (f)   { flag = true; }
                    ~InCall()                                         { flag = false; }
                    std::atomic<bool>& flag;
                } waiting (inCall);
                const auto deadline = nowNs() + (int64_t) timeoutMs (w) * 1000000LL;

                // A light request before this ran into the deadline and is still open:
                // light ones give up at once, the others wait for it
                if (shm->ctlDone.v.load (std::memory_order_acquire) != ctlSeq.load())
                {
                    if (w == Wait::light || w == Wait::quit)
                    {
                        error = "plugin host is busy";
                        return false;
                    }

                    // the host had at most 10 s since this request (like the watchdog)
                    const auto since = sentNs.load();
                    const auto catchUp = since != 0 ? std::min<int64_t> (deadline, since + pendingKillNs) : deadline;

                    if (! waitDone (ctlSeq.load(), catchUp, w, error))
                        return false;
                }

                shm->ctl.op = op;

                if (! writeControl (shm, args, blob, blobBytes))
                {
                    error = "plugin sandbox: data too large (" + juce::String ((juce::int64) blobBytes) + " bytes)";
                    return false;
                }

                const auto seq = ctlSeq.load() + 1;
                ctlSeq = seq;
                sentNs = nowNs();
                shm->ctlRequest.v.store (seq, std::memory_order_release);
                futexWake (shm->ctlRequest.v);

                if (! waitDone (seq, deadline, w, error))
                    return false;

                sentNs = 0;
                reply = readControl (shm, blobOut);

                if (shm->ctl.ok == 0)
                {
                    error = reply.getProperty ("error", "plugin host error").toString();
                    return false;
                }

                return true;
            }

            bool waitDone (uint32_t seq, int64_t deadline, Wait w, juce::String& error)
            {
                // wait in slices: a dead host is noticed at once
                while (! waitUntilEquals (shm->ctlDone.v, seq, std::min<int64_t> (deadline, nowNs() + 100LL * 1000000LL)))
                {
                    if (host->exited (0))
                    {
                        host->markDead ("exited");
                        error = "plugin host exited";
                        return false;
                    }

                    if (nowNs() >= deadline)
                    {
                        if (w == Wait::light || w == Wait::quit)
                        {
                            // host may deliver later; the watchdog terminates it after 10 s
                            error = "plugin host did not answer within " + juce::String (timeoutMs (w) / 1000) + " s";
                            return false;
                        }

                        host->kill ("not responding: no answer within " + juce::String (timeoutMs (w) / 1000) + " s");
                        error = "plugin host did not answer";
                        return false;
                    }
                }

                return true;
            }
        };

        //==============================================================================
        // Process-wide: groups (one host per plugin), crashes per plugin,
        // block list, grouping setting, status counters for the UI
        struct Registry
        {
            std::mutex lock;
            std::map<juce::String, std::weak_ptr<HostProcess>> groups;
            std::map<juce::String, std::vector<int64_t>> crashes;
            std::set<juce::String> blocked;
            std::map<juce::String, juce::String> modes;
            juce::File modesFile;
            std::atomic<uint32_t> statusSeq { 0 };
            std::function<void (juce::AudioPluginInstance&)> lostHandler;
        };

        Registry& registry()
        {
            static Registry r;
            return r;
        }

        void statusChanged()   { registry().statusSeq.fetch_add (1); }

        // Plugin, as the setting and the block list know it
        juce::String hostingIdentity (const juce::PluginDescription& d)
        {
            return d.pluginFormatName + ":" + d.name + ":" + juce::String::toHexString (d.uniqueId);
        }

        juce::String modeFor (const juce::String& identity)
        {
            auto& r = registry();
            const std::lock_guard<std::mutex> l (r.lock);
            auto it = r.modes.find (identity);
            return it != r.modes.end() ? it->second : juce::String ("plugin");
        }

        void noteCrash (const juce::String& identity)
        {
            auto& r = registry();

            {
                const std::lock_guard<std::mutex> l (r.lock);
                auto& times = r.crashes[identity];
                const auto now = nowNs();
                times.erase (std::remove_if (times.begin(), times.end(), [now] (int64_t t) { return now - t > crashWindowNs; }),
                             times.end());
                times.push_back (now);

                if ((int) times.size() >= crashLimit && r.blocked.insert (identity).second)
                    std::cerr << "[sandbox] " << identity << " crashed " << (int) times.size()
                              << " times within 60 s: not reloaded until reloadPlugin\n";
            }

            statusChanged();
        }

        bool isBlocked (const juce::String& identity)
        {
            auto& r = registry();
            const std::lock_guard<std::mutex> l (r.lock);
            return r.blocked.count (identity) > 0;
        }

        void unblock (const juce::String& identity)
        {
            auto& r = registry();

            {
                const std::lock_guard<std::mutex> l (r.lock);
                r.blocked.erase (identity);
                r.crashes.erase (identity);
            }

            statusChanged();
        }

        // Host for a new instance: "plugin" = the running host of this
        // plugin (otherwise a new one), "single" = always its own
        std::shared_ptr<HostProcess> acquireHost (const juce::String& identity, const juce::String& group, juce::String& error)
        {
            auto& r = registry();
            const std::lock_guard<std::mutex> l (r.lock);

            if (group == "plugin")
                if (auto h = r.groups[identity].lock(); h != nullptr && ! h->dead && ! h->exited (0))
                    return h;

            auto h = std::make_shared<HostProcess>();
            h->identity = identity;
            h->group = group;

            if (! h->launch (error))
                return {};

            if (group == "plugin")
                r.groups[identity] = h;

            return h;
        }

        juce::var loadArgs (const juce::PluginDescription& desc, double rate, int block)
        {
            auto args = new juce::DynamicObject();

            if (auto xml = desc.createXml())
                args->setProperty ("desc", xml->toString (juce::XmlElement::TextFormat().singleLine().withoutHeader()));

            args->setProperty ("rate", rate);
            args->setProperty ("block", block);
            return juce::var (args);
        }

        juce::AudioChannelSet channelSetFrom (const juce::var& types)
        {
            juce::Array<juce::AudioChannelSet::ChannelType> t;

            if (auto* a = types.getArray())
                for (auto& v : *a)
                    t.add ((juce::AudioChannelSet::ChannelType) (int) v);

            return juce::AudioChannelSet::channelSetWithChannels (t);
        }
    }

    //==============================================================================
    // Proxy: for the engine an AudioPluginInstance like any other
    class RemotePluginInstance : public juce::AudioPluginInstance,
                                 private juce::Timer
    {
    public:
        struct RemoteParameter : public HostedParameter
        {
            RemoteParameter (RemotePluginInstance& o, int i, const juce::var& p)
                : owner (o), index (i),
                  id (p.getProperty ("id", juce::String (i)).toString()),
                  defaultValue ((float) p.getProperty ("default", 0.0)),
                  steps ((int) p.getProperty ("steps", AudioProcessor::getDefaultNumParameterSteps())),
                  discrete ((bool) p.getProperty ("discrete", false)),
                  boolean ((bool) p.getProperty ("boolean", false)),
                  automatable ((bool) p.getProperty ("automatable", true)),
                  meta ((bool) p.getProperty ("meta", false)),
                  inverted ((bool) p.getProperty ("inverted", false)),
                  value ((float) p.getProperty ("value", 0.0)),
                  name (p.getProperty ("name", {}).toString()),
                  label (p.getProperty ("label", {}).toString())
            {
            }

            float getValue() const override             { return value.load(); }

            // From any thread: value into the memory, the host takes it before
            // the next block or control call
            void setValue (float v) override
            {
                value = v;
                owner.pushParameter (index, v);
            }

            float getDefaultValue() const override      { return defaultValue; }
            juce::String getName (int maxLen) const override
            {
                const juce::SpinLock::ScopedLockType l (textLock);
                return name.substring (0, maxLen);
            }

            juce::String getLabel() const override
            {
                const juce::SpinLock::ScopedLockType l (textLock);
                return label;
            }

            // New name/unit from the host (dynamic plugins, e.g. Surge XT
            // Effects after the first block); true = changed
            bool setInfo (const juce::String& n, const juce::String& l)
            {
                const juce::SpinLock::ScopedLockType sl (textLock);

                if (n == name && l == label)
                    return false;

                name = n;
                label = l;
                return true;
            }
            int getNumSteps() const override            { return steps; }
            bool isDiscrete() const override            { return discrete; }
            bool isBoolean() const override             { return boolean; }
            bool isAutomatable() const override         { return automatable; }
            bool isMetaParameter() const override       { return meta; }
            bool isOrientationInverted() const override { return inverted; }
            juce::String getParameterID() const override { return id; }

            juce::String getText (float v, int maxLen) const override
            {
                return owner.parameterText (index, v).substring (0, maxLen);
            }

            float getValueForText (const juce::String& text) const override
            {
                return owner.parameterValueForText (index, text);
            }

            // Value from the host (after setState/program, from editor or plugin):
            // without the way back into the memory
            void updateFromHost (float v)
            {
                if (value.exchange (v) != v)
                    sendValueChangedMessageToListeners (v);
            }

            RemotePluginInstance& owner;
            const int index;
            const juce::String id;
            const float defaultValue;
            const int steps;
            const bool discrete, boolean, automatable, meta, inverted;
            std::atomic<float> value;

        private:
            juce::SpinLock textLock;
            juce::String name, label;
        };

        RemotePluginInstance (std::unique_ptr<Channel> c, const juce::var& info,
                              const juce::PluginDescription& req, const juce::String& ident)
            : AudioPluginInstance (busesFrom (info)), requested (req), identity (ident)
        {
            if (auto xml = juce::parseXML (info.getProperty ("desc", {}).toString()))
                description.loadFromXml (*xml);

            name = info.getProperty ("name", description.name).toString();
            tailSeconds = (double) info.getProperty ("tail", 0.0);
            midiIn = (bool) info.getProperty ("acceptsMidi", false);
            midiOut = (bool) info.getProperty ("producesMidi", false);
            midiEffect = (bool) info.getProperty ("isMidiEffect", false);
            setLatencySamples ((int) info.getProperty ("latency", 0));
            readPrograms (info);

            if (auto* ps = info.getProperty ("params", {}).getArray())
                for (int i = 0; i < ps->size(); ++i)
                    addHostedParameter (std::make_unique<RemoteParameter> (*this, i, (*ps)[i]));

            c->shm->rt.latency = getLatencySamples();
            live.store (c.get());
            channels.push_back (std::move (c));

            const auto n = (size_t) juce::jmin (getParameters().size(), maxParams);
            seenOut.resize (n);
            dirty = std::vector<std::atomic<bool>> (n);

            // Fetch the host's messages and check for crash/hang, also
            // when no op comes (syncFromHost, checkHost)
            startTimer (50);
        }

        ~RemotePluginInstance() override
        {
            stopTimer();
            live.store (nullptr);
            channels.clear();   // op quit per channel; the last channel of a host ends it
        }

        // Buses as in the host (after its enableAllBuses)
        static BusesProperties busesFrom (const juce::var& info)
        {
            BusesProperties props;

            for (auto isInput : { true, false })
                if (auto* a = info.getProperty (isInput ? "inputs" : "outputs", {}).getArray())
                    for (auto& b : *a)
                        props.addBus (isInput, b.getProperty ("name", {}).toString(),
                                      channelSetFrom (b.getProperty ("types", {})),
                                      (bool) b.getProperty ("enabled", true));

            return props;
        }

        //==============================================================================
        const juce::String getName() const override             { return name; }
        void fillInPluginDescription (juce::PluginDescription& d) const override { d = description; }
        double getTailLengthSeconds() const override             { return tailSeconds; }
        bool acceptsMidi() const override                        { return midiIn; }
        bool producesMidi() const override                       { return midiOut; }
        bool isMidiEffect() const override                       { return midiEffect; }

        // The editor runs in the host process in its own window
        // (openWindow); in dawd there is none. Only on request to the host
        // (PluginWindows asks after checking for a display): for this JUCE
        // creates a view for VST3, LSP ends the process without a display
        bool hasEditor() const override
        {
            if (! editorKnown)
            {
                juce::var reply;
                juce::String err;

                if (! ch()->call (Op::hasEditor, {}, nullptr, 0, reply, nullptr, Wait::light, err))
                    return false;

                editor = (bool) reply.getProperty ("hasEditor", false);
                editorKnown = true;
            }

            return editor;
        }

        juce::AudioProcessorEditor* createEditor() override      { return nullptr; }

        // Bus layout (e.g. sidechain bus on/off): the host checks and
        // takes it; the engine releases the plugin before and prepares it
        // again afterwards (ExternalPlugin::setBusesLayout)
        bool isBusesLayoutSupported (const BusesLayout& l) const override
        {
            if (l == getBusesLayout())
                return true;

            juce::var reply;
            juce::String err;

            if (! ch()->call (Op::setLayout, layoutArgs (l, false), nullptr, 0, reply, nullptr, Wait::light, err))
            {
                std::cerr << "[sandbox] layout " << name << ": " << err << "\n";
                return false;
            }

            return (bool) reply.getProperty ("supported", false);
        }

        void processorLayoutsChanged() override
        {
            juce::var reply;
            juce::String err;

            if (! ch()->call (Op::setLayout, layoutArgs (getBusesLayout(), true), nullptr, 0, reply, nullptr, Wait::heavy, err)
                || ! (bool) reply.getProperty ("supported", false))
                std::cerr << "[sandbox] layout " << name << " not applied in the plugin host: " << err << "\n";
        }

        //==============================================================================
        void prepareToPlay (double rate, int block) override
        {
            setRateAndBufferSizeDetails (rate, block);
            midiScratch.ensureSize (16384);
            prepared = true;

            juce::var reply;
            juce::String err;

            if (ch()->call (Op::prepare, prepareArgs(), nullptr, 0, reply, nullptr, Wait::heavy, err))
                updateLatency ((int) reply.getProperty ("latency", getLatencySamples()));
            else
                std::cerr << "[sandbox] prepareToPlay " << name << ": " << err << "\n";
        }

        void releaseResources() override
        {
            prepared = false;
            juce::var reply;
            juce::String err;
            ch()->call (Op::release, {}, nullptr, 0, reply, nullptr, Wait::heavy, err);
        }

        // in the next block, in order with the audio (the engine also calls
        // reset from the audio thread)
        void reset() override                                     { pendingReset = true; }

        void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer& m) override  { process (b, m, false); }
        void processBlockBypassed (juce::AudioBuffer<float>& b, juce::MidiBuffer& m) override { process (b, m, true); }
        using AudioPluginInstance::processBlock;
        using AudioPluginInstance::processBlockBypassed;

        //==============================================================================
        int getNumPrograms() override                             { return programNames.size(); }
        int getCurrentProgram() override                          { return currentProgram; }
        const juce::String getProgramName (int i) override        { return programNames[i]; }
        void changeProgramName (int index, const juce::String& newName) override
        {
            auto args = new juce::DynamicObject();
            args->setProperty ("index", index);
            args->setProperty ("name", newName);
            juce::var reply;
            juce::String err;

            if (ch()->call (Op::setProgramName, juce::var (args), nullptr, 0, reply, nullptr, Wait::light, err))
                readProgramNames (reply);
            else
                std::cerr << "[sandbox] changeProgramName " << name << ": " << err << "\n";
        }

        void setCurrentProgram (int index) override
        {
            auto args = new juce::DynamicObject();
            args->setProperty ("index", index);
            juce::var reply;
            juce::String err;

            if (ch()->call (Op::setProgram, juce::var (args), nullptr, 0, reply, nullptr, Wait::heavy, err))
                applyHostValues (reply);
            else
                std::cerr << "[sandbox] setCurrentProgram " << name << ": " << err << "\n";
        }

        // State over the control channel; the last known one stays in the
        // proxy — if the host is gone, it returns that one instead of nothing
        // (otherwise saving would delete the state in the edit), and a new
        // host starts with it (phase 3)
        void getStateInformation (juce::MemoryBlock& mb) override
        {
            juce::var reply;
            juce::String err;
            juce::MemoryBlock blob;

            if (ch()->call (Op::getState, {}, nullptr, 0, reply, &blob, Wait::heavy, err))
            {
                const std::lock_guard<std::mutex> l (stateLock);
                lastState = blob;
            }
            else
            {
                std::cerr << "[sandbox] getState " << name << ": " << err << " (last known state used)\n";
            }

            const std::lock_guard<std::mutex> l (stateLock);
            mb = lastState;
        }

        void setStateInformation (const void* data, int size) override
        {
            {
                const std::lock_guard<std::mutex> l (stateLock);
                lastState.replaceAll (data, (size_t) juce::jmax (0, size));
            }

            juce::var reply;
            juce::String err;

            if (ch()->call (Op::setState, {}, data, (size_t) juce::jmax (0, size), reply, nullptr, Wait::heavy, err))
                applyHostValues (reply);
            else
                std::cerr << "[sandbox] setState " << name << ": " << err << "\n";
        }

        //==============================================================================
        void pushParameter (int index, float v)
        {
            if (index >= maxParams)
                return;

            auto* c = ch();

            // Host gone: deliver after the restart
            if (c->dead() && juce::isPositiveAndBelow (index, (int) dirty.size()))
                dirty[(size_t) index] = true;

            c->shm->paramValue[index].store (v, std::memory_order_relaxed);
            c->shm->paramSeq[index].fetch_add (1, std::memory_order_release);
        }

        juce::String parameterText (int index, float v)
        {
            auto args = new juce::DynamicObject();
            args->setProperty ("index", index);
            args->setProperty ("value", v);
            juce::var reply;
            juce::String err;

            if (ch()->call (Op::getText, juce::var (args), nullptr, 0, reply, nullptr, Wait::light, err))
                return reply.getProperty ("text", {}).toString();

            return juce::String (v, 2);
        }

        float parameterValueForText (int index, const juce::String& text)
        {
            auto args = new juce::DynamicObject();
            args->setProperty ("index", index);
            args->setProperty ("text", text);
            juce::var reply;
            juce::String err;

            if (ch()->call (Op::getValueForText, juce::var (args), nullptr, 0, reply, nullptr, Wait::light, err))
                return (float) reply.getProperty ("value", 0.0);

            return text.getFloatValue();
        }

        juce::int64 failureCount() const     { return failures.load(); }

        bool running() const                 { return ! ch()->dead(); }

        // running | restarting | blocked | failed
        juce::String state() const
        {
            if (running())
                return "running";

            if (isBlocked (identity))
                return "blocked";

            return restartError.isNotEmpty() ? "failed" : "restarting";
        }

        // Hint for user and agent (English, like all responses)
        juce::String message() const
        {
            const auto s = state();

            if (s == "blocked")
                return "the plugin host crashed " + juce::String (crashLimit) + " times within "
                       + juce::String (crashWindowNs / 1000000000LL) + " s (last: " + lastReason
                       + "); the plugin stays silent until you reload it (reloadPlugin)";

            if (s == "failed")
                return "the plugin could not be reloaded after its host stopped (" + restartError
                       + "); it stays silent until you reload it (reloadPlugin)";

            if (s == "restarting")
                return "the plugin host stopped (" + lastReason + "); reloading the plugin with its last known state";

            if (crashes > 0)
                return "the plugin host stopped (" + lastReason + ") and the plugin was reloaded with its last known "
                       "state; changes made in its window since then are lost";

            return {};
        }

        juce::var info() const
        {
            auto* c = ch();
            auto o = new juce::DynamicObject();
            o->setProperty ("pid", c->host != nullptr ? (int) c->host->pid : -1);
            o->setProperty ("missedBlocks", (juce::int64) failures.load());
            o->setProperty ("failed", c->dead());
            o->setProperty ("group", c->host != nullptr ? c->host->group : juce::String());
            o->setProperty ("state", state());
            o->setProperty ("crashes", crashes);
            o->setProperty ("restarts", restarts);

            if (auto m = message(); m.isNotEmpty())
                o->setProperty ("message", m);

            return juce::var (o);
        }

        // Message thread: host still there? Does it hang (watchdog)? Gone: book
        // the failure, close the window in dawd, reload — unless blocked
        void checkHost()
        {
            auto* c = ch();

            if (c == nullptr)
                return;

            if (! c->dead())
            {
                if (c->host->exited (0))
                    c->host->markDead ("exited");
                else
                    watchdog (*c);
            }

            if (! c->dead())
                return;

            if (! c->lost)
                hostLost (*c);

            if (restarting || restartError.isNotEmpty() || isBlocked (identity))
                return;

            juce::String err;
            restart (err);
        }

        // reloadPlugin: lift the block for this plugin, reload if
        // the host is not running ("" = running)
        juce::String reload()
        {
            unblock (identity);
            restartError = {};
            auto* c = ch();

            if (! c->dead())
                return {};

            if (! c->lost)
                hostLost (*c);

            juce::String err;
            return restart (err) ? juce::String() : (err.isNotEmpty() ? err : juce::String ("plugin host stopped again"));
        }

        // On the message thread: what the host reported — values from the
        // editor or the plugin itself, gestures, new names/programs. Values
        // go to the listeners as in process (ExternalAutomatableParameter,
        // ProcessorChangedManager): automation, undo and state see them.
        // A value that dawd set and the host has not taken yet
        // wins (the host takes it right away) — like automation in
        // process.
        void syncFromHost()
        {
            auto& s = *ch()->shm;
            const auto ev = s.hostEvents.v.load (std::memory_order_acquire);

            if (ev == seenEvents)
                return;

            seenEvents = ev;

            if (auto i = s.infoSeq.load (std::memory_order_acquire); i != seenInfo)
            {
                seenInfo = i;
                refreshInfo();
            }

            auto& ps = getParameters();

            for (int i = 0; i < (int) seenOut.size(); ++i)
            {
                auto* rp = static_cast<RemoteParameter*> (ps.getUnchecked (i));
                auto& seen = seenOut[(size_t) i];
                const auto b = s.gestureBegin[i].load (std::memory_order_acquire);
                const auto v = s.outSeq[i].load (std::memory_order_acquire);
                const auto e = s.gestureEnd[i].load (std::memory_order_acquire);

                if (b != seen.begin)
                {
                    seen.begin = b;
                    rp->beginChangeGesture();
                }

                if (v != seen.value)
                {
                    seen.value = v;

                    if (! dawdValuePending (i) && ! reportOutdated (i))
                        rp->updateFromHost (s.outValue[i].load (std::memory_order_relaxed));
                }

                if (e != seen.end)
                {
                    seen.end = e;
                    rp->endChangeGesture();
                }
            }
        }

        //==============================================================================
        // Editor window in the host (PluginWindows: RemoteWindow)
        juce::String openWindow (const juce::String& title, juce::Point<int> at)
        {
            auto args = new juce::DynamicObject();
            args->setProperty ("title", title);
            args->setProperty ("x", at.x);
            args->setProperty ("y", at.y);
            juce::var reply;
            juce::String err;
            auto* c = ch();

            // earlier messages do not apply to this window
            windowOuter.reset();
            seenMoves = c->shm->windowMoves.load (std::memory_order_acquire);
            seenCloseRequests = c->shm->windowCloseRequests.load (std::memory_order_acquire);

            if (! c->call (Op::openWindow, juce::var (args), nullptr, 0, reply, nullptr, Wait::heavy, err))
                return err;

            return {};
        }

        void moveWindow (juce::Point<int> at)
        {
            auto args = new juce::DynamicObject();
            args->setProperty ("x", at.x);
            args->setProperty ("y", at.y);
            juce::var reply;
            juce::String err;
            // the old position no longer applies; the host reports the new one
            windowOuter.reset();
            ch()->call (Op::moveWindow, juce::var (args), nullptr, 0, reply, nullptr, Wait::light, err);
        }

        void closeWindow()
        {
            juce::var reply;
            juce::String err;

            if (! ch()->dead())
                ch()->call (Op::closeWindow, {}, nullptr, 0, reply, nullptr, Wait::heavy, err);
        }

        SandboxWindowEvents pollWindow()
        {
            auto& s = *ch()->shm;
            SandboxWindowEvents ev;

            if (auto m = s.windowMoves.load (std::memory_order_acquire); m != seenMoves)
            {
                seenMoves = m;
                windowOuter = juce::Point<int> (s.windowX.load (std::memory_order_relaxed), s.windowY.load (std::memory_order_relaxed));
            }

            if (auto c = s.windowCloseRequests.load (std::memory_order_acquire); c != seenCloseRequests)
            {
                seenCloseRequests = c;
                ev.closeRequested = true;
            }

            ev.outer = windowOuter;
            return ev;
        }

        // VST3: sync the controller in the host with the component, fetch names and
        // values (syncSandboxedController)
        bool syncController()
        {
            return running() && refreshInfo (true);
        }

        // --window-sim: turn controls in the host like the plugin's UI;
        // the message comes over the return path like from a real editor
        juce::String editParameter (int index, float v)
        {
            auto args = new juce::DynamicObject();
            args->setProperty ("index", index);
            args->setProperty ("value", v);
            juce::var reply;
            juce::String err;

            if (! ch()->call (Op::editParam, juce::var (args), nullptr, 0, reply, nullptr, Wait::light, err))
                return err;

            syncFromHost();
            return {};
        }

    private:
        Channel* ch() const   { return live.load (std::memory_order_acquire); }

        void timerCallback() override
        {
            checkHost();
            syncFromHost();
        }

        // Does the host hang? A control answer nobody waits for any more,
        // open 10 s, or a real-time block 5 s in the host: terminate — then
        // the restart takes over
        void watchdog (Channel& c)
        {
            const auto now = nowNs();

            if (! c.inCall)
                if (auto sent = c.sentNs.load(); sent != 0 && now - sent > pendingKillNs
                    && c.shm->ctlDone.v.load (std::memory_order_acquire) != c.ctlSeq.load())
                    c.host->kill ("not responding: no answer for " + juce::String (pendingKillNs / 1000000000LL) + " s");

            if (auto sent = c.rtSentNs.load(); sent != 0 && ! c.rtSentNonRealtime && now - sent > rtStuckNs
                && c.shm->rtDone.v.load (std::memory_order_acquire) != c.rtSeq.load())
                c.host->kill ("not responding: audio block stuck for " + juce::String (rtStuckNs / 1000000000LL) + " s");
        }

        // Host gone (crash, ended, terminated as hung): once per channel
        void hostLost (Channel& c)
        {
            c.lost = true;
            lastReason = c.host->reap();

            if (! c.host->crashNoted.exchange (true))
                noteCrash (identity);

            ++crashes;
            statusChanged();
            std::cerr << "[sandbox] " << name << ": plugin host " << c.host->pid << " lost (" << lastReason << ")\n";

            // close the window in dawd (belonged to the dead host)
            if (auto& h = registry().lostHandler)
                h (*this);
        }

        // New host (or the group's running one), same plugin, last
        // state, same bus layout, prepared as last time. Only when everything
        // is in place does the audio thread take the new channel (live). Message thread.
        bool restart (juce::String& error)
        {
            const juce::ScopedValueSetter<bool> busy (restarting, true);

            // "dawd" (in process) only works via loading anew (open project)
            const auto group = modeFor (identity) == "single" ? juce::String ("single") : juce::String ("plugin");
            auto host = acquireHost (identity, group, error);

            if (host == nullptr)
            {
                restartError = error;
                statusChanged();
                return false;
            }

            auto c = std::make_unique<Channel>();
            juce::var loaded, reply;
            const double rate = getSampleRate() > 0 ? getSampleRate() : 44100.0;
            const int block = getBlockSize() > 0 ? getBlockSize() : 512;

            auto stoppedAgain = [&]
            {
                // The new host died while loading: counts as a crash
                if (host->exited (0))
                    host->markDead ("exited");

                if (! host->dead)
                    return false;

                c->lost = true;
                lastReason = host->reap();

                if (! host->crashNoted.exchange (true))
                    noteCrash (identity);

                ++crashes;
                statusChanged();
                return true;
            };

            if (! c->open (host, error)
                || ! c->call (Op::load, loadArgs (requested, rate, block), nullptr, 0, loaded, nullptr, Wait::load, error))
            {
                if (! stoppedAgain())
                    restartError = error;

                statusChanged();
                std::cerr << "[sandbox] " << name << ": reload failed: " << error << "\n";
                return false;
            }

            if (auto* ps = loaded.getProperty ("params", {}).getArray(); ps == nullptr || ps->size() != getParameters().size())
            {
                restartError = error = "the plugin has a different parameter list now";
                statusChanged();
                return false;
            }

            juce::String err;

            if (! c->call (Op::setLayout, layoutArgs (getBusesLayout(), true), nullptr, 0, reply, nullptr, Wait::heavy, err))
                std::cerr << "[sandbox] " << name << ": layout after reload: " << err << "\n";

            juce::MemoryBlock state;

            {
                const std::lock_guard<std::mutex> l (stateLock);
                state = lastState;
            }

            juce::var stateReply;

            if (state.getSize() > 0
                && ! c->call (Op::setState, {}, state.getData(), state.getSize(), stateReply, nullptr, Wait::heavy, err))
                std::cerr << "[sandbox] " << name << ": state after reload: " << err << "\n";

            if (prepared && ! c->call (Op::prepare, prepareArgs(), nullptr, 0, reply, nullptr, Wait::heavy, err))
                std::cerr << "[sandbox] " << name << ": prepare after reload: " << err << "\n";

            // LV2 reports restored patch parameters only from a block
            // (like ExternalPlugin after restoring,
            // passPendingValuesToPlugin): a short block of silence in the new host before
            // the audio thread takes it. The values from setState would before that be
            // the defaults — refreshInfo below reads the right ones.
            // VST3: Surge XT loads the state only in a block and renames its
            // parameters from the 12th block on (settleParameterNames) — without
            // an audio device the names of the default patch stayed until the
            // next render. 32 short blocks, then refreshInfo syncs the
            // controller and reads names and values.
            const bool lv2 = requested.pluginFormatName == "LV2";
            const bool passed = prepared && passSilence (*c, lv2 ? 1 : 32);

            if (stoppedAgain())
            {
                error = "plugin host stopped again (" + lastReason + ")";
                statusChanged();
                return false;
            }

            // From now on the new host computes; the old channel stays until the end
            // of the proxy (the audio thread may still hold it)
            c->shm->rt.latency = getLatencySamples();
            auto* fresh = c.get();
            channels.push_back (std::move (c));
            live.store (fresh, std::memory_order_release);

            // Return path: the new memory counts from zero
            seenEvents = seenInfo = seenMoves = seenCloseRequests = 0;
            std::fill (seenOut.begin(), seenOut.end(), SeenOut {});
            windowOuter.reset();

            // Values dawd set while the host was gone
            auto& ps = getParameters();

            for (size_t i = 0; i < dirty.size(); ++i)
                if (dirty[i].exchange (false))
                    pushParameter ((int) i, ps.getUnchecked ((int) i)->getValue());

            applyHostValues (passed ? juce::var() : stateReply);
            updateLatency ((int) loaded.getProperty ("latency", getLatencySamples()));
            restartError = {};
            ++restarts;
            statusChanged();
            std::cerr << "[sandbox] " << name << " reloaded in plugin host " << host->pid << "\n";
            refreshInfo (requested.pluginFormatName == "VST3");
            return true;
        }

        // Blocks with 32 samples of silence over a channel the audio thread
        // does not take (yet) — message thread, each waits like a heavy call.
        // Some VST3s drop the values that come with a block of 1 sample.
        bool passSilence (Channel& c, int blocks)
        {
            const int len = juce::jlimit (1, 32, getBlockSize());
            juce::AudioBuffer<float> buffer (juce::jlimit (1, maxChannels, juce::jmax (getTotalNumInputChannels(), getTotalNumOutputChannels())), len);
            juce::MidiBuffer in, out;

            for (int i = 0; i < blocks; ++i)
            {
                buffer.clear();
                out.clear();

                if (! roundTrip (c, buffer, in, out, 0, len, {}, false, false, true))
                    return false;
            }

            return true;
        }

        juce::var prepareArgs() const
        {
            auto args = new juce::DynamicObject();
            args->setProperty ("rate", getSampleRate());
            args->setProperty ("block", getBlockSize());
            args->setProperty ("nonRealtime", isNonRealtime());
            return juce::var (args);
        }

        // Has dawd given this parameter a value that the host has not
        // taken yet?
        bool dawdValuePending (int i) const
        {
            auto& s = *ch()->shm;
            return i < maxParams && s.paramSeq[i].load (std::memory_order_acquire) != s.paramApplied[i].load (std::memory_order_acquire);
        }

        // Did the host report the value before it took the last dawd value of this
        // parameter? Then it is older than the dawd value.
        bool reportOutdated (int i) const
        {
            auto& s = *ch()->shm;
            return i < maxParams && s.outBase[i].load (std::memory_order_relaxed) != s.paramSeq[i].load (std::memory_order_acquire);
        }

        static juce::var layoutArgs (const BusesLayout& l, bool apply)
        {
            auto o = new juce::DynamicObject();
            o->setProperty ("inputs", layoutVar (l, true));
            o->setProperty ("outputs", layoutVar (l, false));
            o->setProperty ("apply", apply);
            return juce::var (o);
        }

        // true = list changed
        bool readProgramNames (const juce::var& reply)
        {
            juce::StringArray names;

            if (auto* a = reply.getProperty ("programs", {}).getArray())
                for (auto& p : *a)
                    names.add (p.toString());

            if (names == programNames)
                return false;

            programNames = names;
            return true;
        }

        void readPrograms (const juce::var& info)
        {
            readProgramNames (info);
            currentProgram = (int) info.getProperty ("program", 0);
        }

        // Names, units, values, programs anew from the host (it reported
        // parameterInfoChanged/programChanged) — like in process afterwards
        // updateHostDisplay, the engine rereads names and values.
        // withController: the host first syncs the VST3 controller with the
        // component (syncPluginParameters)
        bool refreshInfo (bool withController = false)
        {
            juce::var reply;
            juce::String err;
            auto args = new juce::DynamicObject();

            if (withController)
                args->setProperty ("syncController", true);

            if (! ch()->call (Op::info, juce::var (args), nullptr, 0, reply, nullptr, Wait::light, err))
            {
                std::cerr << "[sandbox] info " << name << ": " << err << "\n";
                return false;
            }

            bool changed = false;
            auto* names = reply.getProperty ("names", {}).getArray();
            auto* labels = reply.getProperty ("labels", {}).getArray();
            auto& ps = getParameters();

            if (names != nullptr && labels != nullptr)
                for (int i = 0; i < juce::jmin (names->size(), labels->size(), ps.size()); ++i)
                    changed = static_cast<RemoteParameter*> (ps.getUnchecked (i))->setInfo ((*names)[i].toString(), (*labels)[i].toString()) || changed;

            const int program = currentProgram;
            changed = readProgramNames (reply) || changed;
            applyHostValues (reply);

            if (changed || program != currentProgram)
                updateHostDisplay (ChangeDetails().withParameterInfoChanged (true).withProgramChanged (true));

            return true;
        }

        void applyHostValues (const juce::var& reply)
        {
            if (auto* vs = reply.getProperty ("values", {}).getArray())
            {
                auto& ps = getParameters();

                for (int i = 0; i < juce::jmin (vs->size(), ps.size()); ++i)
                    if (auto* rp = dynamic_cast<RemoteParameter*> (ps.getUnchecked (i)); rp != nullptr && ! dawdValuePending (i))
                        rp->updateFromHost ((float) (*vs)[i]);
            }

            if (reply.hasProperty ("program"))
                currentProgram = (int) reply.getProperty ("program", 0);

            if (reply.hasProperty ("latency"))
                updateLatency ((int) reply.getProperty ("latency", 0));
        }

        void updateLatency (int l)
        {
            if (l != getLatencySamples())
                setLatencySamples (l);
        }

        // One block there and back (audio in place, MIDI replaced). Blocks
        // above maxFrames go in parts.
        void process (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi, bool bypassed)
        {
            const int n = buffer.getNumSamples();

            if (n <= 0)
                return;

            auto* c = ch();

            if (c == nullptr || c->dead())
            {
                buffer.clear();
                midi.clear();
                failures.fetch_add (1, std::memory_order_relaxed);
                return;
            }

            juce::AudioPlayHead::PositionInfo pos;
            bool hasPos = false;

            if (auto* ph = getPlayHead())
                if (auto p = ph->getPosition())
                {
                    pos = *p;
                    hasPos = true;
                }

            midiScratch.clear();

            // A block from the message thread outside a render comes from
            // ExternalPlugin::passPendingValuesToPlugin (32 samples, no graph):
            // it brings pending values, LV2 patch parameters and messages of an
            // open LV2 editor to the plugin. It waits like a heavy
            // control call instead of one real-time block, and what the plugin
            // reports in it applies right after — like in process, where it goes
            // to the listeners within the block itself.
            const bool passing = ! isNonRealtime() && juce::MessageManager::existsAndIsCurrentThread();

            for (int start = 0; start < n; start += maxFrames)
            {
                const int len = juce::jmin (maxFrames, n - start);

                if (! roundTrip (*c, buffer, midi, midiScratch, start, len, pos, hasPos, bypassed, passing))
                {
                    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                        buffer.clear (ch, start, len);

                    failures.fetch_add (1, std::memory_order_relaxed);
                }

                if (hasPos)
                    advance (pos, len);
            }

            midi.swapWith (midiScratch);

            if (passing)
                syncFromHost();
        }

        void advance (juce::AudioPlayHead::PositionInfo& pos, int len) const
        {
            const auto sr = getSampleRate() > 0 ? getSampleRate() : 44100.0;

            if (auto t = pos.getTimeInSamples())
                pos.setTimeInSamples (*t + len);

            if (auto t = pos.getTimeInSeconds())
                pos.setTimeInSeconds (*t + len / sr);

            if (auto ppq = pos.getPpqPosition())
                if (auto bpm = pos.getBpm())
                    pos.setPpqPosition (*ppq + len / sr * *bpm / 60.0);
        }

        bool roundTrip (Channel& c, juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi, juce::MidiBuffer& midiOut,
                        int start, int len,
                        const juce::AudioPlayHead::PositionInfo& pos, bool hasPos, bool bypassed, bool passing)
        {
            auto& s = *c.shm;

            // Host still on the last block (missed deadline): do not write into its data,
            // skip this block (the watchdog terminates it if
            // it hangs there)
            if (s.rtDone.v.load (std::memory_order_acquire) != c.rtSeq.load (std::memory_order_relaxed))
            {
                if (c.host->exited (0))
                    c.host->markDead ("exited");

                return false;
            }

            const int chans = juce::jmin (buffer.getNumChannels(), maxChannels);
            s.rt.numSamples = len;
            s.rt.numChannels = chans;

            for (int i = 0; i < chans; ++i)
                std::memcpy (s.audio[i], buffer.getReadPointer (i, start), sizeof (float) * (size_t) len);

            s.rt.midiInBytes = writeMidi (s.midiIn, midiBytes, midi, start, len, 0);
            s.rt.flags = (isNonRealtime() ? rtNonRealtime : 0u) | (bypassed ? rtBypassed : 0u)
                       | (pendingReset.exchange (false) ? rtReset : 0u) | (hasPos ? rtHasPosition : 0u);

            if (hasPos)
                s.rt.position = pos;

            const auto seq = c.rtSeq.load (std::memory_order_relaxed) + 1;
            c.rtSeq.store (seq, std::memory_order_relaxed);
            c.rtSentNonRealtime = isNonRealtime();
            c.rtSentNs = nowNs();
            s.rtRequest.v.store (seq, std::memory_order_release);
            futexWake (s.rtRequest.v);

            const auto sr = getSampleRate() > 0 ? getSampleRate() : 44100.0;
            const bool longWait = isNonRealtime() || passing;
            const int64_t deadline = nowNs() + (isNonRealtime() ? renderDeadlineNs
                                             : passing ? (int64_t) heavyTimeoutMs * 1000000LL
                                                       : std::max (minLiveDeadlineNs, (int64_t) (len / sr * 1.0e9)));

            // Render (and block from the message thread): wait in slices, a
            // dead host is noticed after at most 50 ms instead of after the full deadline
            const int64_t slice = longWait ? 50LL * 1000000LL : renderDeadlineNs;

            while (! waitUntilEquals (s.rtDone.v, seq, std::min (deadline, nowNs() + slice)))
            {
                if (c.host->exited (0))
                {
                    c.host->markDead ("exited");
                    return false;
                }

                if (nowNs() >= deadline)
                {
                    if (longWait)
                        c.host->kill ("not responding: no block within "
                                      + juce::String ((isNonRealtime() ? renderDeadlineNs / 1000000000LL : heavyTimeoutMs / 1000)) + " s");

                    return false;
                }
            }

            c.rtSentNs = 0;

            for (int i = 0; i < chans; ++i)
                std::memcpy (buffer.getWritePointer (i, start), s.audio[i], sizeof (float) * (size_t) len);

            readMidi (s.midiOut, juce::jmin<uint32_t> (s.rt.midiOutBytes, (uint32_t) midiBytes), midiOut, start);

            if (s.rt.latency != getLatencySamples())
                setLatencySamples (s.rt.latency);

            return true;
        }

        // Channels: the current one (live, read by the audio thread) and those
        // of earlier, dead hosts (stay until the end)
        std::vector<std::unique_ptr<Channel>> channels;
        std::atomic<Channel*> live { nullptr };

        const juce::PluginDescription requested;   // reload like this
        const juce::String identity;
        juce::PluginDescription description;
        juce::String name;
        double tailSeconds = 0.0;
        bool midiIn = false, midiOut = false, midiEffect = false;
        mutable bool editor = false, editorKnown = false;
        juce::StringArray programNames;
        std::atomic<int> currentProgram { 0 };
        std::atomic<bool> pendingReset { false };
        std::atomic<bool> prepared { false };
        std::atomic<juce::int64> failures { 0 };
        juce::MidiBuffer midiScratch;
        std::mutex stateLock;
        juce::MemoryBlock lastState;
        std::vector<std::atomic<bool>> dirty;      // set while the host was gone

        // Crash and restart (message thread)
        int crashes = 0, restarts = 0;
        juce::String lastReason, restartError;
        bool restarting = false;

        // Return path (message thread only): last seen counters of the host
        struct SeenOut { uint32_t begin = 0, value = 0, end = 0; };
        std::vector<SeenOut> seenOut;
        uint32_t seenEvents = 0, seenInfo = 0, seenMoves = 0, seenCloseRequests = 0;
        std::optional<juce::Point<int>> windowOuter;
    };

    //==============================================================================
    namespace
    {
        std::unique_ptr<juce::AudioPluginInstance> createSandboxed (const juce::PluginDescription& desc, const juce::String& group,
                                                                    double rate, int block, juce::String& error)
        {
            const auto identity = hostingIdentity (desc);

            // A host that dies while loading gets one more try with a fresh one,
            // like the scan: the yabridge bridge sometimes aborts on a cold Wine
            // start and loads fine the second time
            for (int attempt = 0;; ++attempt)
            {
                auto host = acquireHost (identity, group, error);

                if (host == nullptr)
                    return {};

                auto c = std::make_unique<Channel>();
                juce::var info;

                if (c->open (host, error)
                    && c->call (Op::load, loadArgs (desc, rate, block), nullptr, 0, info, nullptr, Wait::load, error))
                {
                    std::cerr << "[sandbox] " << desc.name << " in plugin host " << host->pid << " (" << group << ")\n";
                    return std::make_unique<RemotePluginInstance> (std::move (c), info, desc, identity);
                }

                // exited by itself — not after a missed deadline (that took long
                // enough) and not when the plugin only reported an error
                if (host->exited (0) && ! host->wasKilled())
                {
                    error = "plugin host " + host->reap() + " while loading";

                    if (attempt == 0)
                    {
                        std::cerr << ("[sandbox] " + desc.name + ": " + error + ", loading once more\n");   // one write, see scanLog
                        continue;
                    }
                }

                error = "plugin sandbox: " + error;
                return {};
            }
        }

        RemotePluginInstance* remoteOf (te::Plugin& p)
        {
            if (auto* ep = dynamic_cast<te::ExternalPlugin*> (&p))
                return dynamic_cast<RemotePluginInstance*> (ep->getAudioPluginInstance());

            return nullptr;
        }

        RemotePluginInstance* remoteOf (juce::AudioPluginInstance& pi)
        {
            return dynamic_cast<RemotePluginInstance*> (&pi);
        }

        // Formats that can go into a host process (LV2 since phase 4)
        bool sandboxable (const juce::PluginDescription& d)
        {
            return d.pluginFormatName == "VST3" || d.pluginFormatName == "LV2";
        }

        bool sandboxInstalled = false;
    }

    bool pluginSandboxRequested()
    {
        // Default on (after phase 3, decision); UNIDAW_PLUGIN_SANDBOX=0 = as before
        return juce::SystemStats::getEnvironmentVariable ("UNIDAW_PLUGIN_SANDBOX", {}) != "0";
    }

    void installPluginSandbox (te::Engine& engine)
    {
        auto& pm = engine.getPluginManager();
        auto inProcess = pm.createPluginInstance;

        pm.createPluginInstance = [inProcess, &pm] (const juce::PluginDescription& desc, double rate, int block,
                                               juce::String& error) -> std::unique_ptr<juce::AudioPluginInstance>
        {
            // VST3 and LV2 into a host process (grouping per setting,
            // "dawd" = in process); everything else as before
            // An ARA editor of a clip needs the plugin's own component (Ara.h).
            if (sandboxable (desc) && ! pm.isCreatingARAInstance)
                if (auto mode = modeFor (hostingIdentity (desc)); mode != "dawd")
                    return createSandboxed (desc, mode, rate, block, error);

            return inProcess (desc, rate, block, error);
        };

        sandboxInstalled = true;
        std::cerr << "[sandbox] VST3 and LV2 plugins run in plugin host processes (UNIDAW_PLUGIN_SANDBOX=0 turns it off)\n";
    }

    void setPluginHostingFile (const juce::File& f)
    {
        auto& r = registry();
        const std::lock_guard<std::mutex> l (r.lock);
        r.modesFile = f;
        r.modes.clear();

        const auto json = f.existsAsFile() ? juce::JSON::parse (f) : juce::var();

        if (auto* o = json.getDynamicObject())
            for (auto& p : o->getProperties())
                if (auto m = p.value.toString(); m == "plugin" || m == "single" || m == "dawd")
                    r.modes[p.name.toString()] = m;
    }

    juce::String pluginHostingMode (te::Plugin& p)
    {
        auto* ep = dynamic_cast<te::ExternalPlugin*> (&p);

        if (! sandboxInstalled || ep == nullptr || ! sandboxable (ep->desc))
            return {};

        return modeFor (hostingIdentity (ep->desc));
    }

    juce::String setPluginHostingMode (te::Plugin& p, const juce::String& mode)
    {
        auto* ep = dynamic_cast<te::ExternalPlugin*> (&p);

        if (ep == nullptr)
            return "no plugin host for built-in plugins: " + p.getName();

        if (! sandboxable (ep->desc))
            return "only VST3 and LV2 plugins run in a plugin host: " + p.getName() + " is " + ep->desc.pluginFormatName;

        if (mode != "plugin" && mode != "single" && mode != "dawd")
            return "mode must be plugin, single or dawd";

        auto& r = registry();
        const std::lock_guard<std::mutex> l (r.lock);
        const auto identity = hostingIdentity (ep->desc);

        if (mode == "plugin")
            r.modes.erase (identity);
        else
            r.modes[identity] = mode;

        if (r.modesFile != juce::File())
        {
            auto o = new juce::DynamicObject();

            for (auto& [k, v] : r.modes)
                o->setProperty (k, v);

            r.modesFile.getParentDirectory().createDirectory();
            r.modesFile.replaceWithText (juce::JSON::toString (juce::var (o)));
        }

        return {};
    }

    bool isSandboxed (const juce::AudioPluginInstance* pi)
    {
        return dynamic_cast<const RemotePluginInstance*> (pi) != nullptr;
    }

    bool isSandboxed (te::Plugin& p)
    {
        return remoteOf (p) != nullptr;
    }

    juce::var sandboxInfo (te::Plugin& p)
    {
        if (auto* r = remoteOf (p))
            return r->info();

        return {};
    }

    juce::String sandboxProblem (juce::AudioPluginInstance& pi)
    {
        if (auto* r = remoteOf (pi); r != nullptr && ! r->running())
            return "plugin host not running: " + r->getName() + " (" + r->message() + ")";

        return {};
    }

    juce::String reloadSandboxedPlugin (te::Plugin& p)
    {
        auto* r = remoteOf (p);

        if (r == nullptr)
            return "not in a plugin host: " + p.getName();

        return r->reload();
    }

    uint32_t sandboxStatusSeq()
    {
        return registry().statusSeq.load();
    }

    void notePluginStatusChange()
    {
        ++registry().statusSeq;
    }

    void setPluginHostLostHandler (std::function<void (juce::AudioPluginInstance&)> h)
    {
        registry().lostHandler = std::move (h);
    }

    void syncSandboxedPlugin (te::Plugin& p)
    {
        if (auto* r = remoteOf (p))
        {
            r->checkHost();
            r->syncFromHost();
            markLv2EditorPending (p);
        }
    }

    bool syncSandboxedController (te::Plugin& p)
    {
        auto* r = remoteOf (p);
        return r != nullptr && r->syncController();
    }

    void markLv2EditorPending (te::Plugin& p)
    {
        // An LV2 editor queues its changes for the next block
        // (in the host process). In process the engine counts open editors
        // (numOpenEditors, patch tracktion-flush-pending-values) and gives the
        // plugin a short block for it when saving without a graph; the window in the host
        // does not see them — here the same via markValuesPending.
        if (auto* ep = dynamic_cast<te::ExternalPlugin*> (&p);
            ep != nullptr && ep->desc.pluginFormatName == "LV2" && remoteOf (p) != nullptr
            && p.windowState != nullptr && p.windowState->isWindowShowing())
            ep->markValuesPending();
    }

    void syncSandboxedPlugins (te::Edit& edit)
    {
        for (auto* p : te::getAllPlugins (edit, false))
            syncSandboxedPlugin (*p);
    }

    juce::String openSandboxWindow (juce::AudioPluginInstance& pi, const juce::String& title, juce::Point<int> at)
    {
        auto* r = remoteOf (pi);
        return r != nullptr ? r->openWindow (title, at) : juce::String ("not in the plugin sandbox");
    }

    void moveSandboxWindow (juce::AudioPluginInstance& pi, juce::Point<int> at)
    {
        if (auto* r = remoteOf (pi))
            r->moveWindow (at);
    }

    void closeSandboxWindow (juce::AudioPluginInstance& pi)
    {
        if (auto* r = remoteOf (pi))
            r->closeWindow();
    }

    SandboxWindowEvents pollSandboxWindow (juce::AudioPluginInstance& pi)
    {
        auto* r = remoteOf (pi);
        return r != nullptr ? r->pollWindow() : SandboxWindowEvents();
    }

    juce::String turnSandboxedKnob (juce::AudioPluginInstance& pi, int index, float value)
    {
        auto* r = remoteOf (pi);
        return r != nullptr ? r->editParameter (index, value) : juce::String ("not in the plugin sandbox");
    }

    juce::int64 sandboxFailureCount (te::Edit& edit)
    {
        juce::int64 n = 0;

        for (auto* p : te::getAllPlugins (edit, false))
            if (auto* r = remoteOf (*p))
                n += r->failureCount();

        return n;
    }

    juce::String sandboxFailureText (te::Edit& edit)
    {
        juce::StringArray names;

        for (auto* p : te::getAllPlugins (edit, false))
            if (auto* r = remoteOf (*p); r != nullptr && r->failureCount() > 0)
                names.addIfNotAlreadyThere (p->getName());

        return "plugin host failed during render (output incomplete): " + names.joinIntoString (", ");
    }

    //==============================================================================
    // Plugin scan in a child process: one child for all files of a format;
    // if it dies by a signal, a new child scans the file in progress once
    // more (a Windows plugin through yabridge sometimes fails to load on a
    // cold Wine start; yabridge then ends the process with std::terminate).
    // A second crash, or an exit without a signal, counts the file as broken
    // and a new child continues with the next one. A file that takes longer than 10 s is
    // left to its child in the background (deadline 120 s, large bundles,
    // a plugin under Wine), a new child continues with the next file at
    // once — one hanging plugin does not hold back the list for 2 minutes.
    // Past the deadline the file gets its second try as well (the same
    // yabridge failure: the Windows DLL waits more than a minute for a
    // missing pipe before it gives up, sometimes longer than the deadline);
    // only the second deadline counts it as broken. UNIDAW_SCAN_DEADLINE
    // (seconds) shortens the deadline for the tests.
    // A file without an answer for 2 s already gets a new child for the files
    // behind it, in parallel: several hanging files cost about 10 s together,
    // not 10 s each. The late result comes through takeLateScanResults.
    namespace
    {
        int64_t scanDeadlineSeconds()
        {
            static const int64_t s = [] {
                const auto v = juce::SystemStats::getEnvironmentVariable ("UNIDAW_SCAN_DEADLINE", {}).getLargeIntValue();
                return v > 0 ? v : (int64_t) 120;
            }();
            return s;
        }

        constexpr int64_t scanHandOffNs = 10LL * 1000000000LL;
        constexpr int64_t scanParallelNs = 2LL * 1000000000LL;

        // Never destroyed: a background thread may still run at exit
        struct LateScans
        {
            std::mutex lock;
            std::vector<LateScanResult> results;
        };

        LateScans& lateScans()
        {
            static auto* s = new LateScans();
            return *s;
        }

        // One JSON line of the child: index relative to the child's first file
        int parseScanLine (const std::string& line, std::vector<juce::PluginDescription>& descs)
        {
            auto j = juce::JSON::parse (juce::String::fromUTF8 (line.data(), (int) line.size()));

            if (auto* ds = j.getProperty ("descs", {}).getArray())
                for (auto& d : *ds)
                    if (auto xml = juce::parseXML (d.toString()))
                    {
                        juce::PluginDescription desc;

                        if (desc.loadFromXml (*xml))
                            descs.push_back (desc);
                    }

            return (int) j.getProperty ("i", -1);
        }

        juce::String scanFailure (bool timedOut, int status)
        {
            if (timedOut)
                return "timed out while scanning (" + juce::String (scanDeadlineSeconds()) + " s)";

            if (WIFSIGNALED (status))
                return "crashed while scanning: signal " + juce::String (WTERMSIG (status))
                     + " (" + juce::String (::strsignal (WTERMSIG (status))) + ")";

            return "scan process ended early (exit code " + juce::String (WEXITSTATUS (status)) + ")";
        }

        // Scan child (dawd --plugin-scan) for the files, its lines on fd;
        // pid -1 and the reason in error if it cannot start
        struct ScanChild
        {
            pid_t pid = -1;
            int fd = -1;
            juce::String error;
        };

        ScanChild spawnScanChild (const juce::String& format, const juce::StringArray& files)
        {
            const auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName().toStdString();
            int p[2];

            if (::pipe2 (p, O_CLOEXEC) != 0)
                return { -1, -1, "cannot start the scan process (" + juce::String (std::strerror (errno)) + ")" };

            std::vector<std::string> args { exe, "--plugin-scan", "3", format.toStdString() };

            for (auto& f : files)
                args.push_back (f.toStdString());

            std::vector<char*> argv;

            for (auto& a : args)
                argv.push_back (a.data());

            argv.push_back (nullptr);

            pid_t pid = -1;
            posix_spawn_file_actions_t fa;
            posix_spawn_file_actions_init (&fa);
            posix_spawn_file_actions_adddup2 (&fa, p[1], 3);
            posix_spawn_file_actions_addclosefrom_np (&fa, 4);
            const auto rc = ::posix_spawn (&pid, exe.c_str(), &fa, nullptr, argv.data(), environ);
            posix_spawn_file_actions_destroy (&fa);
            ::close (p[1]);

            if (rc != 0)
            {
                ::close (p[0]);
                return { -1, -1, "cannot start the scan process (" + juce::String (std::strerror (rc)) + ")" };
            }

            return { pid, p[0], {} };
        }

        // One line about a file to stderr, in one write: std::cerr writes every
        // << on its own, and the scan children and the Wine hosts they start
        // share this stderr — their output would land in the middle of the line
        void scanLog (const juce::String& format, const juce::String& file, const juce::String& text)
        {
            std::cerr << ("[scan] " + format + " " + file + ": " + text + "\n");
        }

        // Died by a signal or past the deadline at a file that has not had its
        // second try yet
        bool scanAgain (bool retried, bool timedOut, int status, const juce::String& format, const juce::String& file)
        {
            if (retried || ! (timedOut || WIFSIGNALED (status)))
                return false;

            scanLog (format, file, scanFailure (timedOut, status) + ", scanning once more");
            return true;
        }

        // The child is at file `want` (index relative to its first file) since
        // `since`: wait for its line up to the deadline, then end the child —
        // it would go on with files a new child has taken over. If it dies by
        // a signal or passes the deadline and the file has not had its second
        // try (`retried`), a new
        // child scans the file alone, with a deadline of its own
        void finishScanInBackground (pid_t pid, int fd, std::string buf, int want, int64_t since,
                                     juce::String format, juce::String file, bool retried)
        {
            std::thread ([=, buf = std::move (buf)] () mutable
            {
                PluginScanResult r;
                bool got = false, timedOut = false;

                for (;;)
                {
                    for (;;)
                    {
                        for (size_t nl; ! got && (nl = buf.find ('\n')) != std::string::npos;)
                        {
                            std::vector<juce::PluginDescription> descs;
                            got = parseScanLine (buf.substr (0, nl), descs) == want;
                            buf.erase (0, nl + 1);

                            if (got)
                                r.descs = std::move (descs);
                        }

                        if (got)
                            break;

                        pollfd pf { fd, POLLIN, 0 };
                        const int pr = ::poll (&pf, 1, 500);

                        if (pr > 0)
                        {
                            char tmp[65536];
                            const auto n = ::read (fd, tmp, sizeof (tmp));

                            if (n <= 0)
                                break;

                            buf.append (tmp, (size_t) n);
                        }
                        else if (pr == 0 && ! timedOut && nowNs() - since > scanDeadlineSeconds() * 1000000000LL)
                        {
                            ::kill (pid, SIGKILL);
                            timedOut = true;
                        }
                    }

                    if (got)
                        ::kill (pid, SIGKILL);

                    ::close (fd);
                    int status = 0;
                    ::waitpid (pid, &status, 0);

                    if (got)
                        break;

                    if (scanAgain (retried, timedOut, status, format, file))
                    {
                        auto child = spawnScanChild (format, juce::StringArray (file));

                        if (child.pid < 0)
                        {
                            r.error = child.error;
                            scanLog (format, file, r.error);
                            break;
                        }

                        pid = child.pid;
                        fd = child.fd;
                        buf.clear();
                        want = 0;
                        since = nowNs();
                        retried = true;
                        timedOut = false;
                        continue;
                    }

                    r.error = scanFailure (timedOut, status);
                    scanLog (format, file, r.error);
                    break;
                }

                std::lock_guard<std::mutex> l (lateScans().lock);
                lateScans().results.push_back ({ format, file, std::move (r) });
            }).detach();
        }
    }

    std::vector<LateScanResult> takeLateScanResults()
    {
        std::lock_guard<std::mutex> l (lateScans().lock);
        return std::exchange (lateScans().results, {});
    }

    std::vector<PluginScanResult> scanPluginFilesInChild (const juce::String& format, const juce::StringArray& files)
    {
        std::vector<PluginScanResult> results ((size_t) files.size());

        // A child scans the files [base, end) — end shrinks below argEnd (its
        // last file + 1) when a new child takes over the files behind a
        // stalled one. retry: it scans its first file the second time
        struct Child
        {
            pid_t pid = -1;
            int fd = -1;
            std::string buf;
            int base = 0, end = 0, argEnd = 0, current = 0;
            int64_t last = 0;
            bool retry = false;
            bool ready = false;   // started up (its line i = -1), now at its files
        };

        struct Start { int from, end; bool retry; };

        std::vector<Child> children;

        auto fail = [&] (int i, const juce::String& why)
        {
            results[(size_t) i].error = why;
            scanLog (format, files[i], why);
        };

        // New child for the files [from, end); if it cannot start, they fail
        auto spawn = [&] (Start s)
        {
            juce::StringArray mine;

            for (int i = s.from; i < s.end; ++i)
                mine.add (files[i]);

            auto child = spawnScanChild (format, mine);

            if (child.pid < 0)
            {
                for (int i = s.from; i < s.end; ++i)
                    fail (i, child.error);

                return;
            }

            children.push_back ({ child.pid, child.fd, {}, s.from, s.end, s.end, s.from, nowNs(), s.retry });
        };

        if (! files.isEmpty())
            spawn ({ 0, files.size(), false });

        while (! children.empty())
        {
            std::vector<pollfd> pfs;

            for (auto& c : children)
                pfs.push_back ({ c.fd, POLLIN, 0 });

            ::poll (pfs.data(), (nfds_t) pfs.size(), 200);
            std::vector<Start> started;   // new children [from, end)

            for (size_t k = 0; k < children.size(); ++k)
            {
                auto& c = children[k];
                bool eof = false;

                if (pfs[k].revents != 0)
                {
                    char tmp[65536];
                    const auto n = ::read (c.fd, tmp, sizeof (tmp));

                    if (n <= 0)
                        eof = true;
                    else
                        c.buf.append (tmp, (size_t) n);

                    for (size_t nl; c.current < c.end && (nl = c.buf.find ('\n')) != std::string::npos;)
                    {
                        std::vector<juce::PluginDescription> descs;
                        const int rel = parseScanLine (c.buf.substr (0, nl), descs);
                        const int i = c.base + rel;
                        c.buf.erase (0, nl + 1);

                        if (rel == -1 && ! c.ready)
                        {
                            c.ready = true;
                            c.last = nowNs();
                        }

                        if (i < c.current || i >= c.end)
                            continue;

                        results[(size_t) i].descs = std::move (descs);
                        c.current = i + 1;
                        c.last = nowNs();
                    }
                }

                const auto stalled = nowNs() - c.last;
                const bool owned = c.current < c.end;   // files of this child still open

                if (owned && ! eof && stalled > scanHandOffNs)
                {
                    // The rest of the deadline in the background
                    results[(size_t) c.current].pending = true;
                    scanLog (format, files[c.current], "slow, continues in the background");
                    const int next = c.current + 1, end = c.end;
                    finishScanInBackground (c.pid, c.fd, std::move (c.buf), c.current - c.base, c.last, format,
                                            files[c.current], c.retry && c.current == c.base);
                    c.fd = -1;

                    if (next < end)   // not yet taken over by a parallel child
                        started.push_back ({ next, end, false });

                    continue;
                }

                if (owned && ! eof && stalled > scanParallelNs && c.current + 1 < c.end && c.ready)
                {
                    // Stalled: a new child takes the files behind the
                    // current one at once, this one keeps the current file.
                    // Counted from the child's start-up line: starting may
                    // take > 2 s by itself (LV2 loads its world)
                    started.push_back ({ c.current + 1, c.end, false });
                    c.end = c.current + 1;
                    continue;
                }

                if (owned && ! eof)
                    continue;

                if (! eof)
                {
                    // All its files done: let it end by itself — unless its next
                    // files belong to another child or it hangs on its way out
                    if (c.end == c.argEnd && stalled <= scanHandOffNs)
                        continue;

                    ::kill (c.pid, SIGKILL);
                }

                ::close (c.fd);
                c.fd = -1;
                int status = 0;
                ::waitpid (c.pid, &status, 0);

                if (owned)
                {
                    // Died at file current: by a signal a new child tries it
                    // once more, otherwise broken and a new child goes on with
                    // the next one
                    if (scanAgain (c.retry && c.current == c.base, false, status, format, files[c.current]))
                    {
                        started.push_back ({ c.current, c.end, true });
                    }
                    else
                    {
                        fail (c.current, scanFailure (false, status));

                        if (c.current + 1 < c.end)
                            started.push_back ({ c.current + 1, c.end, false });
                    }
                }
            }

            children.erase (std::remove_if (children.begin(), children.end(), [] (const Child& c) { return c.fd < 0; }),
                            children.end());

            for (auto& s : started)
                spawn (s);
        }

        return results;
    }
}
