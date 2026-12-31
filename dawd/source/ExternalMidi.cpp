#include "ExternalMidi.h"
#include "PluginSettings.h"
#include "Routing.h"

#include <condition_variable>
#include <deque>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

namespace dawd
{
    namespace ump = juce::universal_midi_packets;

    namespace
    {
        const juce::Identifier portProp ("port"), channelProp ("channel"), protocolProp ("protocol"),
                               delayProp ("delayMs"), namesProp ("ccNames");

        // Per-note messages of MIDI 2.0: numbers and format as in ni-midi2
        // (registered_per_note_controller::brightness, registered_parameter_number::
        // per_note_pitch_bend_sensitivity, pitch_7_25) and alsa/ump_msg.h
        constexpr uint8_t slideController = 74;
        constexpr uint8_t noteBendRangeIndex = 7;                  // registered controller 0/7
        constexpr uint32_t noteBendRange = 48u << 25;              // 48 semitones, 7.25 fixed point
        constexpr std::byte detachAndReset { 0x03 };

        double nowMs()   { return juce::Time::getMillisecondCounterHiRes(); }

        uint32_t midi1Word (int status, int channel, int d1, int d2)
        {
            return 0x20000000u | (uint32_t) (status | channel) << 16 | (uint32_t) (d1 & 127) << 8 | (uint32_t) (d2 & 127);
        }

        struct Port
        {
            juce::String name;
            ump::EndpointId id;
            int group = 0;
            bool midi2 = false;
        };

        bool loopbackOnly = false;   // test instance (DawdContext::midiLoopbackOnly)

        // Asks the blocks: for a MIDI 1.0 port with input and output JUCE says
        // hasDestination() = false (makeProxyEndpoint, juce_UMPIOHelpers.cpp)
        bool canReceive (const ump::EndpointId& id, const ump::StaticDeviceInfo& info, const std::optional<ump::Endpoint>& endpoint)
        {
           #if JUCE_LINUX
            // The system client of ALSA: its "Timer" is input and output, but no device
            if (id.get (ump::IOKind::dst).startsWith ("0-"))
                return false;
           #endif

            if (! endpoint.has_value() || endpoint->getBlocks().empty())
                return info.hasDestination();

            const auto blocks = endpoint->getBlocks();
            return std::any_of (blocks.begin(), blocks.end(), [] (auto& b) { return b.getDirection() != ump::BlockDirection::sender; });
        }

        // A port per receiving function block of a MIDI 2.0 endpoint, else one
        // per endpoint; equal names get a number
        std::vector<Port> findPorts()
        {
            std::vector<Port> out;
            auto* endpoints = ump::Endpoints::getInstance();

            if (endpoints == nullptr)
                return out;

            auto add = [&] (juce::String name, const ump::EndpointId& id, int group, bool midi2)
            {
                // A test instance: the loopback and the receiver of its test (tests/midi2_sink.py)
                if (name.isEmpty() || (loopbackOnly && ! isMidiLoopbackPort (name) && ! name.startsWith ("unidaw test")))
                    return;

                const auto base = name;

                for (int n = 2; std::any_of (out.begin(), out.end(), [&] (auto& p) { return p.name == name; }); ++n)
                    name = base + " (" + juce::String (n) + ")";

                out.push_back ({ name, id, group, midi2 });
            };

            for (auto& id : endpoints->getEndpoints())
            {
                const auto info = endpoints->getStaticDeviceInfo (id);
                const auto endpoint = endpoints->getEndpoint (id);

                if (! info.has_value() || ! canReceive (id, *info, endpoint))
                    continue;

                const bool midi2 = info->getTransport() == ump::Transport::ump && endpoint.has_value() && endpoint->hasMidi2Support();
                auto name = endpoint.has_value() && endpoint->getName().isNotEmpty() ? endpoint->getName() : info->getName();

                std::vector<ump::Block> receiving;

                if (midi2)
                    for (auto& b : endpoint->getBlocks())
                        if (b.isEnabled() && b.getDirection() != ump::BlockDirection::sender)
                            receiving.push_back (b);

                if (receiving.size() < 2)
                    add (name, id, receiving.empty() ? 0 : (int) receiving[0].getFirstGroup(), midi2);
                else
                    for (auto& b : receiving)
                        add (name + " / " + b.getName(), id, (int) b.getFirstGroup(), midi2);
            }

            return out;
        }

