#include "AutomationCapture.h"
#include "Automation.h"
#include "PluginWindows.h"

#include <unordered_map>

namespace dawd
{
    struct AutomationCapture  : private te::AutomatableParameter::Listener,
                                private juce::Timer
    {
        // Stretch without a loop jump: times ascending, the last value holds to the end
        struct Segment
        {
            double start = 0, end = 0;
            std::vector<std::pair<double, float>> events;
        };

        struct Moves
        {
            float original = 0;   // value before the first move
            std::vector<Segment> segments;
        };

        // Item id of the plugin and id of the parameter: the same in every copy of the edit
        using Key = std::pair<juce::uint64, juce::String>;

        struct Known
        {
            te::SafeSelectable<te::AutomatableParameter> param;
            float value = 0;
        };

        explicit AutomationCapture (DawdContext& c) : ctx (c) {}
        ~AutomationCapture() override { detach(); }

        static Key keyOf (const te::AutomatableParameter& p)
        {
            return { p.getOwnerID().getRawID(), p.paramID };
        }

        void sync (bool reattach)
        {
            auto* e = ctx.edit.get();

            if (edit.get() != e)   // another state of the song
            {
                detach();
                moves.clear();
                passOpen = false;
                edit = e;
            }

            if (reattach)
                lastOtherOp = juce::Time::getMillisecondCounter();

            if (e == nullptr || ctx.autoRecMode != "off" || ! e->getTransport().isPlaying())
            {
                endPass (lastPos);
                detach();
                stopTimer();
                return;
            }

            if (! passOpen)
            {
                passOpen = true;
                passMoved = false;
                lastPos = playhead();
                attach();
                startTimerHz (20);
            }
            else if (reattach)
            {
                attach();
            }

            advance();
        }

        void adopt()
        {
            detach();
            edit = ctx.edit.get();

            if (passOpen && ctx.edit != nullptr && ctx.edit->getTransport().isPlaying())
            {
                lastPos = ctx.edit->getTransport().getPosition().inSeconds();
                attach();
            }
        }

        void endPass (double pos)
        {
            if (passOpen && passMoved)
                closeSegments (pos);

            passOpen = false;
        }

        void endPassAtPlayhead()
        {
            if (passOpen && edit.get() != nullptr && edit.get() == ctx.edit.get())
            {
                advance();
                endPass (lastPos);
            }
        }

        std::map<Key, Moves> take()
        {
            if (passOpen && passMoved)
            {
                advance();
                closeSegments (lastPos);
                passMoved = false;
            }

            return std::exchange (moves, {});
        }

        DawdContext& ctx;
        std::map<Key, Moves> moves;
        int moveDepth = 0;

    private:
        te::SafeSelectable<te::Edit> edit;   // the moves and the listeners belong to it
        std::unordered_map<te::AutomatableParameter*, Known> known;
        bool passOpen = false, passMoved = false;
        double lastPos = 0;
        juce::uint32 lastOtherOp = 0;

        void detach()
        {
            for (auto& k : known)
                if (auto* p = k.second.param.get())
                    p->removeListener (this);

            known.clear();
        }

        void attach()
        {
            detach();

            for (auto* plugin : te::getAllPlugins (*ctx.edit, false))
                for (auto* p : plugin->getAutomatableParameters())
                    if (known.emplace (p, Known { *p, p->getCurrentExplicitValue() }).second)
                        p->addListener (this);
        }

        double playhead() const
        {
            auto& transport = ctx.edit->getTransport();

            if (auto* epc = transport.getCurrentPlaybackContext(); epc != nullptr && epc->isPlaying())
                return epc->getPosition().inSeconds();

            return transport.getPosition().inSeconds();
        }

        // Follow the playhead; a loop jump closes the stretch at the loop end
        // and holds the value from the loop start on
        void advance()
        {
            const auto pos = playhead();
            auto& transport = ctx.edit->getTransport();

            if (pos < lastPos - 0.1)
            {
                const auto loop = transport.getLoopRange();

                if (! transport.looping || loop.isEmpty())
                {
                    // Located from outside (MTC): a pass of its own
                    if (passMoved)
                        closeSegments (lastPos);

                    passMoved = false;
                }
                else if (passMoved)
                {
                    closeSegments (loop.getEnd().inSeconds());
                    const auto start = loop.getStart().inSeconds();

                    for (auto& m : moves)
                        m.second.segments.push_back ({ start, start, { { start, m.second.segments.back().events.back().second } } });
                }

                lastPos = pos;
            }

            lastPos = juce::jmax (lastPos, pos);
        }

        void closeSegments (double end)
        {
            for (auto& m : moves)
            {
                auto& segments = m.second.segments;
                auto last = segments.back();
                last.end = juce::jmax (end, last.events.back().first);
                segments.pop_back();

                // What the loop overwrote completely is gone
                std::erase_if (segments, [&last] (const Segment& s) { return s.start >= last.start - 1.0e-6 && s.end <= last.end + 1.0e-6; });
                segments.push_back (std::move (last));
            }
        }

        void parameterChanged (te::AutomatableParameter& p, float) override
        {
            auto it = known.find (&p);

            if (it == known.end())
                return;

            const auto value = p.getCurrentExplicitValue();
            const auto before = std::exchange (it->second.value, value);

            if (value == before || ! passOpen || ! (moveDepth > 0 || movedInWindow (p)))
                return;

            advance();

            if (! passMoved)
            {
                moves.clear();   // the moves of an earlier pass
                passMoved = true;
            }

            auto& m = moves[keyOf (p)];

            if (m.segments.empty())
            {
                m.original = before;
                m.segments.push_back ({ lastPos, lastPos, {} });
            }

            auto& events = m.segments.back().events;

            if (! events.empty() && lastPos <= events.back().first + 0.001)
                events.back().second = value;   // several values of one op
            else
                events.push_back ({ lastPos, value });
        }

        void curveHasChanged (te::AutomatableParameter&) override {}

        // Knob in the open window of a plugin. Not what the plugin still
        // reports about an op that just ran (loading a preset)
        bool movedInWindow (te::AutomatableParameter& p) const
        {
            auto* plugin = p.getPlugin();
            return plugin != nullptr && ctx.songOpDepth == 0 && juce::Time::getMillisecondCounter() - lastOtherOp > 500
                && pluginWindowOpen (*plugin);
        }

        void timerCallback() override
        {
            // Not in the middle of an op (nested message loop) or with a
            // parked project swapped in
            if (ctx.songOpDepth == 0 && ctx.addressDepth == 0)
                sync (false);
        }
    };

