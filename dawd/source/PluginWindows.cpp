#include "PluginWindows.h"
#include "Ara.h"
#include "Dawd.h"
#include "OpRegistry.h"
#include "Routing.h"
#include "PluginSandbox.h"

#include <cstdlib>

namespace dawd
{
    namespace
    {
        juce::File positionsFile (DawdContext& ctx)
        {
            return ctx.tree ? ctx.tree->projectDir.getChildFile ("windows.json") : juce::File();
        }

        // Positions of the open project (read on first access per project)
        std::map<juce::String, juce::Point<int>>& positions (DawdContext& ctx)
        {
            auto& w = *ctx.windows;
            auto f = positionsFile (ctx);

            if (! w.loaded || f != w.loadedFor)
            {
                w.positions.clear();
                w.loadedFor = f;
                w.loaded = true;

                // The parsed var must live as long as o is used — as a
                // temporary in the if condition, o was freed afterwards
                // (crash on open as soon as windows.json existed)
                const auto json = f.existsAsFile() ? juce::JSON::parse (f) : juce::var();

                if (auto* o = json.getDynamicObject())
                    for (auto& p : o->getProperties())
                        if (p.value.hasProperty ("x") && p.value.hasProperty ("y"))
                            w.positions[p.name.toString()] = { (int) p.value.getProperty ("x", 0),
                                                               (int) p.value.getProperty ("y", 0) };
            }

            return w.positions;
        }

        void savePositions (DawdContext& ctx)
        {
            auto f = positionsFile (ctx);

            if (f == juce::File())
                return;

            auto o = new juce::DynamicObject();

            for (auto& [id, pt] : positions (ctx))
            {
                auto e = new juce::DynamicObject();
                e->setProperty ("x", pt.x);
                e->setProperty ("y", pt.y);
                o->setProperty (id, juce::var (e));
            }

            f.replaceWithText (juce::JSON::toString (juce::var (o)));
        }

        // Module of a plugin in the open edit ("" = none)
        juce::String moduleIdOf (te::Edit& edit, te::Plugin& plugin)
        {
            for (auto& id : moduleIds (edit))
                if (auto* m = findModuleTrack (edit, id); m != nullptr && modulePlugin (*m) == &plugin)
                    return id;

            for (auto& id : araPluginIds (edit))
                if (findAraPlugin (edit, id) == &plugin)
                    return id;

            return {};
        }

        juce::AudioPluginInstance* instanceOf (te::Plugin& p)
        {
            auto* ep = dynamic_cast<te::ExternalPlugin*> (&p);
            return ep != nullptr ? ep->getAudioPluginInstance() : nullptr;
        }

        EditorState pluginState (te::Plugin& p)
        {
            EditorState s;

            // Plugin sandbox: first fetch changes from the editor in the host
            syncSandboxedPlugin (p);

            if (auto* inst = instanceOf (p))
            {
                // Changes in the editor of an LV2 wait for the next block
                static_cast<te::ExternalPlugin&> (p).passPendingValuesToPlugin();
                inst->getStateInformation (s.chunk);

                for (auto* prm : inst->getParameters())
                    s.values.add (prm->getValue());
            }

            return s;
        }

        void restoreState (te::Plugin& p, const EditorState& s)
        {
            if (auto* inst = instanceOf (p))
            {
                if (s.chunk.getSize() > 0)
                    inst->setStateInformation (s.chunk.getData(), (int) s.chunk.getSize());

                auto& prms = inst->getParameters();

                for (int i = 0; i < juce::jmin (prms.size(), s.values.size()); ++i)
                    if (prms[i]->getValue() != s.values[i])
                        prms[i]->setValueNotifyingHost (s.values[i]);

                p.flushPluginStateToValueTree();
            }
        }

        te::Plugin* pluginOf (DawdContext& ctx, const juce::String& moduleId)
        {
            if (ctx.edit == nullptr)
                return nullptr;

            if (auto* m = findModuleTrack (*ctx.edit, moduleId))
                return modulePlugin (*m);

            return findAraPlugin (*ctx.edit, moduleId);
        }

        // ARA editor of a clip: its edits are the archive of the clip, not
        // the state of the plugin
        EditorState stateOf (DawdContext& ctx, const juce::String& id, te::Plugin& p)
        {
            if (auto* clip = findAraClip (*ctx.edit, id))
            {
                EditorState s;
                s.ara = true;
                s.chunk = araArchive (*clip);
                return s;
            }

            return pluginState (p);
        }

