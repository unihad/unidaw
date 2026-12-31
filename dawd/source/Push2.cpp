#include "Push2.h"
#include "Push2Display.h"
#include "OpRegistry.h"
#include "EngineHelpers.h"
#include "Routing.h"
#include "Automation.h"
#include "PluginSettings.h"

#include <array>
#include <atomic>
#include <map>
#include <mutex>
#include <set>

// Push 2 control (Push2.h). MIDI numbers from the public "Push 2 MIDI and
// Display Interface Manual" (rev. 1.1, figure "MIDI Mapping"): pads notes
// 36..99 (bottom left 36, 8 per row), encoders CC 71..78 relative (1..63
// right, 127..64 left), buttons CC with 127 = pressed, LEDs by sending the
// same note/CC with a palette index as value. No code of others.
namespace dawd
{
    namespace
    {
        constexpr int faderMs = 60;          // like OSC and the UI faders
        constexpr int padFirst = 36, padLast = 99;
        constexpr int defaultLow = 36;       // lowest pad note (bottom left)
        constexpr int rowStep = 5;           // a row up = a fourth up
        const juce::String padDeviceName { "unidaw Push 2" };

        // Buttons (CC)
        enum Cc
        {
            ccPlay = 85, ccRecord = 86, ccUndo = 119, ccShift = 49,
            ccDevice = 110, ccMix = 112,
            ccLeft = 44, ccRight = 45, ccUp = 46, ccDown = 47,
            ccPageLeft = 62, ccPageRight = 63,
            ccOctaveDown = 54, ccOctaveUp = 55,
            ccTrack1 = 20,                    // lower display buttons 20..27
            ccEncoder1 = 71                   // track encoders 71..78
        };

        // Palette indices of the default palette (manual, "Default Color
        // Palettes"): RGB LEDs and pads, white LEDs are a brightness 0..127
        constexpr int black = 0, white = 122, darkGray = 124, blue = 125, green = 126, red = 127;
        constexpr int whiteDim = 16, whiteFull = 127;

        bool isPushName (const juce::String& n) { return n.containsIgnoreCase ("push 2") || n.containsIgnoreCase ("push2"); }

        juce::var object (std::initializer_list<std::pair<const char*, juce::var>> props)
        {
            auto o = new juce::DynamicObject();

            for (auto& [k, v] : props)
                o->setProperty (k, v);

            return juce::var (o);
        }

        juce::var fail (const juce::String& e) { return resultObj (false, { { "error", e } }); }

        // Relative encoder value: 1..63 right, 127..64 left (two's complement)
        int encoderDelta (int v) { return v < 64 ? v : v - 128; }

        struct Push2Control : public juce::MidiInputCallback, private juce::Timer
        {
            explicit Push2Control (DawdContext& c) : ctx (c) {}

            ~Push2Control() override
            {
                stopTimer();
                close();
            }

            DawdContext& ctx;
            bool enabled = true;
            juce::String port;                // "" = auto (names with "Push 2")

            // Open ports
            std::vector<std::unique_ptr<juce::MidiInput>> inputs;
            std::vector<std::unique_ptr<juce::MidiOutput>> outputs;
            juce::StringArray inNames, outNames;

            // Selection and mode (message thread)
            juce::String trackName;
            juce::String mode { "mix" };       // mix | device
            int moduleIndex = 0, page = 0;
            bool shift = false;
            std::set<int> pressed;             // pads held down (0..63)

            // Counters (message thread, except received/notes)
            std::atomic<int> received { 0 }, notes { 0 };
            int ran = 0, failed = 0;
            juce::var last;

            // MIDI thread <-> message thread
            std::atomic<int> low { defaultLow };
            std::array<std::atomic<int>, 64> padPitch {};   // pitch of the held note per pad
            std::atomic<bool> graphReady { false };
            std::atomic<int> pendingSlow { 0 };
            std::mutex deviceLock;
            std::shared_ptr<te::MidiInputDevice> padDevice;

            // LEDs: what the device should show (status) and what was sent
            std::array<int, 64> padLeds {};
            std::map<int, int> buttonLeds;
            std::array<int, 64> padSent {};
            std::map<int, int> buttonSent;

            // Display (USB, Push2Display.h): what it shows and when it was sent
            Push2Usb usb;
            Push2DisplayContent shown;
            bool shownValid = false;
            juce::uint32 lastFrame = 0;
            std::set<int> touched;               // encoders touched (notes 0..7)
            int focusEncoder = -1;
            juce::uint32 focusAt = 0;

            //==================================================================
            bool connected() const { return ! inputs.empty(); }

            // Candidate input ports: a test instance only sees the loopback
            juce::Array<juce::MidiDeviceInfo> candidateInputs() const
            {
                juce::Array<juce::MidiDeviceInfo> out;

                for (auto& d : juce::MidiInput::getAvailableDevices())
                    if (! ctx.midiLoopbackOnly || isMidiLoopbackPort (d.name))
                        out.add (d);

                return out;
            }

            juce::StringArray candidateNames() const
            {
                juce::StringArray n;

                for (auto& d : candidateInputs())
                    n.add (d.name);

                return n;
            }

