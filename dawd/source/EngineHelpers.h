#pragma once

#include "Dawd.h"
#include "Routing.h"

#include <map>

// Track, lane, section and insert helpers: everything that works directly on
// the Edit without being an op handler.
namespace dawd
{
    // Get the user track at an index, create missing ones at the end (audio, to Main).
    // An instrument does not get a track automatically — the routing
    // (Routing.h) leads MIDI tracks through modules to Main.
    te::AudioTrack* getOrInsertAudioTrackAt (te::Edit& edit, int index);

    // Lane track: its own track whose output runs into the target track — the
    // clip sounds through its routing (modules, volume). The lane inherits the
    // track type. Lane named after the target track: Track 2 -> Track 2.1, 2.2 ...
    te::AudioTrack* makeLaneTrack (te::Edit& edit, te::AudioTrack& target);

    // Only one lane plays: the new one activates its group — the sibling
    // lanes are muted, the group track stays on as a bus (its track mute
    // would kill the lanes that run through it too). Their clips
    // stay untouched — seed audio as the song base keeps playing.
    void activateLane (te::Edit& edit, te::AudioTrack& lane);

    // The playing lane of a group (not muted), otherwise nullptr
    te::AudioTrack* activeLaneOf (te::Edit& edit, te::AudioTrack& group);

    // Grid for quantize/groove: "1/16", "1/8T" (triplet), "1/4." (dotted)
    // in note values (1/4 = one beat) or a number in beats. Error text or "".
    juce::String parseGrid (const juce::var& grid, double& beats);

    // No clip of the track lies in [start, end) (seconds)
    bool rangeIsFree (te::AudioTrack& track, double start, double end);

    // The clips of the track in [start, end) as "'Name' (12.0-20.0 s)" — for
    // messages on why a clip got a new lane (field test 2/3)
    juce::StringArray clipsInRange (te::AudioTrack& track, double start, double end);

    // The lanes of the group that are playing now and have clips — the ones
    // a new lane mutes (names for mutedLanes)
    juce::StringArray playingLanesWithClips (te::Edit& edit, te::AudioTrack& group);

    // May unidaw use this input? In a test instance (midiLoopbackOnly) real
    // MIDI ports are neither listed nor enabled, only the loopback.
    bool inputAllowed (DawdContext& ctx, te::InputDevice& device);

    // Enable inputs, allocate the context, find the instance (record + monitor).
    // The context must exist before the first record/monitor — no graph, no
    // live monitoring.
    te::InputDeviceInstance* armInputInstance (DawdContext& ctx, bool midi);

    // Instance for a given input device in the playback context — fetch it
    // after a rebuild (otherwise pointers hang into the old context).
    te::InputDeviceInstance* inputInstanceFor (DawdContext& ctx, te::InputDevice* device);

    // Available inputs (wave + midi) with their track assignments —
    // listInputs and the state op read them (the UI shows the assignment in
    // the track dropdown).
    juce::Array<juce::var> enumerateInputs (DawdContext& ctx);

    // Inputs as rows of the routing matrix ("in:<name>"): an input device
    // feeds tracks only (the engine targets an input at a track) — adds
    // routing.inputs [{id, name, type, targets}], the cells per column
    // (inputMatrix, rows like matrix) or, with compact + reasons, the
    // reasons per row (inputReasons, like reasons). connect/
    // disconnect {from: "in:<name>", to: track} run as assignInput/clearInput.
    void addInputRouting (DawdContext& ctx, juce::var& routing, bool compact, bool reasons, const MatrixCells& = MatrixCells());
    extern const char* const inputTargetReason;

    // Unique display name of an input: devices with the same name (an
    // interface with two MIDI ports of the same name) get " #2", " #3" …;
    // over JACK an audio input is named after its device
    // — output and search (assignInput, armTrack, record) go through it
    juce::String inputDisplayName (DawdContext& ctx, te::InputDevice& device);
    te::InputDevice* findInputByName (DawdContext& ctx, const juce::String& name);

    // Decode compressed formats (ogg, flac, mp3) once to media/<name>.<ext>.wav
    // (render/sampler with the original would not come back);
    // uncompressed files unchanged. Error text in err.
    juce::File playableAudioFile (DawdContext& ctx, const juce::File& file, juce::String& err);

