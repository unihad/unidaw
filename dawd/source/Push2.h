#pragma once

#include "Dawd.h"

// Ableton Push 2 as a controller (USB MIDI). On by default: unidaw looks for
// MIDI ports named "... Push 2 ..." every 2 s and opens them (a test instance
// only the Midi Through loopback, and only when push2 {port} names it).
// Pads play notes on the selected MIDI track through a virtual MIDI input
// ("unidaw Push 2") straight from the MIDI thread; buttons and encoders
// become commands of the op registry (play, record, undo, trackMix,
// setParameter) and run through executeOp on the message thread, like OSC.
// Encoder values are bundled (every 60 ms), one encoder gesture is one undo
// step. Pad and button LEDs show the state; the display (USB,
// Push2Display.h) shows the track, the mode, the transport and name and
// value over each encoder. MIDI numbers: public "Push 2
// MIDI and Display Interface Manual" of the maker. Mapping and threads:
// ARCHITECTURE.md, section Push 2.
namespace dawd
{
    // At startup: read push2.json in the --config folder, look for the device
    void push2Startup (DawdContext&);
    // Before the end of the dispatch loop: close the ports
    void push2Shutdown();

    // push2 {enabled?, port?, track?, display?}: settings and state (with
    // display: what the device display shows; display "png" adds the picture,
    // "frame" also the USB frame). Without enabled/port/track only read.
    juce::var push2Settings (DawdContext&, const juce::var& cmd);

    // The physical MIDI input belongs to the Push 2 control (open there):
    // not listed and not armed as a normal input. The virtual pad input
    // also not (it follows the selected track by itself).
    bool push2OwnsInput (const juce::String& deviceName);

    // The virtual pad input while no Push 2 is connected: its assignment
    // (still in the song) does not count for record
    bool push2PadsIdle (const juce::String& deviceName);
}
