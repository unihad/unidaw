#include "RecordedExpression.h"
#include "PluginSettings.h"

#include <array>
#include <mutex>
#include <set>

namespace dawd
{
    namespace ump = juce::universal_midi_packets;

    namespace
    {
        // The per-note messages of a MIDI 2.0 device as an MPE stream: a member
        // channel (2-16) per sounding note, bend range 48. So both kinds of
        // keyboards take the same way into the clip (readMpeNotes).
        class PerNoteReader
        {
        public:
            void clear()   { messages.clear(); perNote = false; }

            void read (const uint32_t* w, int group, double time)
            {
                if ((w[0] >> 28) != 4 || (int) (w[0] >> 24 & 15) != group)
                    return;

                const int status = (int) (w[0] >> 20 & 15), channel = (int) (w[0] >> 16 & 15),
                          note = (int) (w[0] >> 8 & 127), index = (int) (w[0] & 255);
                auto& n = notes[(size_t) channel][(size_t) note];

                auto change = [&] (float Values::* what, double value)
                {
                    perNote = true;
                    n.now.*what = (float) value;

                    if (n.member > 0 && ! n.detached)
                        send (n, what, time);
                };

                if (status == 9)
                {
                    release (n, note, time);

                    // The channel that has been free the longest; none free
                    // (more than 15 notes at once): this note stays without
                    // expression, on the master channel
                    n.member = 0;

                    for (int ch = 2; ch <= 16; ++ch)
                        if (! busy[(size_t) ch] && (n.member == 0 || freeSince[(size_t) ch] < freeSince[(size_t) n.member]))
                            n.member = ch;

                    if (n.member == 0)
                        n.member = 1;

                    busy[(size_t) n.member] = true;
                    n.detached = false;

                    for (auto what : { &Values::bend, &Values::pressure, &Values::slide })
                        send (n, what, time);

                    messages.push_back ({ juce::MidiMessage::noteOn (n.member, note, (juce::uint8) juce::jmax (1u, w[1] >> 25)), time });
                }
                else if (status == 8)
                {
                    release (n, note, time);
                }
                else if (status == 6)                                   // per-note pitch bend
                {
                    change (&Values::bend, ((double) w[1] - 2147483648.0) / 2147483648.0 * range[(size_t) channel]);
                }
                else if (status == 10)                                  // pressure of a key
                {
                    change (&Values::pressure, (double) w[1] / 4294967295.0);
                }
                else if (status == 0 && index == 74)                    // registered per-note controller: brightness
                {
                    change (&Values::slide, (double) w[1] / 4294967295.0);
                }
                else if (status == 2 && note == 0 && index == 7)        // range of the per-note bend, 7.25 fixed point
                {
                    range[(size_t) channel] = (double) w[1] / (double) (1u << 25);
                }
                else if (status == 15)                                  // per-note management
                {
                    if ((index & 2) != 0)
                        n.detached = true;

                    if ((index & 1) != 0)
                    {
                        const Values rest;

                        for (auto what : { &Values::bend, &Values::pressure, &Values::slide })
                            if (! juce::exactlyEqual (n.now.*what, rest.*what))
                                change (what, rest.*what);
                    }
                }
            }

            std::vector<juce::MidiMessage> messages;
            bool perNote = false;   // the device sent expression, not only notes

        private:
            struct Values { float bend = 0.0f, pressure = 0.0f, slide = 0.5f; };
            struct Note { Values now; int member = 0; bool detached = false; };

            void send (const Note& n, float Values::* what, double time)
            {
                const auto v = n.now.*what;

                if (n.member == 1)
                    return;

                if (what == &Values::bend)
                    messages.push_back ({ juce::MidiMessage::pitchWheel (n.member, juce::jlimit (0, 16383, juce::roundToInt (8192.0f + v / 48.0f * (v > 0.0f ? 8191.0f : 8192.0f)))), time });
                else if (what == &Values::pressure)
                    messages.push_back ({ juce::MidiMessage::channelPressureChange (n.member, juce::roundToInt (v * 127.0f)), time });
                else
                    messages.push_back ({ juce::MidiMessage::controllerEvent (n.member, 74, juce::roundToInt (v * 127.0f)), time });
            }

