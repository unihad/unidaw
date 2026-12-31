#include "Ops.h"
#include "../ClipChain.h"
#include "../DeviceViews.h"
#include "../PluginProfiles.h"
#include "../PluginSettings.h"
#include "../Resources.h"
#include "../Routing.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <map>

// Own views of a device (ARCHITECTURE.md, device views; decision
// 2026-12-25-device-views-per-type): the user or an agent builds the panel of
// an instrument or effect from controls — knob, slider, switch, choice,
// envelope, value, label — on a grid and binds each to a parameter or
// setting. One view per device type (format + uid), kept as
// <config>/device-views/<format>-<uid>.json, format "unidaw-device-view",
// version 1. Below it lies the built-in view (decision
// 2026-12-26-built-in-device-views): the file of the same name that ships in
// dawd/device-views/, or for a device without one a view generated from its
// parameters; it shows as long as there is no own view. Like the views of the UI it belongs to the workplace, not to the
// song: no version, no node action, no undo. The controls themselves send
// setParameter, so undo, automation recording and links work as with the
// parameter list.
namespace dawd
{
    namespace
    {
        const int maxColumns = 12, maxRows = 200, maxHeight = 12, maxElements = 200, maxLabel = 60;
        const int maxOptions = 64;

        struct ElementType
        {
            const char* name;
            int w, h;      // default size in grid cells (one row = half a knob)
        };

        const std::vector<ElementType>& elementTypes()
        {
            static const std::vector<ElementType> types {
                { "knob", 1, 2 }, { "slider", 2, 1 }, { "switch", 1, 1 }, { "choice", 2, 1 },
                { "envelope", 4, 3 }, { "value", 1, 1 }, { "label", 2, 1 }
            };
            return types;
        }

        const juce::StringArray envelopeStages { "attack", "decay", "sustain", "release" };

        std::atomic<uint32_t> viewSeq { 0 };

        juce::var err (const juce::String& e)
        {
            return resultObj (false, { { "error", e } });
        }

        struct Device
        {
            te::Plugin* plugin = nullptr;
            juce::String id, format, uid;

            juce::String key() const { return profileSlug (format, uid); }
        };

        // Module ("p3", also by name — executeOp resolves it) or plugin at a clip ("c1")
        Device deviceFor (DawdContext& ctx, const juce::var& cmd)
        {
            Device d;
            d.id = cmd.getProperty ("plugin", {}).toString();

            if (auto* m = findModuleTrack (*ctx.edit, d.id))
                d.plugin = modulePlugin (*m);
            else
                d.plugin = findClipPlugin (*ctx.edit, d.id);

            if (d.plugin == nullptr)
                return d;

            d.format = "builtin";
            d.uid = d.plugin->getPluginType();

            if (auto* ep = dynamic_cast<te::ExternalPlugin*> (d.plugin))
            {
                d.format = ep->desc.pluginFormatName;
                d.uid = juce::String::toHexString (ep->desc.uniqueId);
            }

            return d;
        }

        juce::File viewsDir (DawdContext& ctx)
        {
            return ctx.configDir.getChildFile ("device-views");
        }

        juce::File viewFile (DawdContext& ctx, const Device& d)
        {
            return viewsDir (ctx).getChildFile (d.key() + ".json");
        }

        const PluginSetting* findSetting (const std::vector<PluginSetting>& settings, const juce::String& name)
        {
            for (auto& s : settings)
                if (s.name == name)
                    return &s;

            return nullptr;
        }

        // What a parameter can show, in order — empty for a continuous one
        juce::StringArray parameterOptions (te::AutomatableParameter& p)
        {
            juce::StringArray out;

            for (int i = 0; i <= 256; ++i)
            {
                out.addIfNotAlreadyThere (p.valueToString (p.valueRange.convertFrom0to1 ((float) i / 256.0f)).trim());

                if (out.size() > maxOptions)
                    return {};
            }

            return out.size() > 1 ? out : juce::StringArray();
        }

