#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>

// Test plugin for the ARA 2 host of unidaw: an audio editor whose only edit is
// the level of a clip. The parameter "Gain" stands for its editor: turning it
// changes the audio modifications of this instance, i.e. of one clip. The level
// lives in the ARA document (archive), not in the state of the plugin.
//
// A real editor shows only the clip the host names as selected. This one has
// nothing to show, so it writes every selection it gets as a line to the file
// in UNIDAW_TESTARA_SELECTION: {"own": [...], "selected": [...]}, the start
// times in the song of the regions of its own clip and of the selected ones.

struct TestModification final : public juce::ARAAudioModification
{
    TestModification (juce::ARAAudioSource* source, ARA::ARAAudioModificationHostRef hostRef,
                      const juce::ARAAudioModification* clone)
        : ARAAudioModification (source, hostRef, clone)
    {
        if (clone != nullptr)
            gain = static_cast<const TestModification*> (clone)->gain.load();
    }

    std::atomic<float> gain { 1.0f };
};

struct TestRenderer final : public juce::ARAPlaybackRenderer
{
    using ARAPlaybackRenderer::ARAPlaybackRenderer;
    using ARAPlaybackRenderer::processBlock;

    void prepareToPlay (double rate, int maxBlock, int channels, juce::AudioProcessor::ProcessingPrecision,
                        AlwaysNonRealtime) override
    {
        sampleRate = rate;
        temp.setSize (channels, maxBlock * 8 + 8);
        readers.clear();

        for (auto* region : getPlaybackRegions())
        {
            auto* source = region->getAudioModification()->getAudioSource();

            if (readers.count (source) == 0)
                readers[source] = std::make_unique<juce::ARAAudioSourceReader> (source);
        }
    }

    void releaseResources() override   { readers.clear(); }

    // A test plugin: reads the source right here instead of ahead of time
    bool processBlock (juce::AudioBuffer<float>& buffer, juce::AudioProcessor::Realtime,
                       const juce::AudioPlayHead::PositionInfo& pos) noexcept override
    {
        buffer.clear();

        if (! pos.getIsPlaying())
            return true;

        const auto blockStart = pos.getTimeInSamples().orFallback (0);

        for (auto* region : getPlaybackRegions())
        {
            auto* mod = region->getAudioModification<TestModification>();
            auto* source = mod->getAudioSource();
            auto it = readers.find (source);

            if (it == readers.end())
                continue;

            const double ratio = source->getSampleRate() / sampleRate;
            const auto range = region->getSampleRange (sampleRate, juce::ARAPlaybackRegion::IncludeHeadAndTail::no)
                                   .getIntersectionWith ({ blockStart, blockStart + buffer.getNumSamples() });

            if (range.isEmpty())
                continue;

            // Source position of the first sample, then linear interpolation
            const double first = (region->getStartInAudioModificationTime()
                                  + (double) range.getStart() / sampleRate - region->getStartInPlaybackTime()) * source->getSampleRate();
            const auto readStart = (juce::int64) std::floor (first + 1.0e-6);
            const int numRead = juce::jmin (temp.getNumSamples(), (int) std::ceil ((double) range.getLength() * ratio) + 2);
            temp.clear();

            if (! it->second->read (&temp, 0, numRead, readStart, true, true))
                continue;

            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            {
                auto* in = temp.getReadPointer (juce::jmin (ch, temp.getNumChannels() - 1));
                auto* out = buffer.getWritePointer (ch, (int) (range.getStart() - blockStart));

                for (int i = 0; i < (int) range.getLength(); ++i)
                {
                    const double at = juce::jmax (0.0, first - (double) readStart + i * ratio);
                    const int k = juce::jmin ((int) at, numRead - 2);
                    out[i] += mod->gain * (float) (in[k] + (at - k) * (in[k + 1] - in[k]));
                }
            }
        }

        return true;
    }

    double sampleRate = 44100.0;
    juce::AudioBuffer<float> temp;
    std::map<juce::ARAAudioSource*, std::unique_ptr<juce::ARAAudioSourceReader>> readers;
};

struct TestDocument final : public juce::ARADocumentControllerSpecialisation
{
    using ARADocumentControllerSpecialisation::ARADocumentControllerSpecialisation;

    juce::ARAAudioModification* doCreateAudioModification (juce::ARAAudioSource* source, ARA::ARAAudioModificationHostRef ref,
                                                           const juce::ARAAudioModification* clone) noexcept override
    {
        return new TestModification (source, ref, clone);
    }

    juce::ARAPlaybackRenderer* doCreatePlaybackRenderer() noexcept override
    {
        return new TestRenderer (getDocumentController());
    }

