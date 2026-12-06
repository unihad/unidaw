#include "Ops.h"
#include "../ClipChain.h"
#include "../EngineHelpers.h"
#include "../Resources.h"
#include "../Routing.h"
#include "../MidiLearn.h"

// Guided steps: a guide is a list of steps, each with a control in the
// Flow UI (target, a CSS selector), what to do (text), what to expect
// (expect) and when the step is done (done). The Flow UI highlights the
// target of the current step; the step moves on by itself once its done
// condition holds — after any op, so it does not matter whether the user,
// an agent or OSC did it. Bundled guides live in guides/<name>.json; an
// agent may send a guide of its own to guideStart and follow the user
// with guideState (status per step).
//
// done: { op, params?, has? } — that op ran successfully, with these
//       parameter values (track by name or index; from, to and plugin by
//       id or name — track, module label or plugin name, group) and these
//       keys present ("points[].bend": an element of the array points has
//       bend);
//       or { state: { playing?, automationRecord?, midiLearning? } } — the
//       session is in that state (midiLearning: waiting for a controller
//       CC). No done = the user clicks "Next" (guideNext).
// open: [{ target, text }] — how to reach a target that sits in a closed
//       panel (lane, popover, dock tab), outermost first. While the step's
//       target is hidden, the Flow UI highlights the last of these whose
//       target is visible and not on (panel open already) and shows its
//       text instead.
namespace dawd
{
    namespace
    {
        juce::File guidesDir()
        {
            return resourceDir ("guides");
        }

        juce::Array<juce::File> guideFiles()
        {
            auto files = guidesDir().findChildFiles (juce::File::findFiles, false, "*.json");
            files.sort();
            return files;
        }

        // Empty = fine; otherwise the error text
        juce::String checkGuide (const juce::var& g)
        {
            auto steps = g.getProperty ("steps", {});

            if (! g.isObject() || ! steps.isArray() || steps.size() == 0)
                return "guide has no steps";

            for (int i = 0; i < steps.size(); ++i)
            {
                auto s = steps[i];
                auto at = "step " + juce::String (i + 1) + ": ";

                if (! s.isObject() || s.getProperty ("text", {}).toString().isEmpty())
                    return at + "no text";

                if (auto open = s.getProperty ("open", {}); ! open.isVoid())
                {
                    bool good = open.isArray() && open.size() > 0;

                    for (int k = 0; good && k < open.size(); ++k)
                        good = open[k].getProperty ("target", {}).toString().isNotEmpty()
                            && open[k].getProperty ("text", {}).toString().isNotEmpty();

                    if (! good)
                        return at + "open needs a list of {target, text}";
                }

                // device: a picture of the controller with the controls of
                // the step lit ({model: "push2", controls: ["enc1"]}); the ids
                // are the data-ctl of the picture in the Flow UI
                if (auto device = s.getProperty ("device", {}); ! device.isVoid())
                {
                    auto controls = device.getProperty ("controls", {});
                    bool good = device.getProperty ("model", {}).toString() == "push2"
                             && controls.isArray() && controls.size() > 0;

                    for (int k = 0; good && k < controls.size(); ++k)
                        good = controls[k].isString() && controls[k].toString().isNotEmpty();

                    if (! good)
                        return at + "device needs {model: \"push2\", controls: [ids]}";
                }

                if (auto done = s.getProperty ("done", {}); ! done.isVoid())
                {
                    auto state = done.getProperty ("state", {});

                    if (! done.isObject() || (done.getProperty ("op", {}).toString().isEmpty() && ! state.isObject()))
                        return at + "done needs op or state";

                    if (auto* st = state.getDynamicObject())
                        for (auto& kv : st->getProperties())
                            if (kv.name.toString() != "playing" && kv.name.toString() != "automationRecord"
                                && kv.name.toString() != "midiLearning")
                                return at + "unknown state " + kv.name.toString() + " (playing, automationRecord, midiLearning)";
                }
            }

            return {};
        }

        juce::var trackRef (DawdContext& ctx, const juce::var& v)
        {
            if (ctx.edit != nullptr && v.isString())
                if (auto idx = trackIndexFor (*ctx.edit, v.toString()); idx >= 0)
                    return idx;

            return v;
        }

        bool sameValue (const juce::var& a, const juce::var& b)
        {
            if ((a.isInt() || a.isInt64() || a.isDouble()) && (b.isInt() || b.isInt64() || b.isDouble()))
                return std::abs ((double) a - (double) b) < 1e-9;

            return a == b && a.isString() == b.isString();
        }