        bool isWhole (const juce::var& v)
        {
            return v.isInt() || v.isInt64() || (v.isDouble() && (double) v == std::floor ((double) v));
        }

        // A bound name: the current name, plus the parameter id — some plugins
        // rename their parameters with the preset
        juce::var binding (Device& d, const std::vector<PluginSetting>& settings, const juce::String& name)
        {
            auto* o = new juce::DynamicObject();
            juce::var v (o);

            if (findSetting (settings, name) != nullptr)
            {
                o->setProperty ("param", name);
                return v;
            }

            auto* p = name.isEmpty() ? nullptr : findParameter (*d.plugin, name);

            if (p == nullptr)
                return {};

            o->setProperty ("param", parameterLabel (*d.plugin, *p));
            o->setProperty ("id", p->paramID);
            return v;
        }

        // Check one element and bring it into the stored form; error text or ""
        juce::String checkElement (Device& d, const std::vector<PluginSetting>& settings, const juce::var& in, int columns, juce::var& out)
        {
            if (! in.isObject())
                return "must be an object";

            const auto typeName = in.getProperty ("type", {}).toString();
            const ElementType* type = nullptr;
            juce::StringArray names;

            for (auto& t : elementTypes())
            {
                names.add (t.name);

                if (typeName == t.name)
                    type = &t;
            }

            if (type == nullptr)
                return "type must be one of " + names.joinIntoString (", ");

            auto* o = new juce::DynamicObject();
            out = juce::var (o);
            o->setProperty ("type", typeName);

            const auto label = in.getProperty ("label", {}).toString().trim();

            if (label.length() > maxLabel)
                return "label too long (max " + juce::String (maxLabel) + " characters)";

            if (typeName == "label")
            {
                if (label.isEmpty())
                    return "label needs a text in label";
            }
            else if (typeName == "envelope")
            {
                auto* stages = new juce::DynamicObject();
                juce::var stagesVar (stages);
                const auto params = in.getProperty ("params", {});

                for (auto& stage : envelopeStages)
                {
                    auto want = params.getProperty (juce::Identifier (stage), {});
                    auto name = want.isObject() ? want.getProperty ("param", {}).toString() : want.toString();

                    if (name.isEmpty())
                        return "envelope needs params {attack, decay, sustain, release} with a parameter each (" + stage + " is missing)";

                    if (findSetting (settings, name) != nullptr)
                        return "envelope: " + name + " is a setting, not a parameter";

                    auto b = binding (d, settings, name);

                    if (b.isVoid())
                        return "no such parameter: " + name + " (see listParameters)";

                    stages->setProperty (juce::Identifier (stage), b);
                }

                o->setProperty ("params", stagesVar);
            }
            else
            {
                const auto name = in.getProperty ("param", {}).toString();

                if (name.isEmpty())
                    return "needs param (a name from listParameters)";

                auto b = binding (d, settings, name);

                if (b.isVoid())
                    return "no such parameter: " + name + " (see listParameters)";

                auto* setting = findSetting (settings, name);
                const auto kind = setting != nullptr ? setting->kind : juce::String();

                if ((typeName == "knob" || typeName == "slider") && (kind == "choice" || kind == "bool"))
                    return name + " is a " + (kind == "bool" ? "switch" : "choice") + " - use type " + (kind == "bool" ? "switch" : "choice");

                if (typeName == "switch" && setting != nullptr && kind != "bool")
                    return name + " is no on/off setting - use type " + (kind == "choice" ? "choice" : "knob");

                if (typeName == "choice" && (setting != nullptr ? kind != "choice"
                                                                : parameterOptions (*findParameter (*d.plugin, name)).isEmpty()))
                    return name + " has no list of values - use type " + (kind == "bool" ? "switch" : "knob");

                for (auto& prop : b.getDynamicObject()->getProperties())
                    o->setProperty (prop.name, prop.value);
            }

            if (label.isNotEmpty())
                o->setProperty ("label", label);

            // Size and place in grid cells
            for (auto [key, dflt, max] : { std::tuple<const char*, int, int> { "w", juce::jmin (type->w, columns), columns },
                                           { "h", type->h, maxHeight } })
            {
                auto v = in.getProperty (key, dflt);

                if (! isWhole (v) || (int) v < 1 || (int) v > max)
                    return juce::String (key) + " must be 1.." + juce::String (max);

                o->setProperty (key, (int) v);
            }

            if (in.hasProperty ("x") != in.hasProperty ("y"))
                return "needs x and y, or neither (then it goes to the first free place)";

            if (in.hasProperty ("x"))
            {
                auto x = in.getProperty ("x", {}), y = in.getProperty ("y", {});

                if (! isWhole (x) || (int) x < 0 || (int) x + (int) o->getProperty ("w") > columns)
                    return "does not fit: x + w must be 0.." + juce::String (columns) + " (columns)";

                if (! isWhole (y) || (int) y < 0 || (int) y >= maxRows)
                    return "y must be 0.." + juce::String (maxRows - 1);

                o->setProperty ("x", (int) x);
                o->setProperty ("y", (int) y);
            }

            return {};
        }