    bool doRestoreObjectsFromStream (juce::ARAInputStream& in, const juce::ARARestoreObjectsFilter* filter) noexcept override
    {
        for (auto n = in.readInt64(); --n >= 0;)
        {
            const auto id = in.readString();
            const auto gain = in.readFloat();

            if (auto* mod = filter->getAudioModificationToRestoreStateWithID<TestModification> (id.getCharPointer()))
                mod->gain = gain;
        }

        return ! in.failed();
    }

    bool doStoreObjectsToStream (juce::ARAOutputStream& out, const juce::ARAStoreObjectsFilter* filter) noexcept override
    {
        const auto& mods = filter->getAudioModificationsToStore<TestModification>();
        bool ok = out.writeInt64 ((juce::int64) mods.size());

        for (auto* mod : mods)
            ok = ok && out.writeString (mod->getPersistentID()) && out.writeFloat (mod->gain);

        return ok;
    }
};

class TestAraProcessor final : public juce::AudioProcessor,
                               public juce::AudioProcessorARAExtension,
                               private juce::AudioProcessorParameter::Listener,
                               private juce::ARAEditorView::Listener
{
public:
    TestAraProcessor()
        : AudioProcessor (BusesProperties().withInput ("In", juce::AudioChannelSet::stereo(), true)
                                           .withOutput ("Out", juce::AudioChannelSet::stereo(), true))
    {
        addParameter (gain = new juce::AudioParameterFloat (juce::ParameterID { "gain", 1 }, "Gain", 0.0f, 1.0f, 1.0f));
        gain->addListener (this);
    }

    ~TestAraProcessor() override   { gain->removeListener (this); }

    // The view belongs to this instance and goes with it. It passes selections
    // on only while an editor is open, and the simulated window of the suite
    // creates none: open from the start, the host decides whom it tells
    void didBindToARA() noexcept override
    {
        AudioProcessorARAExtension::didBindToARA();

        if (auto* view = getEditorView<juce::ARAEditorView>())
        {
            view->addListener (this);
            view->setEditorOpen (true);
        }
    }

    void prepareToPlay (double rate, int block) override
    {
        prepareToPlayForARA (rate, block, getMainBusNumOutputChannels(), getProcessingPrecision());
    }

    void releaseResources() override   { releaseResourcesForARA(); }

    bool isBusesLayoutSupported (const BusesLayout& l) const override
    {
        return l.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
    }

    // Without ARA (as a normal insert) the audio passes unchanged
    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        processBlockForARA (buffer, isRealtime(), getPlayHead());
    }

    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override  { return new juce::GenericAudioProcessorEditor (*this); }
    bool hasEditor() const override                      { return true; }
    const juce::String getName() const override          { return "TestAra"; }
    bool acceptsMidi() const override                    { return false; }
    bool producesMidi() const override                   { return false; }
    double getTailLengthSeconds() const override         { return 0.0; }
    int getNumPrograms() override                        { return 1; }
    int getCurrentProgram() override                     { return 0; }
    void setCurrentProgram (int) override                {}
    const juce::String getProgramName (int) override     { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override     {}
    void setStateInformation (const void*, int) override       {}

private:
    static juce::var startsOf (const std::vector<juce::ARAPlaybackRegion*>& regions)
    {
        juce::Array<juce::var> starts;

        for (auto* region : regions)
            starts.add (region->getStartInPlaybackTime());

        return starts;
    }

    void onNewSelection (const juce::ARAViewSelection& selection) override
    {
        const auto file = juce::SystemStats::getEnvironmentVariable ("UNIDAW_TESTARA_SELECTION", {});

        if (file.isEmpty())
            return;

        auto* line = new juce::DynamicObject();
        juce::var lineVar (line);
        line->setProperty ("own", startsOf (getPlaybackRenderer()->getPlaybackRegions()));
        line->setProperty ("selected", startsOf (selection.getPlaybackRegions<juce::ARAPlaybackRegion>()));
        juce::File (file).appendText (juce::JSON::toString (lineVar, true) + "\n");
    }

    void parameterValueChanged (int, float value) override
    {
        if (auto* renderer = getPlaybackRenderer())
            for (auto* region : renderer->getPlaybackRegions())
            {
                auto* mod = region->getAudioModification<TestModification>();

                if (mod->gain.exchange (value) != value)
                    mod->notifyContentChanged (juce::ARAContentUpdateScopes::samplesAreAffected(), true);
            }
    }

    void parameterGestureChanged (int, bool) override {}

    juce::AudioParameterFloat* gain = nullptr;
};

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new TestAraProcessor();
}

const ARA::ARAFactory* JUCE_CALLTYPE createARAFactory()
{
    return juce::ARADocumentControllerSpecialisation::createARAFactory<TestDocument>();
}
