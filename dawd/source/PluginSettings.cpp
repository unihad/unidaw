#include "PluginSettings.h"
#include "ExternalMidi.h"
#include "Modular.h"
#include <map>

namespace dawd
{
    namespace
    {
        // "reverbMix" -> "Reverb Mix"
        juce::String prettyId (const juce::String& id)
        {
            juce::String out;

            for (int i = 0; i < id.length(); ++i)
            {
                auto c = id[i];

                if (i == 0)
                    out << juce::CharacterFunctions::toUpperCase (c);
                else if (juce::CharacterFunctions::isUpperCase (c) || (juce::CharacterFunctions::isDigit (c) && ! juce::CharacterFunctions::isDigit (id[i - 1])))
                    out << ' ' << c;
                else
                    out << c;
            }

            return out;
        }

        double round4 (double v) { return std::round (v * 10000.0) / 10000.0; }

        PluginSetting choice (const juce::String& name, juce::StringArray options, juce::CachedValue<int>& cv, std::vector<int> values = {})
        {
            PluginSetting s;
            s.name = name;
            s.kind = "choice";
            s.options = options;
            auto vals = values.empty() ? [&] { std::vector<int> v; for (int i = 0; i < options.size(); ++i) v.push_back (i); return v; }() : values;
            s.get = [&cv, options, vals]
            {
                for (size_t i = 0; i < vals.size(); ++i)
                    if (vals[i] == cv.get())
                        return juce::var (options[(int) i]);

                return juce::var (cv.get());
            };
            s.set = [&cv, options, vals] (const juce::var& v) { cv = vals[(size_t) options.indexOf (v.toString())]; };
            return s;
        }

        PluginSetting integer (const juce::String& name, int min, int max, juce::CachedValue<int>& cv)
        {
            PluginSetting s;
            s.name = name;
            s.kind = "int";
            s.min = min;
            s.max = max;
            s.get = [&cv] { return juce::var (cv.get()); };
            s.set = [&cv] (const juce::var& v) { cv = (int) v; };
            return s;
        }

        PluginSetting number (const juce::String& name, double min, double max, const juce::String& unit, juce::CachedValue<float>& cv)
        {
            PluginSetting s;
            s.name = name;
            s.kind = "float";
            s.fmin = min;
            s.fmax = max;
            s.unit = unit;
            s.get = [&cv] { return juce::var (std::round ((double) cv.get() * 1000.0) / 1000.0); };
            s.set = [&cv] (const juce::var& v) { cv = (float) (double) v; };
            return s;
        }

        PluginSetting boolean (const juce::String& name, juce::CachedValue<bool>& cv)
        {
            PluginSetting s;
            s.name = name;
            s.kind = "bool";
            s.get = [&cv] { return juce::var (cv.get()); };
            s.set = [&cv] (const juce::var& v) { cv = (bool) v; };
            return s;
        }
    }

