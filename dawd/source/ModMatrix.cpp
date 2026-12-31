#include "ModMatrix.h"
#include "Modular.h"
#include "PluginSettings.h"

namespace dawd
{
    namespace
    {
        class FourOscMatrix : public ModMatrix
        {
        public:
            using FO = te::FourOscPlugin;
            explicit FourOscMatrix (FO& p) : plugin (p) {}

            // engine ids in the order of its ModSource; env1/env2 are the mod
            // envelopes "Mod Attack 1" …
            std::vector<Source> sources() const override
            {
                return { { "lfo1", "LFO 1" }, { "lfo2", "LFO 2" }, { "env1", "Mod Env 1" }, { "env2", "Mod Env 2" },
                         { "mpePressure", "MPE Pressure" }, { "mpeTimbre", "MPE Timbre" },
                         { "midiNote", "Note Number" }, { "midiVelocity", "Velocity" } };
            }

            bool hasSource (const juce::String& id) const override { return sourceOf (id) != FO::none; }
            bool isTarget (te::AutomatableParameter& p) const override { return plugin.modMatrix.find (&p) != plugin.modMatrix.end(); }

            std::vector<Route> routes() const override
            {
                std::vector<Route> out;
                const auto known = sources();

                // Order of the parameters, not of the hash map
                for (auto* p : plugin.getAutomatableParameters())
                    if (auto itr = plugin.modMatrix.find (p); itr != plugin.modMatrix.end())
                        for (int s = FO::lfo1; s < FO::numModSources; ++s)
                            if (const float d = itr->second.depths[s]; d >= -1.0f)
                                out.push_back ({ p, s < FO::ccBankSelect ? known[(size_t) (s - FO::lfo1)].id : "cc" + juce::String (s - FO::ccBankSelect), d });

                return out;
            }

            void set (te::AutomatableParameter& p, const juce::String& source, double depth) override { plugin.setModulationDepth (sourceOf (source), &p, (float) depth); }
            void clear (te::AutomatableParameter& p, const juce::String& source) override { plugin.clearModulation (sourceOf (source), &p); }

            // MODMATRIX in the state (private in FourOscPlugin, public in Plugin)
            void save() override { static_cast<te::Plugin&> (plugin).flushPluginStateToValueTree(); }

        private:
            FO::ModSource sourceOf (const juce::String& id) const
            {
                const auto known = sources();

                for (size_t i = 0; i < known.size(); ++i)
                    if (known[i].id == id)
                        return (FO::ModSource) (FO::lfo1 + (int) i);

                if (id.startsWith ("cc") && id.substring (2).containsOnly ("0123456789") && id.length() > 2)
                    if (auto cc = id.substring (2).getIntValue(); cc >= 0 && cc <= 127)
                        return (FO::ModSource) (FO::ccBankSelect + cc);

                return FO::none;
            }

            FO& plugin;
        };

        class ModularMatrix : public ModMatrix
        {
        public:
            explicit ModularMatrix (ModularPlugin& p) : plugin (p), all (p.routes()) {}

            std::vector<Source> sources() const override
            {
                std::vector<Source> out;

                for (auto& s : plugin.rack().slots)
                    if (s.kind.source)
                        out.push_back ({ s.id, s.name });

                for (auto& [id, name] : modular::midiSources())
                    out.push_back ({ id, name });

                return out;
            }

            bool hasSource (const juce::String& id) const override { return modular::sourceIndex (plugin.rack(), id.toStdString()) >= 0; }

            bool isTarget (te::AutomatableParameter& p) const override
            {
                const int i = plugin.indexOf (p);
                return i >= 0 && plugin.rack().params[(size_t) i].spec.target;
            }

            std::vector<Route> routes() const override
            {
                std::vector<Route> out;

                for (size_t i = 0; i < plugin.rack().params.size(); ++i)
                    for (auto& r : all)
                        if (r.target == plugin.rack().params[i].id)
                            out.push_back ({ plugin.parameterAt ((int) i), juce::String (r.source), r.depth });

                return out;
            }

