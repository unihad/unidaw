// Test plugin of the suite (short_block_values_flow): a VST3 gain that drops
// parameter values arriving in a block shorter than 32 samples, as some plugins
// do. The editor side shows the new value all the same; sound and saved state
// keep the old one. Only the VST3 interfaces, no framework - tests/run_tests.py
// compiles it in a few seconds.
#include <pluginterfaces/base/funknown.cpp>
#include <pluginterfaces/base/coreiids.cpp>
#include <pluginterfaces/base/ibstream.h>
#include <pluginterfaces/base/ipluginbase.h>
#include <pluginterfaces/vst/ivstaudioprocessor.h>
#include <pluginterfaces/vst/ivstcomponent.h>
#include <pluginterfaces/vst/ivsteditcontroller.h>
#include <pluginterfaces/vst/ivstparameterchanges.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace Steinberg;

namespace Steinberg::Vst
{
    DEF_CLASS_IID (IComponent)
    DEF_CLASS_IID (IAudioProcessor)
    DEF_CLASS_IID (IEditController)
}

namespace
{
    constexpr int32 shortestBlock = 32;
    const FUID classId (0x756E6964, 0x61775465, 0x73745368, 0x6F727431);

    void toText (Vst::String128 out, const char* text)
    {
        int i = 0;
        for (; text[i] != 0 && i < 127; ++i)
            out[i] = (Vst::TChar) text[i];
        out[i] = 0;
    }

    // Component and controller in one object with two values: what the editor
    // side shows and what the sound uses
    class ShortBlockGain final : public Vst::IComponent, public Vst::IAudioProcessor, public Vst::IEditController
    {
    public:
        virtual ~ShortBlockGain() = default;

        tresult PLUGIN_API queryInterface (const TUID iid, void** obj) override
        {
            QUERY_INTERFACE (iid, obj, FUnknown::iid, Vst::IComponent)
            QUERY_INTERFACE (iid, obj, IPluginBase::iid, Vst::IComponent)
            QUERY_INTERFACE (iid, obj, Vst::IComponent::iid, Vst::IComponent)
            QUERY_INTERFACE (iid, obj, Vst::IAudioProcessor::iid, Vst::IAudioProcessor)
            QUERY_INTERFACE (iid, obj, Vst::IEditController::iid, Vst::IEditController)
            *obj = nullptr;
            return kNoInterface;
        }

        uint32 PLUGIN_API addRef() override     { return ++refs; }
        uint32 PLUGIN_API release() override
        {
            const auto left = --refs;
            if (left == 0)
                delete this;
            return left;
        }

        tresult PLUGIN_API initialize (FUnknown*) override      { return kResultOk; }
        tresult PLUGIN_API terminate() override                 { return kResultOk; }

        // IComponent
        tresult PLUGIN_API getControllerClassId (TUID id) override      { classId.toTUID (id); return kResultOk; }
        tresult PLUGIN_API setIoMode (Vst::IoMode) override             { return kNotImplemented; }
        int32 PLUGIN_API getBusCount (Vst::MediaType type, Vst::BusDirection) override   { return type == Vst::kAudio ? 1 : 0; }
        tresult PLUGIN_API getBusInfo (Vst::MediaType type, Vst::BusDirection dir, int32 index, Vst::BusInfo& info) override
        {
            if (type != Vst::kAudio || index != 0)
                return kInvalidArgument;

            info.mediaType = type;
            info.direction = dir;
            info.channelCount = 2;
            info.busType = Vst::kMain;
            info.flags = Vst::BusInfo::kDefaultActive;
            toText (info.name, dir == Vst::kInput ? "In" : "Out");
            return kResultOk;
        }
        tresult PLUGIN_API getRoutingInfo (Vst::RoutingInfo&, Vst::RoutingInfo&) override              { return kNotImplemented; }
        tresult PLUGIN_API activateBus (Vst::MediaType, Vst::BusDirection, int32, TBool) override      { return kResultOk; }
        tresult PLUGIN_API setActive (TBool) override                                                  { return kResultOk; }

        // The saved state (of both sides) is the value the sound uses
        tresult PLUGIN_API setState (IBStream* s) override
        {
            double v = 1.0;
            if (s == nullptr || s->read (&v, (int32) sizeof (v)) != kResultOk)
                return kResultFalse;
            used = v;
            return kResultOk;
        }
        tresult PLUGIN_API getState (IBStream* s) override
        {
            double v = used;
            return s != nullptr ? s->write (&v, (int32) sizeof (v)) : kInvalidArgument;
        }

        // IAudioProcessor
        tresult PLUGIN_API setBusArrangements (Vst::SpeakerArrangement* in, int32 numIn, Vst::SpeakerArrangement* out, int32 numOut) override
        {
            return numIn == 1 && numOut == 1 && in[0] == Vst::SpeakerArr::kStereo && out[0] == Vst::SpeakerArr::kStereo ? kResultTrue : kResultFalse;
        }
        tresult PLUGIN_API getBusArrangement (Vst::BusDirection, int32 index, Vst::SpeakerArrangement& arr) override
        {
            arr = Vst::SpeakerArr::kStereo;
            return index == 0 ? kResultOk : kInvalidArgument;
        }
        tresult PLUGIN_API canProcessSampleSize (int32 size) override   { return size == Vst::kSample32 ? kResultTrue : kResultFalse; }
        uint32 PLUGIN_API getLatencySamples() override                  { return 0; }
        tresult PLUGIN_API setupProcessing (Vst::ProcessSetup&) override    { return kResultOk; }
        tresult PLUGIN_API setProcessing (TBool) override               { return kResultOk; }
        uint32 PLUGIN_API getTailSamples() override                     { return 0; }