        struct Event
        {
            double due = 0.0;
            uint32_t words[2] {};
            int size = 0;          // 0 = silence: note-offs for everything held
        };
    }

    //==============================================================================
    // From the audio thread (push) over a FIFO to the sender thread, which waits
    // until an event is due. What sounds at the device is known where it is sent.
    class ExternalMidiStream
    {
    public:
        std::atomic<bool> midi2 { false };     // protocol in use
        std::atomic<int> group { 0 };
        std::atomic<bool> silence { false };   // message thread: drop what waits, note-offs now
        std::atomic<double> lastBlock { 0.0 };

        void push (const Event& e)
        {
            const auto scope = fifo.write (1);

            if (scope.blockSize1 > 0)
                events[(size_t) scope.startIndex1] = e;
            else if (scope.blockSize2 > 0)
                events[(size_t) scope.startIndex2] = e;
        }

        // Message thread
        void setOutput (ump::Output o)
        {
            sendSilence();
            const std::lock_guard<std::mutex> l (outputLock);
            std::swap (output, o);
        }

        bool connected() const
        {
            const std::lock_guard<std::mutex> l (outputLock);
            return output.isAlive();
        }

        // Sender thread; returns when the next event is due (ms), < 0 = none
        double run (double now)
        {
            {
                const auto scope = fifo.read (fifo.getNumReady());
                scope.forEach ([&] (int i) { waiting.push_back (events[(size_t) i]); });
            }

            if (silence.exchange (false))
            {
                waiting.clear();
                sendSilence();
            }

            while (! waiting.empty() && waiting.front().due <= now)
            {
                const auto e = waiting.front();
                waiting.pop_front();

                if (e.size == 0)
                    sendSilence();
                else
                    sendNow (e);
            }

            return waiting.empty() ? -1.0 : waiting.front().due;
        }

        void sendSilence()
        {
            const std::lock_guard<std::mutex> l (outputLock);
            const auto notes = std::exchange (held, {});
            const auto sustained = std::exchange (pedals, {});

            for (auto [kind, group4, channel, note] : notes)
            {
                Event e;
                e.words[0] = kind == 4 ? 0x40000000u : 0x20000000u;
                e.words[0] |= (uint32_t) group4 << 24 | (uint32_t) (0x80 | channel) << 16 | (uint32_t) note << 8;
                e.size = kind == 4 ? 2 : 1;
                write (e);
            }

            for (auto [kind, group4, channel] : sustained)
            {
                Event e;
                e.words[0] = (kind == 4 ? 0x40000000u : 0x20000000u) | (uint32_t) group4 << 24
                             | (uint32_t) (0xb0 | channel) << 16 | 64u << 8;
                e.size = kind == 4 ? 2 : 1;
                write (e);
            }
        }

    private:
        void sendNow (const Event& e)
        {
            const std::lock_guard<std::mutex> l (outputLock);
            const auto w = e.words[0];
            const int kind = (int) (w >> 28), group4 = (int) (w >> 24 & 15), status = (int) (w >> 20 & 15),
                      channel = (int) (w >> 16 & 15), d1 = (int) (w >> 8 & 127);

            if (status == 9)
                held.insert ({ kind, group4, channel, d1 });
            else if (status == 8)
                held.erase ({ kind, group4, channel, d1 });
            else if (status == 0xb && d1 == 64)
            {
                if (kind == 4 ? (e.words[1] >> 31) != 0 : (w & 127) >= 64)
                    pedals.insert ({ kind, group4, channel });
                else
                    pedals.erase ({ kind, group4, channel });
            }

            write (e);
        }

        void write (const Event& e)   // outputLock is held
        {
            if (output.isAlive())
                output.send (ump::Iterator (e.words, (size_t) e.size),
                             ump::Iterator (e.words + e.size, 0));
        }

        static constexpr int capacity = 4096;
        juce::AbstractFifo fifo { capacity };
        std::array<Event, (size_t) capacity> events;

        std::deque<Event> waiting;                              // sender thread
        std::set<std::tuple<int, int, int, int>> held;          // kind, group, channel, note
        std::set<std::tuple<int, int, int>> pedals;             // sustain down
        mutable std::mutex outputLock;
        ump::Output output;
    };

