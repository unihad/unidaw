#include "PluginSandbox.h"
#include "PluginSandboxShared.h"
#include "PluginWindows.h"

#include <cerrno>
#include <mutex>
#include <csignal>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <thread>

// Host process of the plugin sandbox (dawd --plugin-host <socket-fd> --parent <pid>).
// Loads plugins via the JUCE formats (the same binary, the same JUCE patches
// as dawd — state blobs are byte-for-byte equal). One process holds one
// or more instances (grouping, phase 3: default "per plugin" = all
// instances of the same plugin in one process). dawd sends one
// memfd per instance over the socket (SCM_RIGHTS); two threads per instance:
//  - control thread: waits for ctlRequest and passes it to the message thread
//  - RT thread: waits for rtRequest, computes the block, reports rtDone
// The (shared) message thread loads, prepares, reads/sets state,
// programs, texts and runs the editor windows (VST3 requires it; the
// JUCE run loop serves X11 and the IRunLoop of the VST3 editors).
// What the plugin reports itself (editor, own modulation, new names)
// an AudioProcessorListener writes into memory (return path, phase 2).
// If dawd closes the socket (no instance left) or dawd is gone
// (parent process checked every 0.5 s), the host ends.
namespace dawd
{
    using namespace sandbox;

    namespace
    {
        struct HostPlayHead : public juce::AudioPlayHead
        {
            juce::Optional<PositionInfo> getPosition() const override
            {
                if (! valid)
                    return {};

                return info;
            }

            PositionInfo info;
            bool valid = false;
        };

        // Reports of the plugin to its host (setValueNotifyingHost from the
        // editor, output parameters in the block, gestures, new names/programs)
        // into memory — from any thread, without a lock
        struct Reporter : public juce::AudioProcessorListener
        {
            explicit Reporter (Shm* s) : shm (s) {}

            void audioProcessorParameterChanged (juce::AudioProcessor*, int i, float v) override
            {
                if (! juce::isPositiveAndBelow (i, maxParams))
                    return;

                shm->outValue[i].store (v, std::memory_order_relaxed);
                shm->outBase[i].store (shm->paramApplied[i].load (std::memory_order_acquire), std::memory_order_relaxed);
                shm->outSeq[i].fetch_add (1, std::memory_order_release);
                bumpHostEvents (shm);
            }

            void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails& d) override
            {
                // only what dawd has to ask for; the latency comes with every block
                if (d.parameterInfoChanged || d.programChanged)
                {
                    shm->infoSeq.fetch_add (1, std::memory_order_release);
                    bumpHostEvents (shm);
                }
            }

            void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int i) override
            {
                if (juce::isPositiveAndBelow (i, maxParams))
                {
                    shm->gestureBegin[i].fetch_add (1, std::memory_order_release);
                    bumpHostEvents (shm);
                }
            }

            void audioProcessorParameterChangeGestureEnd (juce::AudioProcessor*, int i) override
            {
                if (juce::isPositiveAndBelow (i, maxParams))
                {
                    shm->gestureEnd[i].fetch_add (1, std::memory_order_release);
                    bumpHostEvents (shm);
                }
            }

