#include "Ops.h"
#include "../ClipAlias.h"
#include "../Ara.h"
#include "../EngineHelpers.h"

// ARA 2 editor at an audio clip (family processing, Ara.h).
namespace dawd
{
    // setClipAra {track, name, plugin, uid?} | {track, name, clear: true}
    juce::var opSetClipAra (DawdContext& ctx, const juce::var& cmd)
    {
        const auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        const auto name = cmd.getProperty ("name", {}).toString();
        auto tracks = userTracks (*ctx.edit);

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        auto* track = tracks[trackIndex];
        auto* clip = findClipByName (*track, name);
        auto* ac = dynamic_cast<te::AudioClipBase*> (clip);

        if (clip == nullptr)
            return resultObj (false, { { "error", "no such clip: " + name } });

        if (ac == nullptr)
            return resultObj (false, { { "error", "not an audio clip: " + name + " - ARA editors work on audio" } });

        auto* group = laneGroupOf (*track) != nullptr ? laneGroupOf (*track) : track;

        if (auto e = frozenTrackError (ctx, tracks.indexOf (group)); e.isNotEmpty())
            return resultObj (false, { { "error", e } });

        auto params = new juce::DynamicObject();
        juce::var paramsVar (params);
        params->setProperty ("track", trackIndex);
        params->setProperty ("name", name);

        if ((bool) cmd.getProperty ("clear", false))
        {
            if (! hasAra (*ac))
                return resultObj (false, { { "error", "clip has no ARA editor to clear" } });

            clearAra (*ac);
            saveCurrentEdit (ctx);
            params->setProperty ("clear", true);
            recordNodeAction (ctx, "process", "setClipAra", paramsVar);
            return resultObj (true, { { "track", trackIndex }, { "name", name }, { "ara", juce::var() } });
        }

        const auto wanted = cmd.getProperty ("plugin", {}).toString().trim();
        const auto uid = cmd.getProperty ("uid", {}).toString();

        if (wanted.isEmpty())
            return resultObj (false, { { "error", "need plugin (an ARA plugin, listPlugins {ara: true}) or clear: true" } });

        // The edits live in the editor of one clip, linked clips could not follow
        if (aliasIdOf (*ac).isNotEmpty())
            return resultObj (false, { { "error", "clip is linked with copies - unlink it first (setClip alias: false)" } });

        // The plugin reads the source file: what the engine does to the
        // audio before the clip plays would be lost
        if (isClipFileMissing (*ac))
            return resultObj (false, { { "error", "audio file missing: " + ac->getOriginalFile().getFullPathName() } });

        if (isWarped (*ac))
            return resultObj (false, { { "error", "clip is warped - clear the warp markers first (warpClip clear: true)" } });

        if (ac->getAutoTempo() || std::abs (ac->getSpeedRatio() - 1.0) > 1.0e-6)
            return resultObj (false, { { "error", "clip is stretched - set it back first (stretchClip ratio: 1)" } });

        if (ac->getIsReversed())
            return resultObj (false, { { "error", "clip is reversed - turn that off first (setClip reverse: false)" } });

        if (std::abs (ac->getPitchChange()) > 1.0e-6f)
            return resultObj (false, { { "error", "clip is transposed - set it back first (setClip transpose: 0)" } });

        const juce::PluginDescription* found = nullptr;
        juce::StringArray others;
        const auto all = scannedPlugins (ctx);

        for (auto& d : all)
        {
            if (! d.hasARAExtension)
                continue;

            others.add (d.name);

            if (found == nullptr && d.name.equalsIgnoreCase (wanted)
                && (uid.isEmpty() || juce::String::toHexString (d.uniqueId).equalsIgnoreCase (uid)))
                found = &d;
        }

        if (found == nullptr)
            return resultObj (false, { { "error", "no such ARA plugin: " + wanted
                                                      + (others.isEmpty() ? juce::String (" - no ARA plugin (VST3) is installed")
                                                                          : " - installed: " + others.joinIntoString (", ")) } });

        if (auto err = setAra (*ac, *found); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        saveCurrentEdit (ctx);
        params->setProperty ("plugin", found->name);
        params->setProperty ("uid", juce::String::toHexString (found->uniqueId));
        recordNodeAction (ctx, "process", "setClipAra", paramsVar);
        return resultObj (true, { { "track", trackIndex }, { "name", name }, { "ara", clipAraOf (*ac) } });
    }
}