    namespace
    {
        // Ports and the sender thread; lives on the message thread
        class Hub : private juce::Timer
        {
        public:
            static std::unique_ptr<Hub>& instance()
            {
                static std::unique_ptr<Hub> hub;
                return hub;
            }

            Hub()
            {
                if (auto* endpoints = ump::Endpoints::getInstance())
                    session = endpoints->makeSession ("unidaw");

                sender = std::thread ([this] { run(); });
                startTimer (2000);
            }

            ~Hub() override
            {
                stopTimer();
                stop = true;
                sender.join();

                for (auto& [s, wanted] : streams)
                {
                    s->silence = true;
                    s->run (nowMs());
                    s->setOutput ({});
                }
            }

            bool hasModules()
            {
                const std::lock_guard<std::mutex> l (lock);
                return ! streams.empty();
            }

            void add (std::shared_ptr<ExternalMidiStream> s)
            {
                const std::lock_guard<std::mutex> l (lock);
                streams[std::move (s)] = {};
            }

            void remove (const std::shared_ptr<ExternalMidiStream>& s)
            {
                s->silence = true;
                s->run (nowMs());        // under the lock below nobody else runs it
                s->setOutput ({});
                streams.erase (s);
            }

            void removeLocked (const std::shared_ptr<ExternalMidiStream>& s)
            {
                const std::lock_guard<std::mutex> l (lock);
                remove (s);
            }

            void connect (const std::shared_ptr<ExternalMidiStream>& s, const juce::String& port, const juce::String& protocol)
            {
                const std::lock_guard<std::mutex> l (lock);
                auto it = streams.find (s);

                if (it == streams.end())
                    return;

                const bool samePort = it->second.port == port && s->connected();
                it->second = { port, protocol };

                if (! samePort)
                    s->setOutput ({});

                open (*s, it->second);
            }

            int portListSeq() const    { return portSeq; }

        private:
            struct Wanted { juce::String port, protocol; };

            void open (ExternalMidiStream& s, const Wanted& wanted)
            {
                if (wanted.port.isEmpty() || ! session.has_value())
                    return;

                for (auto& p : findPorts())
                    if (p.name == wanted.port)
                    {
                        const bool midi2 = wanted.protocol == "auto" ? p.midi2 : wanted.protocol == "MIDI 2.0";

                        if (s.midi2.exchange (midi2) != midi2)
                            s.silence = true;

                        s.group = p.group;

                        if (! s.connected())
                        {
                            // A dead output keeps its ALSA port in the session, and a device
                            // that comes back under the same address would get that one
                            for (auto& [other, w] : streams)
                                if (! other->connected())
                                    other->setOutput ({});

                            s.setOutput (session->connectOutput (p.id));
                            std::cerr << "[externalMidi] " << (s.connected() ? "connected: " : "cannot open: ") << p.name << "\n";
                        }

                        return;
                    }
            }

            // A device that was switched on or plugged in again, and a changed list of ports
            void timerCallback() override
            {
                if (auto now = externalMidiPorts(); now != ports)
                {
                    ports = now;
                    ++portSeq;
                }

                const std::lock_guard<std::mutex> l (lock);

                for (auto& [s, wanted] : streams)
                    if (wanted.port.isNotEmpty() && ! s->connected())
                        open (*s, wanted);
            }

            void run()
            {
                juce::Thread::setCurrentThreadName ("external MIDI");

                while (! stop)
                {
                    double wait = 20.0;

                    {
                        const std::lock_guard<std::mutex> l (lock);
                        const auto now = nowMs();

                        for (auto& [s, wanted] : streams)
                        {
                            if (const auto next = s->run (now); next >= 0.0)
                                wait = juce::jlimit (0.1, wait, next - now);

                            if (now - s->lastBlock.load() < 1000.0)
                                wait = juce::jmin (wait, 1.0);
                        }
                    }

                    std::this_thread::sleep_for (std::chrono::duration<double, std::milli> (wait));
                }
            }