    namespace
    {
        AutomationCapture& captureOf (DawdContext& ctx)
        {
            if (ctx.autoCapture == nullptr)
                ctx.autoCapture = std::make_shared<AutomationCapture> (ctx);

            return *ctx.autoCapture;
        }

        void writeMoves (te::AutomatableParameter& p, const AutomationCapture::Moves& m)
        {
            auto& curve = p.getCurve();
            const float shape = p.isDiscrete() ? 1.0f : 0.0f;
            const auto sec = [] (double s) { return te::TimePosition::fromSeconds (s); };
            constexpr double after = 1.0e-6;

            for (auto& s : m.segments)
            {
                // The old curve goes on before and after the stretch
                const bool hadCurve = curve.getNumPoints() > 0;
                const auto before = hadCurve ? curve.getValueAt (sec (s.start), m.original) : m.original;
                const auto next = hadCurve ? curve.getValueAt (sec (s.end + after), m.original) : m.original;

                curve.removePointsInRegion ({ sec (s.start), sec (s.end + after) }, nullptr);

                if (s.start > 0)
                    curve.addPoint (sec (s.start), before, shape, nullptr);

                double t = s.start;
                float value = before;

                for (auto& e : s.events)
                {
                    // A value holds until the next move, no slow ramp to it
                    if (e.first - t > 0.1)
                        curve.addPoint (sec (e.first - 0.05), value, shape, nullptr);

                    curve.addPoint (sec (e.first), e.second, shape, nullptr);
                    t = e.first;
                    value = e.second;
                }

                curve.addPoint (sec (s.end), value, shape, nullptr);

                if (hadCurve)
                    curve.addPoint (sec (s.end), next, shape, nullptr);

                // As the engine does after recording
                curve.simplify (te::TimeRange (sec (juce::jmax (0.0, s.start - 0.001)), sec (s.end + 0.001)), 0.01, 0.002f, nullptr);
            }
        }
    }

    bool isControlMove (const juce::String& op, const juce::var& cmd)
    {
        if (op == "trackMix" || op == "groupMix")
            return cmd.hasProperty ("volumeDb") || cmd.hasProperty ("pan");

        return op == "setParameter" || op == "setWet" || op == "setEdge";
    }

    void captureSync (DawdContext& ctx, bool reattach)     { captureOf (ctx).sync (reattach); }
    void captureAdopt (DawdContext& ctx)                   { captureOf (ctx).adopt(); }
    void captureEndPass (DawdContext& ctx)                 { captureOf (ctx).endPassAtPlayhead(); }
    int captureCount (DawdContext& ctx)                    { return ctx.autoCapture != nullptr ? (int) ctx.autoCapture->moves.size() : 0; }

    CaptureMoveScope::CaptureMoveScope (DawdContext& ctx, bool active)
        : capture (active ? ctx.autoCapture : nullptr)
    {
        if (capture != nullptr)
            ++capture->moveDepth;
    }

    CaptureMoveScope::~CaptureMoveScope()
    {
        if (capture != nullptr)
            --capture->moveDepth;
    }

    juce::StringArray captureWrite (DawdContext& ctx, int& lost)
    {
        auto moves = captureOf (ctx).take();
        juce::StringArray ids;

        for (auto& t : listAutomationTargets (*ctx.edit))
        {
            if (t.bindings.empty())
                continue;

            auto& p = *t.bindings.front().param;
            auto it = moves.find (AutomationCapture::keyOf (p));

            if (it == moves.end())
                continue;

            writeMoves (p, it->second);
            ids.add (t.id);
            moves.erase (it);
        }

        lost = (int) moves.size();
        return ids;
    }
}