    // The clip gets the whole file — also past the end of the section.
    // sourceStart/sourceLength (seconds in the file, length 0 = to the
    // end) cut a range of the file instead (a chop); the caller checks
    // the range against the file before any track artefact.
    juce::String insertAudioClip (DawdContext& ctx, int trackIndex, const juce::File& file, double start,
                                  double* lengthOut = nullptr, double sourceStart = 0.0, double sourceLength = 0.0);

    // Create a MidiClip on the track and fill it with a sequence — an
    // audio track becomes a MIDI track. The timestamps of the sequence are seconds relative to the clip start
    // (importMidiSequence converts them to beats via the Edit tempo);
    // length <= 0 takes the end of the sequence, notesOut reports the note count in the clip.
    juce::String insertMidiSequence (DawdContext& ctx, int trackIndex, const juce::String& name,
                                     juce::MidiMessageSequence& seq, double start, double length,
                                     double* lengthOut, int* notesOut = nullptr);

    // Merge notes with times relative to the clip start (seconds) into the clip.
    // The engine reads the timestamps as absolute Edit time — without an offset,
    // notes in sections that do not start at 0 would land before the clip.
    void mergeNotesRelative (te::MidiClip& clip, juce::MidiMessageSequence& seq);

    // Convert beats from a song time into seconds (via the engine's tempo
    // track, so also across tempo changes between sections):
    // seconds from `from` to from + beats. One beat = one beat of the
    // section tempo.
    double beatsToSeconds (te::Edit& edit, double fromSeconds, double beats);

    // Wait until no audio clip is still creating its playback file (copy
    // rendered in reverse, proxy) — the engine renders it in the
    // background and reports back via the message thread; a render before that
    // would still take the original. false after timeoutMs.
    bool waitForClipRenders (te::Edit& edit, int timeoutMs = 30000);

    // Missing media files (2026-10-26):
    // The engine knows the length of a file from its cache; if the file is
    // missing before a reader has opened it, the offline render waits for it
    // 5 s per block (WaveNode, AudioFileCache) — the render practically
    // hangs, and the message thread with it. kind: clip (audio clip of a
    // user track, track = index in userTracks), freeze (audio of a
    // frozen track, track = its group), sample (sampler module, module =
    // id, name = sample). scope: only what this render reads (tracks,
    // allowedClips, time range; not samplers — they load into memory
    // and do not hang); without scope everything.
    struct MissingFile
    {
        juce::String kind, trackName, name, module;
        int track = -1;
        juce::File file;
        juce::String problem;   // kind "ara": what is missing (the plugin, not the file)
    };

    bool isClipFileMissing (const te::AudioClipBase&);
    juce::Array<MissingFile> missingMedia (te::Edit&, const te::Renderer::Parameters* scope = nullptr);
    juce::var missingMediaList (const juce::Array<MissingFile>&);   // state.missingFiles
    juce::String missingMediaError (const juce::Array<MissingFile>&);   // error text for render/analysis
    double secondsToBeats (te::Edit& edit, double fromSeconds, double seconds);

    // Notes from the command into a sequence (times in seconds relative to the
    // clip start): per note {pitch, start, length} in seconds or {pitch,
    // beat, beats} (also startBeat/lengthBeats) in beats from the clip start,
    // velocity 1..127 (default 100); mixed in one list is rejected,
    // unknown fields too. notesEnd = end of the last note, inBeats =
    // the notes came in beats. bend/pressure/slide (MPE, see below) are
    // checked and go to `expression`. Error text ("invalid note 3: …") or "".
    // MPE: per-note expression (bend in semitones -48..48, pressure and
    // slide 0..1), points {beat, value} with beat counted from the note
    // start. One entry per note of the command that carries it.
    using ExpressionDims = std::map<juce::String, std::vector<std::pair<double, float>>>;   // "bend", "pressure", "slide"

    struct NoteExpression
    {
        int pitch = 0;
        double start = 0.0;   // seconds from the clip start, like the parsed note
        ExpressionDims dims;
    };

    // Optional fields bend/pressure/slide of a note or an editNotes edit:
    // checked (beat 0..noteBeats, value range, point fields), into `dims`.
    // Error text ("bend point 2: …") or "".
    juce::String parseExpressionFields (const juce::var& note, double noteBeats, ExpressionDims& dims);

    // Replace the given dimensions of a note ([] clears one)
    void setNoteExpression (te::MidiNote& note, const ExpressionDims& dims);

    // Expression of a note as {bend?, pressure?, slide?} for clipNotes
    // (empty object without expression)
    juce::var noteExpressionVar (const te::MidiNote& note);