            void release (Note& n, int note, double time)
            {
                if (n.member == 0)
                    return;

                messages.push_back ({ juce::MidiMessage::noteOff (n.member, note), time });
                busy[(size_t) n.member] = false;
                freeSince[(size_t) n.member] = time;
                n.member = 0;
                n.now.pressure = 0.0f;   // the key is up
            }

            std::array<std::array<Note, 128>, 16> notes;
            std::array<double, 16> range = [] { std::array<double, 16> r; r.fill (48.0); return r; }();
            std::array<bool, 17> busy {};
            std::array<double, 17> freeSince {};
        };

        // Listens to one MIDI input
        class Watcher : private te::PhysicalMidiInputDevice::Listener,
                        private ump::Consumer
        {
        public:
            Watcher (std::shared_ptr<te::MidiInputDevice> d, std::optional<ump::Session>& session)
                : device (d)
            {
                if (session.has_value())
                    connectMidi2 (*d, *session);

                static_cast<te::PhysicalMidiInputDevice&> (*d).addListener (this);
            }

            ~Watcher() override
            {
                if (input.isAlive())
                    input.removeConsumer (*this);

                device->setLiveNoteTargets ({});
                static_cast<te::PhysicalMidiInputDevice&> (*device).removeListener (this);
            }

            bool listensTo (const te::InputDevice& d) const   { return device.get() == &d; }
            bool gone() const                                 { return device.use_count() == 1; }
            bool readsPerNote() const                         { return input.isAlive(); }

            // The tracks that hear the notes of this keyboard as MPE
            void playLive (std::vector<te::MidiInputDevice::LiveNoteTarget> targets)
            {
                if (targets == liveTargets)
                    return;

                liveTargets = targets;
                device->setLiveNoteTargets (std::move (targets));
            }

            void begin()
            {
                const std::lock_guard<std::mutex> l (lock);
                messages.clear();
                perNote.clear();
                recording = true;
                rangeAtStart = range;
            }

            void cancel()
            {
                const std::lock_guard<std::mutex> l (lock);
                recording = false;
            }

            // toSong: time of a message -> song seconds
            RecordedExpression end (te::Edit& edit, const std::function<double (double)>& toSong)
            {
                std::vector<juce::MidiMessage> played;
                RecordedExpression out;
                int bendRange = 48;

                {
                    const std::lock_guard<std::mutex> l (lock);
                    recording = false;
                    out.mpe = playedMpe();

                    if (out.mpe)
                    {
                        played = std::move (messages);
                        bendRange = rangeAtStart;
                    }
                    else if (perNote.perNote)
                    {
                        played = std::move (perNote.messages);
                    }

                    messages.clear();
                    perNote.clear();
                }

                if (played.empty())
                    return out;

                juce::MidiMessageSequence stream, rest;
                const double first = toSong (played.front().getTimeStamp());

                for (auto [controller, value] : { std::pair { 101, 0 }, { 100, 0 }, { 6, bendRange }, { 101, 127 }, { 100, 127 } })
                    stream.addEvent (juce::MidiMessage (juce::MidiMessage::controllerEvent (2, controller, value), first));

                for (auto& m : played)
                    if (! m.isSysEx() && m.getChannel() > 0)
                        stream.addEvent (juce::MidiMessage (m, toSong (m.getTimeStamp())));

                out.notes = readMpeNotes (edit, stream, rest);

                if (out.mpe)
                    for (auto* e : rest)
                        if (const auto& m = e->message; m.getChannel() == 1 && (m.isPitchWheel() || m.isChannelPressure() || m.isControllerOfType (74)))
                            out.master.addEvent (m);

                return out;
            }

        private:
            // The legacy input of the engine gives the address of the device;
            // only a MIDI 2.0 device gets the second connection
            void connectMidi2 (te::MidiInputDevice& d, ump::Session& session)
            {
                auto* endpoints = ump::Endpoints::getInstance();

                for (auto& info : juce::MidiInput::getAvailableDevices())
                {
                    if ("midiin_" + juce::String::toHexString (info.identifier.hashCode()) != d.getDeviceID())
                        continue;

                    const auto port = juce::MidiInput::openDevice (info.identifier, nullptr);

                    if (port == nullptr)
                        return;

                    const auto id = port->getEndpointId();
                    const auto device2 = endpoints->getStaticDeviceInfo (id);
                    const auto endpoint = endpoints->getEndpoint (id);

                    if (! device2.has_value() || device2->getTransport() != ump::Transport::ump
                        || ! endpoint.has_value() || ! endpoint->hasMidi2Support())
                        return;

                    group = port->getGroup();
                    input = session.connectInput (id, ump::PacketProtocol::MIDI_2_0);

                    if (input.isAlive())
                        input.addConsumer (*this);

                    return;
                }
            }

            // Two or more of the channels 2-16 with notes and none on channel 1,
            // or notes on them after the device announced an MPE zone
            bool playedMpe() const
            {
                std::set<int> channels;

                for (auto& m : messages)
                    if (m.isNoteOn())
                        channels.insert (m.getChannel());

                if (zone)
                    return ! channels.empty() && *channels.rbegin() > 1;

                return channels.size() >= 2 && *channels.begin() > 1;
            }

            // MIDI thread, as the engine gets the messages
            void handleIncomingMidiMessage (const juce::MidiMessage& m) override
            {
                const std::lock_guard<std::mutex> l (lock);

                if (m.isController())
                {
                    auto& [msb, lsb] = parameter[(size_t) m.getChannel()];
                    const int cc = m.getControllerNumber(), value = m.getControllerValue();

                    if (cc == 101)
                        msb = value;
                    else if (cc == 100)
                        lsb = value;
                    else if (cc == 6 && msb == 0 && lsb == 6 && m.getChannel() == 1)
                    {
                        zone = value > 0;
                        range = 48;
                    }
                    else if (cc == 6 && msb == 0 && lsb == 0 && m.getChannel() > 1)
                        range = value;
                }

                if (recording)
                    messages.push_back (m);
            }

            void consume (ump::Iterator b, ump::Iterator e, double time) override
            {
                std::vector<juce::MidiMessage> live;

                {
                    const std::lock_guard<std::mutex> l (lock);

                    for (auto it = b; it != e; ++it)
                    {
                        const auto* words = (*it).data();
                        const auto before = (std::ptrdiff_t) perNote.messages.size();
                        perNote.read (words, group, time);

                        // The engine leaves only the notes of channel 1 to us: on the
                        // others they may be the MPE of the keyboard itself
                        if ((words[0] >> 16 & 15) == 0)
                            live.insert (live.end(), perNote.messages.begin() + before, perNote.messages.end());
                    }

                    if (! recording)
                        perNote.messages.clear();   // only the state counts
                }

                for (auto& m : live)
                    device->sendLiveNoteMessage (m);
            }

            // Kept until the engine has let go of it (gone), so that it never
            // ends on the MIDI thread
            const std::shared_ptr<te::MidiInputDevice> device;
            std::vector<te::MidiInputDevice::LiveNoteTarget> liveTargets;   // message thread
            std::mutex lock;
            bool recording = false;
            std::vector<juce::MidiMessage> messages;
            std::array<std::pair<int, int>, 17> parameter = [] { std::array<std::pair<int, int>, 17> p; p.fill ({ 127, 127 }); return p; }();
            bool zone = false;                    // MPE configuration message seen
            int range = 48, rangeAtStart = 48;    // bend range of the member channels
            ump::Input input;
            int group = 0;
            PerNoteReader perNote;
        };

