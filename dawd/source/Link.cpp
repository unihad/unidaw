#if UNIDAW_WITH_LINK
// UNIDAW_LINK_PORT=<port> (test suite): Link only on the loopback interface
// and on another discovery port — a test never joins a real session on the
// network, and two suites on one machine do not hear each other. Link has no
// setting for either; its headers get both through these two names.
#include <cstdlib>
#include <ifaddrs.h>
#include <net/if.h>

namespace dawd::linknet
{
    inline int testPort()
    {
        static const int port = [] { auto* v = std::getenv ("UNIDAW_LINK_PORT"); return v != nullptr ? std::atoi (v) : 0; }();
        return port;
    }

    inline int interfaces (ifaddrs** list)
    {
        const int r = getifaddrs (list);

        if (r == 0 && testPort() > 0)
            for (auto* i = *list; i != nullptr; i = i->ifa_next)
                if ((i->ifa_flags & IFF_LOOPBACK) == 0)
                    i->ifa_flags &= ~(unsigned) IFF_RUNNING;   // Link takes running interfaces only

        return r;
    }
}

#include <ableton/discovery/IpInterface.hpp>

namespace ableton::discovery
{
    inline UdpEndpoint unidawMulticastEndpointV4()
    {
        auto e = multicastEndpointV4();

        if (dawd::linknet::testPort() > 0)
            e.port ((unsigned short) dawd::linknet::testPort());

        return e;
    }
}

#define multicastEndpointV4 unidawMulticastEndpointV4
#define getifaddrs dawd::linknet::interfaces
#include <ableton/Link.hpp>
#include <ableton/link/HostTimeFilter.hpp>
#undef getifaddrs
#undef multicastEndpointV4
#endif

#include "Link.h"
#include "OpRegistry.h"

namespace dawd
{
    namespace
    {
        juce::var fail (const juce::String& e) { return resultObj (false, { { "error", e } }); }
    }

#if UNIDAW_WITH_LINK
    namespace
    {
        using Micros = std::chrono::microseconds;

        constexpr double minBpm = 20.0, maxBpm = 999.0;   // range of Link

        double wrap (double x, double q) { return x - q * std::floor (x / q); }

        // Bar position of the song at a time, in quarter notes (Link counts
        // quarters; the engine's beat is an eighth in 3/8 or 6/8)
        struct BarPos
        {
            double bpm = 120, quartersPerBeat = 1, quarter = 0, quantum = 4;
        };

        BarPos barPos (const te::tempo::Sequence& seq, te::TimePosition t)
        {
            BarPos p;
            p.bpm = juce::jlimit (minBpm, maxBpm, seq.getBpmAt (t));
            p.quartersPerBeat = p.bpm / 60.0 / seq.getBeatsPerSecondAt (t).v;
            const auto bb = seq.toBarsAndBeats (t);
            p.quantum = juce::jmax (1, bb.numerator) * p.quartersPerBeat;
            p.quarter = wrap (bb.beats.inBeats() * p.quartersPerBeat, p.quantum);
            return p;
        }

        // Session tempo far from the song tempo: half or double time, so
        // playback stays between about 0.7 and 1.4 times its own speed
        // (170 BPM in the session, 85 in the song). factor = session quarters
        // per song quarter
        double sessionFactor (double session, double song)
        {
            double f = 1.0;

            while (session / (song * f) > juce::MathConstants<double>::sqrt2)       f *= 2.0;
            while (session / (song * f) < 1.0 / juce::MathConstants<double>::sqrt2) f *= 0.5;

            return f;
        }

        // Built-in second app (abletonLink {test}): for trying Link without
        // another program. Joins like any other app; once it is in the
        // session it sets its tempo and, with play, starts the transport.
        struct TestApp : private juce::Timer
        {
            TestApp()
            {
                link.enableStartStopSync (true);
                link.enable (true);
                startTimer (50);
            }

            void set (double b, bool p)
            {
                bpm = b;
                play = p;
                pending = true;
            }

