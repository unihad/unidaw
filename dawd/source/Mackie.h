#pragma once

#include "Dawd.h"

// Mackie Control Universal (MCU) as a controller, built on the control
// surface profiles of the Tracktion Engine (ExternalControllerManager,
// MackieMCU). The engine profile speaks the protocol to the device: fader
// motors, V-Pot rings, mute/solo/transport LEDs, track names on the display,
// banks of 8 channels. Everything that changes the song runs through the op
// registry instead of the engine's own handlers: fader and V-Pot become
// trackMix (one fader gesture = one undo step), mute/solo trackMix as a
// listening aid, Play/Stop/Record the ops play and record, the master fader
// mainMix (volume of Main). The V-Pots set pan, the sends into one module
// (setEdge) or the parameters of a module of the selected track (setParameter):
// buttons Pan, Send, Plug-in, Select and the cursor keys. Up to 3 extenders (Mackie XT, engine profile
// MackieXT) add 8 channels each with their own port. Off by default; the
// MIDI input and output are chosen with the op mackie and kept by the
// engine in Settings.xml of the --config folder. A test instance only sees the
// Midi Through loopback. Mapping and the echo filter on the loopback:
// ARCHITECTURE.md, section Mackie Control.
namespace dawd
{
    // At startup: register the MCU profile with the engine (reconnects the
    // ports kept in Settings.xml)
    void mackieStartup (DawdContext&);
    // Before the end of the dispatch loop: detach from the edit, remove the profile
    void mackieShutdown (DawdContext&);

    // mackie {input?, output?, extenders?, xt?, mode?, track?}: settings and
    // state (xt k: input/output of extender k; mode pan | send | plugin: what the
    // V-Pots set; track: the one whose plugins they set). Without parameters only read.
    juce::var mackieSettings (DawdContext&, const juce::var& cmd);

    // The MIDI input of the MCU or an extender belongs to the control (the engine hands its
    // messages to the profile): not listed and not armed as a normal input
    bool mackieOwnsInput (const juce::String& deviceName);
}
