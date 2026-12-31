#include "MidiLearn.h"
#include "OpRegistry.h"
#include "EngineHelpers.h"
#include "Automation.h"
#include "Push2.h"

#include <algorithm>
#include <atomic>
#include <map>

// MIDI-Learn (MidiLearn.h). Absolute controllers: a CC value 0..127 is the
// position of the knob or fader. Relative encoders (Push 2 style) are not
// learned — the Push 2 has its own control (Push2.h).
namespace dawd
{
    namespace
    {
        constexpr int flushMs = 60;          // like OSC, Push 2 and the UI faders
        constexpr int rescanTicks = 33;      // ~2 s

        juce::var object (std::initializer_list<std::pair<const char*, juce::var>> props)
        {
            auto o = new juce::DynamicObject();

            for (auto& [k, v] : props)
                o->setProperty (k, v);

            return juce::var (o);
        }

        juce::var fail (const juce::String& e) { return resultObj (false, { { "error", e } }); }

        // UI fader (flow.html: MX_FLOOR, MX_TOP, mxDbOf), same as the OSC
        // fader: 0..1 linear in dB from -60 to +6, at the very bottom -100 dB (off)
        double faderDb (double x) { return x <= 0.0 ? -100.0 : -60.0 + x * 66.0; }

        // Pan: 64 is the middle exactly (0..64 left half, 64..127 right half)
        double panOf (int v) { return v <= 64 ? (v - 64) / 64.0 : (v - 64) / 63.0; }

        const juce::String supported { "MIDI-Learn moves volume and pan of a track or group, the wet of a module "
                                       "and plugin parameters (t<i>.volume, t<i>.pan, g<N>.volume, g<N>.pan, "
                                       "p<N>.wet, p<N>.<parameter>, c<N>.<parameter>; listAutomatable lists them)" };

        // One assignment. Track targets by name (indexes shift), the rest by
        // the stable id (p<N>, g<N>, c<N>)
        struct Mapping
        {
            juce::String port;     // "" = any input
            int channel = 0;       // 1..16, 0 = any
            int cc = 0;
            juce::String track;    // track name for t<i>.volume / t<i>.pan
            juce::String param;    // "volume" / "pan" with track, else the full id

            bool sameTarget (const Mapping& o) const { return track == o.track && param == o.param; }
            bool sameControl (const Mapping& o) const { return port == o.port && channel == o.channel && cc == o.cc; }

            bool matches (const juce::String& p, int ch, int c) const
            {
                return cc == c && (channel == 0 || channel == ch) && (port.isEmpty() || port == p);
            }

            juce::var toVar() const
            {
                auto o = object ({ { "port", port }, { "channel", channel }, { "cc", cc }, { "param", param } });

                if (track.isNotEmpty())
                    o.getDynamicObject()->setProperty ("track", track);

                return o;
            }

            static Mapping fromVar (const juce::var& v)
            {
                Mapping m;
                m.port = v.getProperty ("port", "").toString();
                m.channel = (int) v.getProperty ("channel", 0);
                m.cc = (int) v.getProperty ("cc", 0);
                m.track = v.getProperty ("track", "").toString();
                m.param = v.getProperty ("param", "").toString();
                return m;
            }
        };

        // Current API id of an assignment ("" = target gone: track renamed or deleted)
        juce::String currentId (te::Edit& edit, const Mapping& m)
        {
            if (m.track.isEmpty())
                return findAutomationTarget (edit, m.param).error.isEmpty() ? m.param : juce::String();

            const int i = trackIndexFor (edit, m.track);

            if (i < 0 || userTracks (edit)[i]->getName() != m.track)
                return {};

            const auto id = "t" + juce::String (i) + "." + m.param;
            return findAutomationTarget (edit, id).error.isEmpty() ? id : juce::String();
        }

        // API id -> assignment target; error text or ""
        juce::String targetOf (te::Edit& edit, const juce::String& id, Mapping& out)
        {
            if (id.startsWith ("edge:") || id.startsWith ("feedback:"))
                return supported;

            auto t = findAutomationTarget (edit, id);

            if (t.error.isNotEmpty())
                return t.error;

            const auto node = id.upToFirstOccurrenceOf (".", false, false);
            const auto key = id.fromFirstOccurrenceOf (".", false, false);

            if (node.startsWithChar ('t') && node.substring (1).containsOnly ("0123456789"))
            {
                out.track = userTracks (edit)[node.substring (1).getIntValue()]->getName();
                out.param = key;
            }
            else
            {
                if (node.startsWithChar ('g') && key != "volume" && key != "pan")
                    return supported;

                out.track = {};
                out.param = id;
            }

            return {};
        }

