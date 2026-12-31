#include "Ops.h"
#include "../ClipChain.h"
#include "../Automation.h"
#include "../AutomationCapture.h"
#include "../EngineHelpers.h"
#include "../Routing.h"
#include "../OpRegistry.h"

// Automation (family processing): parameters of tracks, plugins and
// routing matrix over song time. Targets and units: Automation.h.
namespace dawd
{
    juce::var opListAutomatable (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        auto target = cmd.getProperty ("target", {}).toString().trim();

        // target: node id or name of track, module or group — an
        // unknown target is an error (field test remix-1: the track name
        // silently gave an empty list)
        if (target.isNotEmpty())
        {
            const auto num = target.substring (1);
            const bool isId = target.length() > 1 && num.containsOnly ("0123456789");
            juce::String node;

            if (isId && target.startsWithChar ('t'))
                node = num.getIntValue() < userTracks (edit).size() ? target : juce::String();
            else if (isId && target.startsWithChar ('p'))
                node = findModuleTrack (edit, target) != nullptr ? target : juce::String();
            else if (isId && target.startsWithChar ('g'))
                node = groupIdFor (edit, target);
            else if (auto ti = trackIndexFor (edit, target); ti >= 0 && ti < userTracks (edit).size())
                node = "t" + juce::String (ti);
            else if (auto m = moduleIdFor (edit, target); m.isNotEmpty())
                node = m;
            else if (auto* cp = findClipPlugin (edit, target))   // plugin at a clip: id or name
                node = clipPluginId (*cp);
            else
                node = groupIdFor (edit, target);

            if (node.isEmpty())
                return resultObj (false, { { "error", "no such target: " + target + " (t<i>, p<N>, g<N>, c<N> or a track, module, group or clip plugin name)" } });

            target = node;
        }

        auto targets = listAutomationTargets (edit, target);

        // compact without target (MCP): per node only name and count — the
        // full list had 119 000 characters (field test remix-1)
        if (target.isEmpty() && (bool) cmd.getProperty ("compact", false))
        {
            auto names = nodeNames (edit);
            juce::StringArray order;
            std::map<juce::String, std::pair<juce::String, int>> nodes;   // node -> name, count

            for (auto& t : targets)
            {
                const bool edge = t.id.startsWith ("edge:") || t.id.startsWith ("feedback:");
                auto node = edge ? t.id.fromFirstOccurrenceOf (":", false, false).upToFirstOccurrenceOf (">", false, false)
                                 : t.id.upToFirstOccurrenceOf (".", false, false);
                order.addIfNotAlreadyThere (node);
                auto& n = nodes[node];

                if (n.first.isEmpty() && ! edge)
                {
                    n.first = names[node];
                }

                ++n.second;
            }

            juce::Array<juce::var> list;

            for (auto& n : order)
                list.add (resultObj (true, { { "target", n }, { "name", nodes[n].first }, { "count", nodes[n].second } }));

            for (auto& v : list)
                v.getDynamicObject()->removeProperty ("ok");

            return resultObj (true, { { "targets", list },
                                      { "note", juce::String::fromUTF8 ("parameters per node — listAutomatable {target} lists one node's (id or name), detail: true all") } });
        }

        juce::Array<juce::var> params;

        for (auto& t : targets)
            params.add (describeAutomationTarget (t, false));

        return resultObj (true, { { "params", params } });
    }

    // Read-only: one target with points, without param all automated targets
    // (for the lanes in the timeline)
    juce::var opAutomation (DawdContext& ctx, const juce::var& cmd)
    {
        auto id = cmd.getProperty ("param", {}).toString();

        if (id.isNotEmpty())
        {
            auto t = findAutomationTarget (*ctx.edit, id);

            if (t.error.isNotEmpty())
                return resultObj (false, { { "error", t.error } });

            auto o = describeAutomationTarget (t, true, true);
            o.getDynamicObject()->setProperty ("ok", true);

            if (auto texts = (bool) cmd.getProperty ("texts", false) ? automationTexts (t) : juce::var(); ! texts.isVoid())
                o.getDynamicObject()->setProperty ("texts", texts);

            return o;
        }

        juce::Array<juce::var> params, modifiers;

        for (auto& t : listAutomationTargets (*ctx.edit, {}, true))
        {
            if (t.bindings.front().param->getCurve().getNumPoints() > 0)
                params.add (describeAutomationTarget (t, true));

            if (! describeModifier (t).isVoid())
                modifiers.add (describeAutomationTarget (t, false));
        }

        return resultObj (true, { { "params", params }, { "modifiers", modifiers } });
    }

