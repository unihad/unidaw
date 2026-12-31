#pragma once

#include "Dawd.h"

// Mod matrix of an instrument, the same for the op setModulation whoever
// keeps it: the 4OSC of the engine or an instrument of the modular synth
// engine (Modular.h). A route moves a voice parameter by a source, per note;
// depth -1..1 is the share of the parameter's range at full source.
namespace dawd
{
    class ModMatrix
    {
    public:
        struct Source { juce::String id, name; };
        struct Route { te::AutomatableParameter* target; juce::String source; double depth; };

        virtual ~ModMatrix() = default;
        virtual std::vector<Source> sources() const = 0;                     // without cc0..cc127
        virtual bool hasSource (const juce::String& id) const = 0;           // with them
        virtual bool isTarget (te::AutomatableParameter&) const = 0;
        virtual std::vector<Route> routes() const = 0;                       // in the order of the parameters
        virtual void set (te::AutomatableParameter&, const juce::String& source, double depth) = 0;
        virtual void clear (te::AutomatableParameter&, const juce::String& source) = 0;
        virtual void save() = 0;                                             // into the plugin state, after all changes
    };

    // null: the plugin has none
    std::unique_ptr<ModMatrix> modMatrixOf (te::Plugin&);

    // Unit of a depth given as `real`: only where the shown number is linear
    // in the range (st, ct, %); empty otherwise
    juce::String modRealUnit (te::AutomatableParameter&);

    // {sources: [{id, name}], targets: [names], units: {name: {unit, span}},
    // routes: [{target, source, depth, real?, unit?}]}; units holds only the
    // targets that take `real`, span is depth 1 in that unit
    juce::var modulationVar (te::Plugin&, const ModMatrix&);
}