    // Hang the parsed expression on the notes of the clip (same pitch and
    // start) and update the MPE playback of the clip
    void attachNoteExpression (te::MidiClip& clip, const std::vector<NoteExpression>& expr);

    // A clip plays as MPE (one MIDI channel per note) exactly when one of
    // its notes carries expression
    void updateMpeMode (te::MidiClip& clip);

    // Expression per note of an MPE stream (lower zone, 15 member channels, times
    // in song seconds; start = song seconds too). `rest` gets everything else.
    std::vector<NoteExpression> readMpeNotes (te::Edit& edit, const juce::MidiMessageSequence& stream,
                                              juce::MidiMessageSequence& rest);

    juce::String parseNotes (te::Edit& edit, const juce::var& notes, double clipStart,
                             juce::MidiMessageSequence& seq, double& notesEnd, bool* inBeats = nullptr,
                             std::vector<NoteExpression>* expression = nullptr);

    // Controller events of a MIDI clip for the API (clipNotes): per event
    // {controller, beat (from the clip start), start (s), value}, only what lies
    // in the clip, sorted by beat. controller = CC number 0..127 or
    // "pitchBend" (value -8192..8191, 0 = center); CC values 0..127. From
    // MIDI files also "program", "channelPressure", "aftertouch" come in.
    juce::Array<juce::var> clipControllers (te::Edit& edit, te::MidiClip& clip);

    // Read a MIDI file for insertMidiSequence, without changing the edit — the
    // notes of all tracks of the file land in one sequence; the timestamps
    // (after converting to seconds) are relative to the clip start `start`.
    // A file track with an MPE lower zone (as exportMidi writes it) gives the
    // expression per note to `expression`, for attachNoteExpression on the new clip.
    juce::String readMidiFile (te::Edit& edit, const juce::File& file, double start, juce::MidiMessageSequence& seq,
                               double& length, std::vector<NoteExpression>& expression);

    // Find a clip on a track by its name — the addressing from
    // state.trackList (the linear view shows it). Every insert/
    // take lives in its own lane, the name is unique per track.
    te::Clip* findClipByName (te::AudioTrack& track, const juce::String& name);

    // Free clip name on the track: base, otherwise "base 2", "base 3" … (an
    // appended " <n>" on base is cut off first — copies of
    // "Notes 2" are named "Notes 3", not "Notes 2 2")
    juce::String uniqueClipName (te::AudioTrack& track, const juce::String& base);

    // Section = MarkerClip on the Edit's MarkerTrack (name + time range).
    te::MarkerClip* findSection (te::Edit& edit, const juce::String& name);

    // Sections sorted by start — the order in the song.
    std::vector<te::MarkerClip*> sortedSections (te::Edit& edit);

    // Create a section as a MarkerClip — the color lands in the Edit (other branches
    // inherit it). Returns the clip, nullptr if the insert fails.
    te::MarkerClip* insertSection (te::Edit& edit, const juce::String& name, double start, double end,
                                   juce::Colour colour);

    // Default length of a new section in seconds — later configurable per
    // user, fixed for now.
    constexpr double defaultSectionLength = 30.0;

    // "Section N" — next free number over the existing names.
    juce::String nextSectionName (te::Edit& edit);

    // First palette color that no existing section has — every
    // section has its own.
    juce::Colour nextSectionColour (te::Edit& edit);

    // Tempo and time signature per section: stored at the marker (dawdBpm, dawdTimeSig
    // "3/4"). Without its own value the previous one applies, the first section without
    // a value is 120 BPM, 4/4. applySectionTempos rebuilds the engine's tempo track
    // from this (change as a jump at the section start, bar rounded to the next
    // beat). Sections keep their length in seconds, audio stays
    // in place; MIDI notes lie in beats and follow the tempo.
    struct SectionTempo
    {
        double bpm = 120.0;
        int num = 4, den = 4;
        bool bpmSet = false, sigSet = false;
        bool ramp = false;        // own value (dawdRamp), not inherited
        double bpmEnd = 120.0;    // tempo at the end: with a ramp that of the next section, otherwise bpm

        bool ramps() const { return ramp && bpmEnd != bpm; }
        double barSeconds() const { return num * (4.0 / den) * 60.0 / bpm; }
        double beatsPerBar() const { return num * (4.0 / den); }
        juce::String timeSig() const { return juce::String (num) + "/" + juce::String (den); }
    };

    // Effective values, parallel to sortedSections
    std::vector<SectionTempo> sectionTempos (te::Edit& edit);