        tresult PLUGIN_API process (Vst::ProcessData& data) override
        {
            if (auto* changes = data.inputParameterChanges; changes != nullptr && data.numSamples >= shortestBlock)
                for (int32 i = 0; i < changes->getParameterCount(); ++i)
                    if (auto* queue = changes->getParameterData (i); queue != nullptr && queue->getParameterId() == 0 && queue->getPointCount() > 0)
                    {
                        int32 offset = 0;
                        Vst::ParamValue v = 0;
                        if (queue->getPoint (queue->getPointCount() - 1, offset, v) == kResultOk)
                            used = v;
                    }

            if (data.numInputs > 0 && data.numOutputs > 0)
                for (int32 ch = 0; ch < data.inputs[0].numChannels && ch < data.outputs[0].numChannels; ++ch)
                    for (int32 i = 0; i < data.numSamples; ++i)
                        data.outputs[0].channelBuffers32[ch][i] = data.inputs[0].channelBuffers32[ch][i] * (float) used;

            return kResultOk;
        }

        // IEditController
        tresult PLUGIN_API setComponentState (IBStream* s) override
        {
            double v = 1.0;
            if (s == nullptr || s->read (&v, (int32) sizeof (v)) != kResultOk)
                return kResultFalse;
            shown = v;
            return kResultOk;
        }
        int32 PLUGIN_API getParameterCount() override       { return 1; }
        tresult PLUGIN_API getParameterInfo (int32 index, Vst::ParameterInfo& info) override
        {
            if (index != 0)
                return kInvalidArgument;

            info = {};
            toText (info.title, "Gain");
            toText (info.shortTitle, "Gain");
            info.defaultNormalizedValue = 1.0;
            info.flags = Vst::ParameterInfo::kCanAutomate;
            return kResultOk;
        }
        tresult PLUGIN_API getParamStringByValue (Vst::ParamID, Vst::ParamValue v, Vst::String128 out) override
        {
            char text[32];
            std::snprintf (text, sizeof (text), "%.2f", v);
            toText (out, text);
            return kResultOk;
        }
        tresult PLUGIN_API getParamValueByString (Vst::ParamID, Vst::TChar* in, Vst::ParamValue& v) override
        {
            char text[32] = {};
            for (int i = 0; i < 31 && in[i] != 0; ++i)
                text[i] = (char) in[i];
            v = std::atof (text);
            return kResultOk;
        }
        Vst::ParamValue PLUGIN_API normalizedParamToPlain (Vst::ParamID, Vst::ParamValue v) override    { return v; }
        Vst::ParamValue PLUGIN_API plainParamToNormalized (Vst::ParamID, Vst::ParamValue v) override    { return v; }
        Vst::ParamValue PLUGIN_API getParamNormalized (Vst::ParamID) override                           { return shown; }
        tresult PLUGIN_API setParamNormalized (Vst::ParamID, Vst::ParamValue v) override                { shown = v; return kResultOk; }
        tresult PLUGIN_API setComponentHandler (Vst::IComponentHandler*) override                       { return kResultOk; }
        IPlugView* PLUGIN_API createView (FIDString) override                                           { return nullptr; }

    private:
        std::atomic<uint32> refs { 1 };
        std::atomic<double> shown { 1.0 }, used { 1.0 };
    };

    class Factory final : public IPluginFactory
    {
    public:
        tresult PLUGIN_API queryInterface (const TUID iid, void** obj) override
        {
            QUERY_INTERFACE (iid, obj, FUnknown::iid, IPluginFactory)
            QUERY_INTERFACE (iid, obj, IPluginFactory::iid, IPluginFactory)
            *obj = nullptr;
            return kNoInterface;
        }
        uint32 PLUGIN_API addRef() override     { return 1; }
        uint32 PLUGIN_API release() override    { return 1; }

        tresult PLUGIN_API getFactoryInfo (PFactoryInfo* info) override
        {
            *info = PFactoryInfo ("unihad", "", "", Vst::kDefaultFactoryFlags);
            return kResultOk;
        }
        int32 PLUGIN_API countClasses() override    { return 1; }
        tresult PLUGIN_API getClassInfo (int32 index, PClassInfo* info) override
        {
            if (index != 0)
                return kInvalidArgument;

            TUID id;
            classId.toTUID (id);
            *info = PClassInfo (id, PClassInfo::kManyInstances, kVstAudioEffectClass, "testshortblock");
            return kResultOk;
        }
        tresult PLUGIN_API createInstance (FIDString cid, FIDString iid, void** obj) override
        {
            *obj = nullptr;
            if (! FUnknownPrivate::iidEqual (cid, classId))
                return kNoInterface;

            auto* p = new ShortBlockGain();
            const auto result = p->queryInterface (iid, obj);
            p->release();
            return result;
        }
    };
}

extern "C"
{
    __attribute__ ((visibility ("default"))) bool ModuleEntry (void*)   { return true; }
    __attribute__ ((visibility ("default"))) bool ModuleExit()          { return true; }

    __attribute__ ((visibility ("default"))) IPluginFactory* PLUGIN_API GetPluginFactory()
    {
        static Factory factory;
        return &factory;
    }
}