            void close()
            {
                for (auto& in : inputs)
                    in->stop();

                inputs.clear();

                // Pads and buttons dark when unidaw lets go of the device
                for (auto& o : outputs)
                {
                    for (int n = padFirst; n <= padLast; ++n)
                        o->sendMessageNow (juce::MidiMessage::noteOn (1, n, (juce::uint8) 0));

                    for (auto& [cc, v] : buttonSent)
                        o->sendMessageNow (juce::MidiMessage::controllerEvent (1, cc, 0));
                }

                outputs.clear();
                inNames.clear();
                outNames.clear();
                buttonSent.clear();
                padSent.fill (-1);
                pressed.clear();
                releaseTarget();
            }

            // Open the ports that match the setting; "" = ok (also: nothing found)
            juce::String open()
            {
                close();

                juce::Array<juce::MidiDeviceInfo> ins, outs;

                for (auto& d : candidateInputs())
                    if (port.isNotEmpty() ? d.name == port : isPushName (d.name))
                        ins.add (d);

                if (port.isNotEmpty() && ins.isEmpty())
                    return "no MIDI input '" + port + "'";

                // LEDs: the output of the same device. Never into the
                // loopback — the LED messages would come back as pad presses
                if (! ctx.midiLoopbackOnly)
                    for (auto& d : juce::MidiOutput::getAvailableDevices())
                        if (port.isNotEmpty() ? d.name == port : isPushName (d.name))
                            outs.add (d);

                for (auto& d : ins)
                    if (auto in = juce::MidiInput::openDevice (d.identifier, this))
                    {
                        in->start();
                        inNames.add (d.name);
                        inputs.push_back (std::move (in));
                    }

                for (auto& d : outs)
                    if (auto o = juce::MidiOutput::openDevice (d.identifier))
                    {
                        // MIDI mode "Live port" (sysex command 0x0A, argument 0):
                        // the device sends on its first port, where unidaw listens
                        const juce::uint8 live[] = { 0x00, 0x21, 0x1D, 0x01, 0x01, 0x0A, 0x00 };
                        o->sendMessageNow (juce::MidiMessage::createSysExMessage (live, (int) sizeof (live)));
                        outNames.add (d.name);
                        outputs.push_back (std::move (o));
                    }

                if (! ins.isEmpty() && inputs.empty())
                    return "cannot open MIDI input '" + ins[0].name + "'";

                if (connected())
                {
                    std::cerr << "[push2] connected: " << inNames.joinIntoString (", ") << "\n";
                    housekeeping();
                }

                return {};
            }

            void start() { startTimer (faderMs); }

            //==================================================================
            // MIDI thread
            void handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& m) override
            {
                ++received;

                if (m.isNoteOnOrOff() && m.getNoteNumber() >= padFirst && m.getNoteNumber() <= padLast)
                {
                    const int pad = m.getNoteNumber() - padFirst;
                    const bool on = m.isNoteOn();

                    // The note off plays the pitch of its note on, even if the
                    // octave changed in between
                    if (on)
                        padPitch[(size_t) pad] = juce::jlimit (0, 127, low.load() + (pad / 8) * rowStep + pad % 8);

                    const int pitch = padPitch[(size_t) pad];
                    play (on ? juce::MidiMessage::noteOn (1, pitch, m.getVelocity())
                             : juce::MidiMessage::noteOff (1, pitch));

                    if (on)
                        ++notes;

                    post ([pad, on] (Push2Control& c) { c.padEvent (pad, on); });
                    return;
                }

                if (m.isChannelPressure() || m.isPitchWheel())
                {
                    auto f = m;
                    f.setChannel (1);
                    play (f);
                    return;
                }

                if (m.isController() || m.isNoteOnOrOff())
                    post ([m] (Push2Control& c) { c.control (m); });
            }

            // Into the virtual input: straight from the MIDI thread while the
            // audio graph runs, otherwise through the message thread, which
            // builds the graph first (released after 20 s idle)
            void play (const juce::MidiMessage& m)
            {
                if (graphReady && pendingSlow == 0)
                {
                    std::shared_ptr<te::MidiInputDevice> dev;
                    {
                        std::lock_guard<std::mutex> l (deviceLock);
                        dev = padDevice;
                    }

                    if (dev != nullptr)
                        dev->handleIncomingMidiMessage (nullptr, m);

                    return;
                }

                ++pendingSlow;
                post ([m] (Push2Control& c)
                {
                    c.ensureGraph();

                    if (c.padDevice != nullptr)
                        c.padDevice->handleIncomingMidiMessage (nullptr, m);

                    --c.pendingSlow;
                });
            }

            void post (std::function<void (Push2Control&)> fn)
            {
                juce::WeakReference<Push2Control> target (this);
                juce::MessageManager::callAsync ([target, fn = std::move (fn)]
                {
                    if (auto* c = target.get())
                        fn (*c);
                });
            }