            std::optional<ump::Session> session;
            juce::StringArray ports = externalMidiPorts();   // message thread, as portSeq
            int portSeq = 0;
            std::mutex lock;
            std::map<std::shared_ptr<ExternalMidiStream>, Wanted> streams;
            std::atomic<bool> stop { false };
            std::thread sender;
        };
    }

    //==============================================================================
    const char* ExternalMidiPlugin::xmlTypeName = "dawdExternalMidi";

    ExternalMidiPlugin::ExternalMidiPlugin (te::PluginCreationInfo info)
        : te::Plugin (info), stream (std::make_shared<ExternalMidiStream>())
    {
        auto& hub = Hub::instance();

        if (hub == nullptr)
            hub = std::make_unique<Hub>();

        hub->add (stream);
        load();
    }

    ExternalMidiPlugin::~ExternalMidiPlugin()
    {
        notifyListenersOfDeletion();

        if (auto& hub = Hub::instance())
            hub->removeLocked (stream);
    }

    juce::String ExternalMidiPlugin::port() const      { return state.getProperty (portProp).toString(); }
    int ExternalMidiPlugin::channel() const            { return juce::jlimit (1, 16, (int) state.getProperty (channelProp, 1)); }
    juce::String ExternalMidiPlugin::protocol() const  { return state.getProperty (protocolProp, "auto").toString(); }
    int ExternalMidiPlugin::delayMs() const            { return juce::jlimit (0, 500, (int) state.getProperty (delayProp, 0)); }

    bool ExternalMidiPlugin::playsMidi2() const        { return stream->connected() && stream->midi2; }

    void ExternalMidiPlugin::setPort (const juce::String& p)      { state.setProperty (portProp, p, nullptr); load(); }
    void ExternalMidiPlugin::setChannel (int c)                   { state.setProperty (channelProp, c, nullptr); load(); }
    void ExternalMidiPlugin::setProtocol (const juce::String& p)  { state.setProperty (protocolProp, p, nullptr); load(); }
    void ExternalMidiPlugin::setDelayMs (int ms)                  { state.setProperty (delayProp, ms, nullptr); load(); }

    std::map<int, juce::String> ExternalMidiPlugin::controllerNames() const
    {
        std::map<int, juce::String> out;

        const auto names = juce::JSON::parse (state.getProperty (namesProp).toString());

        if (auto* o = names.getDynamicObject())
            for (auto& p : o->getProperties())
                out[p.name.toString().getIntValue()] = p.value.toString();

        return out;
    }

    void ExternalMidiPlugin::setControllerNames (const std::map<int, juce::String>& names)
    {
        auto* o = new juce::DynamicObject();
        const juce::var v (o);

        for (auto& [cc, name] : names)
            o->setProperty (juce::String (cc), name);

        if (names.empty())
            state.removeProperty (namesProp, nullptr);
        else
            state.setProperty (namesProp, juce::JSON::toString (v, true), nullptr);
    }

    juce::var ExternalMidiPlugin::status() const
    {
        auto* o = new juce::DynamicObject();
        const juce::var v (o);
        const bool on = stream->connected();
        o->setProperty ("port", port());
        o->setProperty ("connected", on);

        if (on)
            o->setProperty ("protocol", stream->midi2 ? "MIDI 2.0" : "MIDI 1.0");

        o->setProperty ("channel", channel());

        if (const auto names = controllerNames(); ! names.empty())
        {
            auto* n = new juce::DynamicObject();

            for (auto& [cc, name] : names)
                n->setProperty (juce::String (cc), name);

            o->setProperty ("controllers", juce::var (n));
        }

        return v;
    }

    void ExternalMidiPlugin::load()
    {
        if (outChannel.exchange (channel() - 1) != channel() - 1)
            stream->silence = true;

        delay = (double) delayMs();

        if (auto& hub = Hub::instance())
            hub->connect (stream, port(), protocol());
    }

    void ExternalMidiPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        for (auto& p : { portProp, channelProp, protocolProp, delayProp, namesProp, readsMpeProperty })
            if (v.hasProperty (p))
                state.setProperty (p, v.getProperty (p), nullptr);
            else
                state.removeProperty (p, nullptr);

