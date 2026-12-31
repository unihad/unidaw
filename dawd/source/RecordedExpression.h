#pragma once

#include "Dawd.h"
#include "EngineHelpers.h"

// Expression per note (bend, pressure, slide) from a MIDI keyboard into the
// recorded clip. Two kinds of keyboards send it:
//
// - MPE (MIDI 1.0): every note on a channel of its own. The engine would put
//   all channels on one; here the take is recognised as MPE and recorded per note.
// - MIDI 2.0: per-note messages on one channel. The engine reads its inputs as
//   MIDI 1.0, where these messages do not exist, so a second connection to the
//   device reads them.
//
// Both become the note fields that clipNotes shows. While a MIDI 2.0 keyboard
// plays, a track whose instrument reads MPE hears its notes from the second
// connection, as MPE. ARCHITECTURE.md, MPE.
namespace dawd
{
    struct RecordedExpression
    {
        bool mpe = false;                          // the take came as MPE
        std::vector<NoteExpression> notes;         // start in song seconds
        juce::MidiMessageSequence master;          // MPE: bend, pressure and CC 74 for all notes
    };

    void recordedExpressionStartup (DawdContext&); // listens to the MIDI inputs from here on
    void recordedExpressionShutdown();             // before the engine goes

    // After an op: which of the tracks that hear a MIDI 2.0 keyboard now play
    // an instrument that reads MPE
    void updateLiveExpression (DawdContext&);

    // Before the transport starts to record: keep what comes in from here on
    void beginRecordedExpression (DawdContext&);

    // Before the transport stops: what came in, per lane of ctx.armedTakes.
    // Also tells the engine for each input how to read its notes (MPE or not).
    std::map<int, RecordedExpression> endRecordedExpression (DawdContext&, const std::vector<ArmedTake>&);

    // After the transport stopped: into the clip of the take. Returns the
    // number of notes with expression.
    int applyRecordedExpression (te::MidiClip&, const RecordedExpression&);
}