            //==================================================================
            // Message thread
            te::AudioTrack* selectedTrack (int* index = nullptr)
            {
                if (ctx.edit == nullptr)
                    return nullptr;

                auto tracks = userTracks (*ctx.edit);
                auto i = trackName.isNotEmpty() ? trackIndexFor (*ctx.edit, trackName) : -1;

                // Lanes are no own target; the first MIDI track otherwise
                if (i < 0 || laneGroupOf (*tracks[i]) != nullptr)
                {
                    i = -1;

                    for (int k = 0; k < tracks.size(); ++k)
                        if (isMidiTrack (*tracks[k]) && laneGroupOf (*tracks[k]) == nullptr)
                            { i = k; break; }
                }

                if (index != nullptr)
                    *index = i;

                return i >= 0 ? tracks[i] : nullptr;
            }

            // Selectable tracks: the user tracks without lanes
            juce::Array<te::AudioTrack*> selectable()
            {
                juce::Array<te::AudioTrack*> out;

                if (ctx.edit != nullptr)
                    for (auto* t : userTracks (*ctx.edit))
                        if (laneGroupOf (*t) == nullptr)
                            out.add (t);

                return out;
            }

            void select (te::AudioTrack* t)
            {
                if (t == nullptr)
                    return;

                trackName = t->getName();
                moduleIndex = 0;
                page = 0;
                housekeeping();
            }

            std::shared_ptr<te::MidiInputDevice> findPadDevice (bool create)
            {
                auto& dm = ctx.engine->getDeviceManager();

                for (int pass = 0; pass < 2; ++pass)
                {
                    for (auto mi : dm.getMidiInDevices())
                        if (mi->getName() == padDeviceName && dynamic_cast<te::VirtualMidiInputDevice*> (mi.get()) != nullptr)
                            return mi;

                    if (! create || pass > 0)
                        break;

                    [[maybe_unused]] auto r = dm.createVirtualMidiDevice (padDeviceName);
                    dm.dispatchPendingUpdates();
                }

                return {};
            }

            void ensureGraph()
            {
                if (ctx.edit == nullptr)
                    return;

                ctx.lastAudioUse = juce::Time::getMillisecondCounter();
                auto& tc = ctx.edit->getTransport();

                if (! tc.isPlayContextActive())
                {
                    tc.ensureContextAllocated();
                    retarget();
                }

                graphReady = tc.isPlayContextActive();
            }

            // The virtual input follows the selected track (monitor on);
            // the assignment is in the edit, a new graph reads it again
            void retarget()
            {
                auto dev = padDevice;

                if (dev == nullptr || ctx.edit == nullptr)
                    return;

                auto* track = selectedTrack();
                auto& tc = ctx.edit->getTransport();

                // During a recording the input feeds its take lane (record
                // moves it there and back at stop)
                if (! tc.isPlayContextActive() || tc.isRecording())
                    return;

                auto* inst = tc.getCurrentPlaybackContext()->getInputFor (dev.get());

                if (inst == nullptr)
                    return;

                // The same just before the transport records: record runs
                // pending timers, also the one that calls this, after it has
                // armed the lane
                if (! ctx.armedTakes.empty() && inst->isRecordingActive())
                    return;

                if (track == nullptr)
                {
                    for (auto id : inst->getTargets())
                        [[maybe_unused]] auto r = inst->removeTarget (id, nullptr);

                    return;
                }

                if (! inst->getTargets().contains (track->itemID) || inst->getTargets().size() != 1)
                {
                    for (auto id : inst->getTargets())
                        if (id != track->itemID)
                            [[maybe_unused]] auto r = inst->removeTarget (id, nullptr);

                    if (! inst->getTargets().contains (track->itemID))
                        [[maybe_unused]] auto r = inst->setTarget (track->itemID, true, nullptr, 0);
                }

                if (auto* mi = dynamic_cast<te::MidiInputDevice*> (dev.get()))
                    mi->mergeRecordings = false;   // takes stay single clips, like record

                if (dev->getMonitorMode() != te::InputDevice::MonitorMode::on)
                    dev->setMonitorMode (te::InputDevice::MonitorMode::on);
            }

            void releaseTarget()
            {
                auto dev = padDevice;

                {
                    std::lock_guard<std::mutex> l (deviceLock);
                    padDevice.reset();
                }

                graphReady = false;

                if (dev == nullptr || ctx.edit == nullptr)
                    return;

                auto& tc = ctx.edit->getTransport();

                if (tc.isPlayContextActive())
                    if (auto* inst = tc.getCurrentPlaybackContext()->getInputFor (dev.get()))
                        for (auto id : inst->getTargets())
                            [[maybe_unused]] auto r = inst->removeTarget (id, nullptr);

                dev->setMonitorMode (te::InputDevice::MonitorMode::automatic);
            }

            // Every 250 ms and after each control: device, target, LEDs
            const te::Edit* lastEdit = nullptr;