        // One watcher per open MIDI input, on the message thread. Runs all the
        // time: a keyboard names its MPE zone and bend range when it is switched
        // on, not when the recording starts.
        class Inputs : private juce::Timer
        {
        public:
            static std::unique_ptr<Inputs>& instance()
            {
                static std::unique_ptr<Inputs> inputs;
                return inputs;
            }

            explicit Inputs (DawdContext& c) : ctx (c)
            {
                if (auto* endpoints = ump::Endpoints::getInstance())
                    session = endpoints->makeSession ("unidaw");

                startTimer (2000);
            }

            void update()
            {
                std::erase_if (watchers, [] (auto& w) { return w->gone(); });

                for (auto& d : ctx.engine->getDeviceManager().getMidiInDevices())
                    if (d->isEnabled() && dynamic_cast<te::PhysicalMidiInputDevice*> (d.get()) != nullptr
                        && inputAllowed (ctx, *d) && find (*d) == nullptr)
                        watchers.push_back (std::make_unique<Watcher> (d, session));

                updateLive();
            }

            void updateLive()
            {
                if (std::none_of (watchers.begin(), watchers.end(), [] (auto& w) { return w->readsPerNote(); }))
                    return;

                // Without a playback context nobody hears the keyboard
                auto* context = ctx.edit != nullptr ? ctx.edit->getTransport().getCurrentPlaybackContext() : nullptr;

                if (context == nullptr)
                    return;

                for (auto* in : context->getAllInputs())
                {
                    auto* w = find (in->getInputDevice());

                    if (w == nullptr)
                        continue;

                    std::vector<te::MidiInputDevice::LiveNoteTarget> targets;

                    if (w->readsPerNote())
                        for (auto id : in->getTargets())
                            if (auto* track = te::findAudioTrackForID (*ctx.edit, id); track != nullptr && playsMpe (*track))
                                targets.push_back ({ ctx.edit.get(), id });

                    w->playLive (std::move (targets));
                }
            }