        struct MidiLearnControl : public juce::MidiInputCallback, private juce::Timer
        {
            explicit MidiLearnControl (DawdContext& c) : ctx (c) {}

            ~MidiLearnControl() override
            {
                stopTimer();
                close();
            }

            DawdContext& ctx;

            std::vector<std::unique_ptr<juce::MidiInput>> inputs;
            juce::StringArray inNames;

            // Learning: target and the song it belongs to
            bool learning = false;
            Mapping learnTarget;
            juce::File learnDir;

            // Assignments of the song in loadedDir
            juce::File loadedDir;
            std::vector<Mapping> mappings;

            std::atomic<int> received { 0 };
            int ran = 0, failed = 0;
            juce::var last;

            struct Pending { juce::String op; juce::var cmd; };
            std::map<juce::String, Pending> pending;   // per target the last value
            int tick = 0;

            //==================================================================
            juce::File projectDir() const { return ctx.tree ? ctx.tree->projectDir : juce::File(); }
            static juce::File fileIn (const juce::File& dir) { return dir.getChildFile ("midi-learn.json"); }

            std::vector<Mapping>& current()
            {
                auto dir = projectDir();

                if (dir != loadedDir)
                {
                    loadedDir = dir;
                    mappings.clear();

                    // the parsed file must outlive the array it holds
                    const auto json = dir != juce::File() ? juce::JSON::parse (fileIn (dir)) : juce::var();

                    if (auto* a = json.getProperty ("mappings", {}).getArray())
                        for (auto& v : *a)
                            mappings.push_back (Mapping::fromVar (v));
                }

                return mappings;
            }

            juce::String save()
            {
                juce::Array<juce::var> a;

                for (auto& m : mappings)
                    a.add (m.toVar());

                auto f = fileIn (loadedDir);

                if (! f.replaceWithText (juce::JSON::toString (object ({ { "mappings", a } }))))
                    return "cannot write " + f.getFullPathName();

                return {};
            }

            void assign (const Mapping& m)
            {
                auto& list = current();
                list.erase (std::remove_if (list.begin(), list.end(), [&m] (const Mapping& x)
                                            { return x.sameTarget (m) || x.sameControl (m); }), list.end());
                list.push_back (m);
            }

            //==================================================================
            // Ports
            juce::StringArray candidateNames() const
            {
                juce::StringArray n;

                for (auto& d : juce::MidiInput::getAvailableDevices())
                    if ((! ctx.midiLoopbackOnly || isMidiLoopbackPort (d.name)) && ! push2OwnsInput (d.name))
                        n.add (d.name);

                return n;
            }

            void close()
            {
                for (auto& in : inputs)
                    in->stop();

                inputs.clear();
                inNames.clear();
            }

            // Listen while learning or while the song has assignments
            void updatePorts()
            {
                if (ctx.addressDepth > 0)
                    return;   // a parked project is swapped in (ops/Projects.cpp)

                const bool wanted = learning || ! current().empty();

                if (! wanted)
                {
                    if (! inputs.empty())
                        close();

                    return;
                }

                auto names = candidateNames();

                for (int i = (int) inputs.size(); --i >= 0;)
                    if (! names.contains (inNames[i]))
                    {
                        std::cerr << "[midiLearn] closed: " << inNames[i] << "\n";
                        inputs[(size_t) i]->stop();
                        inputs.erase (inputs.begin() + i);
                        inNames.remove (i);
                    }

                for (auto& d : juce::MidiInput::getAvailableDevices())
                    if (names.contains (d.name) && ! inNames.contains (d.name))
                        if (auto in = juce::MidiInput::openDevice (d.identifier, this))
                        {
                            in->start();
                            inNames.add (d.name);
                            inputs.push_back (std::move (in));
                            std::cerr << "[midiLearn] listening: " << d.name << "\n";
                        }
            }

            void start() { startTimer (flushMs); }