            void housekeeping()
            {
                if (! connected())
                    return;

                if (padDevice == nullptr)
                {
                    auto dev = findPadDevice (true);

                    if (dev != nullptr && ! dev->isEnabled())
                    {
                        dev->setEnabled (true);
                        ctx.engine->getDeviceManager().dispatchPendingUpdates();
                    }

                    std::lock_guard<std::mutex> l (deviceLock);
                    padDevice = dev;
                }

                if (ctx.edit != nullptr)
                {
                    auto& tc = ctx.edit->getTransport();
                    graphReady = tc.isPlayContextActive();

                    if (graphReady)
                        retarget();
                }
                else
                {
                    graphReady = false;
                }

                lastEdit = ctx.edit.get();
                refreshLeds();
            }

            void padEvent (int pad, bool on)
            {
                ensureGraph();

                if (on)
                    pressed.insert (pad);
                else
                    pressed.erase (pad);

                refreshLeds();
            }

            //==================================================================
            // Buttons and encoders
            struct Pending { juce::String op; juce::var cmd; };
            std::map<juce::String, Pending> pending;     // per encoder target, the last value
            std::map<juce::String, double> values;       // value of the running gesture
            juce::uint32 lastTurn = 0;
            int tick = 0;

            void control (const juce::MidiMessage& m)
            {
                // Encoder touch (notes 0..7): the display marks its column
                if (m.isNoteOnOrOff() && m.getNoteNumber() < 8)
                {
                    if (m.isNoteOn())
                        touched.insert (m.getNoteNumber());
                    else
                        touched.erase (m.getNoteNumber());

                    return;
                }

                if (! m.isController())
                    return;   // other touches (strip, master): nothing to do

                const int cc = m.getControllerNumber();
                const int v = m.getControllerValue();

                if (cc == ccShift)
                {
                    shift = v > 0;
                    return;
                }

                if (cc >= ccEncoder1 && cc < ccEncoder1 + 8)
                {
                    turn (cc - ccEncoder1, encoderDelta (v));
                    return;
                }

                if (v == 0)
                    return;   // button released

                flush();      // buttons after everything that came before

                if (ctx.edit == nullptr)
                {
                    note ("button " + juce::String (cc), "no edit");
                    return;
                }

                auto& tc = ctx.edit->getTransport();
                auto tracks = selectable();
                int selIndex = -1;
                auto* sel = selectedTrack (&selIndex);
                const int selPos = sel != nullptr ? tracks.indexOf (sel) : -1;

                switch (cc)
                {
                    case ccPlay:
                        if (tc.isRecording())
                            run ("record", object ({ { "on", false } }));
                        else if (tc.isPlaying())
                            run ("play", object ({ { "on", false } }));
                        else
                            run ("play", object ({ { "on", true }, { "from", restPosition (ctx) } }));
                        break;

                    case ccRecord:
                        if (tc.isRecording())
                            run ("record", object ({ { "on", false } }));
                        else if (sel == nullptr)
                            note ("record", "no MIDI track for the pads");
                        else
                        {
                            ensureGraph();
                            run ("record", object ({ { "on", true }, { "type", "midi" },
                                                     { "section", sectionAtPlayhead() }, { "track", selIndex } }));
                        }
                        break;

                    case ccUndo:
                        run (shift ? "redo" : "undo", object ({}));
                        break;

                    case ccMix:     mode = "mix"; break;
                    case ccDevice:  mode = "device"; break;

                    case ccLeft:
                    case ccRight:
                        if (! tracks.isEmpty())
                            select (tracks[juce::jlimit (0, tracks.size() - 1, (selPos < 0 ? 0 : selPos) + (cc == ccLeft ? -1 : 1))]);
                        break;

                    case ccUp:
                    case ccDown:
                        moduleIndex = juce::jmax (0, moduleIndex + (cc == ccUp ? -1 : 1));
                        page = 0;
                        break;

                    case ccPageLeft:
                    case ccPageRight:
                        page = juce::jmax (0, page + (cc == ccPageLeft ? -1 : 1));
                        break;

                    case ccOctaveDown:
                    case ccOctaveUp:
                        low = juce::jlimit (0, 84, low.load() + (cc == ccOctaveDown ? -12 : 12));
                        break;

                    default:
                        if (cc >= ccTrack1 && cc < ccTrack1 + 8)
                        {
                            const int bank = juce::jmax (0, selPos) / 8;
                            const int i = bank * 8 + (cc - ccTrack1);

                            if (i < tracks.size())
                                select (tracks[i]);
                        }
                        break;
                }

                clampModule();
                refreshLeds();
            }

            // Section under the playhead, otherwise the first one
            juce::String sectionAtPlayhead()
            {
                auto sections = sortedSections (*ctx.edit);
                const double t = ctx.edit->getTransport().getPosition().inSeconds();

                for (auto* s : sections)
                    if (t >= s->getPosition().getStart().inSeconds() && t < s->getPosition().getEnd().inSeconds())
                        return s->getName();

                return sections.empty() ? juce::String() : sections.front()->getName();
            }

            // Modules of the selected track (own chain, in order)
            juce::StringArray modules()
            {
                auto* t = selectedTrack();

                if (t == nullptr)
                    return {};

                juce::StringArray complex, sends;
                return ownChainOf (*ctx.edit, trackNodeId (*ctx.edit, *t), complex, sends);
            }