            void timerCallback() override
            {
                if (! pending || link.numPeers() == 0)
                    return;

                pending = false;
                auto s = link.captureAppSessionState();
                const auto now = link.clock().micros();
                s.setTempo (bpm, now);

                if (s.isPlaying() != play)
                    s.setIsPlaying (play, now);

                link.commitAppSessionState (s);
            }

            ableton::Link link { 120.0 };
            double bpm = 120;
            bool play = false, pending = false;
        };

        struct Session
        {
            explicit Session (DawdContext& c) : ctx (c)
            {
                // Link's own thread
                link.setNumPeersCallback ([this] (std::size_t) { ledBpm = 0.0; });   // leading: send the song tempo again
                link.setStartStopCallback ([this] (bool on)
                {
                    juce::MessageManager::callAsync ([on] { remoteStartStop (on); });
                });
            }

            static void remoteStartStop (bool on);

            void sendTempo (double bpm)
            {
                auto s = link.captureAppSessionState();
                s.setTempo (bpm, link.clock().micros());
                link.commitAppSessionState (s);
            }

            DawdContext& ctx;
            ableton::Link link { 120.0 };
            std::unique_ptr<TestApp> test;
            bool startStop = false;               // message thread
            std::atomic<bool> lead { false };
            std::atomic<double> ledBpm { 0.0 };   // song tempo last sent while leading
            std::atomic<double> speed { 1.0 }, offsetMs { 0.0 };   // display

            // Audio thread only
            ableton::link::HostTimeFilter<ableton::Link::Clock> hostTime;
            double sampleTime = 0, expected = 0;
            bool wasPlaying = false, correcting = false;
            int settle = 0;   // blocks until a posted jump has arrived

            // Every block, also at 1: the playback context keeps its last
            // speed across stop, a new session and a change of the project
            void adjust (te::EditPlaybackContext& epc, double ratio)
            {
                epc.setTempoAdjustment (ratio - 1.0);
                speed = ratio;
            }

            void block (te::EditPlaybackContext& epc, te::TimePosition pos);
        };

        // Audio thread: tries the lock and leaves the block alone if the
        // message thread holds it (only while the session starts or ends)
        juce::SpinLock sessionLock;
        std::unique_ptr<Session> session;

        void Session::remoteStartStop (bool on)
        {
            if (session == nullptr)
                return;

            auto o = new juce::DynamicObject();
            o->setProperty ("op", "play");
            o->setProperty ("on", on);
            o->setProperty ("link", true);   // came from the session: not sent back
            const juce::var cmd (o);
            auto& ctx = session->ctx;

            runCommandWhenFree (ctx, "play", cmd, [&ctx, cmd, on]
            {
                if (session == nullptr || ! session->startStop || ctx.edit == nullptr)
                    return;

                auto& transport = ctx.edit->getTransport();

                // A take is not cut off by another app
                if (transport.isPlaying() != on && ! isRecording (ctx))
                    executeOp (ctx, "play", cmd);
            });
        }

