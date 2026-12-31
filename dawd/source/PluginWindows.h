#pragma once

#include <tracktion_engine/tracktion_engine.h>

#include <map>
#include <optional>

namespace te = tracktion;

// Editor windows of the plugin modules (op pluginWindow): the own UI
// of a third-party plugin (AudioProcessorEditor) in a native window. The
// engine holds the window at the plugin (te::PluginWindowState) and closes
// it before the plugin goes (removePlugin, edit change, quit); dawd builds
// it in HeadlessUIBehaviour::createPluginWindow. Real (JUCE over X11, under
// Wayland XWayland, needs DISPLAY) or simulated (--window-sim: a
// component without a desktop window, the test suite never opens a window).
// With plugin sandbox (default, off with UNIDAW_PLUGIN_SANDBOX=0) the window belongs to the
// host process of the plugin: behind the same functions (module id in,
// error text out) there is then RemoteWindow, the host opens a
// NativeEditorWindow; the op stays.
namespace dawd
{
    struct DawdContext;

    // State of a third-party plugin: chunk and parameter values. Only the values
    // are compared; the chunk follows a set value only after
    // the next audio block (LV2, VST3), a comparison on it reported
    // changes that were booked long ago
    struct EditorState
    {
        juce::MemoryBlock chunk;
        juce::Array<float> values;
        bool ara = false;   // chunk = archive of an ARA editor at a clip (Ara.h), compared itself

        bool operator== (const EditorState& o) const { return ara ? chunk == o.chunk : values == o.values; }
        bool operator!= (const EditorState& o) const { return ! operator== (o); }
    };

    struct PluginWindows
    {
        explicit PluginWindows (bool sim) : simulated (sim) {}

        const bool simulated;

        // Position per module id: per project in windows.json (not per node, not
        // part of the edit), without a project only in memory
        std::map<juce::String, juce::Point<int>> positions;
        juce::File loadedFor;
        bool loaded = false;

        // State of the plugin when opening (or after the last op with
        // node action on it) per module id; if it differs on closing,
        // executeOp books the change in the editor as process action pluginWindow
        // (docs/decisions/2026-10-24-plugin-fenster-als-aktion.md)
        std::map<juce::String, EditorState> openedState;
        // New state while executeOp books this change
        std::map<juce::String, EditorState> closingState;
    };

    // Open the window of a module (at: position on the screen, otherwise the
    // remembered one); "" = open, otherwise error text (API contract)
    juce::String openPluginWindow (DawdContext&, const juce::String& moduleId, std::optional<juce::Point<int>> at);
    // true = closed with a booked change in the editor
    bool closePluginWindow (DawdContext&, const juce::String& moduleId);
    bool pluginWindowOpen (te::Plugin&);
    std::optional<juce::Point<int>> pluginWindowPosition (DawdContext&, const juce::String& moduleId);

    // Edit change in the same project (loadNodeEdit: branch, checkout, undo):
    // remember the modules with an open window before, open them again after
    juce::StringArray openPluginWindowIds (DawdContext&);
    void reopenPluginWindows (DawdContext&, const juce::StringArray& moduleIds);

    // Change in the editor as node action (executeOp, op pluginWindow):
    // does cmd close a window whose plugin state has changed
    // since opening (tree open)?
    bool closesChangedPluginWindow (DawdContext&, const juce::var& cmd);
    // Before snapshot and auto-branch: windows closed, remember the new state,
    // put the one from opening back into the plugin; the before state (undo) and
    // parent node get it, not the change
    void beginPluginWindowChange (DawdContext&, const juce::String& moduleId);
    // Put the remembered new state into the plugin of the (possibly new) edit; false = none
    bool applyPluginWindowChange (DawdContext&, const juce::String& moduleId);
    // After an op with a node action on the module (setParameter, loadPreset ...):
    // its change is already booked, the comparison starts anew
    void pluginWindowSettled (DawdContext&, const juce::String& moduleId);
    // Only with --window-sim (test suite): turn a control in the simulated editor
    // as the plugin's UI does ("" = ok, otherwise error text)
    juce::String turnSimulatedKnob (DawdContext&, const juce::String& moduleId, const juce::String& param, double value);

    // Plugin sandbox: the host process of this instance is gone; an open
    // window of the module no longer counts as open (closed, without action: changes
    // in the editor since the last read state are lost with the host)
    void closeWindowOfLostHost (DawdContext&, juce::AudioPluginInstance&);

    // Factory for HeadlessUIBehaviour::createPluginWindow
    std::unique_ptr<juce::Component> createPluginWindow (DawdContext&, te::PluginWindowState&);

    // Native window with the desktop title bar for an editor, in dawd
    // (EditorWindow) and in the host process of the plugin sandbox. Position = top left
    // corner of the whole window including the title bar.
    //
    // On opening JUCE does not know the frame yet (_NET_FRAME_EXTENTS is set by
    // the window manager only afterwards) and sends the position unchanged: the
    // window manager puts the frame there, the content lands one
    // title bar lower. getPosition() reports the content; remembered as the position,
    // the window moved down by the title bar at every opening
    // (2026-10-25, GNOME/XWayland: requested 400,300, content at 400,337,
    // _NET_FRAME_EXTENTS 0,0,37,0).
    struct NativeEditorWindow : public juce::DocumentWindow, private juce::Timer
    {
        NativeEditorWindow (const juce::String& title, juce::Component* contentToOwn, bool resizable, juce::Point<int> at);

        // Frame of the desktop, as soon as the window manager has reported it
        std::optional<juce::Point<int>> frameOffset();
        // Position including the title bar ({} = frame still unknown)
        std::optional<juce::Point<int>> outerPosition();
        // Whole window to at: with a known frame JUCE subtracts it,
        // without it the frame lies at at anyway
        void place (juce::Point<int> at);

    private:
        // Work off leftover X events (dispatchQueuedXEvents)
        void timerCallback() override;
    };

    // Give X events that Xlib has already read to JUCE (XErrors.cpp).
    // JUCE works them off only when the X connection becomes readable. If
    // a call with a reply outside of that (isWindowShowing asks
    // _NET_WM_STATE, every op pluginWindow) puts a ConfigureNotify into
    // the queue, it stays there until something comes from the server again:
    // JUCE kept the old position of the window (test under load, 2026-10-30).
    void dispatchQueuedXEvents();

    // Log X errors instead of ending the process (XErrors.cpp): JUCE sets
    // its handler only for a JUCEApplication. main calls it right after
    // the initialiser; applies to dawd, plugin host and scan child. Without
    // DISPLAY it does nothing.
    void installXErrorHandler();
}