            void clampModule()
            {
                auto mods = modules();
                moduleIndex = juce::jlimit (0, juce::jmax (0, mods.size() - 1), moduleIndex);

                if (auto* p = currentPlugin())
                {
                    const int pages = juce::jmax (1, (p->getAutomatableParameters().size() + 7) / 8);
                    page = juce::jlimit (0, pages - 1, page);
                }
                else
                {
                    page = 0;
                }
            }

            juce::String currentModule()
            {
                auto mods = modules();
                return juce::isPositiveAndBelow (moduleIndex, mods.size()) ? mods[moduleIndex] : juce::String();
            }

            te::Plugin* currentPlugin()
            {
                auto id = currentModule();

                if (id.isEmpty())
                    return nullptr;

                if (auto* m = findModuleTrack (*ctx.edit, id))
                    return modulePlugin (*m);

                return nullptr;
            }

            // Encoder: Mix — 1 volume (0.25 dB per step), 2 pan (0.01);
            // Device — 1..8 parameters of the module page (1/200 per step)
            void turn (int encoder, int delta)
            {
                if (ctx.edit == nullptr || delta == 0)
                    return;

                int selIndex = -1;
                auto* sel = selectedTrack (&selIndex);

                if (sel == nullptr && mode == "mix")
                {
                    // Mix works on any track: the first selectable one
                    auto tracks = selectable();

                    if (tracks.isEmpty())
                        return;

                    sel = tracks[0];
                    selIndex = userTracks (*ctx.edit).indexOf (sel);
                }

                const auto now = juce::Time::getMillisecondCounter();
                focusEncoder = encoder;
                focusAt = now;

                // A pause of 1 s ends the gesture: read the value anew
                if (now - lastTurn > 1000)
                    values.clear();

                lastTurn = now;

                if (mode == "mix")
                {
                    if (encoder > 1)
                        return;

                    juce::StringArray shared;
                    auto* faderTrack = faderTrackOf (*ctx.edit, *sel, &shared);
                    auto* vol = faderTrack != nullptr ? faderTrack->getVolumePlugin() : nullptr;

                    if (vol == nullptr)
                    {
                        note ("encoder " + juce::String (encoder + 1), "track has no fader (route it through an instrument)");
                        return;
                    }

                    const bool volume = encoder == 0;
                    const auto key = "mix:" + sel->getName() + (volume ? ":volume" : ":pan");

                    if (values.find (key) == values.end())
                        values[key] = volume ? faderSetDb (*vol) : faderSetPan (*vol);

                    auto& x = values[key];
                    x = volume ? juce::jlimit (-100.0, 6.0, x + delta * 0.25)
                               : juce::jlimit (-1.0, 1.0, x + delta * 0.01);
                    pending[key] = { "trackMix", object ({ { "track", selIndex },
                                                           { volume ? "volumeDb" : "pan", std::round (x * 1000.0) / 1000.0 } }) };
                }
                else
                {
                    auto* plugin = currentPlugin();

                    if (plugin == nullptr)
                    {
                        note ("encoder " + juce::String (encoder + 1), "no module on the selected track");
                        return;
                    }

                    auto params = plugin->getAutomatableParameters();
                    const int idx = page * 8 + encoder;

                    auto* prm = params[idx];

                    if (prm == nullptr)
                        return;

                    const auto id = currentModule();
                    const auto name = parameterLabels (*plugin)[idx];
                    const auto key = "device:" + id + ":" + juce::String (idx);

                    if (values.find (key) == values.end())
                        values[key] = prm->getCurrentNormalisedValue();

                    auto& x = values[key];
                    x = juce::jlimit (0.0, 1.0, x + delta / 200.0);
                    pending[key] = { "setParameter", object ({ { "plugin", id }, { "name", name },
                                                               { "value", std::round (x * 10000.0) / 10000.0 } }) };
                }
            }

            void timerCallback() override
            {
                if (! pending.empty())
                    flush();

                if (++tick % 4 == 0)
                    housekeeping();

                if (tick % 2 == 0)
                    updateDisplay();

                // Plugged in or out: look every 2 s
                if (enabled && tick % 33 == 0)
                {
                    rescan();
                    rescanDisplay();
                }
            }

            //==================================================================
            // Display
            void rescanDisplay()
            {
                // A test instance never touches a USB device
                if (! enabled || ctx.midiLoopbackOnly || usb.isOpen())
                    return;

                if (usb.open())
                    shownValid = false;   // a fresh device: send at once
            }

            static juce::String dbText (double db)
            {
                return db <= -99.9 ? juce::String ("-inf dB") : juce::String (db, 1) + " dB";
            }

            static juce::String panText (double pan)
            {
                const int p = juce::roundToInt (pan * 100.0);
                return p == 0 ? juce::String ("C") : (p < 0 ? "L " : "R ") + juce::String (std::abs (p));
            }