        // A routing endpoint (from, to, plugin): the UI sends ids (t0, p3),
        // an agent's guide names them — track name, module label or plugin
        // name ("Reverb"), group name
        bool sameEndpoint (DawdContext& ctx, const juce::var& want, const juce::var& got)
        {
            if (sameValue (want, got))
                return true;

            if (ctx.edit == nullptr || ! want.isString())
                return false;

            auto& edit = *ctx.edit;
            auto canon = [&edit] (const juce::String& ref) -> juce::String
            {
                if (auto m = moduleIdFor (edit, ref); m.isNotEmpty())
                    return m;

                if (auto g = groupIdFor (edit, ref); g.isNotEmpty())
                    return g;

                if (auto* cp = findClipPlugin (edit, ref))   // plugin at a clip: c<N> or its name
                    return clipPluginId (*cp);

                if (! ref.containsOnly ("-0123456789"))
                    if (auto idx = trackIndexFor (edit, ref); idx >= 0)
                        return "t" + juce::String (idx);

                return ref;
            };

            auto g = canon (got.toString());

            if (canon (want.toString()) == g)
                return true;

            if (auto* m = findModuleTrack (edit, g))
                if (auto* p = modulePlugin (*m))
                    return p->getName().equalsIgnoreCase (want.toString().trim());

            if (auto* cp = findClipPlugin (edit, g))
                return cp->getName().equalsIgnoreCase (want.toString().trim());

            return false;
        }

        // #id targets of a guide that the Flow UI does not have — an agent
        // cannot see the page, so it learns at guideStart, not the user
        juce::String checkTargets (DawdContext& ctx, const juce::var& steps)
        {
            if (! ctx.uiFile.existsAsFile())
                return {};

            const auto html = ctx.uiFile.loadFileAsString();

            for (int i = 0; i < steps.size(); ++i)
            {
                // the step's target and the controls of its open list
                juce::StringArray targets (steps[i].getProperty ("target", {}).toString());

                if (auto* open = steps[i].getProperty ("open", {}).getArray())
                    for (auto& o : *open)
                        targets.add (o.getProperty ("target", {}).toString());

                for (auto& target : targets)
                for (int at = target.indexOfChar ('#'); at >= 0; at = target.indexOfChar (at + 1, '#'))
                {
                    int end = at + 1;

                    while (end < target.length() && (juce::CharacterFunctions::isLetterOrDigit (target[end])
                                                     || target[end] == '-' || target[end] == '_'))
                        ++end;

                    const auto id = target.substring (at + 1, end);

                    // in the markup (id="x") or set by the script (el.id = 'x')
                    if (id.isNotEmpty() && ! html.contains ("id=\"" + id + "\"") && ! html.contains (".id = '" + id + "'"))
                        return "step " + juce::String (i + 1) + ": no control #" + id + " in the Flow UI";
                }

                // controls of the device picture (data-ctl="enc1")
                if (auto* controls = steps[i].getProperty ("device", {}).getProperty ("controls", {}).getArray())
                    for (auto& c : *controls)
                        if (! html.contains ("data-ctl=\"" + c.toString() + "\""))
                            return "step " + juce::String (i + 1) + ": no control " + c.toString()
                                 + " on the Push 2 picture (enc1..enc8, upper1..8, lower1..8, display, pads, play, record, device, mix, undo ...)";
            }

            return {};
        }