        void Session::block (te::EditPlaybackContext& epc, te::TimePosition pos)
        {
            auto& dm = epc.edit.engine.getDeviceManager();
            const double sr = epc.getSampleRate();
            const int frames = dm.getBlockSize();

            if (sr <= 0 || frames <= 0)
                return;

            // When this block reaches the output: callback time without its
            // jitter (Link's filter), plus device and plugin latency
            const auto now = link.clock().micros();
            auto host = hostTime.sampleTimeToHostTime (sampleTime);

            if (std::abs ((double) (now - host).count()) > 20000.0)   // gap: the device or the graph stood still
            {
                hostTime.reset();
                sampleTime = 0;
                host = hostTime.sampleTimeToHostTime (sampleTime);
            }

            sampleTime += frames;
            const double latency = dm.getOutputLatencySeconds() + epc.getLatencySamples() / sr;
            const auto at = host + Micros (juce::roundToInt (latency * 1.0e6));

            if (! epc.isPlaying() || epc.isDragging())
            {
                wasPlaying = correcting = false;
                settle = 0;
                adjust (epc, 1.0);
                return;
            }

            const bool looping = epc.isLooping();
            const double t = pos.inSeconds();
            const bool started = ! wasPlaying || (settle == 0 && ! looping && std::abs (t - expected) > 0.05);
            const auto& seq = epc.edit.tempoSequence.getInternalSequence();
            const auto song = barPos (seq, pos);
            const double blockSeconds = frames / sr;
            auto state = link.captureAudioSessionState();
            double ratio = 1.0;

            wasPlaying = true;

            if (link.numPeers() == 0)
            {
                // Alone: the song sets tempo and bar, so an app that joins
                // later finds them and nothing jumps here
                bool changed = false;

                if (std::abs (state.tempo() - song.bpm) > 0.01)
                {
                    state.setTempo (song.bpm, at);
                    changed = true;
                }

                auto err = wrap (state.phaseAtTime (at, song.quantum) - song.quarter + song.quantum / 2, song.quantum) - song.quantum / 2;

                if (std::abs (err) * 60.0 / song.bpm > 0.002)
                {
                    state.requestBeatAtTime (song.quarter, at, song.quantum);
                    changed = true;
                }

                if (changed)
                    link.commitAudioSessionState (state);

                offsetMs = 0.0;
                correcting = false;
            }
            else if (! epc.edit.getTransport().isRecording())   // a take runs at the speed of the song
            {
                if (lead && std::abs (ledBpm - song.bpm) > 0.01)
                {
                    state.setTempo (song.bpm, at);
                    link.commitAudioSessionState (state);
                    ledBpm = song.bpm;
                }

                const double factor = sessionFactor (state.tempo(), song.bpm);
                ratio = state.tempo() / (song.bpm * factor);

                if (std::abs (ratio - 1.0) < 1.0e-5)   // Link keeps whole microseconds per beat
                    ratio = 1.0;

                // > 0: the session is ahead (quarters of the song)
                const double q = song.quantum;
                double err = wrap (state.phaseAtTime (at, q * factor) / factor - song.quarter + q / 2, q) - q / 2;
                const double seconds = err * 60.0 / song.bpm;
                offsetMs = seconds * 1000.0;

                if (settle > 0)
                {
                    --settle;
                }
                else if (std::abs (seconds) > 0.03)
                {
                    // On start roll in from up to one bar before, so nothing of
                    // the song is skipped (before 0: silence, a count-in);
                    // while playing take the nearer way
                    if (started && err > 0)
                        err -= q;

                    auto target = [&] (double quarters)
                    {
                        return seq.toTime (seq.toBeats (pos) + te::BeatDuration::fromBeats (quarters / song.quartersPerBeat)).inSeconds()
                                + blockSeconds * ratio;   // the jump lands in the next block
                    };

                    double to = target (err);

                    if (looping)
                    {
                        const auto loop = epc.getLoopTimes();

                        if (to < loop.getStart().inSeconds())     to = target (err + q);
                        else if (to >= loop.getEnd().inSeconds()) to = target (err - q);

                        if (to < loop.getStart().inSeconds() || to >= loop.getEnd().inSeconds())
                            to = t + blockSeconds * ratio;   // loop shorter than a bar: stays as it is
                    }

                    epc.postPosition (te::TimePosition::fromSeconds (to));
                    settle = 3;
                    correcting = false;
                }
                else
                {
                    // Small offset (clock drift): slightly faster or slower,
                    // and exactly the session tempo again once it is gone
                    const double a = std::abs (seconds);
                    correcting = correcting ? a > 0.0005 : a > 0.003;

                    if (correcting)
                        ratio *= 1.0 + std::copysign (juce::jlimit (0.002, 0.02, a), seconds);
                }
            }

            adjust (epc, ratio);
            expected = t + blockSeconds * ratio;
        }

        juce::File settingsFile (DawdContext& ctx) { return ctx.configDir.getChildFile ("link.json"); }

        double songBpm (DawdContext& ctx)
        {
            if (ctx.edit == nullptr)
                return 0.0;

            return juce::jlimit (minBpm, maxBpm, ctx.edit->tempoSequence.getInternalSequence()
                                                     .getBpmAt (ctx.edit->getTransport().getPosition()));
        }

