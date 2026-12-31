#include "EditLimits.h"

namespace dawd
{
    namespace
    {
        LimitKind noted = LimitKind::none;
    }

    te::EditLimits editLimits()
    {
        static const auto limits = []
        {
            te::EditLimits l;

            // Every send is a plugin on its track, so the default of 16 left
            // room for 13. A track has at most one send per target, and
            // maxNumTracks bounds the targets: 1000 is never reached.
            l.maxPluginsOnTrack = 1000;

            // The engine takes the list of a clip (no owner track) for a
            // master list too, whose 4 would come before the 5 of a clip;
            // the master list itself is empty, the master chain are modules
            l.maxNumMasterPlugins = l.maxPluginsOnClip;

            // Tests: UNIDAW_EDIT_LIMITS_SIM="<clips per track>,<tracks>"
            auto sim = juce::StringArray::fromTokens (juce::SystemStats::getEnvironmentVariable ("UNIDAW_EDIT_LIMITS_SIM", {}), ",", {});

            if (sim.size() == 2)
            {
                l.maxClipsInTrack = sim[0].getIntValue();
                l.maxNumTracks = sim[1].getIntValue();
            }

            return l;
        }();

        return limits;
    }

    void noteLimit (LimitKind k)
    {
        noted = k;
    }

    LimitKind takeNotedLimit()
    {
        return std::exchange (noted, LimitKind::none);
    }

    juce::String limitError (LimitKind k)
    {
        const auto l = editLimits();

        switch (k)
        {
            case LimitKind::clips:
                return "clip limit reached: a track holds at most " + juce::String (l.maxClipsInTrack)
                     + " clips and a song as many sections - use another track";
            case LimitKind::tracks:
                return "track limit reached: a song holds at most " + juce::String (l.maxNumTracks)
                     + " tracks, and every lane, module and group counts as one";
            case LimitKind::plugins:
                return "send limit reached: a track holds at most " + juce::String (l.maxPluginsOnTrack) + " sends";
            case LimitKind::none:
                break;
        }

        return {};
    }

    bool roomForTracks (te::Edit& edit, int count)
    {
        return te::getAllTracks (edit).size() + count <= editLimits().maxNumTracks;
    }
}
