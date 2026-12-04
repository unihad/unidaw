#pragma once

#include "SoundIndex.h"

#include <juce_core/juce_core.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

// Sample libraries for the search (findSamples) — the counterpart to the
// browser of a DAW. Roots: the bundled kits (always) and folders that
// the user registers (<config>/libraries.json). Per root an index of the
// audio files (relative paths), built in the background and cached as a text file
// in <config>/index/ — so a large library on a
// slow disk is only walked once.
namespace dawd
{
    // Bundled kits: dawd/kits/<name>/kit.json (GM mapping, one-shots)
    // — created by dawd/kits/make_basic_kit.py
    juce::File kitsDirectory();

    class SampleLibrary
    {
    public:
        SampleLibrary (const juce::File& configDir, const juce::File& kitsDir);
        ~SampleLibrary();

        struct Info
        {
            juce::File root;
            int files = 0;
            bool indexing = false, builtin = false;
        };

        std::vector<Info> libraries() const;

        // Error text or ""; addRoot starts indexing in the background
        juce::String addRoot (const juce::File& dir);
        juce::String removeRoot (const juce::File& dir);
        void refresh();

        struct Hit
        {
            juce::File file, root;
            double score = 0.0;
        };

        // All words of the query must appear in the path (relative to the root);
        // matches in the file name count more. within: only under
        // this folder. indexing: true while a root is still running.
        std::vector<Hit> find (const juce::String& query, const juce::File& within, int limit, bool& indexing, int& total) const;

        static bool isAudioFile (const juce::File& f);

        // All indexed files (under within, else all) — feed for
        // the sound analysis; without the files in blocked folders
        std::vector<SoundIndex::Item> items (const juce::File& within) const;

        // Sound index (CLAP vectors, features) for the same roots
        SoundIndex& sounds() { return *soundIndex; }

        // Folders without sound analysis (licence forbids data mining / AI
        // use),
        // stored in libraries.json. blockAnalysis stops a running
        // analysis and deletes the sound data below (removed: count).
        // Error text or "".
        juce::String blockAnalysis (const juce::File& dir, int& removed);
        juce::String allowAnalysis (const juce::File& dir);
        std::vector<juce::File> blockedForAnalysis() const;
        // The blocked folder that f is under; else juce::File()
        juce::File analysisBlockedBy (const juce::File& f) const;

    private:
        struct Index
        {
            juce::File root;
            bool builtin = false;
            std::vector<juce::String> paths;   // relative, '/' as separator
            std::atomic<bool> indexing { false };
        };

        void startIndexing (std::shared_ptr<Index> index);
        juce::File cacheFileFor (const juce::File& root) const;
        void saveRoots() const;

        juce::File configDir;
        mutable std::mutex lock;
        std::vector<std::shared_ptr<Index>> indexes;
        std::vector<juce::File> noAnalysis;   // under lock
        std::shared_ptr<std::atomic<bool>> cancelled = std::make_shared<std::atomic<bool>> (false);
        juce::ThreadPool pool { 2 };
        std::unique_ptr<SoundIndex> soundIndex;   // created last, ended first
    };
}