            Shm* shm;
        };

        // Editor window in the host: the same position logic as in dawd
        // (NativeEditorWindow); it reports position and close to dawd, dawd
        // closes it via the op pluginWindow (action, undo, windows.json)
        struct HostEditorWindow : public NativeEditorWindow
        {
            HostEditorWindow (Shm* s, const juce::String& title, juce::AudioProcessorEditor* editor, juce::Point<int> at)
                : NativeEditorWindow (title, editor, editor->isResizable(), at), shm (s)
            {
                tracking = true;
            }

            void moved() override
            {
                juce::DocumentWindow::moved();

                if (tracking)
                    if (auto o = outerPosition())
                    {
                        shm->windowX.store (o->x, std::memory_order_relaxed);
                        shm->windowY.store (o->y, std::memory_order_relaxed);
                        shm->windowMoves.fetch_add (1, std::memory_order_release);
                        bumpHostEvents (shm);
                    }
            }

            void closeButtonPressed() override
            {
                shm->windowCloseRequests.fetch_add (1, std::memory_order_release);
                bumpHostEvents (shm);
            }

            Shm* shm;
            bool tracking = false;
        };

        // LV2 classes loaded (searchPathsForPlugins, once per process; message thread)
        bool lv2ClassesLoaded = false;

        // One plugin instance in the host: its memory (memfd from dawd), its
        // control and RT threads. Op quit removes only it, not the process.
        struct PluginHost
        {
            PluginHost (Shm* s, int memFd, juce::AudioPluginFormatManager& f, std::function<void (PluginHost*)> remove)
                : shm (s), fd (memFd), formats (f), removeMe (std::move (remove)), reporter (s)
            {
                midi.ensureSize (16384);
            }

            ~PluginHost()
            {
                stopThreads();

                // Window (editor) before the plugin
                window.reset();

                if (plugin != nullptr)
                    plugin->removeListener (&reporter);

                plugin.reset();
                ::munmap (shm, shmSize);
                ::close (fd);
            }

            void stopThreads()
            {
                quit = true;
                // Wake up without a new counter: the loops check quit
                futexWake (shm->ctlRequest.v);
                futexWake (shm->rtRequest.v);

                if (controlThread.joinable() && controlThread.get_id() != std::this_thread::get_id())
                    controlThread.join();

                if (rtThread.joinable())
                    rtThread.join();
            }

            Shm* shm;
            const int fd;
            juce::AudioPluginFormatManager& formats;
            std::function<void (PluginHost*)> removeMe;
            std::unique_ptr<juce::AudioPluginInstance> plugin;
            juce::Array<juce::AudioProcessorParameter*> params;
            int numApplied = 0;                       // Parameters with space in memory
            Reporter reporter;
            std::unique_ptr<HostEditorWindow> window;
            std::mutex instanceLock;                  // prepare/release/setState/program against the block
            std::atomic<bool> quit { false };
            bool prepared = false;
            int channels = 0;                         // max(in, out) of the plugin
            HostPlayHead playHead;
            juce::MidiBuffer midi;
            std::thread rtThread, controlThread;

            // Take over values from memory that dawd has set since the last time
            // (before every block and before state/text). The RT and
            // the message thread may both: the same value twice does no harm.
            void syncParameters()
            {
                for (int i = 0; i < numApplied; ++i)
                {
                    auto seq = shm->paramSeq[i].load (std::memory_order_acquire);

                    if (shm->paramApplied[i].exchange (seq, std::memory_order_acq_rel) != seq)
                        params.getUnchecked (i)->setValue (shm->paramValue[i].load (std::memory_order_relaxed));
                }
            }

            juce::var programNames()
            {
                juce::Array<juce::var> programs;

                for (int i = 0; i < plugin->getNumPrograms(); ++i)
                    programs.add (plugin->getProgramName (i));

                return programs;
            }

            juce::var currentValues()
            {
                juce::Array<juce::var> vs;

                for (auto* p : params)
                    vs.add (p->getValue());

                return vs;
            }

            //==============================================================================
            // seen: rtRequest read before the start of the thread (see load)
            void rtLoop (uint32_t seen)
            {
                // Like Tracktion's audio workers (TRACKTION_RT_PRIORITY, dawd sets 10);
                // without permission it stays with the normal scheduler
                sched_param sp {};
                sp.sched_priority = juce::jlimit (1, 99, juce::SystemStats::getEnvironmentVariable ("TRACKTION_RT_PRIORITY", "10").getIntValue());
                pthread_setschedparam (pthread_self(), SCHED_FIFO, &sp);

                while (! quit)
                {
                    auto r = waitForChange (shm->rtRequest.v, seen, 500LL * 1000000LL);

                    if (r == seen)
                        continue;

                    seen = r;
                    auto t0 = nowNs();
                    processBlock();
                    shm->rt.dspNs = nowNs() - t0;
                    shm->rtDone.v.store (seen, std::memory_order_release);
                    futexWake (shm->rtDone.v);
                }
            }

            void processBlock()
            {
                auto& rt = shm->rt;
                const int n = juce::jlimit (0, maxFrames, (int) rt.numSamples);
                const int sent = juce::jlimit (0, maxChannels, (int) rt.numChannels);
                rt.midiOutBytes = 0;

                const std::lock_guard<std::mutex> l (instanceLock);

                if (plugin == nullptr || ! prepared || n == 0)
                {
                    for (int c = 0; c < sent; ++c)
                        juce::FloatVectorOperations::clear (shm->audio[c], n);

                    return;
                }

                if ((rt.flags & rtReset) != 0)
                    plugin->reset();

                const bool nonRealtime = (rt.flags & rtNonRealtime) != 0;

                if (plugin->isNonRealtime() != nonRealtime)
                    plugin->setNonRealtime (nonRealtime);

                syncParameters();

                playHead.valid = (rt.flags & rtHasPosition) != 0;

                if (playHead.valid)
                    playHead.info = rt.position;

                // The plugin always gets as many channels as it has
                for (int c = sent; c < channels; ++c)
                    juce::FloatVectorOperations::clear (shm->audio[c], n);

                float* chans[maxChannels];

                for (int c = 0; c < channels; ++c)
                    chans[c] = shm->audio[c];

                juce::AudioBuffer<float> buffer (chans, channels, n);
                midi.clear();
                readMidi (shm->midiIn, juce::jmin<uint32_t> (rt.midiInBytes, (uint32_t) midiBytes), midi, 0);

                if ((rt.flags & rtBypassed) != 0)
                    plugin->processBlockBypassed (buffer, midi);
                else
                    plugin->processBlock (buffer, midi);

                rt.midiOutBytes = writeMidi (shm->midiOut, midiBytes, midi, 0, n, 0);
                rt.latency = plugin->getLatencySamples();
            }

            //==============================================================================
            // seen: ctlRequest read before the start of the thread — if the
            // thread read it itself, the first request (load) could already be there
            // and got lost (host hung until the deadline, 2026-10-26)
            void controlLoop (uint32_t seen)
            {
                while (! quit)
                {
                    auto r = waitForChange (shm->ctlRequest.v, seen, 500LL * 1000000LL);

                    if (r == seen || quit)
                        continue;

                    seen = r;
                    juce::WaitableEvent done;
                    bool stop = false;

                    juce::MessageManager::callAsync ([this, &done, &stop]
                    {
                        stop = handleControl();
                        done.signal();
                    });

                    done.wait();
                    shm->ctlDone.v.store (seen, std::memory_order_release);
                    futexWake (shm->ctlDone.v);

                    if (stop)
                    {
                        // only this instance: the process ends when dawd closes the socket
                        quit = true;
                        juce::MessageManager::callAsync ([this] { removeMe (this); });
                    }
                }
            }

            void reply (bool ok, const juce::var& json, const void* blob = nullptr, size_t blobBytes = 0)
            {
                if (! writeControl (shm, json, blob, blobBytes))
                {
                    auto o = new juce::DynamicObject();
                    o->setProperty ("error", "plugin sandbox: data too large (" + juce::String ((juce::int64) blobBytes) + " bytes)");
                    writeControl (shm, juce::var (o), nullptr, 0);
                    ok = false;
                }

                shm->ctl.ok = ok ? 1 : 0;
            }

            void fail (const juce::String& error)
            {
                auto o = new juce::DynamicObject();
                o->setProperty ("error", error);
                reply (false, juce::var (o));
            }

            // On the message thread; true = end the host
            bool handleControl()
            {
                juce::MemoryBlock blob;
                auto args = readControl (shm, &blob);
                const auto op = shm->ctl.op;

                if (op == Op::quit)
                {
                    window.reset();
                    reply (true, {});
                    return true;
                }

                if (op == Op::load)
                {
                    load (args);
                    return false;
                }

                if (plugin == nullptr)
                {
                    fail ("no plugin loaded");
                    return false;
                }

                auto o = new juce::DynamicObject();
                juce::var out (o);

                switch (op)
                {
                    case Op::prepare:
                    {
                        const std::lock_guard<std::mutex> l (instanceLock);
                        plugin->setNonRealtime ((bool) args.getProperty ("nonRealtime", false));
                        plugin->prepareToPlay ((double) args.getProperty ("rate", 44100.0), (int) args.getProperty ("block", 512));
                        prepared = true;
                        o->setProperty ("latency", plugin->getLatencySamples());
                        reply (true, out);
                        break;
                    }

                    case Op::release:
                    {
                        const std::lock_guard<std::mutex> l (instanceLock);
                        plugin->releaseResources();
                        prepared = false;
                        reply (true, out);
                        break;
                    }

                    case Op::getState:
                    {
                        syncParameters();
                        juce::MemoryBlock mb;
                        plugin->getStateInformation (mb);
                        reply (true, out, mb.getData(), mb.getSize());
                        break;
                    }

                    case Op::setState:
                    {
                        const std::lock_guard<std::mutex> l (instanceLock);
                        plugin->setStateInformation (blob.getData(), (int) blob.getSize());
                        o->setProperty ("values", currentValues());
                        o->setProperty ("latency", plugin->getLatencySamples());
                        o->setProperty ("program", plugin->getCurrentProgram());
                        reply (true, out);
                        break;
                    }

                    case Op::setProgram:
                    {
                        const std::lock_guard<std::mutex> l (instanceLock);
                        plugin->setCurrentProgram ((int) args.getProperty ("index", 0));
                        o->setProperty ("values", currentValues());
                        o->setProperty ("program", plugin->getCurrentProgram());
                        reply (true, out);
                        break;
                    }

                    case Op::getText:
                    case Op::getValueForText:
                    {
                        const int i = (int) args.getProperty ("index", -1);

                        if (! juce::isPositiveAndBelow (i, params.size()))
                        {
                            fail ("no such parameter: " + juce::String (i));
                            break;
                        }

                        if (op == Op::getText)
                            o->setProperty ("text", params[i]->getText ((float) args.getProperty ("value", 0.0), 1024));
                        else
                            o->setProperty ("value", params[i]->getValueForText (args.getProperty ("text", {}).toString()));

                        reply (true, out);
                        break;
                    }

                    case Op::info:
                    {
                        // Values only after the pending ones from dawd: otherwise
                        // an old value here would overwrite a newer one in dawd
                        syncParameters();

                        // VST3: sync the controller with the component state
                        // (Surge XT takes over a state only in the block and does not report
                        // the values; patch juce-vst3-sync-controller)
                        if ((bool) args.getProperty ("syncController", false))
                            if (auto* vst3 = plugin->getVST3Client())
                                vst3->syncControllerWithComponent();

                        juce::Array<juce::var> names, labels;

                        for (auto* prm : params)
                        {
                            names.add (prm->getName (1024));
                            labels.add (prm->getLabel());
                        }

                        o->setProperty ("names", names);
                        o->setProperty ("labels", labels);
                        o->setProperty ("values", currentValues());
                        o->setProperty ("programs", programNames());
                        o->setProperty ("program", plugin->getCurrentProgram());
                        o->setProperty ("latency", plugin->getLatencySamples());
                        reply (true, out);
                        break;
                    }

                    case Op::setProgramName:
                    {
                        plugin->changeProgramName ((int) args.getProperty ("index", 0), args.getProperty ("name", {}).toString());
                        o->setProperty ("programs", programNames());
                        reply (true, out);
                        break;
                    }

                    case Op::setLayout:
                    {
                        const auto layout = layoutFrom (args);

                        if (! (bool) args.getProperty ("apply", false))
                        {
                            o->setProperty ("supported", plugin->checkBusesLayoutSupported (layout));
                            reply (true, out);
                            break;
                        }

                        const std::lock_guard<std::mutex> l (instanceLock);

                        if (prepared)
                        {
                            plugin->releaseResources();
                            prepared = false;
                        }

                        const bool ok = plugin->setBusesLayout (layout);
                        const int n = juce::jmax (plugin->getTotalNumInputChannels(), plugin->getTotalNumOutputChannels());

                        if (ok && n <= maxChannels)
                            channels = n;

                        o->setProperty ("supported", ok && n <= maxChannels);
                        reply (true, out);
                        break;
                    }

                    case Op::openWindow:
                    {
                        const juce::Point<int> at ((int) args.getProperty ("x", 100), (int) args.getProperty ("y", 100));

                        if (window == nullptr)
                        {
                            auto* editor = plugin->createEditorAndMakeActive();

                            if (editor == nullptr)
                            {
                                fail ("editor could not be created: " + plugin->getName());
                                break;
                            }

                            window = std::make_unique<HostEditorWindow> (shm, args.getProperty ("title", plugin->getName()).toString(), editor, at);
                        }

                        window->setVisible (true);
                        window->toFront (false);
                        reply (true, out);
                        break;
                    }

                    case Op::moveWindow:
                    {
                        if (window != nullptr)
                            window->place ({ (int) args.getProperty ("x", 0), (int) args.getProperty ("y", 0) });

                        reply (true, out);
                        break;
                    }

                    case Op::closeWindow:
                    {
                        window.reset();
                        reply (true, out);
                        break;
                    }

                    case Op::hasEditor:
                    {
                        o->setProperty ("hasEditor", plugin->hasEditor());
                        reply (true, out);
                        break;
                    }

                    case Op::editParam:
                    {
                        const int i = (int) args.getProperty ("index", -1);

                        if (! juce::isPositiveAndBelow (i, params.size()))
                        {
                            fail ("no such parameter: " + juce::String (i));
                            break;
                        }

                        // like the plugin's UI: gesture and message to the host
                        auto* prm = params[i];
                        prm->beginChangeGesture();
                        prm->setValueNotifyingHost (juce::jlimit (0.0f, 1.0f, (float) args.getProperty ("value", 0.0)));
                        prm->endChangeGesture();
                        reply (true, out);
                        break;
                    }

                    case Op::none:
                    case Op::load:
                    case Op::quit:
                    default:
                        fail ("unknown op");
                        break;
                }

                return false;
            }

            static juce::var busesVar (juce::AudioProcessor& p, bool isInput)
            {
                juce::Array<juce::var> buses;

                for (int i = 0; i < p.getBusCount (isInput); ++i)
                {
                    auto* bus = p.getBus (isInput, i);
                    juce::Array<juce::var> types;

                    for (auto t : bus->getLastEnabledLayout().getChannelTypes())
                        types.add ((int) t);

                    auto b = new juce::DynamicObject();
                    b->setProperty ("name", bus->getName());
                    b->setProperty ("types", types);
                    b->setProperty ("enabled", bus->isEnabled());
                    buses.add (juce::var (b));
                }

                return buses;
            }

            void load (const juce::var& args)
            {
                if (plugin != nullptr)
                {
                    fail ("plugin already loaded");
                    return;
                }

                juce::PluginDescription desc;
                auto xml = juce::parseXML (args.getProperty ("desc", {}).toString());

                if (xml == nullptr || ! desc.loadFromXml (*xml))
                {
                    fail ("bad plugin description");
                    return;
                }

                // LV2: as in the scan child (runPluginScan) searchPathsForPlugins once,
                // otherwise lilv lacks the plugin classes and the description of the
                // instance says category "Plugin", isInstrument false — the engine
                // takes them over (ExternalPlugin::initialise), isSynth would be wrong
                if (desc.pluginFormatName == "LV2" && ! lv2ClassesLoaded)
                {
                    lv2ClassesLoaded = true;

                    for (auto* f : formats.getFormats())
                        if (f->getName() == "LV2")
                            f->searchPathsForPlugins (f->getDefaultLocationsToSearch(), true, false);
                }

                juce::String error;
                auto p = formats.createPluginInstance (desc, (double) args.getProperty ("rate", 44100.0),
                                                       (int) args.getProperty ("block", 512), error);

                if (p == nullptr)
                {
                    fail (error.isNotEmpty() ? error : "cannot load " + desc.name);
                    return;
                }

                p->enableAllBuses();
                channels = juce::jmax (p->getTotalNumInputChannels(), p->getTotalNumOutputChannels());

                if (channels > maxChannels || p->getParameters().size() > maxParams)
                {
                    fail ("plugin sandbox: " + desc.name + " has too many channels or parameters ("
                          + juce::String (channels) + ", " + juce::String (p->getParameters().size()) + ")");
                    return;
                }

                p->setPlayHead (&playHead);
                params = p->getParameters();

                auto o = new juce::DynamicObject();
                juce::var out (o);

                if (auto d = p->getPluginDescription().createXml())
                    o->setProperty ("desc", d->toString (juce::XmlElement::TextFormat().singleLine().withoutHeader()));

                o->setProperty ("name", p->getName());
                o->setProperty ("latency", p->getLatencySamples());
                o->setProperty ("tail", p->getTailLengthSeconds());
                o->setProperty ("acceptsMidi", p->acceptsMidi());
                o->setProperty ("producesMidi", p->producesMidi());
                o->setProperty ("isMidiEffect", p->isMidiEffect());
                o->setProperty ("inputs", busesVar (*p, true));
                o->setProperty ("outputs", busesVar (*p, false));

                juce::Array<juce::var> ps;

                for (auto* prm : params)
                {
                    auto q = new juce::DynamicObject();

                    if (auto* h = dynamic_cast<juce::HostedAudioProcessorParameter*> (prm))
                        q->setProperty ("id", h->getParameterID());

                    q->setProperty ("name", prm->getName (1024));
                    q->setProperty ("label", prm->getLabel());
                    q->setProperty ("default", prm->getDefaultValue());
                    q->setProperty ("value", prm->getValue());
                    q->setProperty ("steps", prm->getNumSteps());
                    q->setProperty ("discrete", prm->isDiscrete());
                    q->setProperty ("boolean", prm->isBoolean());
                    q->setProperty ("automatable", prm->isAutomatable());
                    q->setProperty ("meta", prm->isMetaParameter());
                    q->setProperty ("inverted", prm->isOrientationInverted());
                    ps.add (juce::var (q));
                }

                o->setProperty ("params", ps);

                {
                    const std::lock_guard<std::mutex> l (instanceLock);
                    plugin = std::move (p);
                    numApplied = params.size();
                }

                o->setProperty ("programs", programNames());
                o->setProperty ("program", plugin->getCurrentProgram());

                // from now on the plugin reports its changes to dawd
                plugin->addListener (&reporter);

                std::cerr << "[plugin-host " << ::getpid() << "] loaded " << desc.name << "\n";

                // dawd is waiting for this answer right now: no block in flight yet
                if (! rtThread.joinable())
                    rtThread = std::thread ([this, seen = shm->rtRequest.v.load()] { rtLoop (seen); });

                reply (true, out);
            }
        };
    }

    namespace
    {
        // The process: socket to dawd, list of instances. The socket thread
        // accepts new instances (memfd via SCM_RIGHTS) and checks dawd.
        struct HostProcess
        {
            HostProcess (int s, int parent) : sock (s), parentPid (parent)
            {
                juce::addDefaultFormatsToManager (formats);
            }

            const int sock, parentPid;
            juce::AudioPluginFormatManager formats;
            std::mutex instancesLock;
            std::vector<std::unique_ptr<PluginHost>> instances;
            std::atomic<bool> stop { false };
            std::thread socketThread;

            // memfd from the message; -1 = socket closed (dawd finished or gone)
            int receiveFd()
            {
                char byte = 0;
                iovec io { &byte, 1 };
                alignas (cmsghdr) char ctrl[CMSG_SPACE (sizeof (int))] {};
                msghdr msg {};
                msg.msg_iov = &io;
                msg.msg_iovlen = 1;
                msg.msg_control = ctrl;
                msg.msg_controllen = sizeof (ctrl);

                auto n = ::recvmsg (sock, &msg, MSG_CMSG_CLOEXEC);

                if (n <= 0)
                    return n < 0 && errno == EINTR ? -2 : -1;

                for (auto* c = CMSG_FIRSTHDR (&msg); c != nullptr; c = CMSG_NXTHDR (&msg, c))
                    if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS)
                    {
                        int fd = -1;
                        std::memcpy (&fd, CMSG_DATA (c), sizeof (int));
                        return fd;
                    }

                return -2;   // Message without fd: ignore
            }

            void socketLoop()
            {
                while (! stop)
                {
                    pollfd p { sock, POLLIN, 0 };
                    const int rc = ::poll (&p, 1, 500);

                    if (::getppid() != parentPid)
                    {
                        std::cerr << "[plugin-host " << ::getpid() << "] dawd is gone, exiting\n";
                        std::_Exit (0);
                    }

                    if (rc <= 0)
                        continue;

                    const int fd = receiveFd();

                    if (fd == -2)
                        continue;

                    if (fd < 0)
                    {
                        juce::MessageManager::callAsync ([] { juce::MessageManager::getInstance()->stopDispatchLoop(); });
                        return;
                    }

                    addInstance (fd);
                }
            }

            void addInstance (int fd)
            {
                struct stat st {};

                if (::fstat (fd, &st) != 0 || (size_t) st.st_size < shmSize)
                {
                    std::cerr << "[plugin-host] no shared memory in the message\n";
                    ::close (fd);
                    return;
                }

                auto* mem = ::mmap (nullptr, shmSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);

                if (mem == MAP_FAILED)
                {
                    std::cerr << "[plugin-host] mmap failed\n";
                    ::close (fd);
                    return;
                }

                auto* shm = static_cast<Shm*> (mem);

                if (shm->magic != shmMagic || shm->version != shmVersion)
                {
                    std::cerr << "[plugin-host] shared memory has wrong version\n";
                    ::munmap (mem, shmSize);
                    ::close (fd);
                    return;
                }

                auto inst = std::make_unique<PluginHost> (shm, fd, formats, [this] (PluginHost* h) { remove (h); });
                // dawd writes the first request only after hostReady
                inst->controlThread = std::thread ([h = inst.get(), seen = shm->ctlRequest.v.load()] { h->controlLoop (seen); });

                {
                    const std::lock_guard<std::mutex> l (instancesLock);
                    instances.push_back (std::move (inst));
                }

                shm->hostPid = (int32_t) ::getpid();
                shm->hostReady.store (1, std::memory_order_release);
                futexWake (shm->hostReady);
            }

            // On the message thread (after op quit of the instance)
            void remove (PluginHost* h)
            {
                std::unique_ptr<PluginHost> gone;

                {
                    const std::lock_guard<std::mutex> l (instancesLock);

                    for (auto it = instances.begin(); it != instances.end(); ++it)
                        if (it->get() == h)
                        {
                            gone = std::move (*it);
                            instances.erase (it);
                            break;
                        }
                }

                gone.reset();
            }
        };
    }

    int runPluginHost (int sock, int parentPid)
    {
        struct stat st {};

        if (::fstat (sock, &st) != 0 || ! S_ISSOCK (st.st_mode))
        {
            std::cerr << "[plugin-host] no socket on fd " << sock << "\n";
            return 2;
        }

        if (::getppid() != parentPid)
            return 0;

        auto host = std::make_unique<HostProcess> (sock, parentPid);
        host->socketThread = std::thread ([h = host.get()] { h->socketLoop(); });

        juce::MessageManager::getInstance()->runDispatchLoop();

        host->stop = true;

        if (host->socketThread.joinable())
            host->socketThread.join();

        // Instances: threads, windows, plugins
        std::vector<std::unique_ptr<PluginHost>> instances;

        {
            const std::lock_guard<std::mutex> l (host->instancesLock);
            instances.swap (host->instances);
        }

        instances.clear();
        ::close (sock);
        return 0;
    }

    // Scan child (dawd --plugin-scan <fd> <format> <file>...): first a line
    // with i = -1 when it has started up, then per file one
    // JSON line {i, descs} on fd — not stdout, some plugins write
    // there themselves. If a plugin crashes, dawd sees at which file.
    int runPluginScan (int outFd, const juce::String& formatName, const juce::StringArray& files)
    {
        // A slow file is left to this child in the background
        // (scanPluginFilesInChild): it ends with unidaw, not after it
        prctl (PR_SET_PDEATHSIG, SIGKILL);

        juce::AudioPluginFormatManager formats;
        juce::addDefaultFormatsToManager (formats);
        juce::AudioPluginFormat* format = nullptr;

        for (auto* f : formats.getFormats())
            if (f->getName() == formatName)
                format = f;

        if (format == nullptr)
        {
            std::cerr << "[plugin-scan] unknown format " << formatName << "\n";
            return 2;
        }

        // LV2: JUCE loads its built-in bundles (lv2core with the
        // plugin classes) only after the first lilv_world_load_all; lilv
        // registers classes only there. Without a second load_all (like the scan in
        // process via searchPathsForPlugins) every LV2 would be called "Plugin",
        // isInstrument = false — without lv2core in the system (the case here)
        if (formatName == "LV2")
            format->searchPathsForPlugins (format->getDefaultLocationsToSearch(), true, false);

        // Started up (line i = -1): from here a silence counts as a slow
        // file — the parent starts a child for the files behind it after 2 s
        auto writeLine = [outFd] (int i, const juce::Array<juce::var>& descs)
        {
            auto o = new juce::DynamicObject();
            o->setProperty ("i", i);
            o->setProperty ("descs", descs);
            const auto line = (juce::JSON::toString (juce::var (o), true) + "\n").toStdString();

            for (size_t done = 0; done < line.size();)
            {
                const auto n = ::write (outFd, line.data() + done, line.size() - done);

                if (n <= 0)
                    return false;

                done += (size_t) n;
            }

            return true;
        };

        if (! writeLine (-1, {}))
            return 3;

        for (int i = 0; i < files.size(); ++i)
        {
            juce::OwnedArray<juce::PluginDescription> found;
            format->findAllTypesForFile (found, files[i]);
            juce::Array<juce::var> descs;

            for (auto* d : found)
                if (auto xml = d->createXml())
                    descs.add (xml->toString (juce::XmlElement::TextFormat().singleLine().withoutHeader()));

            if (! writeLine (i, descs))
                return 3;
        }

        return 0;
    }
}
