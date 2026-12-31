#pragma once

#include "Dawd.h"

#include <functional>

// Automation: parameters over song time. Every target has an API id that
// agents and UI use; behind it hang one or more engine parameters
// with their AutomationCurve (in the edit, so per tree node — branches inherit):
//
//   t<i>.volume                 track volume in dB (-100..6), VolumeAndPan
//   t<i>.pan                    panorama -1..1
//   g<N>.volume / g<N>.pan      fader of a group (after its chain), like t<i>
//   p<N>.wet                    dry/wet of the module 0..1 (rack wet + dry = 1 - wet)
//   p<N>.<parameter name>       plugin parameter normalized 0..1 (linked
//                               instances follow, as with setParameter)
//   c<N>.<parameter name>       parameter of a plugin at a clip (ClipChain.h),
//                               like p<N>; the curve moves with the clip
//   edge:<from>><to>            level of an edge 0..1 (AuxSend) — an edge
//                               "on/off over time" is a step 0 <-> level
//   feedback:<from>><to>.level / .delayMs   feedback edge
//
// Points: [{time (s), value (API unit), curve: "linear" | "step" | "bezier",
// bend}]; bend -1..1 (only bezier, the engine's point curve): > 0 the value
// stays near the start value and changes late, < 0 it changes early; beyond
// +-0.5 the curve gets flat ends. Without curve, bend means bezier.
// for p<N>.<parameter name> also real instead of value (displayed number in the
// parameter's unit like setParameter — decision 2026-10-24-einheiten-real).
// "step" holds the value until the next point (in the curve an
// extra point at the time of the next point).
namespace dawd
{
    struct AutomationTarget
    {
        juce::String id, label, unit, error;
        double min = 0.0, max = 1.0;

        struct Binding
        {
            te::AutomatableParameter* param = nullptr;
            std::function<float (double)> toParam;   // API value -> parameter value
        };

        std::vector<Binding> bindings;            // [0] = primary (is read)
        std::function<double (float)> fromParam;  // primary parameter value -> API value

        // real -> API value (plugin parameter: 0..1); error text or "".
        // Empty = the target takes no real.
        std::function<juce::String (double real, double& value)> fromReal;

        // Plugin parameter: value is 0..1, the plugin shows it in its own unit
        bool isPluginParam() const { return fromReal != nullptr; }
    };

    // Resolve the target; error set if the id does not match (API contract).
    AutomationTarget findAutomationTarget (te::Edit&, const juce::String& id);

    // All targets; target filters to one node ("t0", "p3": its values and
    // the edges from/to it). Empty = all.
    std::vector<AutomationTarget> listAutomationTargets (te::Edit&, const juce::String& target = {}, bool onlyAutomated = false);

    // Convert points with real into points with value (out); error text or ""
    // (both at one point, real at the wrong target, real out of range).
    juce::String resolveAutomationReals (const AutomationTarget&, const juce::var& points, juce::var& out);

    // Error text or "" (times >= 0 ascending, values in range, curve).
    juce::String validateAutomationPoints (const AutomationTarget&, const juce::var& points);

    // Replace points (empty = automation gone, the base value applies again).
    void writeAutomation (te::Edit&, const AutomationTarget&, const juce::var& points);

    // Points in API units (steps folded back); a bezier point carries bend and
    // shape (15 values of its segment at 1/16 .. 15/16, for drawing).
    juce::var readAutomation (const AutomationTarget&);

    // {param, label, unit, min, max, value, automated, points, modifier?}
    // Plugin parameter: value is 0..1, so on top what the plugin shows — text,
    // real, realUnit, realMin, realMax. An external plugin answers every text
    // from its host process (Surge XT: 778 parameters), so in lists it only
    // gives realUnit; askPlugin = all of it.
    juce::var describeAutomationTarget (const AutomationTarget&, bool withPoints, bool askPlugin = false);

    // [[value, text], ...] of a plugin parameter, ascending: 65 steps over its
    // range plus the exact values of curve, current value and modifier swing
    // (the lane shows every height in the plugin's unit). Else void.
    juce::var automationTexts (const AutomationTarget&);

    // Modifier: an LFO (te::LFOModifier) or step modifier
    // (te::StepModifier) of the engine per target, on top of the curve. It lives in
    // the ModifierList of the track that carries the parameter (fader, module,
    // group or source track of the edge), the assignments in the plugins
    // (MODIFIERASSIGNMENTS) — all in the edit, so per tree node. Always
    // in sync with the transport (same render at the same song time).
    // depth = swing in fractions of the control range (normalized),
    // +-depth around the base value; dry (= 1 - wet) gets -depth.
    //
    // Fields: {type?, rate?, depth?} and per type lfo {wave?, phase?} or
    // step {steps (2..64 values -1..1, required when creating)}; missing ones
    // stay (new: lfo, sine, 1/4, 0.25, 0; step 1/16 per step). Without
    // type the existing type applies; another type replaces the modifier
    // (depth stays). Error text or "".
    juce::String validateModifier (const AutomationTarget&, const juce::var& settings);
    void writeModifier (te::Edit&, const AutomationTarget&, const juce::var& settings);
    void clearModifier (te::Edit&, const AutomationTarget&);

    // {type: lfo, wave, rate, depth, phase, low, high} or {type: step,
    // steps, rate, depth, low, high} or void (no modifier); low/high =
    // swing (+-depth) in API units around the current base value
    juce::var describeModifier (const AutomationTarget&);

    // The current value of a parameter with a modifier oscillates (getVolumeDb
    // and others). Before moving a fader: set the set value without the
    // modifier share, else it would drift by the swing.
    void settleModifierBase (te::AutomatableParameter&);

    // Set fader value without modifier swing: with a curve its value
    // at the playhead, else the set one (trackMix/groupMix/state report it —
    // field test remix-1: trackMix {volumeDb: -1} reported -5.6 dB, the
    // LFO state at the stop position)
    double faderSetDb (te::VolumeAndPanPlugin&);
    double faderSetPan (te::VolumeAndPanPlugin&);

    // Fader moves (syncFaders): the modifier moves along
    void moveModifier (te::Edit&, te::AutomatableParameter& from, te::AutomatableParameter& to);
}
