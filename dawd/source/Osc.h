#pragma once

#include "Dawd.h"

// OSC remote control (live playing): a UDP receiver (own thread with
// sender address, message types from juce_osc), off by default,
// only on 127.0.0.1 — another address only explicitly (oscSettings
// {address}); packets only from 127.0.0.1 and the senders in allow, all
// others dropped and counted (rejected). Fixed addresses under /dawd/ become
// commands of the op registry (play, loop, trackMix, setParameter) and run
// through executeOp: guards, version, auto-branch, undo and events.jsonl as
// with the UI; the event carries "osc": <address>. No file or
// project access via OSC. Runs on the message thread (like HTTP),
// fader values bundled (per address the last value, every 60 ms), one
// fader gesture is one undo step (UndoStep::mergeKey). Addresses:
// oscAddresses() and ARCHITECTURE.md, section OSC remote control.
namespace dawd
{
    // At startup: read osc.json in the --config folder, listen if enabled
    void oscStartup (DawdContext&);
    // Before the end of the dispatch loop: close the receiver
    void oscShutdown();

    // oscSettings {enabled?, port?, address?}: check and bind first, then
    // save; an error changes nothing. Without parameters only read.
    juce::var oscSettings (DawdContext&, const juce::var& cmd);
}