        juce::Rectangle<int> cellsOf (const juce::var& e)
        {
            return { (int) e["x"], (int) e["y"], (int) e["w"], (int) e["h"] };
        }

        // Index of the element on these cells, or -1
        int elementAt (const juce::Array<juce::var>& list, juce::Rectangle<int> cells, int except)
        {
            for (int i = 0; i < list.size(); ++i)
                if (i != except && list[i].hasProperty ("x") && cellsOf (list[i]).intersects (cells))
                    return i;

            return -1;
        }

        // Elements without a place go to the first free one, row by row
        void placeRest (juce::Array<juce::var>& list, int columns)
        {
            for (auto& e : list)
            {
                if (e.hasProperty ("x"))
                    continue;

                const int w = e["w"], h = e["h"];

                for (int cell = 0;; ++cell)
                {
                    const int x = cell % columns, y = cell / columns;

                    if (x + w <= columns && elementAt (list, { x, y, w, h }, -1) < 0)
                    {
                        e.getDynamicObject()->setProperty ("x", x);
                        e.getDynamicObject()->setProperty ("y", y);
                        break;
                    }
                }
            }
        }

        // ── Built-in view ──

        // The file that ships for this device. An element whose parameter the
        // device does not have is left out
        juce::var shippedView (Device& d)
        {
            auto f = resourceDir ("device-views").getChildFile (d.key() + ".json");

            if (! f.existsAsFile())
                return {};

            const auto json = juce::JSON::parse (f);
            const int columns = json.getProperty ("columns", 4);
            auto settings = pluginSettings (*d.plugin);
            juce::Array<juce::var> elements;

            if (auto* in = json.getProperty ("elements", {}).getArray())
                for (auto& raw : *in)
                {
                    juce::var e;

                    if (checkElement (d, settings, raw, columns, e).isEmpty())
                        elements.add (e);
                }

            if (elements.isEmpty())
                return {};

            placeRest (elements, columns);
            auto* o = new juce::DynamicObject();
            o->setProperty ("columns", columns);
            o->setProperty ("elements", elements);
            return juce::var (o);
        }

        const int generatedColumns = 4, generatedControls = 24;