    juce::var opSetAutomation (DawdContext& ctx, const juce::var& cmd)
    {
        auto id = cmd.getProperty ("param", {}).toString();
        auto t = findAutomationTarget (*ctx.edit, id);

        if (t.error.isNotEmpty())
            return resultObj (false, { { "error", t.error } });

        // real per point (plugin parameter) -> value; the action holds value
        juce::var points;

        if (auto err = resolveAutomationReals (t, cmd.getProperty ("points", {}), points); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        if (auto err = validateAutomationPoints (t, points); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        writeAutomation (*ctx.edit, t, points);

        // Follow-up calls on the same parameter (dragging points) = one action
        auto params = new juce::DynamicObject();
        params->setProperty ("param", id);
        params->setProperty ("points", points);
        recordNodeAction (ctx, "process", "setAutomation", juce::var (params), {}, true);

        auto o = describeAutomationTarget (t, true, true);
        o.getDynamicObject()->setProperty ("ok", true);
        return o;
    }

    juce::var opClearAutomation (DawdContext& ctx, const juce::var& cmd)
    {
        auto id = cmd.getProperty ("param", {}).toString();
        auto t = findAutomationTarget (*ctx.edit, id);

        if (t.error.isNotEmpty())
            return resultObj (false, { { "error", t.error } });

        writeAutomation (*ctx.edit, t, juce::var (juce::Array<juce::var>()));

        auto params = new juce::DynamicObject();
        params->setProperty ("param", id);
        recordNodeAction (ctx, "process", "clearAutomation", juce::var (params));

        auto o = describeAutomationTarget (t, false, true);
        o.getDynamicObject()->setProperty ("ok", true);
        return o;
    }

    // Modifier (LFO, step) on a target: create or change — follow-up calls on
    // the same target are one action; the action holds the whole
    // settings (coalesced, it replaces the previous one)
    juce::var opSetModifier (DawdContext& ctx, const juce::var& cmd)
    {
        auto id = cmd.getProperty ("param", {}).toString();
        auto t = findAutomationTarget (*ctx.edit, id);

        if (t.error.isNotEmpty())
            return resultObj (false, { { "error", t.error } });

        if (auto err = validateModifier (t, cmd); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        writeModifier (*ctx.edit, t, cmd);
        auto m = describeModifier (t);

        if (m.isVoid())
            return resultObj (false, { { "error", "no modifier possible on " + id } });

        auto params = new juce::DynamicObject();
        params->setProperty ("param", id);

        for (auto& nv : m.getDynamicObject()->getProperties())
            if (nv.name.toString() != "low" && nv.name.toString() != "high")
                params->setProperty (nv.name, nv.value);

        recordNodeAction (ctx, "process", "setModifier", juce::var (params), {}, true);

        auto o = describeAutomationTarget (t, false, true);
        o.getDynamicObject()->setProperty ("ok", true);
        return o;
    }

    juce::var opClearModifier (DawdContext& ctx, const juce::var& cmd)
    {
        auto id = cmd.getProperty ("param", {}).toString();
        auto t = findAutomationTarget (*ctx.edit, id);

        if (t.error.isNotEmpty())
            return resultObj (false, { { "error", t.error } });

        clearModifier (*ctx.edit, t);

        auto params = new juce::DynamicObject();
        params->setProperty ("param", id);
        recordNodeAction (ctx, "process", "clearModifier", juce::var (params));

        auto o = describeAutomationTarget (t, false, true);
        o.getDynamicObject()->setProperty ("ok", true);
        return o;
    }

    // Automation recording: the engine records (AutomationRecordManager,
    // mode per track), unidaw only switches it on for one pass from play
    // to stop and books the result. Modes (engine names):
    //   touch  records while the value changes; 2 s without a change end
    //          the touch, the old curve continues
    //   latch  records from the first change until stop, the last value holds
    //   write  like latch, and every parameter that already has a curve is
    //          overwritten from play start with the value its control shows
    namespace
    {
        void setTrackModes (te::Edit& edit, const juce::String& mode)
        {
            for (auto* t : te::getAllTracks (edit))
                if (mode == "off")
                    t->state.removeProperty (te::IDs::automationMode, nullptr);
                else
                    t->state.setProperty (te::IDs::automationMode, mode, nullptr);
        }

        std::vector<std::array<double, 3>> rawPoints (te::AutomatableParameter& p)
        {
            std::vector<std::array<double, 3>> out;
            auto& curve = p.getCurve();

            for (int i = 0; i < curve.getNumPoints(); ++i)
                out.push_back ({ curve.getPointTime (i).inSeconds(), (double) curve.getPointValue (i), (double) curve.getPointCurve (i) });

            return out;
        }
    }

    // What the controls of all automated targets show now: the curve value,
    // or the value set since
    HeldValues automationHeld (te::Edit& edit)
    {
        HeldValues held;

        for (auto& t : listAutomationTargets (edit, {}, true))
            for (auto& b : t.bindings)
                held[t.id].push_back (b.param->getCurrentBaseValue());

        return held;
    }

    void startAutomationPass (DawdContext& ctx, const HeldValues& held)
    {
        if (ctx.autoRecPass)
            finishAutomationPass (ctx);

        ctx.autoRecEnded = juce::var();

        if (ctx.autoRecMode == "off" || ctx.edit == nullptr)
            return;

        auto& edit = *ctx.edit;
        DawdContext::AutomationPass pass;
        pass.edit = &edit;

        for (auto& t : listAutomationTargets (edit))
            for (auto& b : t.bindings)
                pass.before[t.id].push_back (rawPoints (*b.param));

        // Write punches in with the set value, and that is what sounds from then
        // on. Behind a curve it can be any old one: the shown value becomes the set one
        if (ctx.autoRecMode == "write")
        {
            auto values = automationHeld (edit);

            for (auto& [id, v] : held)
                values[id] = v;

            for (auto& t : listAutomationTargets (edit, {}, true))
            {
                auto& v = values[t.id];

                for (size_t i = 0; i < juce::jmin (t.bindings.size(), v.size()); ++i)
                    if (t.bindings[i].param->getCurve().getNumPoints() > 0)
                        t.bindings[i].param->setParameter (v[i], juce::sendNotification);
            }
        }

        ctx.autoRecPass = std::move (pass);
        setTrackModes (edit, ctx.autoRecMode);
        edit.getAutomationRecordManager().setWritingAutomation (true);

        if (ctx.autoRecWatch == nullptr)
        {
            auto* c = &ctx;
            ctx.autoRecWatch = std::make_unique<te::LambdaTimer> ([c]
            {
                if (c->addressDepth > 0)
                    return;   // a parked project is swapped in (ops/Projects.cpp)

                if (! c->autoRecPass || c->edit == nullptr || c->edit.get() != c->autoRecPass->edit
                    || ! c->edit->getTransport().isPlaying())
                {
                    auto recorded = finishAutomationPass (*c);

                    if (recorded.size() > 0)
                    {
                        for (auto& entry : *recorded.getArray())
                            entry.getDynamicObject()->removeProperty ("points");

                        c->autoRecEnded = recorded;
                        ++c->autoRecEndSeq;
                    }
                }
            });
        }

        ctx.autoRecWatch->startTimerHz (10);
    }

    // The recording status is what keeps a parameter off its curve
    struct WriteStartScope::Hold : te::AutomatableParameter::Listener
    {
        std::vector<te::AutomatableParameter::Ptr> params;

        ~Hold() override
        {
            for (auto& p : params)
                p->removeListener (this);
        }

        void curveHasChanged (te::AutomatableParameter&) override {}
        void parameterChanged (te::AutomatableParameter& p, float) override    { p.startRecordingStatus(); }
    };

    WriteStartScope::WriteStartScope (DawdContext& ctx, bool controlMove)
    {
        if (! controlMove || ctx.autoRecMode != "write" || ctx.edit == nullptr || ctx.edit->getTransport().isPlaying())
            return;

        hold = std::make_unique<Hold>();

        for (auto& t : listAutomationTargets (*ctx.edit, {}, true))
            for (auto& b : t.bindings)
                if (b.param->getCurve().getNumPoints() > 0)
                {
                    hold->params.push_back (b.param);
                    b.param->addListener (hold.get());
                }
    }

    WriteStartScope::~WriteStartScope() = default;

    juce::var finishAutomationPass (DawdContext& ctx)
    {
        juce::Array<juce::var> recorded;

        if (ctx.autoRecWatch != nullptr)
            ctx.autoRecWatch->stopTimer();

        if (! ctx.autoRecPass)
            return recorded;

        auto pass = std::move (*ctx.autoRecPass);
        ctx.autoRecPass.reset();

        // Edit switched during the pass (checkout, undo): the old one is gone
        if (ctx.edit == nullptr || ctx.edit.get() != pass.edit)
            return recorded;

        auto& edit = *ctx.edit;
        auto& arm = edit.getAutomationRecordManager();
        arm.punchOut (false);
        arm.setWritingAutomation (false);
        setTrackModes (edit, "off");

        // Changed curves: back to the state before the pass, then the
        // recorded points as setAutomation — node action and undo as if
        // written by hand. No auto-branch: the ops that moved the values
        // already chose the node (the first fader value opens "Song: Mix"),
        // the curves belong to the node the pass ran in
        struct AutoBranchOff
        {
            TreeState* t;
            bool was;
            ~AutoBranchOff() { if (t != nullptr) t->autoBranch = was; }
        } autoBranchOff { ctx.tree ? &*ctx.tree : nullptr, ctx.tree && ctx.tree->autoBranch };

        if (ctx.tree)
            ctx.tree->autoBranch = false;

        for (auto& t : listAutomationTargets (edit))
        {
            auto it = pass.before.find (t.id);
            const std::vector<std::array<double, 3>> none;
            const auto& was = it != pass.before.end() && ! it->second.empty() ? it->second.front() : none;

            if (t.bindings.empty() || rawPoints (*t.bindings.front().param) == was)
                continue;

            auto points = readAutomation (t);

            for (size_t i = 0; i < t.bindings.size(); ++i)
            {
                auto& curve = t.bindings[i].param->getCurve();
                curve.clear (nullptr);

                if (it != pass.before.end() && i < it->second.size())
                    for (auto& p : it->second[i])
                        curve.addPoint (te::TimePosition::fromSeconds (p[0]), (float) p[1], (float) p[2], nullptr);
            }

            auto cmd = new juce::DynamicObject();
            cmd->setProperty ("param", t.id);
            cmd->setProperty ("points", points);
            auto r = executeOp (ctx, "setAutomation", juce::var (cmd));

            auto entry = new juce::DynamicObject();
            entry->setProperty ("param", t.id);
            entry->setProperty ("label", t.label);
            entry->setProperty ("points", points.size());

            if (! (bool) r.getProperty ("ok", false))
                entry->setProperty ("error", r.getProperty ("error", {}));

            recorded.add (juce::var (entry));

            // Safety: an edit change would take the remaining targets along
            if (ctx.edit.get() != &edit)
                break;
        }

        return recorded;
    }

    // Arm automation recording for the next passes (session setting, not
    // in the edit); without mode only read
    juce::var opAutomationRecord (DawdContext& ctx, const juce::var& cmd)
    {
        juce::var recorded;

        if (cmd.hasProperty ("mode"))
        {
            auto mode = cmd.getProperty ("mode", {}).toString();

            if (mode != "off" && mode != "touch" && mode != "latch" && mode != "write")
                return resultObj (false, { { "error", "mode must be off, touch, latch or write" } });

            // Switching during a pass: the pass ends here (books what it
            // has), with another mode a new one starts at the playhead
            if (ctx.autoRecPass)
                recorded = finishAutomationPass (ctx);

            // Controls set for write follow their curves again
            if (ctx.autoRecMode == "write" && mode != "write" && ctx.edit != nullptr)
                for (auto& t : listAutomationTargets (*ctx.edit, {}, true))
                    for (auto& b : t.bindings)
                        b.param->resetRecordingStatus();

            ctx.autoRecMode = mode;

            if (mode != "off" && ctx.edit != nullptr && ctx.edit->getTransport().isPlaying())
                startAutomationPass (ctx);
        }

        auto res = resultObj (true, { { "mode", ctx.autoRecMode }, { "active", ctx.autoRecPass.has_value() } });

        if (recorded.size() > 0)
            res.getDynamicObject()->setProperty ("recorded", recorded);

        return res;
    }

    // The control moves of the last pass without automation recording as
    // curves (AutomationCapture.h). One undo step for all of them; in the tree
    // they are setAutomation actions of the current node, no auto-branch: the
    // moves already chose the node
    juce::var opCaptureAutomation (DawdContext& ctx, const juce::var&)
    {
        if (captureCount (ctx) == 0)
            return resultObj (false, { { "error", "nothing to capture: no fader, pan or plugin knob moved while playing "
                                                  "(with automation recording on, the moves are recorded instead)" } });

        int lost = 0;
        const auto ids = captureWrite (ctx, lost);
        juce::Array<juce::var> captured;

        for (auto& id : ids)
        {
            auto t = findAutomationTarget (*ctx.edit, id);
            auto points = readAutomation (t);
            writeAutomation (*ctx.edit, t, points);   // linked instances get the curve too

            auto params = new juce::DynamicObject();
            params->setProperty ("param", id);
            params->setProperty ("points", points);
            recordNodeAction (ctx, "process", "setAutomation", juce::var (params), {}, true);

            auto entry = new juce::DynamicObject();
            entry->setProperty ("param", id);
            entry->setProperty ("label", t.label);
            entry->setProperty ("points", points.size());
            captured.add (juce::var (entry));
        }

        if (captured.isEmpty())
            return resultObj (false, { { "error", "nothing to capture: the moved controls are gone" } });

        auto res = resultObj (true, { { "captured", captured } });

        if (lost > 0)
            res.getDynamicObject()->setProperty ("lost", lost);

        return res;
    }
}