        void start (DawdContext& ctx, bool startStop, bool lead)
        {
            if (session == nullptr)
            {
                auto s = std::make_unique<Session> (ctx);
                const juce::SpinLock::ScopedLockType l (sessionLock);
                session = std::move (s);
            }

            session->startStop = startStop;
            session->lead = lead;
            session->link.enableStartStopSync (startStop);

            if (! session->link.isEnabled())
            {
                if (auto bpm = songBpm (ctx); bpm > 0)
                    session->sendTempo (bpm);   // the tempo an app that joins finds

                session->link.enable (true);
            }
        }

        // What the settings hold while Link is off
        bool savedStartStop = false, savedLead = false;

        juce::var info (DawdContext& ctx)
        {
            auto test = new juce::DynamicObject();
            test->setProperty ("running", session != nullptr && session->test != nullptr);

            auto r = resultObj (true, { { "available", true }, { "enabled", session != nullptr },
                                        { "startStop", savedStartStop }, { "lead", savedLead },
                                        { "songTempo", songBpm (ctx) } });
            auto* o = r.getDynamicObject();
            int peers = 0;

            if (session != nullptr)
            {
                auto s = session->link.captureAppSessionState();
                peers = (int) session->link.numPeers();
                o->setProperty ("sessionTempo", std::round (s.tempo() * 1000.0) / 1000.0);

                if (savedStartStop)
                    o->setProperty ("sessionPlaying", s.isPlaying());

                if (session->test != nullptr)
                {
                    test->setProperty ("bpm", session->test->bpm);
                    test->setProperty ("play", session->test->play);
                }

                if (peers > 0 && ctx.edit != nullptr && ctx.edit->getTransport().isPlaying())
                {
                    o->setProperty ("speed", std::round (session->speed * 10000.0) / 10000.0);
                    o->setProperty ("offsetMs", std::round (session->offsetMs * 10.0) / 10.0);
                }
            }

            o->setProperty ("peers", peers);
            o->setProperty ("test", juce::var (test));
            return r;
        }

        bool isNumber (const juce::var& v) { return v.isInt() || v.isInt64() || v.isDouble(); }
    }

    void linkStartup (DawdContext& ctx)
    {
        const auto json = juce::JSON::parse (settingsFile (ctx));
        savedStartStop = (bool) json.getProperty ("startStop", false);
        savedLead = (bool) json.getProperty ("lead", false);

        if ((bool) json.getProperty ("enabled", false))
            start (ctx, savedStartStop, savedLead);
    }

    void linkShutdown()
    {
        std::unique_ptr<Session> old;
        {
            const juce::SpinLock::ScopedLockType l (sessionLock);
            old = std::move (session);
        }
    }