        bool stepDone (DawdContext& ctx, const juce::var& done, const juce::String& op, const juce::var& cmd, bool ok)
        {
            if (auto state = done.getProperty ("state", {}); state.isObject())
            {
                if (state.hasProperty ("playing"))
                    if (ctx.edit == nullptr || ctx.edit->getTransport().isPlaying() != (bool) state.getProperty ("playing", false))
                        return false;

                if (state.hasProperty ("automationRecord"))
                    if (ctx.autoRecMode != state.getProperty ("automationRecord", {}).toString())
                        return false;

                if (state.hasProperty ("midiLearning"))
                    if (midiLearnLearning() != (bool) state.getProperty ("midiLearning", false))
                        return false;

                return true;
            }

            if (! ok || done.getProperty ("op", {}).toString() != op)
                return false;

            if (auto* params = done.getProperty ("params", {}).getDynamicObject())
                for (auto& kv : params->getProperties())
                {
                    if (! cmd.hasProperty (kv.name))
                        return false;

                    auto want = kv.value, got = cmd.getProperty (kv.name, {});

                    const auto key = kv.name.toString();

                    if (key == "track")
                    {
                        want = trackRef (ctx, want);
                        got = trackRef (ctx, got);
                    }

                    if (key == "from" || key == "to" || key == "plugin" ? ! sameEndpoint (ctx, want, got)
                                                                        : ! sameValue (want, got))
                        return false;
                }

            // "points[].bend": some element of the array points has key bend
            if (auto has = done.getProperty ("has", {}); has.isArray())
                for (auto& k : *has.getArray())
                {
                    auto key = k.toString();

                    if (key.contains ("[]."))
                    {
                        auto arr = cmd.getProperty (juce::Identifier (key.upToFirstOccurrenceOf ("[].", false, false)), {});
                        juce::Identifier inner (key.fromFirstOccurrenceOf ("[].", false, false));
                        bool found = false;

                        if (auto* a = arr.getArray())
                            for (auto& el : *a)
                                found = found || el.hasProperty (inner);

                        if (! found)
                            return false;
                    }
                    else if (! cmd.hasProperty (juce::Identifier (key)))
                        return false;
                }

            return true;
        }

        // Steps whose done holds already (a state condition) are skipped
        // right away — e.g. latch is still on from an earlier try
        void skipSettled (DawdContext& ctx)
        {
            auto steps = ctx.guide.getProperty ("steps", {});

            while (ctx.guideStep < steps.size())
            {
                auto done = steps[ctx.guideStep].getProperty ("done", {});

                if (! done.getProperty ("state", {}).isObject() || ! stepDone (ctx, done, {}, {}, true))
                    break;

                ctx.guideStatus.add ("done");
                ++ctx.guideStep;
            }
        }

        juce::var startGuide (DawdContext& ctx, juce::var g, const juce::String& name)
        {
            g = g.clone();
            g.getDynamicObject()->setProperty ("name", name);
            ctx.guide = g;
            ctx.guideStep = 0;
            ctx.guideStatus.clear();
            ctx.guideEnded = juce::var();
            skipSettled (ctx);
            return resultObj (true, { { "guide", guideView (ctx) } });
        }
    }

    juce::var guideView (DawdContext& ctx)
    {
        if (! ctx.guide.isObject())
            return {};

        auto steps = ctx.guide.getProperty ("steps", {});
        auto* o = new juce::DynamicObject();
        o->setProperty ("name", ctx.guide.getProperty ("name", {}));
        o->setProperty ("title", ctx.guide.getProperty ("title", "Guide"));
        o->setProperty ("step", ctx.guideStep);
        o->setProperty ("total", steps.size());
        o->setProperty ("done", ctx.guideStep >= steps.size());

        if (ctx.guideStep < steps.size())
        {
            auto s = steps[ctx.guideStep];

            for (auto key : { "target", "text", "expect", "open", "device" })
                if (s.hasProperty (key))
                    o->setProperty (key, s.getProperty (key, {}));

            o->setProperty ("manual", ! s.getProperty ("done", {}).isObject());
        }
        else if (ctx.guide.hasProperty ("finish"))
        {
            o->setProperty ("text", ctx.guide.getProperty ("finish", {}));
        }

        return juce::var (o);
    }

    // guideView plus every step with its status: done | skipped | current |
    // open — what an agent polls to follow the user
    static juce::var guideReport (DawdContext& ctx)
    {
        auto view = guideView (ctx);

        if (! view.isObject())
            return view;

        auto steps = ctx.guide.getProperty ("steps", {});
        juce::Array<juce::var> list;

        for (int i = 0; i < steps.size(); ++i)
        {
            auto* s = new juce::DynamicObject();
            s->setProperty ("text", steps[i].getProperty ("text", {}));
            s->setProperty ("status", i < ctx.guideStatus.size() ? ctx.guideStatus[i]
                                    : i == ctx.guideStep         ? juce::String ("current")
                                                                 : juce::String ("open"));
            list.add (juce::var (s));
        }

        view.getDynamicObject()->setProperty ("steps", list);
        return view;
    }