        // How likely a parameter is one to reach for: words in its name, then
        // what the measured profile says about its effect
        int importance (const juce::String& name, const juce::var& measured)
        {
            static const std::vector<std::pair<const char*, int>> words {
                { "cutoff", 12 }, { "threshold", 12 }, { "freq", 9 }, { "reson", 9 }, { "drive", 9 }, { "ratio", 9 },
                { "mix", 9 }, { "wet", 9 }, { "gain", 8 }, { "volume", 8 }, { "level", 7 }, { "attack", 7 }, { "decay", 7 },
                { "sustain", 7 }, { "release", 7 }, { "time", 7 }, { "feedback", 7 }, { "size", 7 }, { "depth", 6 },
                { "rate", 6 }, { "speed", 6 }, { "wave", 6 }, { "type", 5 }, { "tone", 6 }, { "width", 5 }, { "dry", 5 },
                { "tune", 4 }, { "pitch", 4 }, { "output", 5 }, { "input", 4 }, { "ceiling", 9 }, { "amount", 4 }
            };
            int score = 0;

            for (auto& [word, points] : words)
                if (name.containsIgnoreCase (word))
                    score = juce::jmax (score, points);

            // The stages of an envelope belong together, whatever each one measured
            for (auto& stage : envelopeStages)
                if (name.containsIgnoreCase (stage))
                    return score + 3;

            const auto strength = measured.getProperty (juce::Identifier (name.isEmpty() ? "-" : name), {}).getProperty ("strength", {}).toString();
            return score + (strength == "strong" ? 5 : strength == "medium" ? 2 : 0);
        }

        // Not for a panel: host plumbing and parameters without a name
        bool isPlumbing (const juce::String& name)
        {
            static const juce::StringArray whole { "bypass", "program", "preset", "enabled", "latency" };
            return name.isEmpty() || whole.contains (name, true) || name.startsWithIgnoreCase ("MIDI CC") || name.startsWithIgnoreCase ("Controller ")
                || name.containsIgnoreCase ("reserved") || name.containsIgnoreCase ("unused")
                || name.containsOnly ("0123456789#-_. ");
        }

        // The control for a parameter: words are a choice, off/on a switch, the rest a knob
        juce::String controlFor (te::AutomatableParameter& p)
        {
            const auto options = parameterOptions (p);

            if (options.isEmpty())
                return "knob";

            static const juce::StringArray off { "off", "no", "false", "disabled" }, on { "on", "yes", "true", "enabled" };

            if (options.size() == 2 && off.contains (options[0], true) && on.contains (options[1], true))
                return "switch";

            for (auto& o : options)
                if (o.isEmpty() || juce::String ("+-.0123456789").containsChar (o[0]))
                    return "knob";

            return "choice";
        }

        juce::StringArray wordsOf (const juce::String& name)
        {
            auto words = juce::StringArray::fromTokens (name, " _", "");
            words.removeEmptyStrings();
            return words;
        }

        struct Control
        {
            juce::String type, name, id;
            juce::StringArray words;   // of the name
        };