        load();
    }

    void ExternalMidiPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        clock = 0.0;
        expressionReady = false;
        members.fill ({});
    }

    void ExternalMidiPlugin::deinitialise()
    {
        stream->silence = true;
    }

    void ExternalMidiPlugin::send (uint32_t word, double due)
    {
        Event e;
        e.due = due;
        e.words[0] = word | (uint32_t) stream->group.load() << 24;
        e.size = 1;
        stream->push (e);
    }

    void ExternalMidiPlugin::send (uint32_t word1, uint32_t word2, double due)
    {
        Event e;
        e.due = due;
        e.words[0] = word1 | (uint32_t) stream->group.load() << 24;
        e.words[1] = word2;
        e.size = 2;
        stream->push (e);
    }

    void ExternalMidiPlugin::convert (const juce::MidiMessage& m, double due)
    {
        const auto* raw = m.getRawData();
        const int size = m.getRawDataSize(), status = raw[0] & 0xf0, in = raw[0] & 0x0f;

        if (status < 0x80 || status >= 0xf0)
            return;     // sysex and clock: not from a track

        const int d1 = size > 1 ? raw[1] : 0, d2 = size > 2 ? raw[2] : 0;
        const auto out = (uint8_t) outChannel.load();
        const bool midi2 = stream->midi2;

        // Channel 1 = plain notes and controllers, 2-16 = MPE, one per note
        if (in == 0)
        {
            const auto word = midi1Word (status, out, d1, d2);

            if (! midi2)
                send (word, due);
            else
                translator.dispatch (ump::View (&word), [&] (const ump::View& v) { send (v[0], v[1], due); });

            return;
        }

        if (! midi2)
        {
            // Tells the device to play MPE: lower zone, 15 channels (registered
            // parameter 6 on channel 1), bend range 48 as the clip sends it
            if (status == 0x90 && ! expressionReady)
            {
                expressionReady = true;

                for (auto [cc, value] : { std::pair (101, 0), std::pair (100, 6), std::pair (6, 15) })
                    send (midi1Word (0xb0, 0, cc, value), due);

                for (auto [cc, value] : { std::pair (101, 0), std::pair (100, 0), std::pair (6, 48), std::pair (38, 0) })
                    send (midi1Word (0xb0, 1, cc, value), due);
            }

            send (midi1Word (status, in, d1, d2), due);
            return;
        }

        auto& member = members[(size_t) in];
        auto packet = [&] (const ump::PacketX2& p) { send (p[0], p[1], due); };
        const auto scale32 = [] (int v) { return ump::Conversion::scaleTo32 ((uint8_t) v); };
        const auto scaleBend = [] (int v) { return ump::Conversion::scaleTo32 ((uint16_t) v); };
        const auto note = (uint8_t) juce::jmax (0, member.note);

        if (status == 0x90 && d2 > 0)
        {
            const auto key = (uint8_t) d1;

            if (! expressionReady)
            {
                expressionReady = true;
                packet (ump::Factory::makeRegisteredControllerV2 (0, out, 0, noteBendRangeIndex, noteBendRange));
            }

            // Expression at the start lies before the note-on; a note of the same
            // pitch that still rings keeps its own (detach)
            member.note = d1;
            packet (ump::Factory::makePerNoteManagementV2 (0, out, key, detachAndReset));
            packet (ump::Factory::makePerNotePitchBendV2 (0, out, key, scaleBend (member.bend)));
            packet (ump::Factory::makeRegisteredPerNoteControllerV2 (0, out, key, slideController, scale32 (member.slide)));
            packet (ump::Factory::makeNoteOnV2 (0, out, key, ump::Factory::NoteAttributeKind::none,
                                                ump::Conversion::scaleTo16 ((uint8_t) d2), 0));

            if (member.pressure > 0)
                packet (ump::Factory::makePolyPressureV2 (0, out, key, scale32 (member.pressure)));
        }
        else if (status == 0x80 || status == 0x90)
        {
            packet (ump::Factory::makeNoteOffV2 (0, out, (uint8_t) d1, ump::Factory::NoteAttributeKind::none,
                                                 ump::Conversion::scaleTo16 ((uint8_t) (status == 0x80 ? d2 : 64)), 0));

            if (member.note == d1)
                member.note = -1;
        }
        else if (status == 0xe0)
        {
            member.bend = d2 << 7 | d1;

            if (member.note >= 0)
                packet (ump::Factory::makePerNotePitchBendV2 (0, out, note, scaleBend (member.bend)));
        }
        else if (status == 0xd0)
        {
            member.pressure = d1;

            if (member.note >= 0)
                packet (ump::Factory::makePolyPressureV2 (0, out, note, scale32 (d1)));
        }
        else if (status == 0xb0 && d1 == slideController)
        {
            member.slide = d2;

            if (member.note >= 0)
                packet (ump::Factory::makeRegisteredPerNoteControllerV2 (0, out, note, slideController, scale32 (d2)));
        }
    }

    void ExternalMidiPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        // The device sounds outside: silence here, also in a render
        if (fc.destBuffer != nullptr)
            fc.destBuffer->clear (fc.bufferStartSample, fc.bufferNumSamples);

        if (fc.isRendering || fc.bufferForMidiMessages == nullptr)
            return;

        // Blocks arrive with jitter, the notes must not: the clock runs with the
        // samples and follows the real time slowly. One block ahead, so that no
        // event is late already
        const auto now = nowMs(), length = 1000.0 * fc.bufferNumSamples / sampleRate;

        if (std::abs (now - clock) > 50.0 + 2.0 * length)
            clock = now;

        clock += 0.02 * (now - clock);
        const auto start = clock + length + delay;
        clock += length;
        stream->lastBlock = now;

        auto& midi = *fc.bufferForMidiMessages;

        // Stop or a jump of the playhead: nothing may hang at the device
        if (midi.isAllNotesOff)
        {
            Event e;
            e.due = start;
            stream->push (e);
            expressionReady = false;

            for (auto& m : members)
                m.note = -1;
        }

        for (auto& m : midi)
            convert (m, start + 1000.0 * juce::jmax (0.0, m.getTimeStamp() + fc.midiBufferOffset));

        midi.clear();   // an instrument passes no MIDI on
    }

    //==============================================================================
    void registerExternalMidiPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<ExternalMidiPlugin>();
    }

    void externalMidiStartup (DawdContext& ctx)
    {
        loopbackOnly = ctx.midiLoopbackOnly;
    }

    void externalMidiShutdown()
    {
        Hub::instance().reset();
    }

    juce::StringArray externalMidiPorts()
    {
        juce::StringArray names;

        for (auto& p : findPorts())
            names.add (p.name);

        return names;
    }

    int externalMidiPortSeq()
    {
        auto& hub = Hub::instance();
        return hub != nullptr ? hub->portListSeq() : 0;
    }

    juce::var externalMidiConnections (te::Edit& edit)
    {
        auto& hub = Hub::instance();

        if (hub == nullptr || ! hub->hasModules())
            return {};

        juce::var out;

        for (auto& id : moduleIds (edit))
            if (auto* m = findModuleTrack (edit, id))
                if (auto* p = dynamic_cast<ExternalMidiPlugin*> (modulePlugin (*m)))
                {
                    if (out.isVoid())
                        out = new juce::DynamicObject();

                    auto* device = new juce::DynamicObject();
                    device->setProperty ("port", p->port());
                    device->setProperty ("protocol", p->status().getProperty ("protocol", ""));
                    out.getDynamicObject()->setProperty (id, juce::var (device));
                }

        return out;
    }

    ExternalMidiPlugin* externalMidiOf (te::Edit& edit, te::AudioTrack& track, juce::String* moduleId)
    {
        for (auto& id : instrumentsOf (edit, track))
            if (auto* m = findModuleTrack (edit, id))
                if (auto* p = dynamic_cast<ExternalMidiPlugin*> (modulePlugin (*m)))
                {
                    if (moduleId != nullptr)
                        *moduleId = id;

                    return p;
                }

        return nullptr;
    }

    juce::String externalMidiRenderNote (te::Edit& edit)
    {
        juce::StringArray names;

        for (auto* t : userTracks (edit))
            if (laneGroupOf (*t) == nullptr && externalMidiOf (edit, *t) != nullptr)
                names.add (t->getName());

        return names.isEmpty() ? juce::String()
                               : names.joinIntoString (", ") + juce::String::fromUTF8 (" plays an external MIDI device: its sound is not in the file — "
                                                                                      "record the audio output of the device onto an audio track");
    }
}