            Watcher* find (const te::InputDevice& d) const
            {
                for (auto& w : watchers)
                    if (w->listensTo (d))
                        return w.get();

                return nullptr;
            }

            std::vector<std::unique_ptr<Watcher>> watchers;

        private:
            void timerCallback() override   { update(); }

            // All layers: an instrument without MPE could take the bend of one
            // note for all of them
            static bool playsMpe (te::AudioTrack& track)
            {
                const auto ids = instrumentsOf (track.edit, track);

                return ! ids.isEmpty() && std::all_of (ids.begin(), ids.end(), [&] (auto& id)
                {
                    auto* mt = findModuleTrack (track.edit, id);
                    auto* plugin = mt != nullptr ? modulePlugin (*mt) : nullptr;
                    return plugin != nullptr && readsMpe (*plugin);
                });
            }

            DawdContext& ctx;
            std::optional<ump::Session> session;
        };
    }

    void recordedExpressionStartup (DawdContext& ctx)
    {
        Inputs::instance() = std::make_unique<Inputs> (ctx);
    }

    void recordedExpressionShutdown()
    {
        Inputs::instance().reset();
    }

    void updateLiveExpression (DawdContext&)
    {
        // Also connects to a keyboard that this op has just armed: its first
        // notes already come with their expression
        if (auto& inputs = Inputs::instance())
            inputs->update();
    }

    void beginRecordedExpression (DawdContext&)
    {
        if (auto& inputs = Inputs::instance())
        {
            inputs->update();

            for (auto& w : inputs->watchers)
                w->begin();
        }
    }