        // A panel from the parameters of a device: at most generatedControls,
        // the important ones, in the order of the plugin. Neighbours that begin
        // with the same words stand under them as a heading; attack, decay,
        // sustain and release of such a group become an envelope
        juce::var generatedView (Device& d)
        {
            const auto params = d.plugin->getAutomatableParameters();
            const auto labels = parameterLabels (*d.plugin);

            // The plugin may rename its parameters with the preset: one view per set of names
            static std::map<juce::String, juce::var> made;
            const auto key = d.key() + ":" + juce::String::toHexString (labels.joinIntoString ("\n").hashCode64());

            if (auto it = made.find (key); it != made.end())
                return it->second.clone();

            std::vector<std::pair<int, int>> ranked;   // -importance, index
            const auto measured = loadProfile (d.key()).getProperty ("measured", {}).getProperty ("parameters", {});

            // Dry/wet of the host around the plugin: the module has its own
            auto* ep = dynamic_cast<te::ExternalPlugin*> (d.plugin);

            for (int i = 0; i < params.size(); ++i)
                if (! isPlumbing (labels[i]) && (ep == nullptr || (params[i] != ep->dryGain.get() && params[i] != ep->wetGain.get())))
                    ranked.emplace_back (-importance (labels[i], measured), i);

            std::vector<Control> controls;

            for (auto& s : pluginSettings (*d.plugin))
                controls.push_back ({ s.kind == "bool" ? "switch" : s.kind == "choice" ? "choice" : "knob", s.name, {},
                                      wordsOf (s.name) });

            if ((int) controls.size() > generatedControls)
                controls.resize ((size_t) generatedControls);

            // Of a VST3/LV2 only "Reads MPE", which is not part of its sound: at the
            // end, and in place of none of its parameters
            const auto last = ep != nullptr ? std::exchange (controls, {}) : std::vector<Control>();
            const auto room = (size_t) generatedControls - controls.size();

            if (ranked.size() > room)
            {
                std::sort (ranked.begin(), ranked.end());
                ranked.resize (room);

                // Better a short panel than one filled up with anything
                while (ranked.size() > 8 && ranked.back().first == 0)
                    ranked.pop_back();
            }

            std::sort (ranked.begin(), ranked.end(), [] (auto& a, auto& b) { return a.second < b.second; });

            for (auto& [score, i] : ranked)
                controls.push_back ({ controlFor (*params[i]), labels[i], params[i]->paramID, wordsOf (labels[i]) });

            controls.insert (controls.end(), last.begin(), last.end());

            if (controls.empty())
                return {};

            // Groups: neighbours that begin with the same words ("Osc 1 Tune",
            // "Osc 1 Level"); a run ends where a closer one begins
            struct Group { juce::String heading; std::vector<Control> controls; };
            std::vector<Group> groups { {} };   // the first one: what stands alone, no heading

            auto shared = [&controls] (size_t a)   // words controls a and a + 1 begin with, one of each stays
            {
                if (a + 1 >= controls.size())
                    return 0;

                auto& p = controls[a].words;
                auto& q = controls[a + 1].words;
                int n = 0;

                while (n + 1 < juce::jmin (p.size(), q.size()) && p[n].equalsIgnoreCase (q[n]))
                    ++n;

                return n;
            };

            for (size_t i = 0; i < controls.size();)
            {
                const int words = shared (i);

                if (words == 0)
                {
                    groups[0].controls.push_back (controls[i++]);
                    continue;
                }

                size_t end = i + 1;

                while (shared (end - 1) >= words && shared (end) <= words)
                    ++end;

                end = juce::jmax (end, i + 2);
                groups.push_back ({ controls[i].words.joinIntoString (" ", 0, words).substring (0, maxLabel), {} });

                for (; i < end; ++i)
                {
                    groups.back().controls.push_back (controls[i]);
                    groups.back().controls.back().words.removeRange (0, words);
                }
            }

            juce::Array<juce::var> elements;
            int top = 0;

            // First free place below the heading of the group
            auto put = [&] (juce::DynamicObject* o, const juce::String& typeName, int width)
            {
                juce::var e (o);
                int w = 1, h = 1;

                for (auto& t : elementTypes())
                    if (typeName == t.name)
                    {
                        w = width > 0 ? width : t.w;
                        h = t.h;
                    }

                for (int cell = top * generatedColumns;; ++cell)
                {
                    const int x = cell % generatedColumns, y = cell / generatedColumns;

                    if (x + w <= generatedColumns && elementAt (elements, { x, y, w, h }, -1) < 0)
                    {
                        o->setProperty ("type", typeName);
                        o->setProperty ("x", x);
                        o->setProperty ("y", y);
                        o->setProperty ("w", w);
                        o->setProperty ("h", h);
                        elements.add (e);
                        return;
                    }
                }
            };

            auto bound = [] (const Control& c)
            {
                auto* o = new juce::DynamicObject();
                o->setProperty ("param", c.name);

                if (c.id.isNotEmpty())
                    o->setProperty ("id", c.id);

                return o;
            };

            for (auto& g : groups)
            {
                if (g.controls.empty())
                    continue;

                if (g.heading.isNotEmpty())
                {
                    auto* o = new juce::DynamicObject();
                    o->setProperty ("label", g.heading);
                    put (o, "label", generatedColumns);
                    ++top;

                    // Exactly one knob per stage
                    std::array<int, 4> at { -1, -1, -1, -1 };
                    bool whole = true;

                    for (int s = 0; s < envelopeStages.size(); ++s)
                        for (int k = 0; k < (int) g.controls.size(); ++k)
                            if (auto& c = g.controls[(size_t) k]; c.type == "knob" && c.id.isNotEmpty() && c.words.size() == 1 && (c.words[0].equalsIgnoreCase (envelopeStages[s]) || c.words[0].equalsIgnoreCase (envelopeStages[s].substring (0, 3))))
                                at[(size_t) s] = k;

                    for (auto k : at)
                        whole = whole && k >= 0;

                    if (whole)
                    {
                        auto* stages = new juce::DynamicObject();
                        juce::var stagesVar (stages);

                        for (int s = 0; s < envelopeStages.size(); ++s)
                            stages->setProperty (juce::Identifier (envelopeStages[s]), juce::var (bound (g.controls[(size_t) at[(size_t) s]])));

                        auto* e = new juce::DynamicObject();
                        e->setProperty ("params", stagesVar);
                        e->setProperty ("label", g.heading);
                        put (e, "envelope", 0);
                        std::sort (at.begin(), at.end(), std::greater<>());

                        for (auto k : at)
                            g.controls.erase (g.controls.begin() + k);
                    }
                }

                for (auto& c : g.controls)
                {
                    auto* o = bound (c);
                    const auto label = c.words.joinIntoString (" ").substring (0, maxLabel);

                    if (label.isNotEmpty() && label != c.name)
                        o->setProperty ("label", label);

                    put (o, c.type, 0);
                }

                for (auto& e : elements)
                    top = juce::jmax (top, cellsOf (e).getBottom());
            }

            auto* o = new juce::DynamicObject();
            juce::var view (o);
            o->setProperty ("columns", generatedColumns);
            o->setProperty ("elements", elements);
            made[key] = view.clone();
            return view;
        }