            Push2DisplayContent displayContent()
            {
                Push2DisplayContent d;

                if (ctx.edit == nullptr)
                {
                    d.track = "No song open";
                    d.transport = "STOP";
                    return d;
                }

                auto& tc = ctx.edit->getTransport();
                d.transport = tc.isRecording() ? "REC" : tc.isPlaying() ? "PLAY" : "STOP";

                auto tracks = selectable();
                auto* sel = selectedTrack();

                // Mix works on the first track when there is no MIDI track (turn)
                auto* target = sel != nullptr || mode != "mix" || tracks.isEmpty() ? sel : tracks[0];
                d.track = target != nullptr ? target->getName() : juce::String ("No MIDI track");

                const int selPos = sel != nullptr ? tracks.indexOf (sel) : -1;
                const int bank = juce::jmax (0, selPos) / 8;

                for (int i = 0; i < 8 && bank * 8 + i < tracks.size(); ++i)
                    d.tracks[(size_t) i] = tracks[bank * 8 + i]->getName();

                d.selected = selPos >= 0 ? selPos % 8 : -1;

                if (mode == "mix")
                {
                    d.title = "Mix";
                    d.names[0] = "Volume";
                    d.names[1] = "Pan";

                    auto* faderTrack = target != nullptr ? faderTrackOf (*ctx.edit, *target, nullptr) : nullptr;

                    if (auto* vol = faderTrack != nullptr ? faderTrack->getVolumePlugin() : nullptr)
                    {
                        d.values[0] = dbText (faderSetDb (*vol));
                        d.values[1] = panText (faderSetPan (*vol));
                    }
                    else
                    {
                        d.values[0] = d.values[1] = "-";
                    }
                }
                else if (auto* p = currentPlugin())
                {
                    auto* m = findModuleTrack (*ctx.edit, currentModule());
                    auto label = m != nullptr ? moduleLabel (*m) : juce::String();
                    auto params = p->getAutomatableParameters();
                    const int pages = juce::jmax (1, (params.size() + 7) / 8);
                    d.title = (label.isNotEmpty() ? label : pluginDisplayName (*p)) + "  " + juce::String (page + 1) + "/" + juce::String (pages);
                    auto labels = parameterLabels (*p);

                    for (int i = 0; i < 8; ++i)
                        if (auto* prm = params[page * 8 + i])
                        {
                            auto v = prm->getCurrentValueAsString().trim();
                            auto unit = prm->getLabel().trim();

                            if (unit.isNotEmpty() && ! v.endsWithIgnoreCase (unit))
                                v << " " << unit;

                            d.names[(size_t) i] = labels[page * 8 + i];
                            d.values[(size_t) i] = v;
                        }
                }
                else
                {
                    d.title = "Device: no module";
                }

                // The encoder in hand: touched, or turned in the last 1.5 s
                if (! touched.empty())
                    d.focus = *touched.begin();
                else if (focusEncoder >= 0 && juce::Time::getMillisecondCounter() - focusAt < 1500)
                    d.focus = focusEncoder;

                if (d.focus >= 0 && d.names[(size_t) d.focus].isEmpty())
                    d.focus = -1;

                return d;
            }

            void updateDisplay()
            {
                if (usb.lost())
                {
                    std::cerr << "[push2] display gone\n";
                    usb.close();   // unplugged; rescanDisplay looks again
                }

                if (! usb.isOpen())
                    return;

                auto d = displayContent();
                const auto now = juce::Time::getMillisecondCounter();

                // Without a frame for 2 s the display turns black: repeat
                if (shownValid && d == shown && now - lastFrame < 500)
                    return;

                usb.send (push2EncodeFrame (push2RenderDisplay (d)));
                shown = d;
                shownValid = true;
                lastFrame = now;
            }

            juce::var displayVar (const juce::var& want)
            {
                auto d = displayContent();
                juce::Array<juce::var> cols, below;

                for (int i = 0; i < 8; ++i)
                {
                    cols.add (object ({ { "name", d.names[(size_t) i] }, { "value", d.values[(size_t) i] } }));
                    below.add (d.tracks[(size_t) i]);
                }

                auto r = object ({ { "connected", usb.isOpen() }, { "framesSent", usb.framesSent() },
                                   { "track", d.track }, { "title", d.title }, { "transport", d.transport },
                                   { "encoders", cols }, { "focus", d.focus }, { "tracks", below }, { "selected", d.selected } });
                auto* o = r.getDynamicObject();

                if (auto e = usb.error(); e.isNotEmpty())
                    o->setProperty ("error", e);

                if (want.toString() == "png" || want.toString() == "frame")
                {
                    auto img = push2RenderDisplay (d);
                    juce::MemoryOutputStream png;
                    juce::PNGImageFormat().writeImageToStream (img, png);
                    o->setProperty ("png", juce::Base64::toBase64 (png.getData(), png.getDataSize()));

                    if (want.toString() == "frame")
                    {
                        auto frame = push2EncodeFrame (img);
                        juce::MemoryBlock all (push2FrameHeader().data(), push2FrameHeader().size());
                        all.append (frame.getData(), frame.getSize());
                        o->setProperty ("frame", juce::Base64::toBase64 (all.getData(), all.getSize()));
                    }
                }

                return r;
            }

