#include "ClipChain.h"
#include "EditLimits.h"
#include "Routing.h"
#include "PluginSandbox.h"

#include <set>

namespace dawd
{
    namespace
    {
        const juce::Identifier idProp ("dawdClipFx"), labelProp ("dawdLabel"), anchorProp ("dawdFxAnchor");

        juce::Array<te::AudioClipBase*> audioClips (te::Edit& edit)
        {
            juce::Array<te::AudioClipBase*> out;

            for (auto* t : te::getAudioTracks (edit))
                for (auto* c : t->getClips())
                    if (auto* ac = dynamic_cast<te::AudioClipBase*> (c))
                        out.add (ac);

            return out;
        }

        bool looksLikeClipId (const juce::String& s)
        {
            return s.length() > 1 && s[0] == 'c' && s.substring (1).containsOnly ("0123456789");
        }

        // Song second of the source start: moves with the material, not with
        // trimming at the left (start and offset change together)
        double anchorOf (te::AudioClipBase& ac)
        {
            return ac.getPosition().getStartOfSource().inSeconds();
        }

        void shiftCurves (te::Plugin& p, double delta)
        {
            for (auto* prm : p.getAutomatableParameters())
            {
                auto& curve = prm->getCurve();
                const int n = curve.getNumPoints();

                if (n == 0)
                    continue;

                struct Pt { double time; float value, curve; };
                std::vector<Pt> pts;

                for (int i = 0; i < n; ++i)
                    pts.push_back ({ curve.getPointTime (i).inSeconds() + delta, curve.getPointValue (i), curve.getPointCurve (i) });

                curve.clear (nullptr);

                for (auto& pt : pts)
                    curve.addPoint (te::TimePosition::fromSeconds (juce::jmax (0.0, pt.time)), pt.value, pt.curve, nullptr);
            }
        }
    }

    bool isClipPlugin (const te::Plugin& p)
    {
        return p.state.hasProperty (idProp);
    }

    juce::String clipPluginId (const te::Plugin& p)
    {
        return isClipPlugin (p) ? "c" + p.state.getProperty (idProp).toString() : juce::String();
    }

    juce::String clipPluginLabel (const te::Plugin& p)
    {
        return p.state.getProperty (labelProp).toString();
    }

    te::Plugin* findClipPlugin (te::Edit& edit, const juce::String& ref, te::AudioClipBase** clip)
    {
        if (ref.isEmpty())
            return nullptr;

        const bool byId = looksLikeClipId (ref);

        for (auto* ac : audioClips (edit))
            if (auto* list = ac->getPluginList())
                for (auto* p : *list)
                    if (isClipPlugin (*p) && (byId ? clipPluginId (*p) == ref : clipPluginLabel (*p).equalsIgnoreCase (ref.trim())))
                    {
                        if (clip != nullptr)
                            *clip = ac;

                        return p;
                    }

        return nullptr;
    }

    juce::StringArray clipPluginIds (te::Edit& edit)
    {
        juce::StringArray ids;

        for (auto* ac : audioClips (edit))
            if (auto* list = ac->getPluginList())
                for (auto* p : *list)
                    if (isClipPlugin (*p))
                        ids.add (clipPluginId (*p));

        return ids;
    }

    juce::var clipChainOf (te::AudioClipBase& ac)
    {
        juce::Array<juce::var> out;

        if (auto* list = ac.getPluginList())
            for (auto* p : *list)
                if (isClipPlugin (*p))
                {
                    auto o = new juce::DynamicObject();
                    o->setProperty ("id", clipPluginId (*p));
                    o->setProperty ("name", pluginDisplayName (*p));

                    if (clipPluginLabel (*p).isNotEmpty())
                        o->setProperty ("label", clipPluginLabel (*p));

                    // Sandbox as for modules (routing.plugins): only in the host process
                    if (auto sb = sandboxInfo (*p); ! sb.isVoid())
                        o->setProperty ("sandbox", sb);

                    if (auto mode = pluginHostingMode (*p); mode.isNotEmpty())
                        o->setProperty ("hosting", mode);

                    out.add (juce::var (o));
                }

        return out.isEmpty() ? juce::var() : juce::var (out);
    }

    juce::String checkClipPluginLabel (te::Edit& edit, const juce::String& label)
    {
        // One namespace with modules and groups (checkModuleLabel also
        // knows the clip plugins)
        return checkModuleLabel (edit, {}, label);
    }

    juce::String insertClipPlugin (te::Edit& edit, te::AudioClipBase& ac, const juce::ValueTree& state, int index,
                                   const juce::String& label, juce::String& id)
    {
        auto* list = ac.getPluginList();

        if (list == nullptr)
            return "clip has no plugin list";

        if (const auto most = editLimits().maxPluginsOnClip; list->size() >= most)
            return "a clip holds at most " + juce::String (most) + " plugins";

        int next = 1;

        for (auto& existing : clipPluginIds (edit))
            next = juce::jmax (next, existing.substring (1).getIntValue() + 1);

        auto s = state.createCopy();
        s.setProperty (idProp, next, nullptr);

        if (label.trim().isNotEmpty())
            s.setProperty (labelProp, label.trim(), nullptr);

        auto p = list->insertPlugin (s, index < 0 || index > list->size() ? list->size() : index);

        if (p == nullptr)
            return "plugin could not be added to the clip";

        if (! ac.state.hasProperty (anchorProp))
            ac.state.setProperty (anchorProp, anchorOf (ac), nullptr);

        id = clipPluginId (*p);
        return {};
    }

    bool syncClipChains (te::Edit& edit)
    {
        bool changed = false;
        std::set<int> seen;
        int next = 1;

        for (auto& existing : clipPluginIds (edit))
            next = juce::jmax (next, existing.substring (1).getIntValue() + 1);

        for (auto* ac : audioClips (edit))
        {
            auto* list = ac->getPluginList();
            bool hasChain = false;

            if (list != nullptr)
                for (auto* p : *list)
                    if (isClipPlugin (*p))
                    {
                        hasChain = true;
                        auto n = (int) p->state.getProperty (idProp);

                        // Copy (split, duplicate): the first keeps the number;
                        // a copied label would be ambiguous, it stays with the first
                        if (! seen.insert (n).second)
                        {
                            p->state.setProperty (idProp, next, nullptr);
                            p->state.removeProperty (labelProp, nullptr);
                            seen.insert (next++);
                            changed = true;
                        }
                    }

            if (! hasChain)
            {
                if (ac->state.hasProperty (anchorProp))
                {
                    ac->state.removeProperty (anchorProp, nullptr);
                    changed = true;
                }

                continue;
            }

            const auto now = anchorOf (*ac);

            if (! ac->state.hasProperty (anchorProp))
            {
                ac->state.setProperty (anchorProp, now, nullptr);
                changed = true;
                continue;
            }

            const auto delta = now - (double) ac->state.getProperty (anchorProp);

            if (std::abs (delta) < 1.0e-9)
                continue;

            for (auto* p : *list)
                if (isClipPlugin (*p))
                    shiftCurves (*p, delta);

            ac->state.setProperty (anchorProp, now, nullptr);
            changed = true;
        }

        return changed;
    }
}