    // Tempo of the section that ends at t (for a new section there)
    SectionTempo tempoBefore (te::Edit& edit, double t);

    // bpm (0 = inherit), timeSig ("" = inherit); void = unchanged. Error text
    // or "" (API contract), on error everything stays unchanged.
    juce::String setSectionTempo (te::MarkerClip& section, const juce::var& bpm, const juce::var& timeSig);
    juce::String validateSectionTempo (const juce::var& bpm, const juce::var& timeSig);

    void applySectionTempos (te::Edit& edit);

    // Quarter notes on the beat of the sections: the engine counts on through
    // a section that ends inside a bar (as after a ramp), but the next one
    // begins a new bar. place = quarters of the engine (getPPQTime) + offset of
    // the last entry that starts at or before the time. Equal as long as all
    // sections are whole bars. After applySectionTempos
    struct SongStretch { double start = 0.0, offset = 0.0; };   // seconds, quarters
    std::vector<SongStretch> songStretches (te::Edit& edit);

    // Offset in beats (2026-10-26):
    // clips that follow the tempo (followTempo, warped) play their
    // material in beats, but the engine keeps the offset in seconds
    // (getOffsetInBeats = offset * beats/s at the clip start). If the
    // tempo at the clip changes, the material would shift by offset * (1 - old/new) beats.
    // So section ops remember the offset in beats before the change
    // (followTempoOffsets) and restore it after applySectionTempos
    // (keepOffsetBeats) — only on clips whose offset in seconds the op did not
    // change itself (cut off at a boundary); split parts
    // with a new ID stay as the op placed them.
    struct OffsetBeats { te::EditItemID id; double seconds = 0.0, beats = 0.0; };
    std::vector<OffsetBeats> followTempoOffsets (te::Edit& edit);
    void keepOffsetBeats (te::Edit& edit, const std::vector<OffsetBeats>& before);

    // No section op cuts off MIDI notes through a slower tempo (2026-12-30):
    // sections and clips lie in seconds, notes in beats — at a slower tempo
    // (own, inherited, ramp) fewer beats fit into a section, and the notes at
    // the end of its clips would fall silent. A section op takes the beats of
    // all sections before the change (sectionBeats; a copied section gets the
    // entry of its source) and ends with settleTempos instead of
    // applySectionTempos: where a note would be cut off, the section gets
    // longer until it has its old beats again, its MIDI clips and the audio
    // clips that follow the tempo stay on their beats, the rest keeps its
    // seconds and later material moves right (insertTime). Returns the names
    // of these sections. A section is one slice of its old self; after a moved
    // border (moveSectionBorder) one of the two has a second slice, the part
    // it took from its neighbour with the tempo that part had.
    struct SectionSlice { SectionTempo tempo; double beats = 0.0, from = 0.0, to = 0.0; };   // of a whole section: its tempo and beats (of the engine, denominator values); which seconds of it
    struct SectionBeats { te::EditItemID id; std::vector<SectionSlice> slices; };
    // midiOffsets: how many beats a trimmed MIDI clip hides at its start (the
    // engine keeps seconds; they may reach into a section with another tempo)
    struct SongBeats { std::vector<SectionBeats> sections; std::vector<OffsetBeats> midiOffsets; };
    SongBeats sectionBeats (te::Edit& edit);

    // Border between a section and the one before it, to t (inside the two);
    // only the sections change, the clips stay. Then settleTempos
    void moveSectionBorder (te::MarkerClip& previous, te::MarkerClip& section, double t, SongBeats& beats);
    // fixedLength: a section that keeps its length even if notes no longer fit
    juce::StringArray settleTempos (te::Edit& edit, const SongBeats& before, const te::MarkerClip* fixedLength = nullptr);

    // Section shorter, new end at `end`: the time behind it goes (removeTime).
    // Over less time a falling ramp falls faster: if that would cut off a note,
    // the clips of the section stay on their beats, what lies behind the beats
    // that are left is cut off.
    void shortenSection (te::Edit& edit, te::MarkerClip& section, double end);

    // Tempo ramp (2026-10-25, default): ramp on a section = its tempo glides linearly
    // (in beats) from its own bpm to the bpm of the next section, which it
    // reaches at that section's start (accelerando/ritardando). The section keeps its
    // seconds as with every tempo change; the engine's tempo track gets
    // a point with curve 0 (linear) instead of 1 (jump) at the section start.
    // Without a following section with a different tempo it has no effect.
    juce::String setSectionRamp (te::MarkerClip& section, const juce::var& ramp);   // void = unchanged; error text or ""