            void rescan()
            {
                auto names = candidateNames();

                if (connected())
                {
                    for (auto& n : inNames)
                        if (! names.contains (n))
                        {
                            std::cerr << "[push2] disconnected: " << n << "\n";
                            close();
                            return;
                        }

                    return;
                }

                for (auto& n : names)
                    if (port.isNotEmpty() ? n == port : isPushName (n))
                    {
                        open();
                        return;
                    }
            }

            void flush()
            {
                // Not into the middle of an op with a nested message loop
                if ((bool) ctx.load.snapshot().getProperty ("busy", false))
                    return;

                auto items = std::move (pending);
                pending.clear();

                for (auto& [key, p] : items)
                    run (p.op, p.cmd, key);
            }

            void run (const juce::String& op, const juce::var& cmd, const juce::String& gesture = {})
            {
                // Origin in the event log; one encoder gesture = one undo step
                cmd.getDynamicObject()->setProperty ("push2", gesture.isNotEmpty() ? "push2:" + gesture : juce::String ("button"));
                auto r = executeOp (ctx, op, cmd);   // across an auto-branch an encoder plays on (executeOp)
                ++ran;
                const bool ok = (bool) r.getProperty ("ok", false);
                auto l = new juce::DynamicObject();
                l->setProperty ("op", op);
                l->setProperty ("ok", ok);

                if (! ok)
                {
                    ++failed;
                    l->setProperty ("error", r.getProperty ("error", {}));
                    std::cerr << "[push2] " << op << ": " << r.getProperty ("error", {}).toString() << "\n";
                }

                last = juce::var (l);
            }

            void note (const juce::String& what, const juce::String& err)
            {
                ++failed;
                last = object ({ { "control", what }, { "ok", false }, { "error", err } });
            }

            //==================================================================
            // LEDs
            void refreshLeds()
            {
                auto* sel = ctx.edit != nullptr ? selectedTrack() : nullptr;
                const bool midi = sel != nullptr && isMidiTrack (*sel);

                for (int pad = 0; pad < 64; ++pad)
                {
                    const int pitch = low.load() + (pad / 8) * rowStep + pad % 8;
                    padLeds[(size_t) pad] = ! midi || pitch > 127 ? black
                                          : pressed.count (pad) > 0 ? green
                                          : pitch % 12 == 0 ? blue : darkGray;
                }

                const bool playing = ctx.edit != nullptr && ctx.edit->getTransport().isPlaying();
                const bool recording = ctx.edit != nullptr && ctx.edit->getTransport().isRecording();
                buttonLeds.clear();
                buttonLeds[ccPlay] = playing ? green : darkGray;
                buttonLeds[ccRecord] = recording ? red : darkGray;
                buttonLeds[ccUndo] = ctx.edit != nullptr ? whiteDim : 0;
                buttonLeds[ccMix] = mode == "mix" ? whiteFull : whiteDim;
                buttonLeds[ccDevice] = mode == "device" ? whiteFull : whiteDim;

                for (auto cc : { ccLeft, ccRight, ccUp, ccDown, ccPageLeft, ccPageRight, ccOctaveDown, ccOctaveUp })
                    buttonLeds[cc] = whiteDim;

                auto tracks = selectable();
                const int selPos = sel != nullptr ? tracks.indexOf (sel) : -1;
                const int bank = juce::jmax (0, selPos) / 8;

                for (int i = 0; i < 8; ++i)
                {
                    const int k = bank * 8 + i;
                    buttonLeds[ccTrack1 + i] = k >= tracks.size() ? black : k == selPos ? white : darkGray;
                }

                for (auto& o : outputs)
                {
                    for (int pad = 0; pad < 64; ++pad)
                        if (padSent[(size_t) pad] != padLeds[(size_t) pad])
                            o->sendMessageNow (juce::MidiMessage::noteOn (1, padFirst + pad, (juce::uint8) padLeds[(size_t) pad]));

                    for (auto& [cc, v] : buttonLeds)
                        if (auto it = buttonSent.find (cc); it == buttonSent.end() || it->second != v)
                            o->sendMessageNow (juce::MidiMessage::controllerEvent (1, cc, v));
                }

                padSent = padLeds;
                buttonSent = buttonLeds;
            }

            //==================================================================
            juce::var status (const juce::var& display = {})
            {
                juce::Array<juce::var> ins, outs, ports, pads;

                for (auto& n : inNames)
                    ins.add (n);

                for (auto& n : outNames)
                    outs.add (n);

                for (auto& n : candidateNames())
                    ports.add (n);

                for (auto v : padLeds)
                    pads.add (v);

                auto buttons = new juce::DynamicObject();

                for (auto& [cc, v] : buttonLeds)
                    buttons->setProperty (juce::String (cc), v);

                int selIndex = -1;
                auto* sel = selectedTrack (&selIndex);
                auto r = resultObj (true, { { "enabled", enabled }, { "port", port }, { "connected", connected() },
                                            { "inputs", ins }, { "outputs", outs }, { "ports", ports },
                                            { "track", sel != nullptr ? juce::var (sel->getName()) : juce::var() },
                                            { "trackIndex", selIndex },
                                            { "mode", mode }, { "lowNote", low.load() },
                                            { "received", received.load() }, { "notes", notes.load() },
                                            { "ran", ran }, { "failed", failed },
                                            { "leds", object ({ { "pads", pads }, { "buttons", juce::var (buttons) } }) } });
                auto* o = r.getDynamicObject();

                if (ctx.edit != nullptr && mode == "device")
                {
                    o->setProperty ("module", currentModule());
                    o->setProperty ("page", page);

                    if (auto* p = currentPlugin())
                    {
                        juce::Array<juce::var> names;
                        auto labels = parameterLabels (*p);

                        for (int i = page * 8; i < juce::jmin (labels.size(), page * 8 + 8); ++i)
                            names.add (labels[i]);

                        o->setProperty ("parameters", names);
                    }
                }

                if (last.isObject())
                    o->setProperty ("last", last);

                o->setProperty ("display", displayVar (display));
                return r;
            }