    bool guideAfterOp (DawdContext& ctx, const juce::String& op, const juce::var& cmd, bool ok)
    {
        if (! ctx.guide.isObject() || op.startsWith ("guide"))
            return false;

        auto steps = ctx.guide.getProperty ("steps", {});

        if (ctx.guideStep >= steps.size())
            return false;

        auto done = steps[ctx.guideStep].getProperty ("done", {});

        if (! done.isObject() || ! stepDone (ctx, done, op, cmd, ok))
            return false;

        ctx.guideStatus.add ("done");
        ++ctx.guideStep;
        skipSettled (ctx);
        return true;
    }

    juce::var startGuideFor (DawdContext& ctx, const juce::String& testProject)
    {
        for (auto& f : guideFiles())
            if (auto g = juce::JSON::parse (f); g.getProperty ("testProject", {}).toString() == testProject
                                                && checkGuide (g).isEmpty())
                return startGuide (ctx, g, f.getFileNameWithoutExtension()).getProperty ("guide", {});

        return {};
    }

    juce::var opListGuides (DawdContext&, const juce::var&)
    {
        juce::Array<juce::var> list;

        for (auto& f : guideFiles())
            if (auto g = juce::JSON::parse (f); g.isObject())
            {
                auto* o = new juce::DynamicObject();
                o->setProperty ("name", f.getFileNameWithoutExtension());
                o->setProperty ("title", g.getProperty ("title", f.getFileNameWithoutExtension()));
                o->setProperty ("description", g.getProperty ("description", {}));
                o->setProperty ("steps", g.getProperty ("steps", {}).size());

                if (g.hasProperty ("testProject"))
                    o->setProperty ("testProject", g.getProperty ("testProject", {}));

                list.add (juce::var (o));
            }

        return resultObj (true, { { "guides", list } });
    }

    // guideStart {name} — a bundled guide; {title?, steps, finish?} — one
    // of the caller's own (an agent showing a workflow)
    juce::var opGuideStart (DawdContext& ctx, const juce::var& cmd)
    {
        if (cmd.hasProperty ("steps"))
        {
            if (auto err = checkGuide (cmd); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

            if (auto err = checkTargets (ctx, cmd.getProperty ("steps", {})); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

            auto g = new juce::DynamicObject();

            for (auto key : { "title", "description", "steps", "finish" })
                if (cmd.hasProperty (key))
                    g->setProperty (key, cmd.getProperty (key, {}));

            return startGuide (ctx, juce::var (g), {});
        }

        auto name = cmd.getProperty ("name", {}).toString();

        if (name.isEmpty())
            return resultObj (false, { { "error", "no name or steps (listGuides names the guides)" } });

        auto file = guidesDir().getChildFile (name + ".json");

        if (! name.containsOnly ("abcdefghijklmnopqrstuvwxyz0123456789-") || ! file.existsAsFile())
            return resultObj (false, { { "error", "unknown guide: " + name + " (listGuides names them)" } });

        auto g = juce::JSON::parse (file);

        if (auto err = checkGuide (g); err.isNotEmpty())
            return resultObj (false, { { "error", "guide " + name + ": " + err } });

        return startGuide (ctx, g, name);
    }

    // Moves on by hand: the "Next" button (a step without done), or skip
    juce::var opGuideNext (DawdContext& ctx, const juce::var&)
    {
        if (! ctx.guide.isObject())
            return resultObj (false, { { "error", "no guide running" } });

        if (auto steps = ctx.guide.getProperty ("steps", {}); ctx.guideStep < steps.size())
        {
            // A step without done is finished by Next; one with done the
            // user skipped
            ctx.guideStatus.add (steps[ctx.guideStep].getProperty ("done", {}).isObject() ? "skipped" : "done");
            ++ctx.guideStep;
            skipSettled (ctx);
        }

        return resultObj (true, { { "guide", guideView (ctx) } });
    }

    juce::var opGuideStop (DawdContext& ctx, const juce::var&)
    {
        const bool was = ctx.guide.isObject();

        // guideState keeps reporting how far the user got
        if (was)
            ctx.guideEnded = guideReport (ctx);

        ctx.guide = juce::var();
        ctx.guideStep = 0;
        ctx.guideStatus.clear();
        return resultObj (true, { { "stopped", was } });
    }

    // guide: the running guide with the status of every step; without one,
    // ended: the last guide as it was when it was stopped
    juce::var opGuideState (DawdContext& ctx, const juce::var&)
    {
        auto res = resultObj (true, { { "guide", guideReport (ctx) } });

        if (! ctx.guide.isObject() && ctx.guideEnded.isObject())
            res.getDynamicObject()->setProperty ("ended", ctx.guideEnded);

        return res;
    }
}