    // Length of a section in bars: with a ramp via the tempo track, otherwise
    // seconds / bar length. And the other way round: seconds for `bars` bars.
    double sectionBars (te::Edit& edit, te::MarkerClip& section, const SectionTempo& tempo);
    double secondsForBars (const SectionTempo& tempo, double bars);

    // Markers (2026-10-25): named points in time next to the sections, in the Edit
    // under DAWDMARKERS/MARKER {name, time} — so per node, undo via the
    // snapshots. The time helpers below take them along (default,
    // switch
    // markersFollowTime in EngineHelpers.cpp): inserting shifts them,
    // removing deletes those in the range and shifts the rest, reordering moves
    // them with their piece; copying (duplicateTime) copies them with a
    // unique suffix (2026-10-25).
    struct Marker { juce::String name; double time; };
    std::vector<Marker> sortedMarkers (te::Edit&);
    juce::ValueTree findMarker (te::Edit&, const juce::String& name);   // invalid = none
    void addMarker (te::Edit&, const juce::String& name, double time);
    void setMarker (juce::ValueTree& marker, const juce::String& name, double time);
    void removeMarker (te::Edit&, const juce::String& name);
    juce::String nextMarkerName (te::Edit&);   // "Marker N"

    // For the API: {name, time, section, bar, beat} — bar and beat
    // 1-based from the song start via the tempo track (sections)
    juce::var describeMarker (te::Edit&, const Marker&);

    // Song version: a random text on the edit that every change of the song
    // replaces (executeOp). It lives in the node file, so it survives a restart,
    // a branch copies it, and checkout and undo bring back the one of that state.
    juce::String songVersionOf (te::Edit&);   // "" = no change since older versions of unidaw
    void renewSongVersion (te::Edit&);

    // Song marks (2026-12-11, producer agent concept 4.3): a time range of the
    // own song with optional tracks (group names) and a note, kind "note" or
    // "redo"; in the Edit under DAWDSONGMARKS {next}/SONGMARK — so per node,
    // undo via the snapshots. Ids "sm<N>" count up per edit. The time
    // helpers below take them along like markers: inserting shifts them (a
    // mark over the spot grows), removing time shortens them (inside = gone),
    // reordering moves them with the piece of their start, copying copies the
    // marks that lie wholly inside the copied range.
    struct SongMark
    {
        juce::String id;
        double start = 0.0, end = 0.0;
        juce::StringArray tracks;
        juce::String note, kind { "note" }, created;
    };
    std::vector<SongMark> sortedSongMarks (te::Edit&);
    juce::ValueTree findSongMark (te::Edit&, const juce::String& id);   // invalid = none
    SongMark songMarkOf (const juce::ValueTree&);
    void setSongMark (juce::ValueTree&, const SongMark&);              // all fields but id
    juce::String addSongMark (te::Edit&, const SongMark&);             // the new id
    void removeSongMark (te::Edit&, const juce::String& id);
    void renameSongMarkTrack (te::Edit&, const juce::String& from, const juce::String& to);
    void removeSongMarkTrack (te::Edit&, const juce::String& name);   // deleteTrack

    // For the API: {id, start, end, length, tracks, note, kind, created,
    // sections (the sections it touches), bar/beat of its start, endBar/endBeat}
    juce::var describeSongMark (te::Edit&, const SongMark&);

    // Subsections (2026-12-20): named time ranges inside a section, nested up
    // to maxSubsectionLevel deep; in the Edit under DAWDSUBSECTIONS/SUBSECTION
    // {name, start, end} — so per node, undo via the snapshots. The level
    // follows from the containment (a subsection inside another one is one
    // level deeper; equal ranges: the older one is the outer one), so the time
    // helpers below move them like song marks without any parent to keep up.
    // The name is the address, unique among sections and subsections.
    constexpr int maxSubsectionLevel = 3;

    struct Subsection
    {
        juce::String name;
        double start = 0.0, end = 0.0;
        int level = 1;            // 1 = directly in the section
        juce::String parent;      // the subsection it lies in ("" = the section)
        juce::String section;     // the section it lies in
    };
    std::vector<Subsection> sortedSubsections (te::Edit&);   // by start, outer first; level/parent/section filled
    juce::ValueTree findSubsection (te::Edit&, const juce::String& name);   // invalid = none
    void addSubsection (te::Edit&, const juce::String& name, double start, double end);
    void setSubsection (juce::ValueTree&, const juce::String& name, double start, double end);
    void removeSubsection (te::Edit&, const juce::String& name);

