#pragma once

#include "ClatterDsp.h"
#include "Dawd.h"
#include "EngineHelpers.h"
#include "ModularDsp.h"
#include "FiligreeDsp.h"
#include "MarquetryDsp.h"
#include "PergolaDsp.h"
#include "ScreeDsp.h"
#include "SinewDsp.h"
#include "TraceryDsp.h"

// Instruments of the modular synth engine (ModularDsp.h): ModularPlugin
// plays any Rack; a new synth type is a rack and a subclass with a name
// (its destructor calls notifyListenersOfDeletion).
// Trellis (built-in instrument "Trellis") is the general one: three
// oscillators, noise, two filters, two envelopes and two LFOs. Tracery is
// the additive one (TraceryDsp.h), Filigree the one for FM and phase
// distortion (FiligreeDsp.h), Scree the granular one (ScreeDsp.h).
// Clatter (built-in instrument "Clatter", ClatterDsp.h) is a drum kit: nine
// synthesized drums on the keys of General MIDI.
// Marquetry is the wavetable one (MarquetryDsp.h).
// Sinew is the one for physical modeling (SinewDsp.h).
// Pergola is the subtractive one with every analog model (PergolaDsp.h).
//
// All knobs are parameters (not Param::hidden). Cables (op setCable) and routes (op
// setModulation, ModMatrix.h) are children of the plugin state, CABLES and
// ROUTES; without CABLES the ones of the rack count.
namespace dawd
{
    class ModularPlugin : public te::Plugin
    {
    public:
        ModularPlugin (te::PluginCreationInfo, modular::Rack);
        ~ModularPlugin() override;

        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int) override           { return 2; }
        BusLayout getBusses() const override                         { return BusLayout::singleStereoInOut(); }
        bool takesMidiInput() override                               { return true; }
        bool isSynth() override                                      { return true; }
        bool producesAudioWhenNoAudioInput() override                { return true; }
        double getTailLength() const override;

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override                                 { songPosition.reset(); }
        void reset() override;
        void midiPanic() override                                    { reset(); }
        void applyToBuffer (const te::PluginRenderContext&) override;
        void restorePluginStateFromValueTree (const juce::ValueTree&) override;

        const modular::Rack& rack() const                            { return parts; }
        std::vector<modular::Cable> cables() const;
        std::vector<modular::Route> routes() const;
        void setCables (const std::vector<modular::Cable>&);
        void setRoutes (const std::vector<modular::Route>&);
        // {outputs: [names], inputs: [names], cables: [{from, to, level (%)}]}; a
        // rack that folds adds idle: [names of the modules that are not heard]
        juce::var patchVar() const;

        // Puts another module in the place of one: its cables, the routes to its
        // knobs and the knobs both have. What the other one lacks is listed
        juce::StringArray swapModule (const std::string& oldName, const std::string& newName);
        bool isMpe() const;

        // Sections or tempo have changed (applySectionTempos)
        void sectionsMoved();

        // Its place in rack().params, -1 = not one of them
        int indexOf (const te::AutomatableParameter&) const;
        te::AutomatableParameter* parameterAt (int index) const      { return knobs[(size_t) index]->param.get(); }

    protected:
        void knobsAgain() { synth.setPatch (playing.get()); }   // audio thread: before the next sample

    private:
        struct Knob
        {
            juce::CachedValue<float> value;
            te::AutomatableParameter::Ptr param;   // null: hidden
        };

        void rebuild();   // cables and routes of the state to the audio thread
        void readKnobs();
        void handle (const juce::MidiMessage&);
        double placeInSong (te::TimePosition) const;   // quarter notes
        double nextStretch (te::TimeRange) const;      // where another stretch begins inside, in seconds; -1 = none
        double knobValue (size_t index) const;   // follows the automation

        const modular::Rack parts;
        std::vector<std::unique_ptr<Knob>> knobs;   // like rack().params
        modular::Synth synth;
        std::unique_ptr<te::tempo::Sequence::Position> songPosition;

        // sectionsMoved() fills the next ones, the audio thread swaps them in
        std::vector<SongStretch> nextStretches, stretches;
        bool freshStretches = false;