        // What shows without an own view, and where it comes from: shipped | generated
        juce::var builtinView (Device& d, juce::String& source)
        {
            source = "shipped";
            auto view = shippedView (d);

            if (view.isVoid())
            {
                source = "generated";
                view = generatedView (d);
            }

            return view;
        }

        // What the controls of this device need to do something: the rules
        // {params, of, is | not | above | below, say?} of the file that ships
        // for it (ARCHITECTURE.md, device views). They hold for an own view too
        juce::var shippedNeeds (Device& d)
        {
            return juce::JSON::parse (resourceDir ("device-views").getChildFile (d.key() + ".json")).getProperty ("needs", {});
        }

        // The view with the names the plugin uses now, and the values of
        // everything on it (as in listParameters; options of a choice). The own
        // view wins over the built-in one unless wantBuiltin; source says which
        // one it is. null for a device without parameters
        juce::var answer (DawdContext& ctx, Device& d, bool wantBuiltin = false)
        {
            auto f = viewFile (ctx, d);
            const bool own = f.existsAsFile();
            auto res = resultObj (true, { { "plugin", d.id }, { "device", d.key() }, { "pluginName", pluginDisplayName (*d.plugin) },
                                          { "own", own }, { "view", juce::var() }, { "seq", (juce::int64) viewSeq.load() } });
            auto* ro = res.getDynamicObject();
            juce::String source = "own";
            auto stored = own && ! wantBuiltin ? juce::JSON::parse (f) : builtinView (d, source);

            if (stored.isVoid() && source != "own")
                return res;

            auto* list = stored.getProperty ("elements", {}).getArray();

            if (list == nullptr)
                return err ("device view " + f.getFullPathName() + " is not valid JSON");

            ro->setProperty ("source", source);

            auto settings = pluginSettings (*d.plugin);
            auto params = d.plugin->getAutomatableParameters();
            const auto labels = parameterLabels (*d.plugin);
            juce::Array<juce::var> values, valueSettings;
            juce::StringArray seen;
            const auto measured = loadProfile (d.key()).getProperty ("measured", {}).getProperty ("parameters", {});

            auto addParameter = [&] (te::AutomatableParameter& p, const juce::String& now)
            {
                if (seen.contains ("p:" + now))
                    return;

                seen.add ("p:" + now);
                auto v = parameterVar (*d.plugin, p, params.indexOf (&p));

                if (auto needs = profileMeasurement (measured, now).getProperty ("needs", {}); needs.isArray())
                    v.getDynamicObject()->setProperty ("needs", needs);

                values.add (v);
            };

            auto addSetting = [&] (const PluginSetting& s)
            {
                if (! seen.contains ("s:" + s.name))
                    valueSettings.add (settingVar (s));

                seen.addIfNotAlreadyThere ("s:" + s.name);
            };

            // Name now (by id first), its value once; missing: true if the plugin no longer has it
            auto resolve = [&] (juce::DynamicObject& o, bool choice)
            {
                const auto name = o.getProperty ("param").toString();
                const auto id = o.getProperty ("id").toString();
                o.removeProperty ("id");

                if (id.isEmpty())
                {
                    if (auto* s = findSetting (settings, name))
                        addSetting (*s);
                    else
                        o.setProperty ("missing", true);

                    return;
                }

                te::AutomatableParameter* p = nullptr;

                for (auto* q : params)
                    if (q->paramID == id)
                    {
                        p = q;
                        break;
                    }

                if (p == nullptr)
                    p = findParameter (*d.plugin, name);

                if (p == nullptr)
                {
                    o.setProperty ("missing", true);
                    return;
                }

                const auto now = labels[params.indexOf (p)];
                o.setProperty ("param", now);

                if (choice)
                    o.setProperty ("options", juce::var (parameterOptions (*p)));

                addParameter (*p, now);
            };

            for (auto& e : *list)
            {
                auto* o = e.getDynamicObject();

                if (o == nullptr)
                    continue;

                if (auto* stages = o->getProperty ("params").getDynamicObject())
                {
                    for (auto& stage : envelopeStages)
                        if (auto* so = stages->getProperty (juce::Identifier (stage)).getDynamicObject())
                        {
                            resolve (*so, false);

                            if (so->hasProperty ("missing"))
                                o->setProperty ("missing", true);

                            const juce::var now = so->getProperty ("param");   // a copy: the next line drops so
                            stages->setProperty (juce::Identifier (stage), now);
                        }
                }
                else if (o->hasProperty ("param"))
                    resolve (*o, o->getProperty ("type").toString() == "choice");
            }

            // The rules for what stands on the view, with the values they look at
            juce::Array<juce::var> needs;
            const auto shipped = shippedNeeds (d);

            if (auto* rules = shipped.getArray())
                for (auto& rule : *rules)
                {
                    bool shown = false;

                    if (auto* names = rule.getProperty ("params", {}).getArray())
                        for (auto& n : *names)
                            shown = shown || seen.contains ("p:" + n.toString()) || seen.contains ("s:" + n.toString());

                    if (! shown)
                        continue;

                    needs.add (rule);
                    const auto of = rule.getProperty ("of", {});

                    for (auto& n : of.isArray() ? *of.getArray() : juce::Array<juce::var> { of })
                        if (auto* s = findSetting (settings, n.toString()))
                            addSetting (*s);
                        else if (auto* p = findParameter (*d.plugin, n.toString()))
                            addParameter (*p, labels[params.indexOf (p)]);
                }

            auto* view = new juce::DynamicObject();
            view->setProperty ("columns", stored.getProperty ("columns", 4));
            view->setProperty ("elements", stored.getProperty ("elements", {}));
            ro->setProperty ("view", juce::var (view));
            ro->setProperty ("parameters", values);
            ro->setProperty ("settings", valueSettings);

            if (! needs.isEmpty())
                ro->setProperty ("needs", needs);

            return res;
        }
    }

