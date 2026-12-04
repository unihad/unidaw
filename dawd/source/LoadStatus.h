#pragma once

#include <juce_core/juce_core.h>

#include <mutex>

// Load status for the UI (GET /progress): what the message thread is doing
// (op, phase, plugin i of n) and what runs in the background. Written on
// the message thread (executeOp, loadNodeEdit, plugin creation), read by the
// HTTP thread while the message thread is still blocked — hence under a
// lock and without engine access when reading.
namespace dawd
{
    struct LoadStatus
    {
        // An op begins (executeOp, not for display polls). Nested
        // (batch): the outer one stays, the inner one becomes the phase.
        void begin (const juce::String& op)
        {
            std::lock_guard<std::mutex> l (lock);

            if (depth++ > 0)
            {
                phase = op;
                detail = {};
                done = total = 0;
                return;
            }

            current = op;
            phase = detail = {};
            done = total = plugins = 0;
            started = juce::Time::getMillisecondCounterHiRes();
        }

        void end()
        {
            std::lock_guard<std::mutex> l (lock);

            if (--depth > 0)
                return;

            depth = 0;
            lastOp = current;
            lastMs = juce::Time::getMillisecondCounterHiRes() - started;
            lastPlugins = plugins;
            current = phase = detail = {};
            done = total = plugins = 0;
        }

        // Phase of a running op ("node edit", "samples", "audio graph");
        // total > 0 = steps (plugins)
        void setPhase (const juce::String& p, int stepsTotal = 0)
        {
            std::lock_guard<std::mutex> l (lock);

            if (depth == 0)
                return;

            phase = p;
            detail = {};
            done = 0;
            total = stepsTotal;
        }

        // An external plugin is being loaded (EngineBehaviour::shouldLoadPlugin)
        // or is instantiated (doAdditionalInitialisation) — the expensive
        // steps when loading a node (Surge XT: 0.3-1 s per instance)
        void pluginStarting (const juce::String& name)
        {
            std::lock_guard<std::mutex> l (lock);

            if (depth == 0)
                return;

            detail = name;
        }

        void pluginLoaded()
        {
            std::lock_guard<std::mutex> l (lock);

            if (depth == 0)
                return;

            ++plugins;

            if (total > 0)
                done = juce::jmin (total, done + 1);
        }

        // Background (jobs, sound analysis): filled in by the message thread
        void setBackground (const juce::var& list)
        {
            std::lock_guard<std::mutex> l (lock);
            background = list;
        }

        juce::var snapshot() const
        {
            std::lock_guard<std::mutex> l (lock);
            auto o = new juce::DynamicObject();
            o->setProperty ("ok", true);
            o->setProperty ("busy", depth > 0);

            if (depth > 0)
            {
                o->setProperty ("op", current);
                o->setProperty ("phase", phase);
                o->setProperty ("detail", detail);
                o->setProperty ("done", done);
                o->setProperty ("total", total);
                o->setProperty ("plugins", plugins);
                o->setProperty ("ms", juce::roundToInt (juce::Time::getMillisecondCounterHiRes() - started));
            }

            o->setProperty ("background", background.isArray() ? background.clone() : juce::var (juce::Array<juce::var>()));

            if (lastOp.isNotEmpty())
            {
                auto last = new juce::DynamicObject();
                last->setProperty ("op", lastOp);
                last->setProperty ("ms", juce::roundToInt (lastMs));
                last->setProperty ("plugins", lastPlugins);
                o->setProperty ("last", juce::var (last));
            }

            return juce::var (o);
        }

    private:
        mutable std::mutex lock;
        int depth = 0;
        juce::String current, phase, detail, lastOp;
        int done = 0, total = 0, plugins = 0, lastPlugins = 0;
        double started = 0.0, lastMs = 0.0;
        juce::var background;
    };

    // The engine reports plugin creation via the EngineBehaviour (Dawd.cpp),
    // which is created before the context — hence a pointer the context sets
    inline LoadStatus*& engineLoadStatus()
    {
        static LoadStatus* s = nullptr;
        return s;
    }
}