    // For the API: {name, start, end, length, level, parent, section, bar,
    // beat, endBar, endBeat}
    juce::var describeSubsection (te::Edit&, const Subsection&);

    // Range of a section or, if there is none of that name, a subsection —
    // for the ops that take a range by name (loop, render/analysis, song
    // marks). false = no such name.
    bool namedRange (te::Edit&, const juce::String& name, double& start, double& end);

    // Time ranges (sections are time ranges, the material is free —
    // 2026-10-24). All section ops cut, move and copy time
    // via these helpers: clips of the user tracks are split or cut off
    // at the boundaries (MIDI notes and audio stay at their
    // song time, only the audio offset grows), automation is treated like clips
    // (at boundaries a point holds the value).

    // Split a clip at song time `at`: the left part keeps the name, the right part
    // gets a free one ("Notes 2") and is no longer a pattern copy;
    // MIDI notes that one half only hides are dropped. nullptr if `at`
    // is not inside the clip.
    te::Clip* splitClipAt (te::Clip& clip, double at);

    // Split all clips that reach over t at t
    void splitClipsAt (te::Edit& edit, double t);

    // Insert time at t: clips over t are split, from t on
    // sections, clips and automation move right by length; in the gap
    // the automation holds the value at t.
    void insertTime (te::Edit& edit, double t, double length);

    // Remove time [start, end): clips inside are dropped, clips over the
    // boundaries are cut off there, automation inside is dropped (at the
    // seam it jumps to the value at end); from end on everything moves left.
    // The caller removes or shortens sections in the range itself. Returns
    // the number of removed clips, cutOut the number of cut-off ones.
    int removeTime (te::Edit& edit, double start, double end, int* cutOut = nullptr);

    // Insert time [start, end) as a copy at `at` (at is not in the
    // range): insert time like insertTime, then copy the range's clip parts
    // on their tracks and its automation into it; the
    // markers inside come along, with a unique suffix ("Drop 2",
    // 2026-10-25; their names in markersOut). Returns the number of copied
    // clips.
    int duplicateTime (te::Edit& edit, double start, double end, double at,
                       juce::StringArray* markersOut = nullptr);

    // Reorder ranges (moveSection): each piece [from, to) moves by
    // delta; clips over boundaries with different delta are split,
    // the automation moves piece by piece. The pieces must cover the time
    // without gaps or overlaps (the last one up to infinity).
    struct TimeShift { double from, to, delta; };
    void reorderTime (te::Edit& edit, const std::vector<TimeShift>& shifts);

    // Comping (2026-10-24): the comp of a group is its own lane
    // ("<Gruppe>.comp", mark dawdComp) made of copies of the take clips — per part
    // the source lane (dawdCompFrom = ItemID). It is a lane like any
    // other: laneActive selects it or a whole take, section ops,
    // undo, freeze and render treat its clips like all clips.
    bool isCompLane (const te::AudioTrack&);
    te::AudioTrack* compLaneOf (te::Edit&, const te::AudioTrack& group);

    // Source lane of a comp part, otherwise nullptr
    te::AudioTrack* compSourceOf (te::Edit&, const te::Clip&);

    // In the group's comp the lane `take` plays in [start, end). If the
    // comp is missing, it is created as a copy of the lane that plays now. The transitions
    // fade over `fade` seconds (centered on the boundary; audio — MIDI
    // cuts hard, fade 0). Returns the comp lane (not activated).
    te::AudioTrack* compRange (te::Edit&, te::AudioTrack& take, double start, double end, double fade);

    // Ranges of the comp by song time: [{lane (index, -1 = gone), name,
    // start, end}] — fades count from their middle, the same lane in one
    // piece is one range
    juce::Array<juce::var> compRanges (te::Edit&, te::AudioTrack& comp);

    // Material (clips, recordings, automation) may run over section boundaries
    // (2026-10-24). If a clip reaches past the last section,
    // autoSection appends a new one — up to the end of the material in whole bars
    // (rounded up), name "Section N", tempo/time signature inherited — so the song
    // keeps lying in sections without a gap. Result {name, start, end, bars}
    // for the response, void = none needed.
    juce::var autoSection (te::Edit& edit);