        void restoreStateOf (DawdContext& ctx, const juce::String& id, te::Plugin& p, const EditorState& s)
        {
            if (s.ara)
            {
                if (auto* clip = findAraClip (*ctx.edit, id))
                    restoreAraArchive (*clip, s.chunk);
            }
            else
                restoreState (p, s);
        }

        // Edits in an open ARA editor exist only in the plugin: save them
        // while the window stays open
        struct AraWatch : private juce::ChangeListener
        {
            AraWatch (DawdContext& c, const juce::String& id) : ctx (c)
            {
                if (auto* clip = findAraClip (*ctx.edit, id))
                    if (auto proxy = clip->getARAProxy())
                    {
                        reader = proxy.get();
                        reader->addChangeListener (this);
                    }
            }

            // The window goes before the reader (engine: ~ARAClipPlayer)
            ~AraWatch() override
            {
                if (reader != nullptr)
                    reader->removeChangeListener (this);
            }

            void changeListenerCallback (juce::ChangeBroadcaster*) override   { scheduleAutosave (ctx); }

            DawdContext& ctx;
            te::ARAFileReader* reader = nullptr;
        };

        juce::String displayError()
        {
            // Empty DISPLAY: JUCE then silently takes ":0" — dawd does not
            auto* d = std::getenv ("DISPLAY");

            if (d == nullptr || *d == 0)
                return "no display: unidaw runs without DISPLAY (start it in the desktop session, e.g. systemd-run -E DISPLAY=:0)";

            if (juce::Desktop::getInstance().getDisplays().getPrimaryDisplay() == nullptr)
                return "no display: cannot reach the X server at " + juce::String (d);

            return {};
        }

        // Real window: editor of the engine (te::Plugin::createEditor) in
        // a native window (NativeEditorWindow). The position follows when
        // moving, on close it lands in windows.json.
        struct EditorWindow : public NativeEditorWindow
        {
            EditorWindow (DawdContext& c, const juce::String& moduleId, te::PluginWindowState& s,
                          std::unique_ptr<te::Plugin::EditorComponent> editor, const juce::String& title, juce::Point<int> at)
                : NativeEditorWindow (title, editor.get(), editor->allowWindowResizing(), at),
                  ctx (c), id (moduleId), state (s), watch (c, moduleId)
            {
                editor.release();
                tracking = true;
            }

            ~EditorWindow() override
            {
                savePositions (ctx);
            }

            void moved() override
            {
                juce::DocumentWindow::moved();

                if (tracking)
                    if (auto o = outerPosition())
                        positions (ctx)[id] = *o;
            }

            void closeButtonPressed() override
            {
                // Do not delete in the own callback: afterwards, via the engine.
                // The same path as the op (executeOp): a change in the
                // editor thus books action, auto-branch, undo and version as
                // via the API, and the log shows the close
                juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<EditorWindow> (this)]
                {
                    if (safe == nullptr)
                        return;

                    auto& c = safe->ctx;
                    auto cmd = new juce::DynamicObject();
                    cmd->setProperty ("plugin", safe->id);
                    cmd->setProperty ("open", false);
                    executeOp (c, "pluginWindow", juce::var (cmd));
                });
            }