        // rebuild() fills next, the audio thread swaps it in; what it leaves
        // there is freed by the next rebuild()
        juce::SpinLock patchLock;
        std::unique_ptr<modular::Patch> next, playing;
        bool fresh = false;
    };

    class TrellisPlugin : public ModularPlugin
    {
    public:
        explicit TrellisPlugin (te::PluginCreationInfo info) : ModularPlugin (info, modular::trellisRack()) {}
        ~TrellisPlugin() override { notifyListenersOfDeletion(); }

        static const char* xmlTypeName;
        juce::String getName() const override                        { return "Trellis"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
    };

    // The sample of the user is a child of the plugin state, SAMPLE (source =
    // its file, start and length in seconds); without it only the four
    // computed materials sound.
    class ScreePlugin : public ModularPlugin
    {
    public:
        explicit ScreePlugin (te::PluginCreationInfo info) : ScreePlugin (info, std::make_shared<scree::Shelf>()) {}
        ~ScreePlugin() override { notifyListenersOfDeletion(); }

        static const char* xmlTypeName;
        juce::String getName() const override                        { return "Scree"; }
        juce::String getPluginType() override                        { return xmlTypeName; }

        void initialise (const te::PluginInitialisationInfo&) override;
        void applyToBuffer (const te::PluginRenderContext&) override;
        void restorePluginStateFromValueTree (const juce::ValueTree&) override;

        static constexpr double longestSample = 60.0;   // seconds

        // Takes the file as the sample and turns Source to it; length 0 = to
        // its end. An empty file takes the sample out and turns Source back.
        // Error text or ""
        juce::String setSample (const juce::File&, double start, double length);
        void loadSample();                      // again from the state
        juce::File sampleFile() const;          // may be missing; none: juce::File()
        bool playsSample() const;               // Source = Sample
        juce::var sampleVar() const;            // {file, name, start, seconds, missing?}, void without one

    private:
        ScreePlugin (te::PluginCreationInfo info, std::shared_ptr<scree::Shelf> s) : ModularPlugin (info, scree::screeRack (s)), shelf (std::move (s)) { loadSample(); }
        te::AutomatableParameter& sourceKnob() const;
        void takeSample();

        std::shared_ptr<scree::Shelf> shelf;

        // loadSample() fills next, the audio thread swaps it in; what it
        // leaves there is freed by the next loadSample()
        juce::SpinLock sampleLock;
        std::shared_ptr<const scree::Material> next, playing;
        bool freshSample = false;
    };

    class TraceryPlugin : public ModularPlugin
    {
    public:
        explicit TraceryPlugin (te::PluginCreationInfo info) : ModularPlugin (info, tracery::traceryRack()) {}
        ~TraceryPlugin() override { notifyListenersOfDeletion(); }

        static const char* xmlTypeName;
        juce::String getName() const override                        { return "Tracery"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
    };

    class FiligreePlugin : public ModularPlugin
    {
    public:
        explicit FiligreePlugin (te::PluginCreationInfo info) : ModularPlugin (info, filigree::filigreeRack()) {}
        ~FiligreePlugin() override { notifyListenersOfDeletion(); }

        static const char* xmlTypeName;
        juce::String getName() const override                        { return "Filigree"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
    };

    class ClatterPlugin : public ModularPlugin
    {
    public:
        explicit ClatterPlugin (te::PluginCreationInfo info) : ModularPlugin (info, modular::clatter::rack()) {}
        ~ClatterPlugin() override { notifyListenersOfDeletion(); }

        static const char* xmlTypeName;
        juce::String getName() const override                        { return "Clatter"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
    };

    class MarquetryPlugin : public ModularPlugin
    {
    public:
        explicit MarquetryPlugin (te::PluginCreationInfo info) : ModularPlugin (info, marquetry::marquetryRack()) {}
        ~MarquetryPlugin() override { notifyListenersOfDeletion(); }

        static const char* xmlTypeName;
        juce::String getName() const override                        { return "Marquetry"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
    };

    class SinewPlugin : public ModularPlugin
    {
    public:
        explicit SinewPlugin (te::PluginCreationInfo info) : ModularPlugin (info, sinew::sinewRack()) {}
        ~SinewPlugin() override { notifyListenersOfDeletion(); }

        static const char* xmlTypeName;
        juce::String getName() const override                        { return "Sinew"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
    };

    class PergolaPlugin : public ModularPlugin
    {
    public:
        explicit PergolaPlugin (te::PluginCreationInfo info) : ModularPlugin (info, pergola::pergolaRack()) {}
        ~PergolaPlugin() override { notifyListenersOfDeletion(); }

        static const char* xmlTypeName;
        juce::String getName() const override                        { return "Pergola"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
    };

    void registerModularPlugins (te::Engine&);
}