            JUCE_DECLARE_WEAK_REFERENCEABLE (Push2Control)
        };

        std::unique_ptr<Push2Control>& control()
        {
            static std::unique_ptr<Push2Control> c;
            return c;
        }

        juce::File settingsFile (DawdContext& ctx) { return ctx.configDir.getChildFile ("push2.json"); }
    }

    void push2Startup (DawdContext& ctx)
    {
        auto& c = control();
        c = std::make_unique<Push2Control> (ctx);
        c->padSent.fill (-1);
        auto json = juce::JSON::parse (settingsFile (ctx));
        c->enabled = (bool) json.getProperty ("enabled", true);
        c->port = json.getProperty ("port", "").toString();

        // A test instance never opens a port by itself
        if (ctx.midiLoopbackOnly && ! isMidiLoopbackPort (c->port))
            c->port = {};

        if (c->enabled && (c->port.isNotEmpty() || ! ctx.midiLoopbackOnly))
            if (auto err = c->open(); err.isNotEmpty())
                std::cerr << "[push2] " << err << "\n";

        c->rescanDisplay();
        c->start();
    }

    void push2Shutdown()
    {
        control().reset();
    }

    bool push2OwnsInput (const juce::String& name)
    {
        auto& c = control();

        if (name == padDeviceName)
            return true;

        // The loopback stays a normal input (test instance)
        return c != nullptr && c->connected() && c->inNames.contains (name) && ! isMidiLoopbackPort (name);
    }

    bool push2PadsIdle (const juce::String& name)
    {
        auto& c = control();
        return name == padDeviceName && (c == nullptr || ! c->connected());
    }

    juce::var push2Settings (DawdContext& ctx, const juce::var& cmd)
    {
        auto& cp = control();

        if (cp == nullptr)
            return fail ("Push 2 control not started");

        auto& c = *cp;
        auto displayV = cmd.getProperty ("display", {});

        if (! displayV.isVoid() && displayV.toString() != "png" && displayV.toString() != "frame")
            return fail ("display must be \"png\" (picture of the display) or \"frame\" (also the USB frame)");

        auto enabledV = cmd.getProperty ("enabled", c.enabled);
        auto portV = cmd.getProperty ("port", c.port);

        if (! enabledV.isBool())
            return fail ("enabled must be true or false");

        if (! portV.isString())
            return fail ("port must be the name of a MIDI input (push2 lists them in ports) or \"\" for automatic (ports named Push 2)");

        const bool enabled = (bool) enabledV;
        const auto port = portV.toString().trim();

        if (port.isNotEmpty() && ! c.candidateNames().contains (port))
            return fail ("unknown MIDI input '" + port + "' (ports: "
                         + (c.candidateNames().isEmpty() ? juce::String ("none") : c.candidateNames().joinIntoString (", ")) + ")");

        if (cmd.hasProperty ("track"))
        {
            auto ref = cmd.getProperty ("track", {});
            auto i = ctx.edit != nullptr ? trackIndexFor (*ctx.edit, ref.toString()) : -1;

            if (ctx.edit == nullptr)
                return fail ("no edit");

            if (i < 0)
                return fail ("no such track: " + ref.toString());

            auto* t = userTracks (*ctx.edit)[i];

            if (laneGroupOf (*t) != nullptr)
                return fail ("track " + t->getName() + " is a lane: choose its track");
        }

        if (enabled != c.enabled || port != c.port)
        {
            auto o = new juce::DynamicObject();
            o->setProperty ("enabled", enabled);
            o->setProperty ("port", port);

            if (! settingsFile (ctx).replaceWithText (juce::JSON::toString (juce::var (o))))
                return fail ("cannot write " + settingsFile (ctx).getFullPathName());

            c.enabled = enabled;
            c.port = port;

            if (! enabled)
                c.usb.close();
            else
                c.rescanDisplay();

            if (! enabled || (port.isEmpty() && ctx.midiLoopbackOnly))
                c.close();
            else if (auto err = c.open(); err.isNotEmpty())
                return fail (err);
        }

        if (cmd.hasProperty ("track"))
            c.select (userTracks (*ctx.edit)[trackIndexFor (*ctx.edit, cmd.getProperty ("track", {}).toString())]);

        c.housekeeping();
        return c.status (displayV);
    }
}