    std::map<int, RecordedExpression> endRecordedExpression (DawdContext& ctx, const std::vector<ArmedTake>& takes)
    {
        std::map<int, RecordedExpression> out;
        auto& inputs = Inputs::instance();
        auto* context = ctx.edit->getTransport().getCurrentPlaybackContext();

        if (inputs == nullptr || context == nullptr)
            return out;

        const auto tracks = userTracks (*ctx.edit);

        // The same way as the engine takes for the notes (MidiInputDeviceInstanceBase)
        const double latency = context->getNodePlayHead() != nullptr ? context->getLatencySamples() / context->getSampleRate() : 0.0;
        const double start = ctx.edit->getTransport().getTimeWhenStarted().inSeconds();

        for (auto* in : context->getAllInputs())
        {
            auto* device = dynamic_cast<te::MidiInputDevice*> (&in->getInputDevice());
            auto* watcher = device != nullptr ? inputs->find (*device) : nullptr;

            if (watcher == nullptr)
                continue;

            std::vector<int> lanes;

            for (auto& take : takes)
                if (take.midi && juce::isPositiveAndBelow (take.laneIndex, tracks.size())
                    && in->getTargets().contains (tracks[take.laneIndex]->itemID))
                    lanes.push_back (take.laneIndex);

            if (lanes.empty())
                continue;

            const double adjust = device->getAdjustSecs() - latency;
            const auto played = watcher->end (*ctx.edit, [&] (double t)
            {
                return juce::jmax (start, context->globalStreamTimeToEditTimeUnlooped (t).inSeconds() + adjust);
            });

            device->recordToNoteAutomation = played.mpe;

            for (int lane : lanes)
                out[lane] = played;
        }

        for (auto& w : inputs->watchers)
            w->cancel();

        return out;
    }

    int applyRecordedExpression (te::MidiClip& clip, const RecordedExpression& played)
    {
        auto& list = clip.getSequence();

        if (! played.mpe && played.notes.empty())
            return 0;

        // What went into the notes is no controller of the clip any more
        for (int i = list.getNumControllerEvents(); --i >= 0;)
        {
            auto* c = list.getControllerEvent (i);
            const int type = c->getType();
            const bool setup = type == 6 || type == 38 || type == 100 || type == 101;

            if (played.mpe ? setup : type == te::MidiControllerEvent::aftertouchType)
                list.removeControllerEvent (*c, nullptr);
        }

        if (played.mpe)
        {
            clip.setMidiChannel (te::MidiChannel (1));   // the master channel of the zone

            // The engine gives every note a bend, at a range of 48: written anew below
            for (auto* n : list.getNotes())
                setNoteExpression (*n, { { "bend", {} }, { "pressure", {} }, { "slide", {} } });

            for (auto* e : played.master)
            {
                const auto& m = e->message;
                const auto beat = clip.edit.tempoSequence.toBeats (te::TimePosition::fromSeconds (m.getTimeStamp()))
                                    - te::toDuration (clip.getContentStartBeat());

                if (m.isPitchWheel())
                    list.addControllerEvent (beat, te::MidiControllerEvent::pitchWheelType, m.getPitchWheelValue(), nullptr);
                else if (m.isChannelPressure())
                    list.addControllerEvent (beat, te::MidiControllerEvent::channelPressureType, m.getChannelPressureValue() << 7, nullptr);
                else
                    list.addControllerEvent (beat, 74, m.getControllerValue() << 7, nullptr);
            }
        }

        std::set<te::MidiNote*> done;

        for (auto& e : played.notes)
        {
            // The two connections to a MIDI 2.0 device stamp a note a little apart
            te::MidiNote* best = nullptr;
            double distance = 0.03;

            for (auto* n : list.getNotes())
                if (n->getNoteNumber() == e.pitch && done.count (n) == 0)
                    if (const double d = std::abs (n->getEditStartTime (clip).inSeconds() - e.start); d < distance)
                    {
                        best = n;
                        distance = d;
                    }

            if (best == nullptr)
                continue;

            // The last messages can come right at the end of the note
            auto dims = e.dims;
            const double last = juce::jmax (0.0, best->getLengthBeats().inBeats() - 0.001);

            for (auto& [dim, points] : dims)
                for (auto& p : points)
                    p.first = juce::jmin (p.first, last);

            setNoteExpression (*best, dims);
            done.insert (best);
        }

        updateMpeMode (clip);
        return (int) done.size();
    }
}
