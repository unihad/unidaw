#pragma once

#include "SoundFeatures.h"

#include <juce_core/juce_core.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

// Sound index of the sample libraries: per file CLAP vectors (one per
// 10 s window, at most 6), measured features and a category (from the
// name, else via CLAP against category texts). Built in the background with
// several workers (one ONNX session each, one thread, nice 19 — the audio
// threads have priority), incremental (size + modification time) and
// resumable: every finished file is appended to <config>/index/<hash>.sound,
// an abort loses nothing. The search itself only compares
// vectors in memory (brute force, ~52,000 files in milliseconds).
namespace juce { class AudioFormatManager; }
namespace dawd::clap { class AudioEncoder; }

namespace dawd
{
    class SoundIndex
    {
    public:
        explicit SoundIndex (const juce::File& configDir);
        ~SoundIndex();

        // Categories (API names); -1 = unknown
        static const juce::StringArray& categoryNames();
        // Category from path words ("Drums/Snare/Snare Tight.wav" -> snare)
        // or from the words of a query; -1 without a match
        static int categoryFromName (const juce::String& relPath);
        static int categoryFromText (const juce::String& text);

        void load (const juce::File& root);
        void forget (const juce::File& root);
        // Delete records under dir, also from the file (folder blocked for
        // analysis); number of deleted
        int forgetUnder (const juce::File& dir);

        struct Item
        {
            juce::File root;
            juce::String rel;
        };

        // Start analysis (a running one is not started twice); "" or error
        juce::String start (std::vector<Item> items);
        void stop();

        struct Progress
        {
            bool running = false;
            int done = 0, total = 0, failed = 0, skipped = 0;
            double etaSeconds = 0.0;
            juce::String error;
        };

        Progress progress() const;
        int analyzedCount (const juce::File& root) const;

        struct Entry
        {
            sound::Features features;
            int category = -1;
            bool categoryFromName = false;
            std::vector<float> starts;   // Window start per vector, seconds
            std::vector<float> vecs;     // starts.size() * clap::dim
        };

        // Short info per file in one pass (one lock for all):
        // features, category and — with query — the highest similarity to
        // one of its windows with the window start
        struct Brief
        {
            bool analyzed = false;
            sound::Features features;
            int category = -1;
            bool categoryFromName = false;
            double score = 0.0, at = 0.0;
        };

        std::vector<Brief> brief (const std::vector<juce::File>& files, const std::vector<float>* query) const;

    private:
        struct Record
        {
            juce::int64 size = 0, mtime = 0;
            bool ok = false;
            Entry entry;
        };

        struct Root
        {
            juce::File root, file;
            int records = 0;   // in the file, also outdated ones
        };

        juce::File fileFor (const juce::File& root) const;
        void appendRecord (Root& r, const std::string& key, const juce::String& rel, const Record& rec);
        void rewrite (Root& r);
        void run (std::vector<Item> items);
        static Record analyzeFile (const juce::File& file, const juce::String& rel, juce::AudioFormatManager& formats,
                                   clap::AudioEncoder& encoder, const std::vector<std::vector<float>>& labels,
                                   juce::String& error);

        juce::File configDir;
        mutable std::mutex lock;
        std::unordered_map<std::string, Record> records;   // absolute path -> record
        std::vector<Root> roots;

        std::thread manager;
        std::atomic<bool> running { false }, cancel { false };
        std::atomic<int> done { 0 }, total { 0 }, failed { 0 }, skipped { 0 };
        std::atomic<double> startedAt { 0.0 };
        juce::String lastError;   // under lock
    };
}