    juce::String parameterLabel (te::Plugin& plugin, te::AutomatableParameter& p)
    {
        auto name = p.getParameterName();
        int same = 0;

        for (auto* q : plugin.getAutomatableParameters())
            if (q->getParameterName() == name)
                ++same;

        if (same <= 1)
            return name;

        // From the id ("reverbMix" -> "Reverb Mix"), if it has letters;
        // numeric ids (VST3: "2") say nothing, then "Name 2", "Name 3"
        // in order (Dragonfly "Dry Level" next to the engine's one)
        auto pretty = prettyId (p.paramID);

        if (pretty.isNotEmpty() && pretty != name && pretty.containsAnyOf ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"))
            return pretty;

        int nth = 0;

        for (auto* q : plugin.getAutomatableParameters())
        {
            if (q->getParameterName() == name)
                ++nth;

            if (q == &p)
                break;
        }

        return nth <= 1 ? name : name + " " + juce::String (nth);
    }

    juce::StringArray parameterLabels (te::Plugin& plugin)
    {
        auto params = plugin.getAutomatableParameters();
        juce::StringArray names, out;
        std::map<juce::String, int> count, seen;

        for (auto* p : params)
        {
            names.add (p->getParameterName());
            ++count[names[names.size() - 1]];
        }

        for (int i = 0; i < params.size(); ++i)
        {
            const auto& name = names[i];
            const int nth = ++seen[name];

            if (count[name] <= 1)
            {
                out.add (name);
                continue;
            }

            auto pretty = prettyId (params[i]->paramID);

            if (pretty.isNotEmpty() && pretty != name && pretty.containsAnyOf ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"))
                out.add (pretty);
            else
                out.add (nth <= 1 ? name : name + " " + juce::String (nth));
        }

        return out;
    }

    namespace
    {
        // Number from a display text, k/m before a unit as a factor
        // ("1.20 kHz" -> 1200, "500 ms" -> 0.5, "-INF dB" -> -1e9)
        bool parseNumber (const juce::String& t, double& out, bool scaleMilli = true)
        {
            auto s = t.trim();

            if (s.startsWithIgnoreCase ("-inf"))
                { out = -1.0e9; return true; }

            if (s.startsWithIgnoreCase ("inf") || s.startsWithIgnoreCase ("+inf"))
                { out = 1.0e9; return true; }

            int i = 0;

            if (s[i] == '+' || s[i] == '-')
                ++i;

            const int digitsStart = i;

            while (juce::CharacterFunctions::isDigit (s[i]) || s[i] == '.')
                ++i;

            if (i == digitsStart)
                return false;

            out = s.substring (0, i).getDoubleValue();
            auto unit = s.substring (i).trim();

            if (unit.length() >= 2 && juce::CharacterFunctions::isLetter (unit[1]))
            {
                if (unit[0] == 'k' || unit[0] == 'K')
                    out *= 1000.0;
                else if (scaleMilli && unit[0] == 'm' && unit[1] != 'i')   // ms, mV, not "min"
                    out *= 0.001;
            }

            return true;
        }
    }

    namespace
    {
        // Number in the display text in the displayed unit ("500 ms" -> 500,
        // "1.20 kHz" -> 1200 Hz): what "real" means for agents
        bool displayNumber (const juce::String& t, double& out) { return parseNumber (t, out, false); }

        juce::String unitOf (const juce::String& text)
        {
            auto s = text.trim();
            int i = 0;

            while (i < s.length() && (juce::CharacterFunctions::isDigit (s[i]) || s[i] == '.' || s[i] == '-' || s[i] == '+'))
                ++i;

            auto u = s.substring (i).trim();
            return u.startsWithChar ('k') && u.length() > 1 && juce::CharacterFunctions::isLetter (u[1]) ? u.substring (1) : u;
        }
    }

    namespace
    {
        // Time parameters whose text switches between ms and s (4OSC Amp
        // Decay: "1ms" .. "60s"); real is in ms there (field test 1f:
        // "real must be 1..60 s" for text "300ms"), also where the value range
        // in seconds fits the text (4OSC filter/mod envelope 0..60,
        // field test 1h P12; decision 2026-10-24-einheiten-real)
        bool mixedTime (te::AutomatableParameter& p)
        {
            auto at = [&p] (float v) { return unitOf (p.valueToString (p.valueRange.convertFrom0to1 (v))); };
            const auto a = at (0.0f), b = at (1.0f);
            return (a == "ms" && b == "s") || (a == "s" && b == "ms");
        }

        // Number in the text in ms (for mixedTime)
        bool msNumber (const juce::String& t, double& out)
        {
            if (! parseNumber (t, out, true))
                return false;

            out *= 1000.0;
            return true;
        }

        // (the search over the rounded text hit the edge: "50" -> "49ms")
        // ; the search over the rounded text hit the edge ("50" -> "49ms")
        bool secondsInside (te::AutomatableParameter& p)
        {
            for (float v : { 0.0f, 0.5f, 1.0f })
            {
                const float x = p.valueRange.convertFrom0to1 (v);
                double ms = 0.0;

                if (! msNumber (p.valueToString (x), ms) || std::abs (ms / 1000.0 - x) > 0.011 * juce::jmax (0.001, std::abs ((double) x)))
                    return false;
            }

            return true;
        }

        // Share 0..1 (or -1..1) as whole percent in the text (4OSC pan, detune,
        // pulse width): convert real directly; the search over the rounded
        // text hit the edge ("-50" -> "-51%")
        bool percentInside (te::AutomatableParameter& p)
        {
            for (float v : { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f })
            {
                const float x = p.valueRange.convertFrom0to1 (v);
                const auto t = p.valueToString (x);
                double d = 0.0;

                if (! t.trim().endsWithChar ('%') || ! displayNumber (t, d) || std::abs (d - 100.0 * x) > 0.51)
                    return false;
            }

            return true;
        }

        // Text does not depend on the value (Surge macros "M1".."M8": valueToString
        // always shows the current value): real/text cannot be
        // converted; the search over the flat text silently set 0
        // (field test 1m P12, "M5: Distortion Gain"). value 0..1 works.
        bool textIgnoresValue (te::AutomatableParameter& p)
        {
            auto textAt = [&p] (float v) { return p.valueToString (p.valueRange.convertFrom0to1 (v)).trim(); };
            const auto t0 = textAt (0.0f);
            return t0 == textAt (0.5f) && t0 == textAt (1.0f);
        }

        juce::String fixedTextError()
        {
            return juce::String::fromUTF8 ("its text shows only the current value, not the range — set it with value 0..1");
        }
    }

    bool realIsDisplay (te::AutomatableParameter& p)
    {
        if (mixedTime (p))
            return false;

        for (float v : { 0.0f, 0.5f, 1.0f })
        {
            const float x = p.valueRange.convertFrom0to1 (v);
            double d = 0.0;

            if (! displayNumber (p.valueToString (x), d) || std::abs (d - x) > 0.011 * juce::jmax (1.0, std::abs ((double) x)))
                return false;
        }

        return true;
    }

    juce::String valueForText (te::AutomatableParameter& p, const juce::String& text, float& normalised)
    {
        return valueForNumberText (p, text, normalised, true);
    }

    juce::String valueForReal (te::AutomatableParameter& p, double real, float& normalised)
    {
        if (realIsDisplay (p))
        {
            if (real < p.valueRange.start - 1.0e-6 || real > p.valueRange.end + 1.0e-6)
            {
                auto unit = p.getLabel().isNotEmpty() ? p.getLabel() : unitOf (p.getCurrentValueAsString());
                return "real must be " + juce::String (p.valueRange.start) + ".." + juce::String (p.valueRange.end) + (unit.isNotEmpty() ? " " + unit : juce::String());
            }

            normalised = p.valueRange.convertTo0to1 ((float) real);
            return {};
        }

        if (textIgnoresValue (p))
            return fixedTextError();

        auto textAt = [&p] (float v) { return p.valueToString (p.valueRange.convertFrom0to1 (v)); };
        double lo = 0.0, hi = 0.0;

        if (mixedTime (p))
        {
            msNumber (textAt (0.0f), lo);
            msNumber (textAt (1.0f), hi);

            if (real < juce::jmin (lo, hi) - 1.0e-6 || real > juce::jmax (lo, hi) + 1.0e-6)
                return "real must be " + juce::String (juce::jmin (lo, hi)) + ".." + juce::String (juce::jmax (lo, hi)) + " ms";

            if (secondsInside (p))
            {
                normalised = p.valueRange.convertTo0to1 ((float) (real / 1000.0));
                return {};
            }

            return valueForNumberText (p, juce::String (real) + " ms", normalised, true);
        }

        if (! displayNumber (textAt (0.0f), lo) || ! displayNumber (textAt (1.0f), hi))
            return "no numeric value (" + textAt (0.0f) + " .. " + textAt (1.0f) + juce::String::fromUTF8 (") — use text");

        if (real < juce::jmin (lo, hi) - 1.0e-6 || real > juce::jmax (lo, hi) + 1.0e-6)
            return "real must be " + juce::String (juce::jmin (lo, hi)) + ".." + juce::String (juce::jmax (lo, hi)) + " " + unitOf (textAt (1.0f));

        if (percentInside (p))
        {
            normalised = p.valueRange.convertTo0to1 ((float) (real / 100.0));
            return {};
        }

        return valueForNumberText (p, juce::String (real), normalised, false);
    }

    juce::String valueForNumberText (te::AutomatableParameter& p, const juce::String& text, float& normalised, bool scaleMilli)
    {
        auto textAt = [&p] (float v) { return p.valueToString (p.valueRange.convertFrom0to1 (v)); };
        auto parse = [scaleMilli] (const juce::String& t, double& out) { return parseNumber (t, out, scaleMilli); };
        double target = 0.0;

        if (textIgnoresValue (p))
            return fixedTextError();

        // Choice with words at the edges (LSP "High-pass filter mode":
        // off .. 36 dB/oct): "12 dB/oct" is an option name, not a number;
        // search at the words below first (2026-10-15)
        double lo = 0.0, hi = 0.0;
        const bool numericText = parse (text, target);
        const bool numericEnds = parse (textAt (0.0f), lo) && parse (textAt (1.0f), hi);

        if (numericText && numericEnds)
        {
            const bool rising = hi >= lo;

            if (target < juce::jmin (lo, hi) - 1.0e-9 || target > juce::jmax (lo, hi) + 1.0e-9)
                return "text value out of range: " + textAt (0.0f) + " .. " + textAt (1.0f);

            float a = 0.0f, b = 1.0f;

            for (int i = 0; i < 30; ++i)
            {
                auto mid = (a + b) * 0.5f;
                double v = 0.0;
                parse (textAt (mid), v);

                if ((v < target) == rising)
                    a = mid;
                else
                    b = mid;
            }

            normalised = (a + b) * 0.5f;

            // Stepped display (Diva Transpose: whole semitones): the search
            // ends at the edge to the target step and, depending on rounding, hit the
            // neighbouring step ("0" -> "-1", "24" -> "23"; field test 1h P11).
            // If one side of the edge shows exactly the target: the middle of the step
            auto shows = [&] (float v)
            {
                double x = 0.0;
                return parse (textAt (v), x) && std::abs (x - target) <= 1.0e-9 * juce::jmax (1.0, std::abs (target));
            };

            for (float edge : { a, b })
            {
                if (! shows (edge))
                    continue;

                auto bound = [&] (float in, float out)   // boundary between hit and non-hit
                {
                    if (shows (out))
                        return out;

                    for (int k = 0; k < 24; ++k)
                    {
                        auto mid = (in + out) * 0.5f;
                        (shows (mid) ? in : out) = mid;
                    }

                    return in;
                };

                normalised = (bound (edge, 0.0f) + bound (edge, 1.0f)) * 0.5f;
                break;
            }

            return {};
        }

        // Words (choice parameters): sample the text. Do not take the first
        // hit; that is the edge of the range, and LV2 enums
        // (LSP "Filter type": 0..11, integer) truncate: "Lo-pass" from
        // port value 3.5 becomes 3 = Hi-shelf in the plugin. Search both edges exactly
        // and set just above the middle (60 %), which fits
        // truncating as well as rounding.
        auto matches = [&] (float v) { return textAt (v).trim().equalsIgnoreCase (text.trim()); };

        for (int i = 0; i <= 512; ++i)
        {
            auto v = (float) i / 512.0f;

            if (! matches (v))
                continue;

            int j = i;

            while (j < 512 && matches ((float) (j + 1) / 512.0f))
                ++j;

            auto edge = [&] (float in, float out)   // boundary between hit and non-hit
            {
                for (int k = 0; k < 24; ++k)
                {
                    auto mid = (in + out) * 0.5f;
                    (matches (mid) ? in : out) = mid;
                }

                return in;
            };

            auto from = i > 0 ? edge (v, (float) (i - 1) / 512.0f) : 0.0f;
            auto to = j < 512 ? edge ((float) j / 512.0f, (float) (j + 1) / 512.0f) : 1.0f;
            normalised = from + 0.6f * (to - from);
            return {};
        }

        if (numericText)
            return "parameter text is not numeric (" + textAt (0.0f) + " .. " + textAt (1.0f) + ")";

        return "no value shows as '" + text + "'";
    }

    juce::var parameterShape (te::AutomatableParameter& p, int samples)
    {
        samples = juce::jlimit (2, 65, samples);
        auto textAt = [&p] (double v) { return p.valueToString (p.valueRange.convertFrom0to1 ((float) v)).trim(); };
        juce::Array<juce::var> texts;
        juce::StringArray distinct;
        std::vector<double> nums;
        bool numeric = true;

        for (int i = 0; i < samples; ++i)
        {
            auto v = (double) i / (samples - 1);
            auto t = textAt (v);
            texts.add (juce::Array<juce::var> { round4 (v), t });
            distinct.addIfNotAlreadyThere (t);
            double x = 0.0;

            if (parseNumber (t, x))
            {
                if (std::abs (x) < 1.0e8)   // -INF dB counts as a number, not for the scale
                    nums.push_back (x);
            }
            else
                numeric = false;
        }

        auto o = new juce::DynamicObject();
        o->setProperty ("texts", texts);

        if (! numeric)
        {
            // Words: sample the options finely (choice parameters)
            juce::StringArray options;

            for (int i = 0; i <= 256; ++i)
                options.addIfNotAlreadyThere (textAt (i / 256.0));

            o->setProperty ("scale", options.size() <= 64 ? "choice" : "text");

            if (options.size() <= 64)
            {
                juce::Array<juce::var> opts;

                for (auto& x : options)
                    opts.add (x);

                o->setProperty ("options", opts);
            }
        }
        else if (nums.size() < 2)
            o->setProperty ("scale", "linear");
        else if (distinct.size() < samples && distinct.size() <= 8)
            o->setProperty ("scale", "stepped");
        else
        {
            auto lo = nums.front(), hi = nums.back(), mid = nums[nums.size() / 2];
            const bool logLike = lo > 0.0 && hi > 0.0 && std::abs (mid - std::sqrt (lo * hi)) < std::abs (mid - (lo + hi) * 0.5);
            o->setProperty ("scale", logLike ? "log" : "linear");
        }

        auto def = p.getDefaultValue();
        o->setProperty ("default", def.has_value() ? juce::var (round4 ((double) p.valueRange.convertTo0to1 (*def))) : juce::var());
        return juce::var (o);
    }

    namespace
    {
        // Names a parameter already had in this process: plugin and
        // paramID (for external plugins the index at the plugin) -> names
        std::map<juce::String, juce::StringArray>& seenNames()
        {
            static std::map<juce::String, juce::StringArray> names;
            return names;
        }

        juce::String nameKey (te::Plugin& plugin, te::AutomatableParameter& p)
        {
            return plugin.getPluginType() + "|" + plugin.getName() + "|" + p.paramID;
        }

        void rememberName (te::Plugin& plugin, te::AutomatableParameter& p, const juce::String& name)
        {
            seenNames()[nameKey (plugin, p)].addIfNotAlreadyThere (name);
        }
    }

    void rememberParameterNames (te::Plugin& plugin)
    {
        // like parameterLabel, without n^2 for Surge (776 parameters)
        std::map<juce::String, int> count;
        auto params = plugin.getAutomatableParameters();

        for (auto* p : params)
            ++count[p->getParameterName()];

        for (auto* p : params)
        {
            auto name = p->getParameterName();
            rememberName (plugin, *p, count[name] <= 1 ? name : parameterLabel (plugin, *p));
        }
    }

    te::AutomatableParameter* findParameter (te::Plugin& plugin, const juce::String& name)
    {
        auto params = plugin.getAutomatableParameters();

        if (auto i = parameterLabels (plugin).indexOf (name); i >= 0)
            return params[i];

        // A number is the index from listParameters, never the paramID: VST3
        // ids are numbers too, but different ones (field test 1h: Surge "39" hit
        // index 41, FX gain at +24 dB)
        if (name.isNotEmpty() && name.containsOnly ("0123456789"))
            return params[name.getIntValue()];

        for (auto* p : params)
            if (p->getParameterName() == name || p->paramID == name)
                return p;

        // Earlier names of the same parameter (field test 1m: after every reload of the edit
        // Surge reports raw names like "FX A2 Param 5", only after the
        // first processing the real ones like "FX A2 Distortion - Drive"; an
        // auto-node between listParameters and setParameter was enough)
        for (auto* p : params)
            if (auto it = seenNames().find (nameKey (plugin, *p)); it != seenNames().end() && it->second.contains (name))
                return p;

        return nullptr;
    }

    ShownValue shownValue (te::AutomatableParameter& p)
    {
        ShownValue s;
        s.text = p.getCurrentValueAsString();

        // real/min/max in the displayed unit, also where the value range
        // is internally 0..1 (external plugins, compressor threshold as a factor;
        // field test 1d: "real must be 0..1" with Dragonfly)
        auto textAt = [&p] (float v) { return p.valueToString (p.valueRange.convertFrom0to1 (v)); };
        auto inf = [] (double v) { return std::abs (v) >= 1.0e8 ? juce::var() : juce::var (round4 (v)); };
        double cur = 0.0, lo = 0.0, hi = 0.0;

        if (realIsDisplay (p))
        {
            s.real = round4 ((double) p.getCurrentValue());
            s.unit = p.getLabel().isNotEmpty() ? p.getLabel() : unitOf (s.text);
            s.min = round4 ((double) p.valueRange.start);
            s.max = round4 ((double) p.valueRange.end);
        }
        else if (mixedTime (p) && msNumber (s.text, cur) && msNumber (textAt (0.0f), lo) && msNumber (textAt (1.0f), hi))
        {
            s.real = round4 (cur);
            s.unit = "ms";
            s.min = round4 (juce::jmin (lo, hi));
            s.max = round4 (juce::jmax (lo, hi));
        }
        else if (displayNumber (s.text, cur) && displayNumber (textAt (0.0f), lo) && displayNumber (textAt (1.0f), hi))
        {
            // Text unrelated to the value (Surge macros): no range; min = max
            // looked like a fixed parameter (field test 1m P12)
            const bool fixed = textIgnoresValue (p);
            s.real = inf (cur);
            s.unit = unitOf (textAt (1.0f));
            s.min = fixed ? juce::var() : inf (juce::jmin (lo, hi));
            s.max = fixed ? juce::var() : inf (juce::jmax (lo, hi));
        }

        // else words ("Saw", "On"): no number value; use value/text
        return s;
    }

    juce::var parameterVar (te::Plugin& plugin, te::AutomatableParameter& p, int index)
    {
        auto o = new juce::DynamicObject();
        const auto label = parameterLabel (plugin, p);
        rememberName (plugin, p, label);
        const auto shown = shownValue (p);
        o->setProperty ("index", index);
        o->setProperty ("name", label);
        o->setProperty ("value", round4 ((double) p.getCurrentNormalisedValue()));
        o->setProperty ("text", shown.text);
        o->setProperty ("real", shown.real);
        o->setProperty ("unit", shown.unit);
        o->setProperty ("min", shown.min);
        o->setProperty ("max", shown.max);
        return juce::var (o);
    }

    namespace
    {
        // Nobody else can tell: a plugin does not report it, a device neither.
        // It changes nothing in the plugin, only how a MIDI 2.0 keyboard plays it live
        PluginSetting readsMpeSetting (te::Plugin& plugin)
        {
            PluginSetting s;
            s.name = "Reads MPE";
            s.kind = "bool";
            s.get = [&plugin] { return juce::var ((bool) plugin.state[readsMpeProperty]); };
            s.set = [&plugin] (const juce::var& v)
            {
                if ((bool) v)
                    plugin.state.setProperty (readsMpeProperty, true, nullptr);
                else
                    plugin.state.removeProperty (readsMpeProperty, nullptr);
            };
            return s;
        }
    }

    bool readsMpe (te::Plugin& plugin)
    {
        if (auto* fo = dynamic_cast<te::FourOscPlugin*> (&plugin))
            return (bool) fo->state[te::IDs::mpe];

        if (auto* synth = dynamic_cast<ModularPlugin*> (&plugin))
            return synth->isMpe();

        // At a MIDI 2.0 port each note keeps its expression on one channel
        if (auto* em = dynamic_cast<ExternalMidiPlugin*> (&plugin); em != nullptr && em->playsMidi2())
            return true;

        return (bool) plugin.state[readsMpeProperty];
    }

    std::vector<PluginSetting> pluginSettings (te::Plugin& plugin)
    {
        std::vector<PluginSetting> out;

        // Chorus, phaser: the engine keeps their controls only as state,
        // not as parameters (field test 1d: "Chorus does not make it wider":
        // nothing could be set at all). Width comes from Width and
        // Mix: Mix 0.5 leaves half dry and correlated.
        if (auto* ch = dynamic_cast<te::ChorusPlugin*> (&plugin))
        {
            out.push_back (number ("Depth", 0.0, 20.0, "ms", ch->depthMs));
            out.push_back (number ("Speed", 0.05, 10.0, "Hz", ch->speedHz));
            out.push_back (number ("Width", 0.0, 1.0, "", ch->width));
            out.push_back (number ("Mix", 0.0, 1.0, "", ch->mixProportion));
            return out;
        }

        if (auto* ph = dynamic_cast<te::PhaserPlugin*> (&plugin))
        {
            out.push_back (number ("Depth", 0.0, 12.0, "oct", ph->depth));
            out.push_back (number ("Rate", 0.0, 10.0, "Hz", ph->rate));
            out.push_back (number ("Feedback", 0.0, 0.99, "", ph->feedbackGain));
            out.push_back (number ("Output", -40.0, 12.0, "dB", ph->outputDb));
            out.push_back (boolean ("Level Match", ph->levelMatch));
            return out;
        }

        if (auto* de = dynamic_cast<te::DelayPlugin*> (&plugin))
        {
            out.push_back (integer ("Length", 1, 2000, de->lengthMs));
            out.back().unit = "ms";
            return out;
        }

        // Low Pass: the mode is state, not a parameter (field test 1g:
        // "offers no high-pass")
        if (auto* lp = dynamic_cast<te::LowPassPlugin*> (&plugin))
        {
            PluginSetting s;
            s.name = "Mode";
            s.kind = "choice";
            s.options = { "lowpass", "highpass" };
            s.get = [lp] { return juce::var (lp->isLowPass() ? "lowpass" : "highpass"); };
            s.set = [lp] (const juce::var& v) { lp->mode = v.toString(); };
            out.push_back (s);
            return out;
        }

        // Where the notes of the track go: ports of this computer, plus the one
        // the song names when its device is off
        if (auto* em = dynamic_cast<ExternalMidiPlugin*> (&plugin))
        {
            PluginSetting port;
            port.name = "Port";
            port.kind = "choice";
            port.options = externalMidiPorts();
            port.options.insert (0, "none");
            port.options.addIfNotAlreadyThere (em->port().isEmpty() ? juce::String ("none") : em->port());
            port.get = [em] { return juce::var (em->port().isEmpty() ? juce::String ("none") : em->port()); };
            port.set = [em] (const juce::var& v) { em->setPort (v.toString() == "none" ? juce::String() : v.toString()); };
            out.push_back (port);

            PluginSetting channel;
            channel.name = "Channel";
            channel.kind = "int";
            channel.min = 1;
            channel.max = 16;
            channel.get = [em] { return juce::var (em->channel()); };
            channel.set = [em] (const juce::var& v) { em->setChannel ((int) v); };
            out.push_back (channel);

            PluginSetting protocol;
            protocol.name = "Protocol";
            protocol.kind = "choice";
            protocol.options = { "auto", "MIDI 1.0", "MIDI 2.0" };
            protocol.get = [em] { return juce::var (em->protocol()); };
            protocol.set = [em] (const juce::var& v) { em->setProtocol (v.toString()); };
            out.push_back (protocol);

            PluginSetting delay;
            delay.name = "Delay";
            delay.kind = "int";
            delay.min = 0;
            delay.max = 500;
            delay.unit = "ms";
            delay.get = [em] { return juce::var (em->delayMs()); };
            delay.set = [em] (const juce::var& v) { em->setDelayMs ((int) v); };
            out.push_back (delay);
            out.push_back (readsMpeSetting (plugin));
            return out;
        }

        if (auto* ep = dynamic_cast<te::ExternalPlugin*> (&plugin); ep != nullptr && ep->isSynth())
        {
            out.push_back (readsMpeSetting (plugin));
            return out;
        }

        if (auto* fo = dynamic_cast<te::FourOscPlugin*> (&plugin))
        {
            const juce::StringArray waves { "none", "sine", "triangle", "sawUp", "sawDown", "square", "random" };

            // Oscillator waves after Oscillator::Waves (tracktion_Oscillators.h:
            // none, sine, square, saw, triangle, noise); the LFO list above
            // did not fit: "square" played noise, "triangle" square,
            // "sawDown" triangle, "random" nothing (2026-10-25)
            const juce::StringArray oscWaves { "none", "sine", "triangle", "sawUp", "square", "noise" };

            for (int i = 0; i < fo->oscParams.size(); ++i)
            {
                auto n = juce::String (i + 1);
                out.push_back (choice ("Wave " + n, oscWaves, fo->oscParams[i]->waveShapeValue, { 0, 1, 4, 3, 2, 5 }));
                out.push_back (integer ("Unison " + n, 1, 8, fo->oscParams[i]->voicesValue));
            }

            for (int i = 0; i < fo->lfoParams.size(); ++i)
            {
                auto n = juce::String (i + 1);
                out.push_back (choice ("LFO Wave " + n, waves, fo->lfoParams[i]->waveShapeValue));
                out.push_back (boolean ("LFO Sync " + n, fo->lfoParams[i]->syncValue));
            }

            out.push_back (choice ("Filter Type", { "none", "lowpass", "highpass", "bandpass", "notch" }, fo->filterTypeValue));
            out.push_back (choice ("Filter Slope", { "12", "24" }, fo->filterSlopeValue, { 12, 24 }));
            out.push_back (boolean ("Analog Amp", fo->ampAnalogValue));
            out.push_back (boolean ("Distortion On", fo->distortionOnValue));
            out.push_back (boolean ("Reverb On", fo->reverbOnValue));
            out.push_back (boolean ("Delay On", fo->delayOnValue));
            out.push_back (boolean ("Chorus On", fo->chorusOnValue));
            out.push_back (choice ("Voice Mode", { "mono", "legato", "poly" }, fo->voiceModeValue));
            out.push_back (integer ("Voices", 1, 32, fo->voicesValue));

            // MPE: one channel per note, per-note bend (48 semitones),
            // pressure and slide (CC 74) — clips with note expression play so
            PluginSetting mpe;
            mpe.name = "MPE";
            mpe.kind = "bool";
            mpe.get = [fo] { return juce::var ((bool) fo->state[te::IDs::mpe]); };
            mpe.set = [fo] (const juce::var& v) { fo->state.setProperty (te::IDs::mpe, (bool) v, nullptr); };
            out.push_back (mpe);
        }

        return out;
    }

    juce::String checkSetting (const PluginSetting& s, const juce::var& in, juce::var& out)
    {
        if (s.kind == "choice")
        {
            if (! s.options.contains (in.toString()))
                return s.name + " must be one of: " + s.options.joinIntoString (", ");

            out = in.toString();
            return {};
        }

        if (s.kind == "bool")
        {
            // As text (setParameter texts): "true"/"on"/"1", "false"/"off"/"0"
            // (field test 1n)
            if (in.isString())
            {
                auto t = in.toString().trim().toLowerCase();

                if (t == "true" || t == "on" || t == "1")
                    out = true;
                else if (t == "false" || t == "off" || t == "0")
                    out = false;
                else
                    return s.name + " must be true or false (or on/off, 1/0)";

                return {};
            }

            if (! (in.isBool() || in.isInt() || in.isDouble()))
                return s.name + " must be true or false (or on/off, 1/0)";

            out = (bool) in;
            return {};
        }

        auto range = s.kind == "float" ? juce::String (s.fmin) + ".." + juce::String (s.fmax) : juce::String (s.min) + ".." + juce::String (s.max);

        if (s.unit.isNotEmpty())
            range << " " << s.unit;

        // Number as text (setParameter texts: {"Unison 1": "4"}, field test
        // 1n), also with its own unit ("7.5 ms")
        auto num = in;

        if (in.isString())
        {
            auto t = in.toString().trim();
            auto str = (s.unit.isNotEmpty() && t.endsWithIgnoreCase (s.unit) ? t.dropLastCharacters (s.unit.length()).trim() : t).toStdString();
            char* end = nullptr;
            auto d = std::strtod (str.c_str(), &end);

            if (str.empty() || *end != 0 || ! std::isfinite (d))
                return s.name + " must be a number " + range + " (got '" + t + "')";

            num = d;
        }

        if (s.kind == "float")
        {
            auto f = (double) num;

            if (! (num.isInt() || num.isDouble() || num.isInt64()) || f < s.fmin - 1.0e-9 || f > s.fmax + 1.0e-9)
                return s.name + " must be " + range;

            out = f;
            return {};
        }

        auto v = (int) (double) num;

        if (! (num.isInt() || num.isDouble() || num.isInt64()) || v < s.min || v > s.max)
            return s.name + " must be " + range;

        out = v;
        return {};
    }

    juce::var settingVar (const PluginSetting& s)
    {
        auto o = new juce::DynamicObject();
        o->setProperty ("name", s.name);
        o->setProperty ("kind", s.kind);
        o->setProperty ("value", s.get());

        if (s.kind == "choice")
        {
            juce::Array<juce::var> opts;

            for (auto& x : s.options)
                opts.add (x);

            o->setProperty ("options", opts);
        }
        else if (s.kind == "int")
        {
            o->setProperty ("min", s.min);
            o->setProperty ("max", s.max);
        }
        else if (s.kind == "float")
        {
            o->setProperty ("min", s.fmin);
            o->setProperty ("max", s.fmax);
        }

        if (s.unit.isNotEmpty())
            o->setProperty ("unit", s.unit);

        return juce::var (o);
    }
}