    juce::var linkSettings (DawdContext& ctx, const juce::var& cmd)
    {
        const bool hasTempo = cmd.hasProperty ("tempo"), hasTest = cmd.hasProperty ("test");

        // Everything is checked before anything changes
        for (auto* k : { "enabled", "startStop", "lead" })
            if (cmd.hasProperty (k) && ! cmd.getProperty (k, {}).isBool())
                return fail (juce::String (k) + " must be true or false");

        const bool enabled = (bool) cmd.getProperty ("enabled", session != nullptr);
        const bool startStop = (bool) cmd.getProperty ("startStop", savedStartStop);
        const bool lead = (bool) cmd.getProperty ("lead", savedLead);
        const auto tempo = cmd.getProperty ("tempo", {}), test = cmd.getProperty ("test", {});
        const bool testOff = hasTest && test.isBool() && ! (bool) test;
        const int peers = enabled && session != nullptr ? (int) session->link.numPeers() : 0;
        double testBpm = 120;
        bool testPlay = false;

        if (hasTempo)
        {
            if (! isNumber (tempo) || (double) tempo < minBpm || (double) tempo > maxBpm)
                return fail ("tempo must be 20 to 999 (BPM)");

            if (! enabled)
                return fail ("Ableton Link is off (abletonLink {enabled: true})");

            if (peers == 0)
                return fail ("no other app in the Link session: unidaw plays the tempo of the song (updateSection {name, bpm})");
        }

        if (hasTest && ! testOff)
        {
            const auto bpm = test.getProperty ("bpm", 120), play = test.getProperty ("play", false);

            if (! test.isObject() || ! isNumber (bpm) || (double) bpm < minBpm || (double) bpm > maxBpm || ! play.isBool())
                return fail ("test must be {bpm (20 to 999), play (true or false)} or false to stop the test app");

            if (! enabled)
                return fail ("Ableton Link is off (abletonLink {enabled: true})");

            if (peers > 0 && session->test == nullptr)
                return fail ("other apps are in the Link session: the test app would change their tempo");

            testBpm = bpm;
            testPlay = play;
        }

        if (cmd.hasProperty ("enabled") || cmd.hasProperty ("startStop") || cmd.hasProperty ("lead"))
        {
            auto o = new juce::DynamicObject();
            o->setProperty ("enabled", enabled);
            o->setProperty ("startStop", startStop);
            o->setProperty ("lead", lead);

            if (! settingsFile (ctx).replaceWithText (juce::JSON::toString (juce::var (o))))
                return fail ("cannot write " + settingsFile (ctx).getFullPathName());

            if (lead && ! savedLead && session != nullptr)
                session->ledBpm = 0.0;

            savedStartStop = startStop;
            savedLead = lead;

            if (enabled)
                start (ctx, startStop, lead);
            else
                linkShutdown();
        }

        if (session != nullptr)
        {
            if (hasTempo)
                session->sendTempo (tempo);

            if (testOff)
            {
                session->test.reset();
            }
            else if (hasTest)
            {
                if (session->test == nullptr)
                    session->test = std::make_unique<TestApp>();

                session->test->set (testBpm, testPlay);
            }
        }

        linkApply (ctx);
        return info (ctx);
    }

    void linkApply (DawdContext& ctx)
    {
        // While playing the audio thread does it
        if (session == nullptr || ctx.edit == nullptr || ctx.edit->getTransport().isPlaying())
            return;

        const double bpm = songBpm (ctx);

        if (session->link.numPeers() == 0)
        {
            if (std::abs (session->link.captureAppSessionState().tempo() - bpm) > 0.01)
                session->sendTempo (bpm);
        }
        else if (session->lead && std::abs (session->ledBpm - bpm) > 0.01)
        {
            session->sendTempo (bpm);
            session->ledBpm = bpm;
        }
    }

    void linkTransportChanged (DawdContext& ctx, const juce::var& cmd)
    {
        if (session == nullptr || ! session->startStop || ctx.edit == nullptr || cmd.hasProperty ("link"))
            return;

        const bool playing = ctx.edit->getTransport().isPlaying();
        auto s = session->link.captureAppSessionState();

        if (s.isPlaying() != playing)
        {
            s.setIsPlaying (playing, session->link.clock().micros());
            session->link.commitAppSessionState (s);
        }
    }

    double linkPlaybackSpeed() { return session != nullptr ? session->speed.load() : 1.0; }

    void linkPlaybackBlock (te::EditPlaybackContext& epc, te::TimePosition pos)
    {
        const juce::SpinLock::ScopedTryLockType l (sessionLock);

        if (! l.isLocked())
            return;

        if (session != nullptr)
            session->block (epc, pos);
        else
            epc.setTempoAdjustment (0.0);   // Link may have gone off at another speed
    }
#else
    void linkStartup (DawdContext&) {}
    void linkShutdown() {}
    void linkApply (DawdContext&) {}
    void linkTransportChanged (DawdContext&, const juce::var&) {}
    double linkPlaybackSpeed() { return 1.0; }
    void linkPlaybackBlock (te::EditPlaybackContext&, te::TimePosition) {}

    juce::var linkSettings (DawdContext&, const juce::var& cmd)
    {
        for (auto* k : { "enabled", "startStop", "lead", "tempo", "test" })
            if (cmd.hasProperty (k))
                return fail ("this unidaw is built without Ableton Link: run tools/fetch_ml.sh and build again");

        return resultObj (true, { { "available", false }, { "enabled", false } });
    }
#endif
}