            //==================================================================
            // MIDI thread: only CCs, to the message thread
            void handleIncomingMidiMessage (juce::MidiInput* source, const juce::MidiMessage& m) override
            {
                if (! m.isController())
                    return;

                ++received;
                const auto port = source != nullptr ? source->getName() : juce::String();
                const int ch = m.getChannel(), cc = m.getControllerNumber(), v = m.getControllerValue();
                juce::WeakReference<MidiLearnControl> target (this);

                juce::MessageManager::callAsync ([target, port, ch, cc, v]
                {
                    if (auto* c = target.get())
                        c->control (port, ch, cc, v);
                });
            }

            //==================================================================
            // Message thread
            void control (const juce::String& port, int ch, int cc, int v)
            {
                if (ctx.edit == nullptr || ! ctx.tree || ctx.addressDepth > 0)
                    return;

                if (learning)
                {
                    learning = false;

                    if (learnDir != projectDir())
                        return;   // other song open meanwhile: learning ends

                    auto m = learnTarget;
                    m.port = port;
                    m.channel = ch;
                    m.cc = cc;
                    assign (m);

                    if (auto err = save(); err.isNotEmpty())
                    {
                        ++failed;
                        last = object ({ { "ok", false }, { "error", err } });
                        return;
                    }

                    last = object ({ { "learned", describe (m) } });
                    std::cerr << "[midiLearn] CC " << cc << " (channel " << ch << ", " << port << ") -> "
                              << currentId (*ctx.edit, m) << "\n";
                    return;
                }

                for (auto& m : current())
                    if (m.matches (port, ch, cc))
                    {
                        auto id = currentId (*ctx.edit, m);

                        if (id.isEmpty())
                        {
                            note (m, "target gone (track renamed or deleted?): learn it again");
                            return;
                        }

                        pending[id] = commandFor (m, id, v);
                        return;
                    }
            }

            Pending commandFor (const Mapping& m, const juce::String& id, int v)
            {
                const double x = v / 127.0;
                const auto node = id.upToFirstOccurrenceOf (".", false, false);
                const auto key = id.fromFirstOccurrenceOf (".", false, false);
                auto db = std::round (faderDb (x) * 100.0) / 100.0;
                auto pan = std::round (panOf (v) * 1000.0) / 1000.0;

                if (m.track.isNotEmpty())
                    return { "trackMix", key == "volume" ? object ({ { "track", m.track }, { "volumeDb", db } })
                                                         : object ({ { "track", m.track }, { "pan", pan } }) };

                if (node.startsWithChar ('g'))
                    return { "groupMix", key == "volume" ? object ({ { "group", node }, { "volumeDb", db } })
                                                         : object ({ { "group", node }, { "pan", pan } }) };

                if (key == "wet")
                    return { "setWet", object ({ { "plugin", node }, { "wet", std::round (x * 10000.0) / 10000.0 } }) };

                return { "setParameter", object ({ { "plugin", node }, { "name", key },
                                                   { "value", std::round (x * 10000.0) / 10000.0 } }) };
            }

            void timerCallback() override
            {
                if (! pending.empty())
                    flush();

                if (++tick % rescanTicks == 0)
                    updatePorts();
            }

            void flush()
            {
                // Not into the middle of an op with a nested message loop
                if ((bool) ctx.load.snapshot().getProperty ("busy", false) || ctx.addressDepth > 0)
                    return;

                auto items = std::move (pending);
                pending.clear();

                for (auto& [id, p] : items)
                {
                    // Origin in the event log; one knob gesture = one undo step
                    p.cmd.getDynamicObject()->setProperty ("midiLearn", "midiLearn:" + id);
                    auto r = executeOp (ctx, p.op, p.cmd);   // across an auto-branch it plays on (executeOp)
                    ++ran;
                    const bool ok = (bool) r.getProperty ("ok", false);
                    auto l = object ({ { "op", p.op }, { "param", id }, { "ok", ok } });

                    if (! ok)
                    {
                        ++failed;
                        l.getDynamicObject()->setProperty ("error", r.getProperty ("error", {}));
                        std::cerr << "[midiLearn] " << p.op << ": " << r.getProperty ("error", {}).toString() << "\n";
                    }

                    last = l;
                }
            }

            void note (const Mapping& m, const juce::String& err)
            {
                ++failed;
                last = object ({ { "ok", false }, { "cc", m.cc }, { "error", err } });
            }