    uint32_t deviceViewSeq()
    {
        return viewSeq.load();
    }

    juce::var opListDeviceViews (DawdContext& ctx, const juce::var&)
    {
        juce::Array<juce::var> list;

        auto files = viewsDir (ctx).findChildFiles (juce::File::findFiles, false, "*.json");
        files.sort();

        for (auto& f : files)
        {
            auto json = juce::JSON::parse (f);

            if (! json.getProperty ("elements", {}).isArray())
                continue;

            auto* o = new juce::DynamicObject();
            o->setProperty ("device", f.getFileNameWithoutExtension());
            o->setProperty ("pluginName", json.getProperty ("pluginName", ""));
            o->setProperty ("elements", json.getProperty ("elements", {}).size());
            o->setProperty ("updated", f.getLastModificationTime().toISO8601 (true));
            list.add (juce::var (o));
        }

        return resultObj (true, { { "views", list } });
    }

    juce::var opGetDeviceView (DawdContext& ctx, const juce::var& cmd)
    {
        auto d = deviceFor (ctx, cmd);
        return d.plugin == nullptr ? err ("no such plugin: " + d.id) : answer (ctx, d, (bool) cmd.getProperty ("builtin", false));
    }

    // The whole view at once: getDeviceView, change it, setDeviceView
    juce::var opSetDeviceView (DawdContext& ctx, const juce::var& cmd)
    {
        auto d = deviceFor (ctx, cmd);

        if (d.plugin == nullptr)
            return err ("no such plugin: " + d.id);

        const auto view = cmd.getProperty ("view", {});
        const auto* in = view.getProperty ("elements", {}).getArray();

        if (in == nullptr || in->isEmpty())
            return err ("view needs elements [{type, param, ...}] (deleteDeviceView removes a view)");

        if (in->size() > maxElements)
            return err ("too many elements (max " + juce::String (maxElements) + ")");

        const auto columns = view.getProperty ("columns", 4);

        if (! isWhole (columns) || (int) columns < 1 || (int) columns > maxColumns)
            return err ("columns must be 1.." + juce::String (maxColumns));

        auto settings = pluginSettings (*d.plugin);
        juce::Array<juce::var> elements;

        for (int i = 0; i < in->size(); ++i)
        {
            juce::var e;

            if (auto problem = checkElement (d, settings, in->getReference (i), columns, e); problem.isNotEmpty())
                return err ("element " + juce::String (i + 1) + ": " + problem);

            if (e.hasProperty ("x"))
                if (auto other = elementAt (elements, cellsOf (e), -1); other >= 0)
                    return err ("elements " + juce::String (other + 1) + " and " + juce::String (i + 1) + " overlap");

            elements.add (e);
        }

        placeRest (elements, columns);

        auto* o = new juce::DynamicObject();
        juce::var stored (o);
        o->setProperty ("format", "unidaw-device-view");
        o->setProperty ("version", 1);
        o->setProperty ("pluginName", pluginDisplayName (*d.plugin));
        o->setProperty ("columns", (int) columns);
        o->setProperty ("elements", elements);

        auto f = viewFile (ctx, d);
        const bool existed = f.existsAsFile();
        f.getParentDirectory().createDirectory();
        juce::TemporaryFile tmp (f);

        if (! tmp.getFile().replaceWithText (juce::JSON::toString (stored) + "\n") || ! tmp.overwriteTargetFileWithTemporary())
            return err ("cannot write " + f.getFullPathName());

        ++viewSeq;
        auto res = answer (ctx, d);
        res.getDynamicObject()->setProperty ("created", ! existed);
        return res;
    }

    juce::var opDeleteDeviceView (DawdContext& ctx, const juce::var& cmd)
    {
        auto d = deviceFor (ctx, cmd);

        if (d.plugin == nullptr)
            return err ("no such plugin: " + d.id);

        auto f = viewFile (ctx, d);

        if (! f.existsAsFile())
            return err ("no own view for " + pluginDisplayName (*d.plugin));

        if (! f.deleteFile())
            return err ("cannot delete " + f.getFullPathName());

        ++viewSeq;
        return resultObj (true, { { "plugin", d.id }, { "device", d.key() }, { "seq", (juce::int64) viewSeq.load() } });
    }
}
