#pragma once

#include "Dawd.h"

// Ableton Link (op abletonLink): shares tempo, bar phase and, if switched on,
// start/stop with other Link apps on the local network. Off by default. One
// Link session for the whole process, not one per edit as in the engine's own
// class: branch, checkout and undo load a new edit and would leave the
// session each time.
//
// The song stays as it is: with other apps in the session, playback runs
// faster or slower (tempo adjustment of the engine) so that the song follows
// the session tempo, and the playhead is held on the bar of the session. The
// audio thread does this block by block (linkPlaybackBlock, engine patch
// tracktion-playback-block-hook). ARCHITECTURE.md, section Ableton Link.
namespace dawd
{
    // At startup: read link.json in the --config folder, join if enabled
    void linkStartup (DawdContext&);
    // Before the edit goes: leave the session
    void linkShutdown();

    // abletonLink {enabled?, startStop?, lead?, tempo?, test?}: without
    // parameters only read
    juce::var linkSettings (DawdContext&, const juce::var& cmd);

    // After every op and in the housekeeping timer: the tempo of the song
    // goes to the session while stopped (alone or leading)
    void linkApply (DawdContext&);
    // After play and record: tell the session about start and stop
    void linkTransportChanged (DawdContext&, const juce::var& cmd);

    // How fast the song plays (1 = its own tempo), for the playhead
    double linkPlaybackSpeed();

    // Audio thread, once per block of live playback
    void linkPlaybackBlock (te::EditPlaybackContext&, te::TimePosition);
}