            // {param, track?, label, channel, cc, port, missing?}
            juce::var describe (const Mapping& m)
            {
                auto o = m.toVar();
                auto* d = o.getDynamicObject();
                auto id = ctx.edit != nullptr ? currentId (*ctx.edit, m) : juce::String();
                d->setProperty ("param", id.isNotEmpty() ? id : (m.track.isNotEmpty() ? m.track + "." + m.param : m.param));

                if (id.isEmpty())
                    d->setProperty ("missing", true);
                else
                    d->setProperty ("label", findAutomationTarget (*ctx.edit, id).label);

                return o;
            }

            juce::var list()
            {
                juce::Array<juce::var> a;

                if (ctx.tree)
                    for (auto& m : current())
                        a.add (describe (m));

                return a;
            }

            juce::var status()
            {
                juce::Array<juce::var> ins;

                for (auto& n : inNames)
                    ins.add (n);

                juce::var learn;

                if (learning && ctx.edit != nullptr)
                    learn = describe (learnTarget).getProperty ("param", {});

                auto r = resultObj (true, { { "learning", learn }, { "mappings", list() }, { "inputs", ins },
                                            { "received", received.load() }, { "ran", ran }, { "failed", failed } });

                if (last.isObject())
                    r.getDynamicObject()->setProperty ("last", last);

                return r;
            }

            JUCE_DECLARE_WEAK_REFERENCEABLE (MidiLearnControl)
        };

        std::unique_ptr<MidiLearnControl>& control()
        {
            static std::unique_ptr<MidiLearnControl> c;
            return c;
        }
    }

    void midiLearnStartup (DawdContext& ctx)
    {
        control() = std::make_unique<MidiLearnControl> (ctx);
        control()->start();
    }

    void midiLearnShutdown()
    {
        control().reset();
    }

    bool midiLearnLearning()
    {
        return control() != nullptr && control()->learning;
    }

    juce::var midiLearnMappings (DawdContext&)
    {
        return control() != nullptr ? control()->list() : juce::var (juce::Array<juce::var>());
    }

    juce::var midiLearnSettings (DawdContext& ctx, const juce::var& cmd)
    {
        auto& cp = control();

        if (cp == nullptr)
            return fail ("MIDI-Learn not started");

        auto& c = *cp;
        auto& edit = *ctx.edit;   // guard: tree and edit

        if (cmd.hasProperty ("learn"))
        {
            auto v = cmd.getProperty ("learn", {});

            if (v.isBool() && ! (bool) v)
                c.learning = false;
            else if (! v.isString())
                return fail ("learn must be the id of a target (listAutomatable lists them) or false to stop learning");
            else if (v.toString().isEmpty())
                c.learning = false;
            else
            {
                Mapping m;

                if (auto err = targetOf (edit, v.toString(), m); err.isNotEmpty())
                    return fail (err);

                c.learnTarget = m;
                c.learnDir = c.projectDir();
                c.learning = true;
                c.last = juce::var();
            }
        }

        if (cmd.hasProperty ("map"))
        {
            auto v = cmd.getProperty ("map", {});
            auto cc = v.getProperty ("cc", {}), ch = v.getProperty ("channel", 0), port = v.getProperty ("port", "");

            if (! v.isObject())
                return fail ("map must be {param, cc, channel?, port?}");

            if (! cc.isInt() || (int) cc < 0 || (int) cc > 127)
                return fail ("cc must be a controller number 0..127");

            if (! ch.isInt() || (int) ch < 0 || (int) ch > 16)
                return fail ("channel must be 1..16 (0 or missing = any channel)");

            if (! port.isString())
                return fail ("port must be the name of a MIDI input (\"\" or missing = any input)");

            Mapping m;

            if (auto err = targetOf (edit, v.getProperty ("param", "").toString(), m); err.isNotEmpty())
                return fail (err);

            m.cc = (int) cc;
            m.channel = (int) ch;
            m.port = port.toString().trim();
            c.assign (m);

            if (auto err = c.save(); err.isNotEmpty())
                return fail (err);
        }

        if (cmd.hasProperty ("unmap"))
        {
            const auto id = cmd.getProperty ("unmap", {}).toString();
            auto& list = c.current();
            const auto before = list.size();
            list.erase (std::remove_if (list.begin(), list.end(), [&] (const Mapping& m)
                                        { return currentId (edit, m) == id || (m.track.isNotEmpty() ? m.track + "." + m.param : m.param) == id; }),
                        list.end());

            if (list.size() == before)
                return fail ("no MIDI assignment for " + id);

            if (auto err = c.save(); err.isNotEmpty())
                return fail (err);
        }

        c.updatePorts();
        return c.status();
    }
}