            DawdContext& ctx;
            juce::String id;
            te::PluginWindowState& state;
            AraWatch watch;
            bool tracking = false;
        };

        // Plugin sandbox (phase 2): the editor runs in the host process in its
        // own window (NativeEditorWindow, same position logic). In dawd
        // there is a component without a desktop window (like SimWindow) — the engine
        // sees an open window. The host reports position and click on
        // close; the timer fills in both (windows.json, op like
        // EditorWindow::closeButtonPressed).
        struct RemoteWindow : public juce::Component, private juce::Timer
        {
            RemoteWindow (DawdContext& c, const juce::String& moduleId, te::Plugin& p, juce::Point<int> at)
                : ctx (c), id (moduleId), plugin (p)
            {
                setBounds (at.x, at.y, 400, 300);
            }

            bool open (const juce::String& title)
            {
                auto* inst = instanceOf (plugin);

                if (inst == nullptr)
                    return false;

                if (auto err = openSandboxWindow (*inst, title, getPosition()); err.isNotEmpty())
                {
                    std::cerr << "[windows] " << id << ": " << err << "\n";
                    return false;
                }

                startTimer (100);
                return true;
            }

            ~RemoteWindow() override
            {
                stopTimer();

                if (auto* inst = instanceOf (plugin))
                    closeSandboxWindow (*inst);

                savePositions (ctx);
            }

            // Position including title bar, as soon as the host has reported it
            std::optional<juce::Point<int>> outerPosition() const   { return outer; }

            void place (juce::Point<int> at)
            {
                setTopLeftPosition (at);
                outer.reset();

                if (auto* inst = instanceOf (plugin))
                    moveSandboxWindow (*inst, at);

                timerCallback();
            }

            void timerCallback() override
            {
                auto* inst = instanceOf (plugin);

                if (inst == nullptr)
                    return;

                // LV2: changes in the editor wait in the host for a block —
                // a save without an op (autosave) should take them along too
                markLv2EditorPending (plugin);

                auto ev = pollSandboxWindow (*inst);

                if (ev.outer && ev.outer != outer)
                {
                    outer = ev.outer;
                    positions (ctx)[id] = *outer;
                }

                if (ev.closeRequested)
                    juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<RemoteWindow> (this)]
                    {
                        if (safe == nullptr)
                            return;

                        auto& c = safe->ctx;
                        auto cmd = new juce::DynamicObject();
                        cmd->setProperty ("plugin", safe->id);
                        cmd->setProperty ("open", false);
                        executeOp (c, "pluginWindow", juce::var (cmd));
                    });
            }

            DawdContext& ctx;
            juce::String id;
            te::Plugin& plugin;
            std::optional<juce::Point<int>> outer;
        };

        // Simulation (--window-sim): a component without a desktop window — the
        // engine sees a visible window, the screen sees nothing
        struct SimWindow : public juce::Component
        {
            SimWindow (DawdContext& c, const juce::String& moduleId, juce::Point<int> at)
                : ctx (c), id (moduleId), watch (c, moduleId)
            {
                setBounds (at.x, at.y, 400, 300);
                tracking = true;
            }

            ~SimWindow() override
            {
                savePositions (ctx);
            }

            void moved() override
            {
                if (tracking)
                    positions (ctx)[id] = getPosition();
            }

            DawdContext& ctx;
            juce::String id;
            AraWatch watch;
            bool tracking = false;
        };
    }

    std::unique_ptr<juce::Component> createPluginWindow (DawdContext& ctx, te::PluginWindowState& s)
    {
        auto* ws = dynamic_cast<te::Plugin::WindowState*> (&s);

        if (ctx.windows == nullptr || ws == nullptr || ctx.edit == nullptr)
            return {};

        auto& plugin = ws->plugin;
        auto id = moduleIdOf (*ctx.edit, plugin);

        if (id.isEmpty())
            return {};

        auto& pos = positions (ctx);
        auto known = pos.find (id);

        if (ctx.windows->simulated)
        {
            // fixed cascade without a screen: 100, 130, 160 … per open window
            auto at = known != pos.end() ? known->second
                                         : juce::Point<int> (100, 100) + juce::Point<int> (30, 30) * (int) te::PluginWindowState::getNumOpenWindows (*ctx.edit);
            return std::make_unique<SimWindow> (ctx, id, at);
        }

        auto at = known != pos.end() ? known->second : s.choosePositionForPluginWindow();
        auto* m = findModuleTrack (*ctx.edit, id);
        auto label = m != nullptr ? moduleLabel (*m) : juce::String();

        if (auto* clip = findAraClip (*ctx.edit, id))
            label = clip->getName() + " - " + pluginDisplayName (plugin);

        auto title = (label.isNotEmpty() ? label : pluginDisplayName (plugin)) + " (" + id + ") - unidaw";

        // Plugin sandbox: the host process opens the window
        if (isSandboxed (plugin))
        {
            auto w = std::make_unique<RemoteWindow> (ctx, id, plugin, at);

            if (! w->open (title))
                return {};

            return w;
        }

        auto editor = plugin.createEditor();

        if (editor == nullptr)
            return {};

        return std::make_unique<EditorWindow> (ctx, id, s, std::move (editor), title, at);
    }

    bool pluginWindowOpen (te::Plugin& p)
    {
        return p.windowState != nullptr && p.windowState->isWindowShowing();
    }

    juce::String openPluginWindow (DawdContext& ctx, const juce::String& moduleId, std::optional<juce::Point<int>> at)
    {
        auto* p = pluginOf (ctx, moduleId);

        if (p == nullptr)
            return "no such plugin: " + moduleId;

        if (! ctx.windows->simulated)
            if (auto err = displayError(); err.isNotEmpty())
                return err;

        // Only third-party plugins bring their own UI; the
        // built-in ones (4OSC, Sampler, Limiter …) work via the parameters
        auto* ep = dynamic_cast<te::ExternalPlugin*> (p);
        const auto noEditor = "no editor: " + pluginDisplayName (*p) + " has no window of its own (listParameters/setParameter)";

        if (ep == nullptr)
            return noEditor;

        auto* inst = ep->getAudioPluginInstance();

        if (inst == nullptr)
            return "plugin not loaded: " + p->getName();

        // Plugin sandbox: host crashed and not (yet) reloaded
        if (auto err = sandboxProblem (*inst); err.isNotEmpty())
            return err;

        if (! inst->hasEditor())
            return noEditor;

        if (at)
        {
            positions (ctx)[moduleId] = *at;
            savePositions (ctx);
        }

        const bool wasOpen = pluginWindowOpen (*p);
        p->windowState->showWindowExplicitly();

        if (! pluginWindowOpen (*p))
            return "editor could not be created: " + p->getName();

        // An ARA editor shows only the clip the host names as selected
        if (auto* clip = findAraClip (*ctx.edit, moduleId))
            if (auto proxy = clip->getARAProxy())
                proxy->notifyOwnViewSelection();

        if (! wasOpen)
            ctx.windows->openedState[moduleId] = stateOf (ctx, moduleId, *p);

        if (wasOpen && at)
        {
            if (auto* w = dynamic_cast<EditorWindow*> (p->windowState->pluginWindow.get()))
                w->place (*at);
            else if (auto* rw = dynamic_cast<RemoteWindow*> (p->windowState->pluginWindow.get()))
                rw->place (*at);
            else
                p->windowState->pluginWindow->setTopLeftPosition (*at);
        }

        return {};
    }

    bool closePluginWindow (DawdContext& ctx, const juce::String& moduleId)
    {
        // Prepared by executeOp (change in the editor): the window is closed
        if (applyPluginWindowChange (ctx, moduleId))
            return true;

        auto* p = pluginOf (ctx, moduleId);
        ctx.windows->openedState.erase (moduleId);

        if (p != nullptr && pluginWindowOpen (*p))
        {
            p->windowState->closeWindowExplicitly();
            scheduleAutosave (ctx);
        }

        return false;
    }

    bool closesChangedPluginWindow (DawdContext& ctx, const juce::var& cmd)
    {
        if (! ctx.tree || ctx.windows == nullptr || cmd.hasProperty ("x") || cmd.hasProperty ("y")
            || (cmd.hasProperty ("open") && (bool) cmd.getProperty ("open", false)))
            return false;

        const auto id = cmd.getProperty ("plugin", {}).toString();
        auto* p = pluginOf (ctx, id);
        auto it = ctx.windows->openedState.find (id);
        return p != nullptr && pluginWindowOpen (*p) && it != ctx.windows->openedState.end()
            && stateOf (ctx, id, *p) != it->second;
    }

    void beginPluginWindowChange (DawdContext& ctx, const juce::String& moduleId)
    {
        auto* p = pluginOf (ctx, moduleId);
        auto& w = *ctx.windows;

        if (p == nullptr)
            return;

        w.closingState[moduleId] = stateOf (ctx, moduleId, *p);

        if (pluginWindowOpen (*p))
            p->windowState->closeWindowExplicitly();

        restoreStateOf (ctx, moduleId, *p, w.openedState[moduleId]);
        w.openedState.erase (moduleId);
    }

    bool applyPluginWindowChange (DawdContext& ctx, const juce::String& moduleId)
    {
        auto& w = *ctx.windows;
        auto it = w.closingState.find (moduleId);

        if (it == w.closingState.end())
            return false;

        if (auto* p = pluginOf (ctx, moduleId))
        {
            restoreStateOf (ctx, moduleId, *p, it->second);
            saveCurrentEdit (ctx);
        }

        w.closingState.erase (it);
        return true;
    }

    void pluginWindowSettled (DawdContext& ctx, const juce::String& moduleId)
    {
        if (ctx.windows == nullptr || ctx.windows->openedState.count (moduleId) == 0)
            return;

        if (auto* p = pluginOf (ctx, moduleId); p != nullptr && pluginWindowOpen (*p))
            ctx.windows->openedState[moduleId] = stateOf (ctx, moduleId, *p);
    }

    juce::String turnSimulatedKnob (DawdContext& ctx, const juce::String& moduleId, const juce::String& param, double value)
    {
        if (! ctx.windows->simulated)
            return "plugin windows are not simulated (start unidaw with --window-sim)";

        auto* p = pluginOf (ctx, moduleId);

        if (p == nullptr)
            return "no such plugin: " + moduleId;

        if (! pluginWindowOpen (*p))
            return "window is not open: " + moduleId;

        if (auto* inst = instanceOf (*p))
            for (auto* prm : inst->getParameters())
                if (prm->getName (256).equalsIgnoreCase (param))
                {
                    // Plugin sandbox: the control turns in the host process, the
                    // change comes back via the return path as from an editor
                    if (isSandboxed (inst))
                        return turnSandboxedKnob (*inst, prm->getParameterIndex(), (float) juce::jlimit (0.0, 1.0, value));

                    // like the plugin's UI: gesture and message to the host
                    prm->beginChangeGesture();
                    prm->setValueNotifyingHost ((float) juce::jlimit (0.0, 1.0, value));
                    prm->endChangeGesture();

                    // ARA: a real editor changes its document at once, the knob
                    // of a stopped VST3 waits for the next audio block
                    if (auto* ext = dynamic_cast<te::ExternalPlugin*> (p); ext != nullptr && findAraClip (*ctx.edit, moduleId) != nullptr)
                        ext->flushPluginStateToValueTree();

                    return {};
                }

        return "no such parameter: " + param;
    }

    void closeWindowOfLostHost (DawdContext& ctx, juce::AudioPluginInstance& inst)
    {
        if (ctx.edit == nullptr || ctx.windows == nullptr)
            return;

        for (auto& id : moduleIds (*ctx.edit))
            if (auto* p = pluginOf (ctx, id); p != nullptr && instanceOf (*p) == &inst && pluginWindowOpen (*p))
            {
                ctx.windows->openedState.erase (id);
                p->windowState->closeWindowExplicitly();
                std::cerr << "[windows] " << id << ": closed, its plugin host is gone\n";
            }
    }

    std::optional<juce::Point<int>> pluginWindowPosition (DawdContext& ctx, const juce::String& moduleId)
    {
        auto& pos = positions (ctx);
        auto known = pos.find (moduleId);

        if (auto* p = pluginOf (ctx, moduleId))
            if (pluginWindowOpen (*p))
            {
                auto* w = p->windowState->pluginWindow.get();
                auto* ew = dynamic_cast<EditorWindow*> (w);
                auto* rw = dynamic_cast<RemoteWindow*> (w);

                if (ew == nullptr && rw == nullptr)
                    return w->getPosition();

                // Real window including title bar; as long as the frame
                // is unknown, the requested position (remembered or set)
                if (auto o = ew != nullptr ? ew->outerPosition() : rw->outerPosition())
                    return o;

                if (known == pos.end())
                    return w->getPosition();
            }

        if (known != pos.end())
            return known->second;

        return {};
    }

    juce::StringArray openPluginWindowIds (DawdContext& ctx)
    {
        juce::StringArray ids;

        if (ctx.edit != nullptr && ctx.tree && ctx.windows != nullptr)
        {
            // ARA editors are not among the plugins the engine counts
            auto all = araPluginIds (*ctx.edit);

            if (te::PluginWindowState::getNumOpenWindows (*ctx.edit) > 0)
                all.addArray (moduleIds (*ctx.edit));

            for (auto& id : all)
                if (auto* p = pluginOf (ctx, id); p != nullptr && pluginWindowOpen (*p))
                    ids.add (id);
        }

        return ids;
    }

    void reopenPluginWindows (DawdContext& ctx, const juce::StringArray& ids)
    {
        if (ctx.edit == nullptr || ctx.windows == nullptr)
            return;

        for (auto& id : ids)
            if (pluginOf (ctx, id) != nullptr)
                if (auto err = openPluginWindow (ctx, id, {}); err.isNotEmpty())
                    std::cerr << "[windows] " << id << " not reopened: " << err << "\n";
    }

    //==============================================================================
    NativeEditorWindow::NativeEditorWindow (const juce::String& title, juce::Component* contentToOwn, bool resizable, juce::Point<int> at)
        : juce::DocumentWindow (title, juce::Colours::black, closeButton | minimiseButton)
    {
        setUsingNativeTitleBar (true);
        setContentOwned (contentToOwn, true);
        setResizable (resizable, false);
        place (at);
        startTimer (50);
    }

    void NativeEditorWindow::timerCallback()
    {
        dispatchQueuedXEvents();
    }

    std::optional<juce::Point<int>> NativeEditorWindow::frameOffset()
    {
        if (auto* peer = getPeer())
            if (auto frame = peer->getFrameSizeIfPresent())
                return juce::Point<int> (frame->getLeft(), frame->getTop());

        return {};
    }

    std::optional<juce::Point<int>> NativeEditorWindow::outerPosition()
    {
        if (auto f = frameOffset())
            return getPosition() - *f;

        return {};
    }

    void NativeEditorWindow::place (juce::Point<int> at)
    {
        setTopLeftPosition (at + frameOffset().value_or (juce::Point<int>()));
    }
}
