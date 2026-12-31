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
// choose: the text of an entry to pick when the target is a list (a
//       <select>, e.g. the plugin list of a chain): the Flow UI puts that
//       entry (exactly that name, else the ones starting with it) on top of
//       the list, marked, so the user finds it there.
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

                    if (done.hasProperty ("folder") && ! done.getProperty ("folder", {}).isObject())
                        return at + "done.folder needs {key: folder name}";

                    if (auto* st = state.getDynamicObject())
                        for (auto& kv : st->getProperties())
                            if (kv.name.toString() != "playing" && kv.name.toString() != "automationRecord"
                                && kv.name.toString() != "midiLearning")
                                return at + "unknown state " + kv.name.toString() + " (playing, automationRecord, midiLearning)";
                }
            }

            return {};
        }

        // Places of the Flow UI by name (guidePlaces): the JSON block
        // <script type="application/json" id="guidePlaces"> in flow.html,
        // next to the controls its selectors name — so an agent shows
        // "sidechain" instead of guessing a CSS selector. An entry: name,
        // title, component (id in COMPONENTS), target, optional open; a
        // target with {track} needs the track of the step, one with {plugin}
        // the name of a module, one with {from} a track or module, one with
        // {section} a section or subsection of the song.
        juce::var loadPlaces (DawdContext& ctx)
        {
            if (! ctx.uiFile.existsAsFile())
                return {};

            const auto html = ctx.uiFile.loadFileAsString();
            const juce::String head ("<script type=\"application/json\" id=\"guidePlaces\">");
            const int at = html.indexOf (head);

            if (at < 0)
                return {};

            const int from = at + head.length();
            const int to = html.indexOf (from, "</script>");
            auto places = juce::JSON::parse (html.substring (from, to < 0 ? html.length() : to));
            return places.isArray() ? places : juce::var();
        }

        // A track name inside a CSS string in double quotes
        juce::String cssString (const juce::String& s)
        {
            return s.replace ("\\", "\\\\").replace ("\"", "\\\"");
        }

        // Steps with place (and track, plugin, from): target, open, component and
        // done from the place; the step's own text, expect, choose and done
        // stay. Empty = fine.
        juce::String resolvePlaces (DawdContext& ctx, juce::var& g)
        {
            auto* steps = g.getProperty ("steps", {}).getArray();

            if (steps == nullptr)
                return {};

            juce::var places;

            for (int i = 0; i < steps->size(); ++i)
            {
                auto& s = steps->getReference (i);
                auto at = "step " + juce::String (i + 1) + ": ";

                if (! s.hasProperty ("place"))
                    continue;

                if (places.isVoid())
                    places = loadPlaces (ctx);

                const auto name = s.getProperty ("place", {}).toString();
                juce::var place;

                if (auto* list = places.getArray())
                    for (auto& p : *list)
                        if (p.getProperty ("name", {}).toString() == name)
                            place = p;

                if (! place.isObject())
                    return at + "unknown place " + name + " (guidePlaces names them)";

                const auto track = s.getProperty ("track", {}).toString();
                const auto json = juce::JSON::toString (place, true);
                const bool needsTrack = json.contains ("{track}");

                if (needsTrack && track.isEmpty())
                    return at + "place " + name + " needs track";

                if (needsTrack && ctx.edit != nullptr && trackIndexFor (*ctx.edit, track) < 0)
                    return at + "no such track: " + track;

                // {section}: a section or subsection by name (subsections, 2026-12-20)
                const auto section = s.getProperty ("section", {}).toString();

                if (json.contains ("{section}"))
                {
                    double a = 0.0, b = 0.0;

                    if (section.isEmpty())
                        return at + "place " + name + " needs section";

                    if (ctx.edit != nullptr && ! namedRange (*ctx.edit, section, a, b))
                        return at + "no such section: " + section;
                }

                // {plugin}: the name of a module as the UI shows it (label or
                // plugin name), {from}: a track or module (a row of the
                // matrix) — not checked, an earlier step may add it
                const auto plugin = s.getProperty ("plugin", {}).toString();
                const auto from = s.getProperty ("from", {}).toString();

                for (auto [key, value] : { std::pair { "plugin", plugin }, std::pair { "from", from } })
                    if (json.contains ("{" + juce::String (key) + "}") && value.isEmpty())
                        return at + "place " + name + " needs " + key;

                // a selector takes the name as a CSS string, a text as it is
                auto fill = [&] (const juce::var& v) -> juce::var
                {
                    return v.toString().replace ("{track}", cssString (track)).replace ("{plugin}", cssString (plugin))
                                       .replace ("{from}", cssString (from)).replace ("{section}", cssString (section));
                };
                auto fillText = [&] (const juce::var& v) -> juce::var
                {
                    return v.toString().replace ("{track}", track).replace ("{plugin}", plugin).replace ("{from}", from)
                                       .replace ("{section}", section);
                };

                auto* o = s.getDynamicObject();
                o->setProperty ("target", fill (place.getProperty ("target", {})));
                if (place.hasProperty ("component"))
                    o->setProperty ("component", place.getProperty ("component", {}));

                if (auto* open = place.getProperty ("open", {}).getArray(); open != nullptr && ! s.hasProperty ("open"))
                {
                    juce::Array<juce::var> list;

                    for (auto& e : *open)
                    {
                        auto* oe = new juce::DynamicObject();
                        oe->setProperty ("target", fill (e.getProperty ("target", {})));
                        oe->setProperty ("text", fillText (e.getProperty ("text", {})));
                        list.add (juce::var (oe));
                    }

                    o->setProperty ("open", list);
                }

                // done of the place (the op its click runs) when the step
                // brings none: the names go in as JSON strings
                if (place.hasProperty ("done") && ! s.hasProperty ("done"))
                {
                    auto quoted = [] (const juce::String& v)
                    {
                        auto j = juce::JSON::toString (juce::var (v));
                        return j.substring (1, j.length() - 1);
                    };
                    o->setProperty ("done", juce::JSON::parse (juce::JSON::toString (place.getProperty ("done", {}), true)
                                                                   .replace ("{track}", quoted (track))
                                                                   .replace ("{plugin}", quoted (plugin))
                                                                   .replace ("{from}", quoted (from))
                                                                   .replace ("{section}", quoted (section))));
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
                    return pluginDisplayName (*p).equalsIgnoreCase (want.toString().trim());

            if (auto* cp = findClipPlugin (edit, g))
                return pluginDisplayName (*cp).equalsIgnoreCase (want.toString().trim());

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

                    if (key == "track" || key == "toTrack")
                    {
                        want = trackRef (ctx, want);
                        got = trackRef (ctx, got);
                    }

                    if (key == "from" || key == "to" || key == "plugin" ? ! sameEndpoint (ctx, want, got)
                                                                        : ! sameValue (want, got))
                        return false;
                }

            // folder {"path": "Live take"}: the path in that key ends in this
            // folder — the rest of the path differs per copy of a test project
            if (auto* folder = done.getProperty ("folder", {}).getDynamicObject())
                for (auto& kv : folder->getProperties())
                    if (cmd.getProperty (kv.name, {}).toString().trimCharactersAtEnd ("/")
                           .fromLastOccurrenceOf ("/", false, false) != kv.value.toString())
                        return false;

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

            for (auto key : { "target", "text", "expect", "open", "device", "component", "choose" })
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
                                                && checkGuide (g).isEmpty() && resolvePlaces (ctx, g).isEmpty())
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

                // group: heading of the guide in the Guides dialog
                if (g.hasProperty ("group"))
                    o->setProperty ("group", g.getProperty ("group", {}));

                list.add (juce::var (o));
            }

        return resultObj (true, { { "guides", list } });
    }

    // The places of the Flow UI an agent can show by name (read-only):
    // name, title, component, track / plugin / from: true when the place needs one
    juce::var opGuidePlaces (DawdContext& ctx, const juce::var&)
    {
        juce::Array<juce::var> list;
        const auto all = loadPlaces (ctx);

        if (auto* places = all.getArray())
            for (auto& p : *places)
            {
                auto* o = new juce::DynamicObject();

                for (auto key : { "name", "title", "component" })
                    if (p.hasProperty (key))
                        o->setProperty (key, p.getProperty (key, {}));

                if (juce::JSON::toString (p, true).contains ("{track}"))
                    o->setProperty ("track", true);

                for (auto key : { "plugin", "from", "section" })
                    if (juce::JSON::toString (p, true).contains ("{" + juce::String (key) + "}"))
                        o->setProperty (key, true);

                list.add (juce::var (o));
            }

        return resultObj (true, { { "places", list } });
    }

    // guideStart {name} — a bundled guide; {title?, steps, finish?} — one
    // of the caller's own (an agent showing a workflow)
    juce::var opGuideStart (DawdContext& ctx, const juce::var& cmd)
    {
        if (cmd.hasProperty ("steps"))
        {
            auto* o = new juce::DynamicObject();
            juce::var g (o);

            for (auto key : { "title", "description", "steps", "finish" })
                if (cmd.hasProperty (key))
                    o->setProperty (key, cmd.getProperty (key, {}).clone());

            if (auto err = checkGuide (g); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

            if (auto err = resolvePlaces (ctx, g); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

            if (auto err = checkTargets (ctx, g.getProperty ("steps", {})); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

            return startGuide (ctx, g, {});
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

        if (auto err = resolvePlaces (ctx, g); err.isNotEmpty())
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