    // Reverse of the auto-section (field test 2: a whole stem for chops
    // created "Section 1" up to 220 s every time, the agent deleted it by
    // hand): if no material reaches into the last section any more and it is an
    // unchanged auto-section from `names`, it is dropped; if some still reaches
    // into it, it shrinks to the end of the material in whole bars. Result
    // {name, removed: true} | {name, end, bars} | void.
    juce::var retractAutoSection (te::Edit& edit, const juce::StringArray& names);

    // Mark of the auto-section (on the marker clip); updateSection removes it
    extern const juce::Identifier autoSectionProp;

    // Does the instrument play monophonically? Parameter "… Play Mode"/"Voice Mode"
    // with Mono/Legato (Surge XT, Diva, Helm …): "A Play Mode: Mono" or "".
    // Field test 1c: chords ran into a mono lead, of each chord
    // one note sounded, which one depended on the notes before.
    juce::String monoModeOf (te::Plugin&);

    // Do two notes of the sequence sound at the same time (> 30 ms overlap)?
    bool hasChords (const juce::MidiMessageSequence&);

    // Run pending asynchronous plugin updates now (otherwise the sampler builds
    // its sounds only in the next message loop round — a
    // render directly after treeCheckout in the same batch had no samples)
    void settlePlugins (te::Edit&);

    // Bring every plugin to silence before an offline render: reset(), and for
    // external plugins all notes off plus silent blocks until the output is
    // quiet for 100 ms (at most 10 s) — their reset() does not stop voices or
    // tails (Surge XT). Only while no graph holds the plugins
    void silencePlugins (te::Edit&);

    // Sampler sounds from a bundled kit whose path to the binary
    // is no longer right (worktree gone, other build, AppImage under a new
    // /tmp/.mount_…): redirect to the kit of the running binary — path
    // ".../kits/<kit>/<datei>", if it exists under kitsDirectory(). When
    // loading an Edit, without undo. Returns the number of redirected sounds.
    int relinkKitSamples (te::Edit&);

    // VST3 (in process and in the sandbox): sync the controller with the current
    // state of the component, then read names and values again —
    // also the engine's parameters, right away (not only in the next
    // message loop round). Surge XT takes over a state (loadPreset,
    // new instance) only in the next block and never reports the new values:
    // listParameters showed those of the previous preset, a setParameter to
    // the old value never arrived (render random instead of with retrigger). It
    // reports the new names from its own thread, they only arrived after
    // the running op (under load even later). Only call after
    // the plugin got a block and no values from dawd are pending.
    // false = not a VST3 or not possible.
    bool syncPluginParameters (te::Plugin&);

    // 32 silent blocks without a graph (like settleParameterNames), then
    // syncPluginParameters
    void settlePluginNow (te::Plugin&);

    // Parameter names of dynamic plugins: after loading a state and as a new
    // instance Surge XT reports raw names ("FX A1 Param 3", "M5: -",
    // Surge XT Effects "FX Parameter 0"), the real ones only after some
    // audio blocks. dawd builds the graph only on playback — after
    // treeOpen, checkout, undo, auto-node the raw names stayed until the
    // first render (field test 1n P3, 1m P4). New instances (and the module
    // touched after loadPreset/setPluginFile) without a graph therefore get 32
    // silent blocks, then syncPluginParameters fetches names and values in
    // the same op. Not covered: Surge XT Effects after an FX type change
    // via setParameter — silent blocks do not help there, only a render.
    void settleParameterNames (te::Edit&, te::Plugin* touched = nullptr);

    // At the start of the next op: sync the plugins just settled once more
    // (if a graph ran, the blocks only came after that) and remember their
    // real names (rememberParameterNames) — an auto-node in
    // this op reloads them, with raw names
    void rememberSettledNames();

    // Edit state without listening aids (solo/mute, decision 2026-10-20): no
    // solo, mute per track (ItemID) as saved. For copies of a state
    // (undo) and the node file (saveCurrentEdit).
    void applySavedListening (juce::ValueTree& editState, const std::map<juce::String, bool>& savedMute);
    bool anyTrackSolo (te::Edit&);

    // Crossfades (setClip crossfade = autoCrossfade of the engine): the engine
    // keeps the fade lengths of the overlaps only in memory and
    // recomputes them via the message loop — after loading they were missing
    // (fade 0), after moving they only came one round later.
    // Marks every clip with a crossfade for recomputing; the next
    // query (render, state) computes synchronously. executeOp calls it after every
    // mutation, loadNodeEdit after loading.
    // Default (decision 2026-10-25-crossfade-standard): crossfade on, also
    // for clips from existing projects — "never set" = a clip without the
    // property autoCrossfade in the Edit is turned on; one explicitly
    // turned off (setClip crossfade false, autoCrossfade="0") stays
    // off. dawd controls the fade curve as long as fadeCurve was never set
    // (flag dawdAutoCurve): convex on the side that crossfades, otherwise
    // linear.
    void refreshAutoCrossfades (te::Edit&);