            void set (te::AutomatableParameter& p, const juce::String& source, double depth) override
            {
                if (auto r = find (p, source); r != all.end())
                    r->depth = depth;
                else
                    all.push_back ({ source.toStdString(), idOf (p), depth });
            }

            void clear (te::AutomatableParameter& p, const juce::String& source) override
            {
                if (auto r = find (p, source); r != all.end())
                    all.erase (r);
            }

            void save() override { plugin.setRoutes (all); }

        private:
            std::string idOf (te::AutomatableParameter& p) const { return plugin.rack().params[(size_t) plugin.indexOf (p)].id; }

            std::vector<modular::Route>::iterator find (te::AutomatableParameter& p, const juce::String& source)
            {
                return std::find_if (all.begin(), all.end(), [&, id = idOf (p)] (const modular::Route& r) { return r.target == id && r.source == source.toStdString(); });
            }

            ModularPlugin& plugin;
            std::vector<modular::Route> all;
        };
    }

    std::unique_ptr<ModMatrix> modMatrixOf (te::Plugin& plugin)
    {
        if (auto* fo = dynamic_cast<te::FourOscPlugin*> (&plugin))
            return std::make_unique<FourOscMatrix> (*fo);

        if (auto* m = dynamic_cast<ModularPlugin*> (&plugin))
            return std::make_unique<ModularMatrix> (*m);

        return {};
    }

    juce::String modRealUnit (te::AutomatableParameter& p)
    {
        // Not on skewed ranges (envelope times, levels) or ones that show
        // another number (Filter Freq: Hz over a note scale)
        if (std::abs (p.valueRange.skew - 1.0f) > 1.0e-6f)
            return {};

        juce::String unit;

        for (auto v : { p.valueRange.start, p.valueRange.end })
        {
            auto t = p.valueToString (v).trim();
            auto num = t.initialSectionContainingOnly ("+-0123456789.");

            if (num.isEmpty() || std::abs (num.getDoubleValue() - v) > 1.0e-3 * juce::jmax (1.0, std::abs ((double) v)))
                return {};

            unit = t.substring (num.length()).trim();
        }

        return unit;
    }

    juce::var modulationVar (te::Plugin& plugin, const ModMatrix& matrix)
    {
        juce::Array<juce::var> sources, targets, routes;
        auto units = new juce::DynamicObject();

        for (auto& s : matrix.sources())
        {
            auto o = new juce::DynamicObject();
            o->setProperty ("id", s.id);
            o->setProperty ("name", s.name);
            sources.add (juce::var (o));
        }

        for (auto* p : plugin.getAutomatableParameters())
            if (matrix.isTarget (*p))
            {
                const auto name = parameterLabel (plugin, *p);
                targets.add (name);

                if (const auto unit = modRealUnit (*p); unit.isNotEmpty())
                {
                    auto u = new juce::DynamicObject();
                    u->setProperty ("unit", unit);
                    u->setProperty ("span", std::round ((p->valueRange.end - p->valueRange.start) * 1000.0) / 1000.0);
                    units->setProperty (name, juce::var (u));
                }
            }

        for (auto& r : matrix.routes())
        {
            auto o = new juce::DynamicObject();
            o->setProperty ("target", parameterLabel (plugin, *r.target));
            o->setProperty ("source", r.source);
            o->setProperty ("depth", std::round (r.depth * 10000.0) / 10000.0);

            if (const auto unit = modRealUnit (*r.target); unit.isNotEmpty())
            {
                o->setProperty ("real", std::round (r.depth * (r.target->valueRange.end - r.target->valueRange.start) * 1000.0) / 1000.0);
                o->setProperty ("unit", unit);
            }

            routes.add (juce::var (o));
        }

        auto o = new juce::DynamicObject();
        o->setProperty ("sources", sources);
        o->setProperty ("targets", targets);
        o->setProperty ("units", juce::var (units));
        o->setProperty ("routes", routes);
        return juce::var (o);
    }
}
