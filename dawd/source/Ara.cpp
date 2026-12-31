#include "Ara.h"
#include "EngineHelpers.h"
#include "PluginWindows.h"

namespace dawd
{
    namespace
    {
        const juce::Identifier previousModeProp ("dawdAraPreviousMode");
    }

    bool hasAra (const te::AudioClipBase& ac)
    {
        return ac.isUsingARA() && ac.araPluginDescription.get().name.isNotEmpty();
    }

    juce::String araProblem (te::AudioClipBase& ac)
    {
        if (! hasAra (ac))
            return {};

        // Loads the plugin if the clip has none yet (after an edit change)
        if (ac.setupARA (true))
            return {};

        return "ARA plugin not available: " + ac.araPluginDescription.get().name;
    }

    juce::String araClipError (const te::AudioClipBase& ac)
    {
        return hasAra (ac) ? "clip is edited in " + ac.araPluginDescription.get().name
                                 + " (ARA) - render it (bounceNode, freezeTrack) or remove the editor first (setClipAra clear: true)"
                           : juce::String();
    }

    juce::String araPluginId (const te::AudioClipBase& ac)
    {
        return "a" + juce::String (ac.itemID.getRawID());
    }

    te::AudioClipBase* findAraClip (te::Edit& edit, const juce::String& id)
    {
        if (id.length() < 2 || id[0] != 'a' || ! id.substring (1).containsOnly ("0123456789"))
            return nullptr;

        for (auto* t : userTracks (edit))
            for (auto* c : t->getClips())
                if (auto* ac = dynamic_cast<te::AudioClipBase*> (c); ac != nullptr && hasAra (*ac) && araPluginId (*ac) == id)
                    return ac;

        return nullptr;
    }

    te::Plugin* findAraPlugin (te::Edit& edit, const juce::String& id)
    {
        auto* ac = findAraClip (edit, id);

        if (ac == nullptr || araProblem (*ac).isNotEmpty())
            return nullptr;

        auto proxy = ac->getARAProxy();
        return proxy != nullptr ? proxy->getPlugin() : nullptr;
    }

    juce::StringArray araPluginIds (te::Edit& edit)
    {
        juce::StringArray ids;

        for (auto* t : userTracks (edit))
            for (auto* c : t->getClips())
                if (auto* ac = dynamic_cast<te::AudioClipBase*> (c); ac != nullptr && hasAra (*ac))
                    ids.add (araPluginId (*ac));

        return ids;
    }

    juce::var clipAraOf (te::AudioClipBase& ac)
    {
        if (! hasAra (ac))
            return {};

        const auto desc = ac.araPluginDescription.get();
        auto* o = new juce::DynamicObject();
        o->setProperty ("id", araPluginId (ac));
        o->setProperty ("plugin", desc.name);

        if (desc.manufacturerName.isNotEmpty())
            o->setProperty ("vendor", desc.manufacturerName);

        if (auto problem = araProblem (ac); problem.isNotEmpty())
            o->setProperty ("problem", problem);
        else if (auto proxy = ac.getARAProxy(); proxy != nullptr && proxy->getPlugin() != nullptr)
            o->setProperty ("window", pluginWindowOpen (*proxy->getPlugin()));

        return juce::var (o);
    }

    juce::MemoryBlock araArchive (te::AudioClipBase& ac)
    {
        auto proxy = ac.getARAProxy();
        return proxy != nullptr ? proxy->storeARAArchiveForCopy() : juce::MemoryBlock();
    }

    void restoreAraArchive (te::AudioClipBase& ac, const juce::MemoryBlock& data)
    {
        if (auto proxy = ac.getARAProxy(); proxy != nullptr && data.getSize() > 0)
            proxy->restoreARAArchiveForPaste (data, proxy->getAudioSourcePersistentID(),
                                              proxy->getAudioModificationPersistentID(), proxy->getDocumentArchiveID());
    }

    void keepAraEditsForCopy (te::Clip& c)
    {
        if (auto* ac = dynamic_cast<te::AudioClipBase*> (&c); ac != nullptr && hasAra (*ac))
            ac->captureARAStateToValueTree();
    }

    juce::String setAra (te::AudioClipBase& ac, const juce::PluginDescription& desc)
    {
        if (! hasAra (ac))
            ac.state.setProperty (previousModeProp, (int) ac.getTimeStretchMode(), nullptr);
        else
            clearAra (ac), ac.state.setProperty (previousModeProp, (int) ac.getTimeStretchMode(), nullptr);

        ac.araPluginDescription.setValue (desc, nullptr);
        ac.setTimeStretchMode (te::TimeStretcher::ara);

        if (auto problem = araProblem (ac); problem.isNotEmpty())
        {
            clearAra (ac);
            return problem;
        }

        return {};
    }

    void clearAra (te::AudioClipBase& ac)
    {
        ac.tearDownARA();
        ac.setTimeStretchMode ((te::TimeStretcher::Mode) (int) ac.state.getProperty (previousModeProp, (int) te::TimeStretcher::disabled));

        for (auto& id : { te::IDs::araPluginDescription, te::IDs::araArchive, te::IDs::araArchiveSourceID, te::IDs::araArchiveModID,
                          te::IDs::araDocumentArchiveID, te::IDs::araSourceID, te::IDs::araModID, previousModeProp })
            ac.state.removeProperty (id, nullptr);
    }
}