    // Master volume 0 dB (decision docs/decisions/2026-10-26-master-0db.md):
    // the engine creates Edits with -3 dB (Edit::Options::defaultMasterVolumedB),
    // the render leaves out the master — playback was 3 dB quieter than
    // the file. Only replaces the engine default (-3 dB), once per Edit
    // (flag dawdMasterUnity on the master volume state); another value
    // stays. Runs in ensureRouting, so for every new and loaded Edit.
    void unityMasterVolume (te::Edit&);

    // dawd controls the clip's fade curve (fadeCurve never set or "auto")
    bool isFadeCurveAuto (const te::AudioClipBase&);
    void setFadeCurveAuto (te::AudioClipBase&, bool);

    // Name of the fade curve as in setClip fadeCurve (linear, convex, concave, sCurve)
    juce::String fadeCurveName (te::AudioFadeCurve::Type);

    // Warp markers and loop on audio clips (warpClip, loopClip). A
    // warped clip plays the original file and follows the tempo
    // (autoTempo): beats of the material at the tempo of the LoopInfo ->
    // warp seconds -> via the markers seconds of the original file. The
    // engine computes this in real time during playback (getWarpPointsForClip,
    // patch tracktion-warp-realtime). Child DAWDWARP on the clip: source
    // (original file), length (its length in s), realtime (true since
    // 2026-10-31), per user marker MARKER {source, warp}; plus anchors
    // at the file start (0 -> 0) and end (length -> length).
    extern const juce::Identifier warpTreeId;
    bool isWarped (const te::AudioClipBase&);
    juce::File unwarpedFile (const te::AudioClipBase&);   // original file (without warp: the clip's)

    // Points {source, warp} for the engine's real-time warp; empty without
    // warp. Runs while building the playback graph
    std::vector<std::pair<te::TimePosition, te::TimePosition>> realtimeWarpPoints (const te::AudioClipBase&);

    // Projects before 2026-10-31: a warped clip played a rendered
    // media/<name>-warp<N>.wav — on load back to the original file
    // (real-time warp). treeCompact cleans up the old file
    void playWarpSources (te::Edit&);

    // Reversed clips that play without a proxy (warped, transposed: real-time
    // stretching) start rendering their reversed copy only from the proxy
    // timer, which they never run — after loading an edit (undo, treeOpen)
    // the copy would never come and a render would wait for it block by
    // block. On load: start it
    void renderReversedCopies (te::Edit&);

    // Second of the original file for a warp second and back (linear
    // between the markers, tempo 1 outside); without warp the same
    double warpToSource (const te::AudioClipBase&, double warpSeconds);
    double sourceToWarp (const te::AudioClipBase&, double sourceSeconds);

    // Second of the original file at a position in the clip (seconds from
    // the clip start): offset, tempo (speed or followTempo), loop, warp markers
    double clipSourceTime (te::AudioClipBase&, double clipSeconds);

    // Fingerprint of what clipPeaks and clipSpectrogram show of a clip (notes,
    // file, which second of it plays where, length): the same while that stays
    // the same, also after a move, a new name, undo or a reload. The Flow UI
    // keeps the content of a clip under it (state, field content)
    juce::String clipContentId (te::Clip&);

    // User markers of a warped clip: [{source, beat, time}] — beat
    // and time from the clip start; empty without warp
    juce::Array<juce::var> warpMarkersOf (te::AudioClipBase&);

    // Loop of an audio clip for state/loopClip: {start, length, offset}
    // in seconds of the file, for clips that follow the tempo also
    // startBeat/lengthBeats/offsetBeats (beats of the material) and restarts
    // (seconds from the clip start at which the loop starts again; at most
    // 64); void without loop
    juce::var clipLoopOf (te::AudioClipBase&);

    // Track names (renameTrack): a group track carries the name, its lanes
    // are named "<Name>.<n>". A name works as an address instead of the index.
    int trackIndexFor (te::Edit&, const juce::String& nameOrIndex);   // -1 = none
    juce::String checkTrackName (te::Edit&, int index, const juce::String& name);   // error text or ""
    void renameTrack (te::Edit&, int index, const juce::String& name);
}
