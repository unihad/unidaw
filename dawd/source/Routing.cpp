#include "Routing.h"
#include "ClipChain.h"
#include "ClipLevel.h"
#include "ExternalMidi.h"
#include "InstrumentLayers.h"
#include "Automation.h"
#include "Feedback.h"
#include "Sidechain.h"
#include "PluginWindows.h"
#include "PluginSandbox.h"
#include "EngineHelpers.h"
#include "EditLimits.h"

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <unordered_map>

namespace dawd
{
    namespace
    {
        const juce::Identifier roleProp ("dawdRole");       // "module" | "void" | "main" | "group"
        const juce::Identifier typeProp ("dawdType");       // "midi" | "audio" (user track)
        const juce::Identifier moduleProp ("dawdModule");   // module number N = aux bus
        const juce::Identifier classProp ("dawdClass");     // midiFx | instrument | audioFx
        const juce::Identifier nextModuleProp ("dawdNextModule");
        const juce::Identifier nextFeedbackProp ("dawdNextFeedback");
        const juce::Identifier linkProp ("dawdLink");             // link group of linked instances
        const juce::Identifier sendProp ("dawdSend");             // AuxSend is a send (simple mode)
        const juce::Identifier routingVersionProp ("dawdRouting");
        constexpr int routingVersion = 2;
        constexpr int mainBus = 0;   // modules have bus N >= 1
        const juce::Identifier masterProp ("dawdMaster");   // module of the master chain
        const juce::Identifier labelProp ("dawdLabel");     // name of the module (renamePlugin)
        // Input bus of a user track (edge X -> t<i>): AuxReturn at the start of
        // the track, so the signal runs with its clips through fader and chain
        const juce::Identifier inBusProp ("dawdInBus");
        const juce::Identifier freezeBypassProp ("dawdFreezeBypass");   // AuxSend of a frozen track into its layer sum

        bool looksLikeId (const juce::String& s)
        {
            return s == "main" || ((s.startsWithChar ('p') || s.startsWithChar ('t') || s.startsWithChar ('g') || s.startsWithChar ('c')) && s.length() > 1 && s.substring (1).containsOnly ("0123456789"));
        }

        juce::String roleOf (const te::AudioTrack& t)
        {
            return t.state.getProperty (roleProp).toString();
        }

        // Feedback edge in the edit: send (source) and return (target) with
        // the same key
        struct FeedbackEdge
        {
            juce::String from, to;
            FeedbackSendPlugin* send = nullptr;
            FeedbackReturnPlugin* ret = nullptr;
        };

        // Normal edge of the graph
        struct Edge { juce::String from, to; };

        // ---- The remembered routing (ARCHITECTURE.md, routing matrix) ------------
        // What the lookups below derive from the edit, kept until something in the
        // edit changes. Whoever gets a graph holds it: a change replaces it and
        // never touches one that is being read. Functions of this file hand out
        // copies, so a loop may delete what it walks over.
        // Only what the tree of the edit decides belongs in here — no levels:
        // automation and LFOs move them without a change of the tree.
        struct RoutingGraph
        {
            juce::Array<te::AudioTrack*> users, modules, groups;
            std::unordered_map<const te::AudioTrack*, int> userIndex;
            std::unordered_map<int, te::AudioTrack*> moduleByBus, groupByBus;
            std::vector<std::pair<int, juce::String>> busTargets;   // bus, id: modules, groups, tracks with an input
            std::vector<juce::int64> print;                         // only with UNIDAW_ROUTING_CHECK

            // Filled when somebody asks
            struct Fader { te::AudioTrack* track = nullptr; juce::StringArray shared; juce::String instrument; };

            std::map<const te::AudioTrack*, juce::StringArray> targets;
            std::map<const te::AudioTrack*, Fader> faders;
            std::map<const te::AudioTrack*, te::AudioTrack*> groupFaders;
            std::map<juce::String, GroupPath> paths;
            std::optional<std::map<const te::AudioTrack*, te::AudioTrack*>> freezeTracks;
            std::optional<std::vector<Edge>> edges;
            std::optional<std::vector<FeedbackEdge>> feedback;
            std::optional<std::vector<std::pair<juce::String, juce::String>>> sidechains;
        };

        bool checksRouting()
        {
            static const bool on = juce::SystemStats::getEnvironmentVariable ("UNIDAW_ROUTING_CHECK", {}) == "1";
            return on;
        }

        // Everything in the edit a graph is made of, read afresh, as numbers
        // (UNIDAW_ROUTING_CHECK compares it at every lookup)
        std::vector<juce::int64> routingPrint (te::Edit& edit)
        {
            std::vector<juce::int64> print;
            auto add = [&print] (const void* p) { print.push_back ((juce::int64) (juce::pointer_sized_int) p); };

            for (auto* t : te::getAudioTracks (edit))
            {
                add (t);
                add (t->getOutput().getDestinationTrack());

                for (auto* prop : { &roleProp, &typeProp, &moduleProp, &classProp, &inBusProp, &masterProp, &labelProp })
                    print.push_back (t->state.getProperty (*prop).toString().hashCode64());

                for (auto* p : t->pluginList.getPlugins())
                {
                    add (p);
                    print.push_back (p->isSynth() ? 1 : 0);
                    print.push_back ((juce::int64) p->getSidechainSourceID().getRawID());

                    if (auto* send = dynamic_cast<te::AuxSendPlugin*> (p))
                    {
                        print.push_back (send->getBusNumber());
                        print.push_back ((bool) send->state.getProperty (sendProp) ? 1 : 0);
                        print.push_back (send->state.hasProperty (freezeBypassProp) ? 1 : 0);
                    }
                    else if (auto* s = dynamic_cast<FeedbackSendPlugin*> (p))
                        print.push_back (s->key.get());
                    else if (auto* r = dynamic_cast<FeedbackReturnPlugin*> (p))
                        print.push_back (r->key.get());
                    else if (auto* rack = dynamic_cast<te::RackInstance*> (p); rack != nullptr && rack->type != nullptr)
                        for (auto* inner : rack->type->getPlugins())
                            add (inner);
                }
            }

            return print;
        }

        std::shared_ptr<RoutingGraph> buildGraph (te::Edit& edit)
        {
            auto g = std::make_shared<RoutingGraph>();
            auto busOfTrack = [] (const te::AudioTrack& t) { return (int) t.state.getProperty (moduleProp); };

            for (auto* t : te::getAudioTracks (edit))
            {
                const auto role = roleOf (*t);

                if (role.isEmpty())
                {
                    g->userIndex[t] = g->users.size();
                    g->users.add (t);
                }
                else if (role == "module")
                    g->modules.add (t);
                else if (role == "group")
                    g->groups.add (t);
            }

            // Modules by number; group buses (submix, role "group") share the
            // number sequence — the buses must not share one
            for (auto* list : { &g->modules, &g->groups })
                std::sort (list->begin(), list->end(), [&] (auto* a, auto* b) { return busOfTrack (*a) < busOfTrack (*b); });

            for (auto* m : g->modules)
            {
                g->moduleByBus.emplace (busOfTrack (*m), m);
                g->busTargets.push_back ({ busOfTrack (*m), "p" + juce::String (busOfTrack (*m)) });
            }

            for (auto* t : g->groups)
            {
                g->groupByBus.emplace (busOfTrack (*t), t);
                g->busTargets.push_back ({ busOfTrack (*t), "g" + juce::String (busOfTrack (*t)) });
            }

            for (int i = 0; i < g->users.size(); ++i)
                if (auto* t = g->users[i]; t->state.hasProperty (inBusProp) && laneGroupOf (*t) == nullptr)
                    g->busTargets.push_back ({ (int) t->state.getProperty (inBusProp), "t" + juce::String (i) });

            if (checksRouting())
                g->print = routingPrint (edit);

            return g;
        }

        int trackStates (const juce::ValueTree& parent)
        {
            int n = 0;

            for (const auto& c : parent)
                n += c.hasType (te::IDs::TRACK) ? 1 : c.hasType (te::IDs::FOLDERTRACK) ? trackStates (c) : 0;

            return n;
        }

        // The graph of one edit. Every change of its tree makes the graph old,
        // except the properties a fader move writes — a property nobody thought
        // of costs a rebuild, never a wrong routing.
        struct RoutingMemory : juce::ValueTree::Listener
        {
            explicit RoutingMemory (te::Edit& e) : edit (te::makeSafeRef (e)), state (e.state)  { state.addListener (this); }
            ~RoutingMemory() override                                                           { state.removeListener (this); }

            void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier& i) override
            {
                static const juce::Identifier db ("dawdFaderDb"), pan ("dawdFaderPan"), of ("dawdFaderOf");

                if (i != te::IDs::volume && i != te::IDs::pan && i != db && i != pan && i != of)
                    old = true;
            }

            void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override         { old = true; }
            void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override  { old = true; }
            void valueTreeChildOrderChanged (juce::ValueTree&, int, int) override          { old = true; }

            te::SafeSelectable<te::Edit> edit;
            juce::ValueTree state;
            std::atomic<bool> old { true };   // the change may come from another thread, the graph is only used on one
            std::shared_ptr<RoutingGraph> graph;
        };

        RoutingMemory& memoryOf (te::Edit& edit)
        {
            // Never freed: the listeners must not outlive JUCE at exit
            static auto& all = *new std::map<te::Edit*, std::unique_ptr<RoutingMemory>>();
            auto it = all.find (&edit);

            // A new edit can lie at the address of a deleted one
            if (it != all.end() && it->second->edit.get() == &edit && it->second->state == edit.state)
                return *it->second;

            for (auto i = all.begin(); i != all.end();)
                i = i->second->edit.get() == nullptr || i->first == &edit ? all.erase (i) : std::next (i);

            return *(all[&edit] = std::make_unique<RoutingMemory> (edit));
        }

        std::shared_ptr<RoutingGraph> graphOf (te::Edit& edit)
        {
            if (edit.isLoading() || ! juce::MessageManager::existsAndIsCurrentThread())
                return buildGraph (edit);

            auto& m = memoryOf (edit);

            if (m.old.exchange (false) || m.graph == nullptr)
            {
                m.graph = buildGraph (edit);

                // In the middle of a change (tree and track objects differ):
                // nothing would tell when the objects have caught up
                if (trackStates (edit.state) != te::getAudioTracks (edit).size())
                    m.old = true;
            }
            else if (checksRouting() && routingPrint (edit) != m.graph->print)
            {
                std::cerr << "[routing-check] STALE: the song changed, the remembered routing did not" << std::endl;
                std::abort();
            }

            return m.graph;
        }

        te::AudioTrack* trackWithRole (te::Edit& edit, const juce::String& role)
        {
            for (auto* t : te::getAudioTracks (edit))
                if (roleOf (*t) == role)
                    return t;

            return nullptr;
        }

        te::AudioTrack* voidTrack (te::Edit& edit)  { return trackWithRole (edit, "void"); }

        // Level of an edge: linear 0..1 <-> dB at the AuxSend
        float levelToDb (double level)  { return level <= 0.0 ? -100.0f : (float) juce::Decibels::gainToDecibels (level, -100.0); }
        double dbToLevel (float db)     { return db <= -100.0f ? 0.0 : std::round (juce::Decibels::decibelsToGain ((double) db, -100.0) * 10000.0) / 10000.0; }

        te::RackInstance* moduleRack (te::AudioTrack& t)
        {
            for (auto* p : t.pluginList.getPlugins())
                if (auto* r = dynamic_cast<te::RackInstance*> (p))
                    return r;

            return nullptr;
        }

        // Internal plugins of every track (fader, meter) and the routing plugins
        // do not belong to the chain
        bool isInfrastructure (te::Plugin& p)
        {
            return dynamic_cast<te::VolumeAndPanPlugin*> (&p) != nullptr
                || dynamic_cast<te::LevelMeterPlugin*> (&p) != nullptr
                || dynamic_cast<te::AuxSendPlugin*> (&p) != nullptr
                || dynamic_cast<te::AuxReturnPlugin*> (&p) != nullptr
                || dynamic_cast<te::RackInstance*> (&p) != nullptr
                || dynamic_cast<ClipLevelPlugin*> (&p) != nullptr
                || dynamic_cast<LayerFilterPlugin*> (&p) != nullptr;
        }

        bool hasSynth (te::AudioTrack& t)
        {
            for (auto* p : t.pluginList.getPlugins())
                if (p->isSynth())
                    return true;

            return false;
        }

        // Class of an existing plugin (migration)
        juce::String classOfPlugin (te::Plugin& p)
        {
            if (p.isSynth())
                return "instrument";

            if (dynamic_cast<te::MidiModifierPlugin*> (&p) != nullptr
                || dynamic_cast<te::MidiPatchBayPlugin*> (&p) != nullptr)
                return "midiFx";

            return "audioFx";
        }

        juce::Array<te::AudioTrack*> moduleTracks (te::Edit& edit)  { return graphOf (edit)->modules; }
        juce::Array<te::AudioTrack*> groupTracks (te::Edit& edit)   { return graphOf (edit)->groups; }

        bool isGroupId (const juce::String& id)
        {
            return id.startsWithChar ('g') && id.length() > 1 && id.substring (1).containsOnly ("0123456789");
        }

        te::AudioTrack* insertRoutingTrack (te::Edit& edit, const juce::String& role, const juce::String& name)
        {
            auto t = edit.insertNewAudioTrack (te::TrackInsertPoint::getEndOfTracks (edit), nullptr);

            if (t == nullptr)
            {
                noteLimit (LimitKind::tracks);
                return nullptr;
            }

            t->state.setProperty (roleProp, role, nullptr);
            t->setName (name);
            return t.get();
        }

        te::AudioTrack* ensureVoid (te::Edit& edit)
        {
            if (auto* v = voidTrack (edit))
                return v;

            auto* v = insertRoutingTrack (edit, "void", "dawd void");

            // Volume -inf instead of mute: AudioTrack::isMuted (true) inherits the
            // mute of the target — the sends of the sources would go silent too
            if (v != nullptr)
                if (auto* vol = v->getVolumePlugin())
                    vol->setVolumeDb (-100.0f);

            return v;
        }

        juce::ValueTree auxState (const char* type, int bus)
        {
            juce::ValueTree v (te::IDs::PLUGIN);
            v.setProperty (te::IDs::type, type, nullptr);
            v.setProperty (te::IDs::busNum, bus, nullptr);
            return v;
        }

        // Main is a bus like the modules: [AuxReturn bus 0] -> master. So the
        // edge to main also has a level (AuxSend gain).
        te::AudioTrack* ensureMain (te::Edit& edit)
        {
            if (auto* m = trackWithRole (edit, "main"))
                return m;

            auto* m = insertRoutingTrack (edit, "main", "dawd main");

            if (m != nullptr)
            {
                m->setSoloIsolate (true);
                m->pluginList.insertPlugin (auxState (te::AuxReturnPlugin::xmlTypeName, mainBus), 0);
                m->getOutput().setOutputToDefaultDevice (false);
            }

            return m;
        }

        int busOf (const RouteNode& n)
        {
            if (n.kind == "track")
                return n.track->state.hasProperty (inBusProp) ? (int) n.track->state.getProperty (inBusProp) : -1;

            return n.kind == "main" ? mainBus : (int) n.track->state.getProperty (moduleProp);
        }

        te::AuxSendPlugin* sendTo (te::AudioTrack& from, int bus)
        {
            for (auto* p : from.pluginList.getPlugins())
                if (auto* send = dynamic_cast<te::AuxSendPlugin*> (p); send != nullptr && send->getBusNumber() == bus
                                                                       && ! send->state.hasProperty (freezeBypassProp))
                    return send;

            return nullptr;
        }

        // Output of a track or a module: always into the void track — the
        // path to main and to the modules runs via sends
        void parkOutput (te::Edit& edit, te::AudioTrack& t)
        {
            t.getOutput().setOutputToTrack (ensureVoid (edit));
        }

        void addSend (te::AudioTrack& from, int bus, double level, bool asSend = false)
        {
            auto st = auxState (te::AuxSendPlugin::xmlTypeName, bus);

            if (asSend)
                st.setProperty (sendProp, true, nullptr);

            auto p = from.pluginList.insertPlugin (st, -1);

            if (auto* send = dynamic_cast<te::AuxSendPlugin*> (p.get()))
                send->setGainDb (levelToDb (level));
            else
                noteLimit (LimitKind::plugins);
        }

        // Rack of a module whose plugin has a different id than its
        // connections: a preset had overwritten the id of the plugin
        // (sampler from recipes until 2026-10-19) — bend the connections to the
        // plugin, otherwise the module stays silent
        void repairRackPluginIds (te::Edit& edit)
        {
            bool repaired = false;

            for (auto* rack : edit.getRackList().getTypes())
            {
                auto plugins = rack->getPlugins();

                if (plugins.size() != 1)
                    continue;

                const auto id = plugins[0]->itemID;
                juce::Array<te::EditItemID> stale;

                for (auto* c : rack->getConnections())
                    for (auto end : { c->sourceID.get(), c->destID.get() })
                        if (end.isValid() && end != id)
                            stale.addIfNotAlreadyThere (end);

                // only the unambiguous case: exactly one foreign id that does not exist
                if (stale.size() != 1 || te::findPluginForID (edit, stale[0]) != nullptr)
                    continue;

                for (auto* c : rack->getConnections())
                {
                    auto& rc = const_cast<te::RackConnection&> (*c);

                    if (rc.sourceID.get() == stale[0])
                        rc.sourceID = id;

                    if (rc.destID.get() == stale[0])
                        rc.destID = id;
                }

                repaired = true;
            }

            if (repaired)
                edit.restartPlayback();
        }

        // Wrap the plugin of the module in a rack: the RackInstance brings
        // dry/wet for every plugin (also VST3 without a mix knob)
        void wrapInRack (te::Edit& edit, te::AudioTrack& t, te::Plugin& plugin)
        {
            te::Plugin::Array plugins;
            plugins.add (&plugin);
            auto index = t.pluginList.getPlugins().indexOf (&plugin);

            if (auto rack = te::RackType::createTypeToWrapPlugins (plugins, edit))
                t.pluginList.insertPlugin (te::RackInstance::create (*rack), index);
        }

        juce::String nodeIdOf (te::Edit& edit, te::AudioTrack& t)
        {
            if (roleOf (t) == "module")
                return "p" + t.state.getProperty (moduleProp).toString();

            if (roleOf (t) == "group")
                return "g" + t.state.getProperty (moduleProp).toString();

            return trackNodeId (edit, t);
        }

        std::vector<FeedbackEdge> feedbackEdges (te::Edit& edit)
        {
            const auto graph = graphOf (edit);

            if (graph->feedback)
                return *graph->feedback;

            std::map<int, FeedbackEdge> byKey;

            for (auto* t : te::getAudioTracks (edit))
                for (auto* p : t->pluginList.getPlugins())
                {
                    if (auto* s = dynamic_cast<FeedbackSendPlugin*> (p))
                    {
                        auto& e = byKey[s->key.get()];
                        e.send = s;
                        e.from = nodeIdOf (edit, *t);
                    }
                    else if (auto* r = dynamic_cast<FeedbackReturnPlugin*> (p))
                    {
                        auto& e = byKey[r->key.get()];
                        e.ret = r;
                        e.to = nodeIdOf (edit, *t);
                    }
                }

            std::vector<FeedbackEdge> edges;

            for (auto& [k, e] : byKey)
                edges.push_back (e);

            // Modules in order, like the matrix
            std::sort (edges.begin(), edges.end(), [] (auto& a, auto& b)
                       { return a.from != b.from ? a.from < b.from : a.to < b.to; });
            graph->feedback = edges;
            return edges;
        }

        // Clean up half edges (source or target gone, e.g. after treeCompact)
        void pruneFeedback (te::Edit& edit)
        {
            for (auto& e : feedbackEdges (edit))
                if (e.send == nullptr || e.ret == nullptr || e.from.isEmpty() || e.to.isEmpty())
                {
                    if (e.send != nullptr) e.send->deleteFromParent();
                    if (e.ret != nullptr)  e.ret->deleteFromParent();
                }
        }

        const FeedbackEdge* findFeedback (const std::vector<FeedbackEdge>& edges, const juce::String& from, const juce::String& to)
        {
            for (auto& e : edges)
                if (e.from == from && e.to == to && e.send != nullptr && e.ret != nullptr)
                    return &e;

            return nullptr;
        }

        double roundLevel (double v)  { return std::round (v * 10000.0) / 10000.0; }

        // All normal edges of the graph (sources and modules as outputs)
        std::vector<Edge> allEdges (te::Edit& edit)
        {
            const auto graph = graphOf (edit);

            if (graph->edges)
                return *graph->edges;

            std::vector<Edge> edges;
            juce::StringArray outs;
            auto tracks = userTracks (edit);

            for (int i = 0; i < tracks.size(); ++i)
                if (laneGroupOf (*tracks[i]) == nullptr)
                    outs.add ("t" + juce::String (i));

            for (auto* m : moduleTracks (edit))
                outs.add ("p" + m->state.getProperty (moduleProp).toString());

            for (auto* g : groupTracks (edit))
                outs.add ("g" + g->state.getProperty (moduleProp).toString());

            for (auto& from : outs)
                for (auto& to : targetsOf (edit, findRouteNode (edit, from)))
                    edges.push_back ({ from, to });

            graph->edges = edges;
            return edges;
        }

        juce::StringArray inputsOf (const std::vector<Edge>& edges, const juce::String& id)
        {
            juce::StringArray ins;

            for (auto& e : edges)
                if (e.to == id)
                    ins.addIfNotAlreadyThere (e.from);

            return ins;
        }

        juce::StringArray outputsOf (const std::vector<Edge>& edges, const juce::String& id)
        {
            juce::StringArray outs;

            for (auto& e : edges)
                if (e.from == id)
                    outs.add (e.to);

            return outs;
        }

        juce::String classOfModule (te::Edit& edit, const juce::String& id)
        {
            auto* m = id.startsWithChar ('p') ? findModuleTrack (edit, id) : nullptr;
            return m != nullptr ? m->state.getProperty (classProp).toString() : juce::String();
        }

        bool isLayerSum (te::Edit& edit, const juce::String& id)
        {
            auto* m = id.startsWithChar ('p') ? findModuleTrack (edit, id) : nullptr;
            return m != nullptr && dynamic_cast<LayerSumPlugin*> (modulePlugin (*m)) != nullptr;
        }

        // The next module of a layer: its only output that is not a send ("" = none or several)
        juce::String nextInLayer (te::Edit& edit, const std::vector<Edge>& edges, const juce::String& id)
        {
            juce::StringArray outs;

            for (auto& o : outputsOf (edges, id))
                if (! isSendEdge (edit, id, o))
                    outs.add (o);

            return outs.size() == 1 ? outs[0] : juce::String();
        }

        // The stack that runs into a sum; nothing if the graph there is not a
        // plain stack (a layer with a branch, a shared instrument …)
        std::optional<LayerStack> stackAtSum (te::Edit& edit, const std::vector<Edge>& edges, const juce::String& sum)
        {
            LayerStack stack;
            stack.sum = sum;

            for (auto& exit : inputsOf (edges, sum))
            {
                LayerStack::Layer layer;
                juce::StringArray feeders;

                for (auto cur = exit, next = sum;;)
                {
                    if (! cur.startsWithChar ('p') || layer.modules.contains (cur) || isLayerSum (edit, cur)
                        || nextInLayer (edit, edges, cur) != next)
                        return {};

                    layer.modules.insert (0, cur);
                    feeders = inputsOf (edges, cur);

                    if (classOfModule (edit, cur) == "instrument")
                    {
                        layer.id = cur;
                        break;
                    }

                    if (feeders.size() != 1)
                        return {};

                    next = cur;
                    cur = feeders[0];
                }

                const auto feeder = feeders.isEmpty() ? juce::String() : feeders[0];

                if (feeders.size() > 1 || (! stack.layers.empty() && feeder != stack.feeder))
                    return {};

                stack.feeder = feeder;
                stack.layers.push_back (std::move (layer));
            }

            if (stack.layers.empty())
                return {};

            std::sort (stack.layers.begin(), stack.layers.end(), [] (auto& a, auto& b)
                       { return a.id.substring (1).getIntValue() < b.id.substring (1).getIntValue(); });
            return stack;
        }

        // The stack a track or MIDI effect plays
        std::optional<LayerStack> stackBehind (te::Edit& edit, const std::vector<Edge>& edges, const juce::String& feeder)
        {
            for (auto& o : outputsOf (edges, feeder))
            {
                if (classOfModule (edit, o) != "instrument")
                    continue;

                juce::StringArray seen;

                for (auto cur = o; cur.startsWithChar ('p') && ! seen.contains (cur); cur = nextInLayer (edit, edges, cur))
                {
                    if (isLayerSum (edit, cur))
                    {
                        if (auto stack = stackAtSum (edit, edges, cur); stack && stack->feeder == feeder)
                            return stack;

                        break;
                    }

                    seen.add (cur);
                }
            }

            return {};
        }

        std::vector<LayerStack> allStacks (te::Edit& edit, const std::vector<Edge>& edges)
        {
            std::vector<LayerStack> stacks;

            for (auto& id : moduleIds (edit))
                if (isLayerSum (edit, id))
                    if (auto stack = stackAtSum (edit, edges, id))
                        stacks.push_back (*stack);

            return stacks;
        }

        // A chain as elements: a module, or a whole layer stack
        struct ChainUnit
        {
            juce::StringArray in;    // what the element before feeds
            juce::String out;        // what feeds the element after
            juce::StringArray modules;
        };

        std::vector<ChainUnit> chainUnits (const std::vector<LayerStack>& stacks, const juce::StringArray& plugins, juce::String& err)
        {
            std::vector<ChainUnit> units;
            juce::StringArray done;

            for (auto& p : plugins)
            {
                if (done.contains (p))
                    continue;

                auto it = std::find_if (stacks.begin(), stacks.end(), [&p] (auto& st) { return st.contains (p); });

                if (it == stacks.end())
                {
                    units.push_back ({ { p }, p, { p } });
                    continue;
                }

                // The sum alone stands for its stack; a layer alone does not
                if (! plugins.contains (it->sum))
                {
                    err = p + " belongs to the instrument layers " + it->ids().joinIntoString (", ") + juce::String::fromUTF8 (" — they stay together, name their sum ")
                          + it->sum + " in the chain (removeLayer takes one layer out)";
                    return units;
                }

                units.push_back ({ it->ids(), it->sum, it->all() });
                done.addArray (it->all());
            }

            return units;
        }

        // Read the chain of a track from the graph: modules that are fed only by
        // their predecessor, in order. complex collects what the simple mode
        // does not show.
        struct Chain
        {
            juce::StringArray plugins, sends, complex;
            juce::StringArray postSends;   // behind the last module, behind the fader (post-fader send)
            bool toMain = false;
            juce::String toMaster;   // ends in the input of the master chain (module id)
            juce::String toGroup;    // ends in a group (submix) — an end like main, no branch
            std::optional<LayerStack> stack;   // instrument layers, one element of the chain
        };

        Chain deriveChain (te::Edit& edit, const std::vector<Edge>& edges,
                           const std::vector<FeedbackEdge>& fb, const juce::String& trackId)
        {
            Chain c;
            auto cur = trackId;
            juce::StringArray seen { trackId };

            for (;;)
            {
                auto outs = outputsOf (edges, cur);
                juce::StringArray exclusive, sends;

                // Instrument layers: one element, it goes on behind the sum
                if (auto stack = c.stack ? std::nullopt : stackBehind (edit, edges, cur))
                {
                    for (auto& o : outs)
                        if (! stack->ids().contains (o))
                        {
                            if (cur == trackId)
                                c.sends.add (o);
                            else
                                c.complex.addIfNotAlreadyThere ("branch after " + cur);
                        }

                    for (auto& layer : stack->layers)
                        for (auto& m : layer.modules)
                            for (auto& o : outputsOf (edges, m))
                                if (isSendEdge (edit, m, o))
                                    c.complex.addIfNotAlreadyThere ("layer send " + m + " > " + o);

                    c.plugins.addArray (stack->all());
                    seen.addArray (stack->all());
                    cur = stack->sum;
                    c.stack = std::move (stack);
                    continue;
                }

                // Edges marked as a send never belong to the chain
                for (auto& o : outs)
                    if (isSendEdge (edit, cur, o))
                        sends.add (o);
                    else if (o.startsWithChar ('p') && inputsOf (edges, o) == juce::StringArray { cur } && ! seen.contains (o)
                             && ! isMasterModule (edit, o))   // the sum never belongs to the chain of a track
                        exclusive.add (o);

                // First group without a module before it: the end of the chain (like main)
                juce::String groupEnd;

                for (auto& o : outs)
                    if (isGroupId (o) && exclusive.isEmpty() && ! sends.contains (o) && ! outs.contains ("main"))
                        { groupEnd = o; break; }

                if (cur == trackId)
                {
                    for (auto& o : outs)
                    {
                        // Without an own chain directly into the master chain: an
                        // end like main, not a send (2026-10-24, P1d)
                        if (exclusive.isEmpty() && isMasterModule (edit, o) && ! sends.contains (o) && c.toMaster.isEmpty())
                            c.toMaster = o;
                        else if (o != exclusive[0] && o != groupEnd && ! (exclusive.isEmpty() && o == "main" && ! sends.contains (o)))
                            c.sends.add (o);
                    }
                }
                else
                {
                    // Behind the last module, a send into a module is not a
                    // branch but a post-fader send (decision
                    // 2026-10-24): marked always, a normal edge only next to
                    // an end of the chain — main, master chain and groups
                    // are ends, never sends
                    const bool last = exclusive.isEmpty();
                    auto postTarget = [&] (const juce::String& o) { return last && o.startsWithChar ('p') && ! isMasterModule (edit, o); };
                    juce::StringArray loose;

                    for (auto& o : outs)
                        if (sends.contains (o))
                        {
                            if (postTarget (o))
                                c.postSends.add (o);
                            else
                                c.complex.addIfNotAlreadyThere ("send after " + cur);
                        }
                        else if (isMasterModule (edit, o) && exclusive.isEmpty() && c.toMaster.isEmpty())
                            c.toMaster = o;
                        else if (o != "main" && o != groupEnd && ! exclusive.contains (o))
                        {
                            if (postTarget (o))
                                loose.add (o);
                            else
                                c.complex.addIfNotAlreadyThere ("branch after " + cur);
                        }

                    if (! loose.isEmpty())
                    {
                        const bool hasEnd = (outs.contains ("main") && ! sends.contains ("main")) || c.toMaster.isNotEmpty()
                                         || groupEnd.isNotEmpty();

                        if (hasEnd)
                            c.postSends.addArray (loose);
                        else
                            c.complex.addIfNotAlreadyThere ("branch after " + cur);   // the edge is the end
                    }

                    if (! exclusive.isEmpty() && outs.contains ("main"))
                        c.complex.addIfNotAlreadyThere ("branch after " + cur);
                }

                if (exclusive.size() > 1)
                    c.complex.addIfNotAlreadyThere ("parallel plugins after " + cur);

                if (exclusive.isEmpty())
                {
                    c.toMain = outs.contains ("main") && ! sends.contains ("main");
                    c.toGroup = groupEnd;
                    break;
                }

                auto next = exclusive[0];

                if (std::abs (edgeLevel (edit, cur, next) - 1.0) > 0.001)
                    c.complex.addIfNotAlreadyThere ("level " + cur + " > " + next);

                c.plugins.add (next);
                seen.add (next);
                cur = next;
            }

            if (c.toMain && std::abs (edgeLevel (edit, cur, "main") - 1.0) > 0.001)
                c.complex.addIfNotAlreadyThere ("level " + cur + " > main");

            if (c.toGroup.isNotEmpty() && std::abs (edgeLevel (edit, cur, c.toGroup) - 1.0) > 0.001)
                c.complex.addIfNotAlreadyThere ("level " + cur + " > " + c.toGroup);

            for (auto& e : fb)
                if (seen.contains (e.from) || seen.contains (e.to))
                    c.complex.addIfNotAlreadyThere ("feedback " + e.from + " > " + e.to);

            for (auto& [from, to] : sidechainEdges (edit))
                if (seen.contains (from) || seen.contains (to))
                    c.complex.addIfNotAlreadyThere ("sidechain " + from + " > " + to);

            return c;
        }

        // DFS over the edges: does from reach the node target?
        bool reaches (te::Edit& edit, const juce::String& from, const juce::String& target)
        {
            juce::StringArray todo { from }, seen;

            while (! todo.isEmpty())
            {
                auto id = todo[todo.size() - 1];
                todo.remove (todo.size() - 1);

                if (id == target)
                    return true;

                if (seen.contains (id))
                    continue;

                seen.add (id);
                auto n = findRouteNode (edit, id);

                if (n.error.isEmpty())
                {
                    todo.addArray (targetsOf (edit, n));
                    todo.addArray (sidechainTargetsOf (edit, id));   // keys count too
                }
            }

            return false;
        }
    }

    bool isRoutingTrack (const te::AudioTrack& t)
    {
        return roleOf (t).isNotEmpty();
    }

    juce::Array<te::AudioTrack*> userTracks (te::Edit& edit)
    {
        return graphOf (edit)->users;
    }

    te::AudioTrack* freezeTrackOf (te::Edit& edit, const te::AudioTrack& group)
    {
        const auto graph = graphOf (edit);

        if (! graph->freezeTracks)
        {
            graph->freezeTracks.emplace();

            for (auto* t : te::getAudioTracks (edit))
                if (roleOf (*t) == "freeze")
                    graph->freezeTracks->emplace (t->getOutput().getDestinationTrack(), t);
        }

        auto it = graph->freezeTracks->find (&group);
        return it != graph->freezeTracks->end() ? it->second : nullptr;
    }

    te::AudioTrack* addFreezeTrack (te::Edit& edit, te::AudioTrack& group)
    {
        auto* t = insertRoutingTrack (edit, "freeze", "dawd freeze " + group.getName());

        if (t != nullptr)
            t->getOutput().setOutputToTrack (&group);

        return t;
    }

    juce::Array<te::AudioTrack*> clipTracks (te::Edit& edit)
    {
        juce::Array<te::AudioTrack*> tracks;

        for (auto* t : te::getAudioTracks (edit))
            if (! isRoutingTrack (*t) || roleOf (*t) == "freeze")
                tracks.add (t);

        return tracks;
    }

    juce::StringArray ownChainOf (te::Edit& edit, const juce::String& trackId, juce::StringArray& complex,
                                  juce::StringArray& sends, juce::StringArray* postSends)
    {
        auto c = deriveChain (edit, allEdges (edit), feedbackEdges (edit), trackId);
        complex = c.complex;
        sends = c.sends;

        if (postSends != nullptr)
            *postSends = c.postSends;

        return c.plugins;
    }

    te::AudioTrack* appendUserTrack (te::Edit& edit)
    {
        // Before the first routing track: the user tracks stay in front
        te::AudioTrack* firstRouting = nullptr;

        for (auto* t : te::getAudioTracks (edit))
            if (isRoutingTrack (*t))
                { firstRouting = t; break; }

        auto t = edit.insertNewAudioTrack (firstRouting != nullptr ? te::TrackInsertPoint (*firstRouting, true)
                                                                   : te::TrackInsertPoint::getEndOfTracks (edit),
                                           nullptr);

        if (t == nullptr)
        {
            noteLimit (LimitKind::tracks);
            return nullptr;
        }

        // Name "Track N": counts the tracks without their lanes, stored so that it
        // stays. A song from before 2026-12-30 has tracks without a stored name
        // (the engine shows their position): they keep the one they show.
        juce::StringArray names;

        for (auto* u : userTracks (edit))
            if (u != t.get() && laneGroupOf (*u) == nullptr)
            {
                names.add (u->getName());
                u->setName (names[names.size() - 1]);
            }

        int number = names.size() + 1;

        while (names.contains ("Track " + juce::String (number), true))
            ++number;

        t->setName ("Track " + juce::String (number));
        t->state.setProperty (typeProp, "audio", nullptr);
        parkOutput (edit, *t);

        // If there is a master chain, the new track runs into its input
        auto entry = mainEntry (edit);
        auto* entryTrack = entry == "main" ? nullptr : findModuleTrack (edit, entry);
        addSend (*t, entryTrack != nullptr ? (int) entryTrack->state.getProperty (moduleProp) : mainBus, 1.0);
        return t.get();
    }

    te::AudioTrack* laneGroupOf (const te::AudioTrack& t)
    {
        auto* dest = t.getOutput().getDestinationTrack();
        return dest != nullptr && ! isRoutingTrack (*dest) ? dest : nullptr;
    }

    bool isMidiTrack (const te::AudioTrack& t)
    {
        auto type = t.state.getProperty (typeProp).toString();

        if (type.isNotEmpty())
            return type == "midi";

        return hasSynth (const_cast<te::AudioTrack&> (t));
    }

    void setTrackType (te::Edit& edit, te::AudioTrack& t, bool midi)
    {
        t.state.setProperty (typeProp, midi ? "midi" : "audio", nullptr);

        auto node = findRouteNode (edit, trackNodeId (edit, t));

        if (node.error.isNotEmpty())
            return;

        for (auto& to : targetsOf (edit, node))
            if (findRouteNode (edit, to).in != node.out)
                disconnectNodes (edit, node.id, to);

        // Edges into the track: only the signal of its new type
        for (auto& [from, to] : routingEdges (edit))
            if (to == node.id && findRouteNode (edit, from).out != node.out)
                disconnectNodes (edit, from, to);
    }

    bool isValidPluginClass (const juce::String& cls)
    {
        return cls == "midiFx" || cls == "instrument" || cls == "audioFx";
    }

    juce::String classInput (const juce::String& cls)
    {
        return cls == "audioFx" ? "audio" : "midi";
    }

    juce::String classOutput (const juce::String& cls)
    {
        return cls == "midiFx" ? "midi" : "audio";
    }

    juce::String trackNodeId (te::Edit& edit, const te::AudioTrack& t)
    {
        const auto graph = graphOf (edit);
        auto it = graph->userIndex.find (&t);
        return it == graph->userIndex.end() ? juce::String() : "t" + juce::String (it->second);
    }

    namespace
    {
        // Fader carrier: which track a module (or the track itself) carries as
        // fader; tracks that share an instrument share its fader ("t0,t4").
        // The track remembers the last value in case its carrier is deleted
        const juce::Identifier faderOfProp ("dawdFaderOf"), faderDbProp ("dawdFaderDb"), faderPanProp ("dawdFaderPan");

        juce::StringArray faderOwners (const te::AudioTrack& carrier)
        {
            return juce::StringArray::fromTokens (carrier.state.getProperty (faderOfProp).toString(), ",", "");
        }

        void setFaderOwners (te::AudioTrack& carrier, const juce::StringArray& owners)
        {
            if (owners.isEmpty())
                carrier.state.removeProperty (faderOfProp, nullptr);
            else
                carrier.state.setProperty (faderOfProp, owners.joinIntoString (","), nullptr);
        }

        // Location before the chain (until 2026-10-21 the only one): the audio track
        // itself, for MIDI tracks the first instrument in the routing
        te::AudioTrack* preChainFader (te::Edit& edit, te::AudioTrack& track, juce::StringArray* sharedWith, juce::String* instrumentId)
        {
            auto* group = laneGroupOf (track) != nullptr ? laneGroupOf (track) : &track;

            if (! isMidiTrack (*group))
                return &track;

            auto self = trackNodeId (edit, *group);
            juce::StringArray queue = targetsOf (edit, findRouteNode (edit, self)), seen;

            while (! queue.isEmpty())
            {
                auto id = queue[0];
                queue.remove (0);

                if (seen.contains (id))
                    continue;

                seen.add (id);
                auto* m = findModuleTrack (edit, id);

                if (m == nullptr)
                    continue;

                auto cls = m->state.getProperty (classProp).toString();

                if (cls == "instrument")
                {
                    if (instrumentId != nullptr)
                        *instrumentId = id;

                    if (sharedWith != nullptr)
                        for (auto& [from, to] : routingEdges (edit))
                            if (to == id && from != self && ! seen.contains (from))
                                sharedWith->addIfNotAlreadyThere (from);

                    return m;
                }

                if (cls == "midiFx")
                    queue.addArray (targetsOf (edit, findRouteNode (edit, id)));
            }

            return nullptr;
        }

        te::AudioTrack* deriveFader (te::Edit& edit, te::AudioTrack& track, juce::StringArray* sharedWith, juce::String* instrumentId)
        {
            auto* pre = preChainFader (edit, track, sharedWith, instrumentId);
            auto* group = laneGroupOf (track) != nullptr ? laneGroupOf (track) : &track;

            if (group != &track && ! isMidiTrack (*group))
                return pre;

            auto c = deriveChain (edit, allEdges (edit), feedbackEdges (edit), trackNodeId (edit, *group));

            for (auto& x : c.complex)
                if (x.startsWith ("branch") || x.startsWith ("parallel") || x.startsWith ("send after"))
                    return c.stack ? findModuleTrack (edit, c.stack->sum) : pre;   // layers: never at one of them

            if (c.plugins.isEmpty())
                return pre;

            auto* last = findModuleTrack (edit, c.plugins[c.plugins.size() - 1]);

            if (last == nullptr || last->state.getProperty (classProp).toString() == "midiFx")
                return pre;

            // MIDI track: only if its instrument lies in its own chain
            if (isMidiTrack (*group))
            {
                bool ownInstrument = false;

                for (auto& id : c.plugins)
                    ownInstrument = ownInstrument || findRouteNode (edit, id).cls == "instrument";

                if (! ownInstrument)
                    return pre;
            }

            return last;
        }

        void moveCurve (te::AutomatableParameter& from, te::AutomatableParameter& to)
        {
            auto& a = from.getCurve();

            if (a.getNumPoints() == 0)
                return;

            auto& b = to.getCurve();
            b.clear (nullptr);

            for (int i = 0; i < a.getNumPoints(); ++i)
                b.addPoint (a.getPointTime (i), a.getPointValue (i), a.getPointCurve (i), nullptr);

            a.clear (nullptr);
        }

        // Level, pan and their automation (curve and LFO) from one fader to another;
        // the old one is neutral afterwards
        void moveFader (te::VolumeAndPanPlugin& from, te::VolumeAndPanPlugin& to)
        {
            settleModifierBase (*from.volParam);
            settleModifierBase (*from.panParam);
            // The set value, not getVolumeDb()/getPan(): during playback the
            // audio thread writes the modifier value back into the current
            // value as soon as the modifier is on again (2026-12-09: in the
            // full suite the fader took -5.22 dB of the LFO along)
            to.setVolumeDb ((float) faderSetDb (from));
            to.setPan ((float) faderSetPan (from));
            moveCurve (*from.volParam, *to.volParam);
            moveCurve (*from.panParam, *to.panParam);
            moveModifier (from.edit, *from.volParam, *to.volParam);
            moveModifier (from.edit, *from.panParam, *to.panParam);
            from.setVolumeDb (0.0f);
            from.setPan (0.0f);
        }

        // A module that carries the fader of a track is deleted: the
        // fader parks with its automation on the track itself, syncFaders then moves
        // it to the new location
        void parkFader (te::Edit& edit, te::AudioTrack& module)
        {
            const auto marked = faderOwners (module);

            auto owners = userTracks (edit);
            owners.addArray (groupTracks (edit));   // the fader of a group behind its chain

            // Shared fader: the first track takes it, the others have their last value
            for (auto* t : owners)
                if (const auto id = nodeIdOf (edit, *t); marked.contains (id))
                    if (auto* from = module.getVolumePlugin(); from != nullptr && t->getVolumePlugin() != nullptr)
                    {
                        moveFader (*from, *t->getVolumePlugin());
                        setFaderOwners (module, {});
                        setFaderOwners (*t, { id });
                        return;
                    }
        }
    }

    // The fader sits after the chain, like the channel fader after the inserts
    // (decision 2026-10-21; field tests 1h, 1k, 1m: a limiter
    // in the chain compensated the fader before it): at the last module of the own
    // chain. Without an own chain, with branches or a shared instrument:
    // the location before. A send behind the last module is not a branch
    // (deriveChain: postSends) — it leaves behind the fader (decision
    // 2026-10-24). Audio lanes keep their own fader.
    te::AudioTrack* faderTrackOf (te::Edit& edit, te::AudioTrack& track, juce::StringArray* sharedWith, juce::String* instrumentId)
    {
        const auto graph = graphOf (edit);
        auto it = graph->faders.find (&track);

        if (it == graph->faders.end())
        {
            RoutingGraph::Fader f;
            f.track = deriveFader (edit, track, &f.shared, &f.instrument);
            it = graph->faders.emplace (&track, std::move (f)).first;
        }

        if (sharedWith != nullptr)
            for (auto& id : it->second.shared)
                sharedWith->addIfNotAlreadyThere (id);

        if (instrumentId != nullptr && it->second.instrument.isNotEmpty())
            *instrumentId = it->second.instrument;

        return it->second.track;
    }

    juce::String faderIdOf (te::Edit& edit, te::AudioTrack& fader)
    {
        return nodeIdOf (edit, fader);
    }

    te::AudioTrack* groupFaderOf (te::Edit& edit, te::AudioTrack& group)
    {
        const auto graph = graphOf (edit);

        if (auto it = graph->groupFaders.find (&group); it != graph->groupFaders.end())
            return it->second;

        // As for the tracks: at the last module of the group's own chain,
        // without a chain or with branches at the group bus itself
        auto& fader = graph->groupFaders[&group];
        fader = &group;
        auto c = deriveChain (edit, allEdges (edit), feedbackEdges (edit), nodeIdOf (edit, group));

        for (auto& x : c.complex)
            if (x.startsWith ("branch") || x.startsWith ("parallel") || x.startsWith ("send after"))
                return fader;

        auto* last = c.plugins.isEmpty() ? nullptr : findModuleTrack (edit, c.plugins[c.plugins.size() - 1]);

        if (last != nullptr && last->state.getProperty (classProp).toString() == "audioFx")
            fader = last;

        return fader;
    }

    void syncFaders (te::Edit& edit)
    {
        auto users = userTracks (edit);
        auto mods = moduleTracks (edit);

        // Tracks (t<i>) and groups (g<N>): the location before the chain is the track
        // or the group bus
        std::vector<std::pair<te::AudioTrack*, te::AudioTrack*>> owners;   // carrier, fader location

        for (auto* t : users)
            if (laneGroupOf (*t) == nullptr)
                owners.push_back ({ t, faderTrackOf (edit, *t) });

        for (auto* g : groupTracks (edit))
            owners.push_back ({ g, groupFaderOf (edit, *g) });

        // Marks as they were before this run; the new ones are written at the end
        juce::Array<te::AudioTrack*> carriers (mods);

        for (auto& o : owners)
            carriers.add (o.first);

        std::map<te::AudioTrack*, juce::StringArray> before, after;

        for (auto* c : carriers)
            before[c] = faderOwners (*c);

        juce::Array<te::AudioTrack*> settled, left;   // fader is in place, fader has moved away

        // Another track that shares this fader keeps it there
        auto staysForOther = [&] (te::AudioTrack* carrier, te::AudioTrack* self)
        {
            if (settled.contains (carrier))
                return true;

            for (auto [t, at] : owners)
                if (t != self && at == carrier && before[carrier].contains (nodeIdOf (edit, *t)))
                    return true;

            return false;
        };

        for (auto [t, at] : owners)
        {
            auto* atVol = at != nullptr ? at->getVolumePlugin() : nullptr;

            if (atVol == nullptr)
                continue;

            const auto self = nodeIdOf (edit, *t);
            te::AudioTrack* holder = before[t].contains (self) ? t : nullptr;

            for (auto* m : mods)
                if (before[m].contains (self))
                    holder = m;

            // Old projects and new tracks: the value lies at the location before the chain
            if (holder == nullptr && ! t->state.hasProperty (faderDbProp))
                holder = roleOf (*t) == "group" ? t : preChainFader (edit, *t, nullptr, nullptr);

            if (holder != at)
            {
                auto* hv = holder != nullptr ? holder->getVolumePlugin() : nullptr;

                if (hv != nullptr && ! left.contains (holder) && ! staysForOther (holder, t))
                {
                    moveFader (*hv, *atVol);
                    left.add (holder);
                }
                else if (t->state.hasProperty (faderDbProp) && ! staysForOther (at, t))
                {
                    // Carrier deleted (removePlugin, pickInstrument) or kept by
                    // the tracks that still share it: last value
                    atVol->setVolumeDb ((float) (double) t->state.getProperty (faderDbProp));
                    atVol->setPan ((float) (double) t->state.getProperty (faderPanProp, 0.0));
                }
            }

            settled.addIfNotAlreadyThere (at);

            // Even if the fader already sits at the right location (new track):
            // without a carrier mark the next run took the location as deleted
            // and reset the first trackMix to the old value
            after[at].add (self);
        }

        for (auto [t, at] : owners)
        {
            if (auto* atVol = at != nullptr ? at->getVolumePlugin() : nullptr)
            {
                // Fallback value: the set value, not the LFO state
                // (2026-10-30: stopped in the trough, -100 dB stood here)
                t->state.setProperty (faderDbProp, faderSetDb (*atVol), nullptr);
                t->state.setProperty (faderPanProp, faderSetPan (*atVol), nullptr);
                continue;
            }

            // MIDI track without instrument: its fader waits where it was
            const auto self = nodeIdOf (edit, *t);

            for (auto* c : carriers)
                if (before[c].contains (self) && ! left.contains (c))
                    after[c].add (self);
        }

        for (auto* c : carriers)
            setFaderOwners (*c, after[c]);
    }

    void deleteTracks (te::Edit& edit, const juce::Array<te::AudioTrack*>& doomed)
    {
        // The marks name tracks by index: the tracks behind a deleted one move up
        const auto old = userTracks (edit);
        auto carriers = moduleTracks (edit);
        carriers.addArray (old);
        std::map<te::AudioTrack*, juce::Array<te::AudioTrack*>> marked;

        for (auto* c : carriers)
            if (! doomed.contains (c))
                for (auto& id : faderOwners (*c))
                    if (id.startsWithChar ('t'))
                        if (auto* t = old[id.substring (1).getIntValue()]; t != nullptr && ! doomed.contains (t))
                            marked[c].add (t);

        for (auto* t : doomed)
            edit.deleteTrack (t);

        for (auto* c : carriers)
        {
            if (doomed.contains (c))
                continue;

            juce::StringArray ids;

            for (auto& id : faderOwners (*c))
                if (! id.startsWithChar ('t'))
                    ids.add (id);

            for (auto* t : marked[c])
                ids.add (trackNodeId (edit, *t));

            setFaderOwners (*c, ids);
        }
    }

    juce::String moduleLabel (te::AudioTrack& t)
    {
        return t.state.getProperty (labelProp).toString();
    }

    juce::String checkModuleLabel (te::Edit& edit, const juce::String& id, const juce::String& label)
    {
        auto l = label.trim();

        if (l.isEmpty())
            return {};

        if (l.length() > 40)
            return "name too long (max 40 characters)";

        if (looksLikeId (l))
            return "name must not look like an id (p3, t0, main)";

        // Modules and groups share the names — a name is an address
        auto named = moduleTracks (edit);
        named.addArray (groupTracks (edit));

        for (auto* m : named)
            if (m->state.getProperty (labelProp).toString().equalsIgnoreCase (l) && nodeIdOf (edit, *m) != id)
                return "name already used by " + nodeIdOf (edit, *m);

        // Clip plugins (ClipChain.h) share the names too
        if (auto* cp = findClipPlugin (edit, l))
            return "name already used by " + clipPluginId (*cp);

        return {};
    }

    void setModuleLabel (te::AudioTrack& t, const juce::String& label)
    {
        if (label.trim().isEmpty())
            t.state.removeProperty (labelProp, nullptr);
        else
            t.state.setProperty (labelProp, label.trim(), nullptr);
    }

    juce::String moduleIdFor (te::Edit& edit, const juce::String& ref)
    {
        if (auto* m = findModuleTrack (edit, ref))
            return "p" + m->state.getProperty (moduleProp).toString();

        return {};
    }

    juce::String pluginDisplayName (te::Plugin& p)
    {
        if (dynamic_cast<te::LowPassPlugin*> (&p) != nullptr)
            return "Low Pass";

        if (dynamic_cast<te::EqualiserPlugin*> (&p) != nullptr)
            return "Equaliser";

        return p.getName();
    }

    std::map<juce::String, juce::String> nodeNames (te::Edit& edit)
    {
        std::map<juce::String, juce::String> names { { "main", "Main" } };
        auto tracks = userTracks (edit);

        for (int i = 0; i < tracks.size(); ++i)
            names["t" + juce::String (i)] = tracks[i]->getName();

        for (auto* g : groupTracks (edit))
            names[nodeIdOf (edit, *g)] = moduleLabel (*g);

        // Labels are unique, plugin names are not
        std::map<juce::String, juce::StringArray> unnamed;   // plugin name -> ids
        auto add = [&] (const juce::String& id, const juce::String& label, te::Plugin* p)
        {
            names[id] = label.isNotEmpty() ? label : p != nullptr ? pluginDisplayName (*p) : id;

            if (label.isEmpty())
                unnamed[names[id]].add (id);
        };

        for (auto* m : moduleTracks (edit))
            add ("p" + m->state.getProperty (moduleProp).toString(), moduleLabel (*m), modulePlugin (*m));

        for (auto& id : clipPluginIds (edit))
            if (auto* p = findClipPlugin (edit, id))
                add (id, clipPluginLabel (*p), p);

        for (auto& [name, ids] : unnamed)
            if (ids.size() > 1)
                for (auto& id : ids)
                    names[id] = name + " (" + id + ")";

        return names;
    }

    // A plugin name is no address (two modules can hold the same plugin):
    // the way to the modules with that plugin for "no such node", else ""
    juce::String pluginNameHint (te::Edit& edit, const juce::String& name)
    {
        juce::StringArray found;
        juce::String firstId;

        for (auto* m : moduleTracks (edit))
            if (auto* p = modulePlugin (*m); p != nullptr && pluginDisplayName (*p).equalsIgnoreCase (name.trim()))
            {
                auto id = "p" + m->state.getProperty (moduleProp).toString();
                auto label = moduleLabel (*m);

                if (firstId.isEmpty())
                    firstId = id;

                found.add (label.isEmpty() ? id : id + " (" + label + ")");
            }

        if (found.isEmpty())
            return {};

        return juce::String::fromUTF8 (" — a plugin name is no address, this plugin is ") + found.joinIntoString (", ")
             + "; use the id or a module name (label), set with renamePlugin {plugin: \"" + firstId + "\", name}";
    }

    RouteNode findRouteNode (te::Edit& edit, const juce::String& idIn)
    {
        // A module name stands for its id
        auto id = idIn;

        if (! looksLikeId (id))
        {
            if (auto mid = moduleIdFor (edit, id); mid.isNotEmpty())
                id = mid;
            else if (auto gid = groupIdFor (edit, id); gid.isNotEmpty())
                id = gid;
        }

        RouteNode n;
        n.id = id;

        if (id == "main")
        {
            n.kind = "main";
            n.in = "audio";
            return n;
        }

        auto num = id.substring (1);

        if (id.length() < 2 || ! num.containsOnly ("0123456789"))
        {
            n.error = "no such node: " + id + pluginNameHint (edit, id);
            return n;
        }

        if (id.startsWithChar ('t'))
        {
            auto tracks = userTracks (edit);
            auto idx = num.getIntValue();

            if (idx >= tracks.size())
            {
                n.error = "no such node: " + id;
                return n;
            }

            n.kind = "track";
            n.track = tracks[idx];
            n.out = isMidiTrack (*n.track) ? "midi" : "audio";
            n.in = n.out;   // edges into the track: its own signal type

            if (auto* g = laneGroupOf (*n.track))
                n.error = id + juce::String::fromUTF8 (" is a lane — route its track t") + juce::String (tracks.indexOf (g));

            return n;
        }

        if (id.startsWithChar ('g'))
        {
            if (auto* t = findGroupTrack (edit, id))
            {
                n.kind = "group";
                n.track = t;
                n.in = "audio";
                n.out = "audio";
                return n;
            }
        }

        if (id.startsWithChar ('p'))
        {
            if (auto* t = findModuleTrack (edit, id))
            {
                n.kind = "plugin";
                n.track = t;
                n.cls = t->state.getProperty (classProp).toString();
                n.in = classInput (n.cls);
                n.out = classOutput (n.cls);
                return n;
            }
        }

        n.error = "no such node: " + id;
        return n;
    }

    juce::StringArray targetsOf (te::Edit& edit, const RouteNode& node)
    {
        juce::StringArray targets;

        if (node.track == nullptr)
            return targets;

        const auto graph = graphOf (edit);

        if (auto it = graph->targets.find (node.track); it != graph->targets.end())
            return it->second;

        juce::Array<int> buses;

        for (auto* p : node.track->pluginList.getPlugins())
            if (auto* send = dynamic_cast<te::AuxSendPlugin*> (p); send != nullptr && ! send->state.hasProperty (freezeBypassProp))
                buses.addIfNotAlreadyThere (send->getBusNumber());

        // Modules, groups, tracks with an input bus, main
        for (auto& [bus, id] : graph->busTargets)
            if (buses.contains (bus))
                targets.add (id);

        if (buses.contains (mainBus))
            targets.add ("main");

        graph->targets[node.track] = targets;
        return targets;
    }

    namespace
    {
        // edgeError with an exchangeable loop check: routingState asks
        // ~1000 cells and computes the reachability for that once in advance
        juce::String edgeErrorWith (const RouteNode& from, const RouteNode& to,
                                    const std::function<bool (const juce::String&, const juce::String&)>& reachesFn)
        {
            if (from.error.isNotEmpty())
                return from.error;

            if (to.error.isNotEmpty())
                return to.error;

            if (from.kind == "main")
                return "main has no output";

            if (from.id == to.id)
                return "would create a loop";

            // Track as target: the signal enters the track before its fader
            // and chain — MIDI into a MIDI track, audio into an audio track
            if (to.kind == "track" && from.out != to.in)
                return from.out == "midi" ? "midi cannot enter an audio track" : "audio cannot enter a midi track";

            if (from.out == "midi" && to.in == "audio")
                return to.kind == "main" ? "midi cannot reach main" : "midi needs an instrument or midi fx";

            if (from.out == "audio" && to.in == "midi")
                return "audio cannot enter a midi plugin";

            if (reachesFn (to.id, from.id))
                return "would create a loop";

            return {};
        }
    }

    juce::String trackInputError (te::Edit& edit, const RouteNode& to)
    {
        if (to.kind != "track" || to.track == nullptr || freezeTrackOf (edit, *to.track) == nullptr)
            return {};

        return "track " + to.id.substring (1) + " (" + to.track->getName() + ") is frozen; unfreeze it first (freezeTrack {track, on: false})";
    }

    juce::String edgeError (te::Edit& edit, const RouteNode& from, const RouteNode& to)
    {
        if (auto err = edgeErrorWith (from, to, [&edit] (const juce::String& a, const juce::String& b) { return reaches (edit, a, b); });
            err.isNotEmpty())
            return err;

        return trackInputError (edit, to);
    }

    bool isSendEdge (te::Edit& edit, const juce::String& fromId, const juce::String& toId)
    {
        auto from = findRouteNode (edit, fromId);
        auto to = findRouteNode (edit, toId);

        if (from.track == nullptr || to.error.isNotEmpty() || busOf (to) < 0)
            return false;

        auto* send = sendTo (*from.track, busOf (to));
        return send != nullptr && (bool) send->state.getProperty (sendProp, false);
    }

    juce::String connectNodes (te::Edit& edit, const juce::String& fromId, const juce::String& toId, double level,
                               bool asSend)
    {
        auto from = findRouteNode (edit, fromId);
        auto to = findRouteNode (edit, toId);

        if (auto err = edgeError (edit, from, to); err.isNotEmpty())
            return err;

        if (targetsOf (edit, from).contains (toId))
            return "already connected";

        if (level < 0.0 || level > 1.0)
            return "level must be 0..1";

        if (to.kind == "track" && busOf (to) < 0)
            ensureTrackInput (edit, *to.track);

        addSend (*from.track, busOf (to), level, asSend);
        return {};
    }

    juce::String setEdgeLevel (te::Edit& edit, const juce::String& fromId, const juce::String& toId, double level)
    {
        auto from = findRouteNode (edit, fromId);
        auto to = findRouteNode (edit, toId);

        if (from.error.isNotEmpty())
            return from.error;

        if (to.error.isNotEmpty())
            return to.error;

        if (level < 0.0 || level > 1.0)
            return "level must be 0..1";

        auto* send = from.track != nullptr && busOf (to) >= 0 ? sendTo (*from.track, busOf (to)) : nullptr;

        if (send == nullptr)
            return "not connected";

        send->setGainDb (levelToDb (level));
        return {};
    }

    double edgeLevel (te::Edit& edit, const juce::String& fromId, const juce::String& toId)
    {
        auto from = findRouteNode (edit, fromId);
        auto to = findRouteNode (edit, toId);

        if (from.track == nullptr || to.error.isNotEmpty() || busOf (to) < 0)
            return 0.0;

        auto* send = sendTo (*from.track, busOf (to));
        return send != nullptr ? dbToLevel (send->getGainDb()) : 0.0;
    }

    juce::String disconnectNodes (te::Edit& edit, const juce::String& fromId, const juce::String& toId)
    {
        auto from = findRouteNode (edit, fromId);
        auto to = findRouteNode (edit, toId);

        // A lane has no edges — its error applies here too
        if (from.error.isNotEmpty())
            return from.error;

        if (to.error.isNotEmpty())
            return to.error;

        if (! targetsOf (edit, from).contains (toId))
            return "not connected";

        auto bus = busOf (to);

        for (auto* p : from.track->pluginList.getPlugins())
            if (auto* send = dynamic_cast<te::AuxSendPlugin*> (p); send != nullptr && send->getBusNumber() == bus)
                p->deleteFromParent();

        return {};
    }

    namespace
    {
        int allocateBus (te::Edit& edit)
        {
            auto n = juce::jmax (1, (int) edit.state.getProperty (nextModuleProp, 1));

            // Highest existing number + 1 — ids are never reused,
            // even if the field is missing (the actions at the node name them); the
            // group buses count too (shared bus numbers)
            auto buses = moduleTracks (edit);
            buses.addArray (groupTracks (edit));

            for (auto* m : buses)
                n = juce::jmax (n, (int) m->state.getProperty (moduleProp) + 1);

            for (auto* t : userTracks (edit))
                if (t->state.hasProperty (inBusProp))
                    n = juce::jmax (n, (int) t->state.getProperty (inBusProp) + 1);

            edit.state.setProperty (nextModuleProp, n + 1, nullptr);
            return n;
        }
    }

    void ensureTrackInput (te::Edit& edit, te::AudioTrack& track)
    {
        if (track.state.hasProperty (inBusProp))
            return;

        auto n = allocateBus (edit);
        track.state.setProperty (inBusProp, n, nullptr);
        track.pluginList.insertPlugin (auxState (te::AuxReturnPlugin::xmlTypeName, n), 0);
    }

    juce::String addPluginModule (te::Edit& edit, const juce::ValueTree& pluginState, const juce::String& cls)
    {
        auto n = allocateBus (edit);
        auto* t = insertRoutingTrack (edit, "module", "p" + juce::String (n));

        if (t == nullptr)
            return {};

        t->state.setProperty (moduleProp, n, nullptr);
        t->state.setProperty (classProp, cls, nullptr);

        // Solo of a source must not mute the modules
        t->setSoloIsolate (true);

        t->pluginList.insertPlugin (auxState (te::AuxReturnPlugin::xmlTypeName, n), 0);
        auto plugin = t->pluginList.insertPlugin (pluginState, 1);

        if (plugin == nullptr)
        {
            edit.deleteTrack (t);
            return {};
        }

        t->setName (plugin->getName());
        wrapInRack (edit, *t, *plugin);
        parkOutput (edit, *t);
        return "p" + juce::String (n);
    }

    void markMasterModule (te::Edit& edit, const juce::String& id)
    {
        if (auto* m = findModuleTrack (edit, id))
            m->state.setProperty (masterProp, true, nullptr);
    }

    bool isMasterModule (te::Edit& edit, const juce::String& id)
    {
        auto* m = findModuleTrack (edit, id);
        return m != nullptr && (bool) m->state.getProperty (masterProp, false);
    }

    juce::StringArray masterModules (te::Edit& edit)
    {
        juce::StringArray masters;

        for (auto* m : moduleTracks (edit))
            if ((bool) m->state.getProperty (masterProp, false))
                masters.add ("p" + m->state.getProperty (moduleProp).toString());

        return masters;
    }

    juce::String mainEntry (te::Edit& edit)
    {
        auto masters = masterModules (edit);

        if (masters.isEmpty())
            return "main";

        auto edges = allEdges (edit);
        juce::StringArray heads;

        // Head = master module without master input that reaches main via
        // master modules (or directly)
        for (auto& m : masters)
        {
            bool fedByMaster = false;

            for (auto& in : inputsOf (edges, m))
                fedByMaster = fedByMaster || masters.contains (in);

            if (fedByMaster)
                continue;

            auto cur = m;

            for (int guard = 0; guard <= masters.size() && cur != "main"; ++guard)
            {
                juce::String next;

                for (auto& e : edges)
                    if (e.from == cur && (e.to == "main" || masters.contains (e.to)))
                        { next = e.to; break; }

                if (next.isEmpty())
                    break;

                cur = next;
            }

            if (cur == "main")
                heads.add (m);
        }

        return heads.size() == 1 ? heads[0] : juce::String ("main");
    }

    te::AudioTrack* findModuleTrack (te::Edit& edit, const juce::String& id)
    {
        auto num = id.substring (1);

        if (! id.startsWithChar ('p') || num.isEmpty() || ! num.containsOnly ("0123456789"))
        {
            // name instead of id
            if (id.trim().isEmpty() || looksLikeId (id))
                return nullptr;

            for (auto* m : moduleTracks (edit))
                if (m->state.getProperty (labelProp).toString().equalsIgnoreCase (id.trim()))
                    return m;

            return nullptr;
        }

        const auto graph = graphOf (edit);
        auto it = graph->moduleByBus.find (num.getIntValue());
        return it != graph->moduleByBus.end() ? it->second : nullptr;
    }

    te::Plugin* modulePlugin (te::AudioTrack& t)
    {
        if (auto* rack = moduleRack (t); rack != nullptr && rack->type != nullptr)
            for (auto* p : rack->type->getPlugins())
                return p;

        for (auto* p : t.pluginList.getPlugins())
            if (! isInfrastructure (*p))
                return p;

        return nullptr;
    }

    double moduleWet (te::AudioTrack& t)
    {
        auto* rack = moduleRack (t);
        return rack != nullptr ? std::round (rack->wetGain->getCurrentValue() * 10000.0) / 10000.0 : 1.0;
    }

    juce::String setModuleWet (te::Edit& edit, const juce::String& id, double wet)
    {
        auto* t = findModuleTrack (edit, id);

        if (t == nullptr)
            return "no such plugin: " + id;

        if (t->state.getProperty (classProp).toString() == "midiFx")
            return "midi plugins have no wet/dry";

        if (wet < 0.0 || wet > 1.0)
            return "wet must be 0..1";

        auto* rack = moduleRack (*t);

        if (rack == nullptr)
            return "plugin has no rack";

        // One knob like on the synth: wet = share through the plugin, the rest
        // goes on dry
        rack->wetGain->setParameter ((float) wet, juce::sendNotification);
        rack->dryGain->setParameter ((float) (1.0 - wet), juce::sendNotification);
        return {};
    }

    bool removePluginModule (te::Edit& edit, const juce::String& id)
    {
        auto* t = findModuleTrack (edit, id);

        if (t == nullptr)
            return false;

        parkFader (edit, *t);
        auto bus = (int) t->state.getProperty (moduleProp);

        for (auto* other : te::getAudioTracks (edit))
            for (auto* p : other->pluginList.getPlugins())
                if (auto* send = dynamic_cast<te::AuxSendPlugin*> (p); send != nullptr && send->getBusNumber() == bus)
                    p->deleteFromParent();

        for (auto& e : feedbackEdges (edit))
            if (e.from == id || e.to == id)
            {
                if (e.send != nullptr) e.send->deleteFromParent();
                if (e.ret != nullptr)  e.ret->deleteFromParent();
            }

        te::RackType::Ptr rackType;

        if (auto* rack = moduleRack (*t))
            rackType = rack->type;

        edit.deleteTrack (t);

        if (rackType != nullptr)
            edit.getRackList().removeRackType (rackType);

        return true;
    }

    // ---- Groups (submix) -------------------------------------------------

    juce::String addGroupBus (te::Edit& edit, const juce::String& name)
    {
        auto n = allocateBus (edit);
        auto* t = insertRoutingTrack (edit, "group", "g" + juce::String (n));

        if (t == nullptr)
            return {};

        t->state.setProperty (moduleProp, n, nullptr);

        // Solo of the members must not mute the group (like modules)
        t->setSoloIsolate (true);
        t->pluginList.insertPlugin (auxState (te::AuxReturnPlugin::xmlTypeName, n), 0);
        setModuleLabel (*t, name);
        parkOutput (edit, *t);
        return "g" + juce::String (n);
    }

    te::AudioTrack* findGroupTrack (te::Edit& edit, const juce::String& ref)
    {
        if (isGroupId (ref))
        {
            const auto graph = graphOf (edit);
            auto it = graph->groupByBus.find (ref.substring (1).getIntValue());
            return it != graph->groupByBus.end() ? it->second : nullptr;
        }

        if (ref.trim().isEmpty() || looksLikeId (ref))
            return nullptr;

        for (auto* g : groupTracks (edit))
            if (g->state.getProperty (labelProp).toString().equalsIgnoreCase (ref.trim()))
                return g;

        return nullptr;
    }

    juce::String groupIdFor (te::Edit& edit, const juce::String& ref)
    {
        auto* g = findGroupTrack (edit, ref);
        return g != nullptr ? nodeIdOf (edit, *g) : juce::String();
    }

    juce::StringArray groupIds (te::Edit& edit)
    {
        juce::StringArray ids;

        for (auto* g : groupTracks (edit))
            ids.add (nodeIdOf (edit, *g));

        return ids;
    }

    bool removeGroupBus (te::Edit& edit, const juce::String& id)
    {
        auto* t = findGroupTrack (edit, id);

        if (t == nullptr || ! isGroupId (id))
            return false;

        auto bus = (int) t->state.getProperty (moduleProp);

        for (auto* other : te::getAudioTracks (edit))
            for (auto* p : other->pluginList.getPlugins())
                if (auto* send = dynamic_cast<te::AuxSendPlugin*> (p); send != nullptr && send->getBusNumber() == bus)
                    p->deleteFromParent();

        for (auto& e : feedbackEdges (edit))
            if (e.from == id || e.to == id)
            {
                if (e.send != nullptr) e.send->deleteFromParent();
                if (e.ret != nullptr)  e.ret->deleteFromParent();
            }

        edit.deleteTrack (t);
        return true;
    }

    GroupPath groupPathOf (te::Edit& edit, const juce::String& nodeId)
    {
        // Normal edges without sends; main, the master chain and groups are
        // ends (behind a group it does not go further)
        const auto graph = graphOf (edit);

        if (auto it = graph->paths.find (nodeId); it != graph->paths.end())
            return it->second;

        GroupPath gp;
        juce::StringArray todo { nodeId };

        while (! todo.isEmpty())
        {
            auto id = todo[0];
            todo.remove (0);

            if (gp.nodes.contains (id))
                continue;

            gp.nodes.add (id);
            auto n = findRouteNode (edit, id);

            if (n.error.isNotEmpty())
                continue;

            for (auto& to : targetsOf (edit, n))
            {
                if (isSendEdge (edit, id, to))
                    continue;

                if (to == "main" || isMasterModule (edit, to) || isGroupId (to))
                {
                    gp.exits.push_back ({ id, to });

                    if (isGroupId (to))
                        gp.groups.addIfNotAlreadyThere (to);
                }
                else
                    todo.add (to);
            }
        }

        graph->paths[nodeId] = gp;
        return gp;
    }

    std::vector<std::pair<juce::String, juce::String>> rememberedSidechains (
        te::Edit& edit, const std::function<std::vector<std::pair<juce::String, juce::String>>()>& read)
    {
        const auto graph = graphOf (edit);

        if (! graph->sidechains)
            graph->sidechains = read();

        return *graph->sidechains;
    }

    void checkRouting (te::Edit& edit, const juce::String& after)
    {
        if (! checksRouting())
            return;

        auto derived = [&edit]
        {
            juce::StringArray lines;
            auto ptr = [] (const void* p) { return juce::String::toHexString ((juce::pointer_sized_int) p); };

            for (auto* t : userTracks (edit))
            {
                juce::StringArray shared;
                juce::String instrument;
                auto* fader = faderTrackOf (edit, *t, &shared, &instrument);
                lines.add (trackNodeId (edit, *t) + " " + ptr (t) + " fader " + ptr (fader) + " shared " + shared.joinIntoString (",")
                           + " instrument " + instrument + " freeze " + ptr (freezeTrackOf (edit, *t))
                           + " groups " + groupPathOf (edit, trackNodeId (edit, *t)).groups.joinIntoString (","));
            }

            for (auto& id : moduleIds (edit))
                lines.add (id + " " + ptr (findModuleTrack (edit, id)));

            for (auto& id : groupIds (edit))
            {
                auto* g = findGroupTrack (edit, id);
                lines.add (id + " " + ptr (g) + " fader " + ptr (groupFaderOf (edit, *g)) + " groups "
                           + groupPathOf (edit, id).groups.joinIntoString (","));
            }

            for (auto& e : routingEdges (edit))
                lines.add (e.first + " > " + e.second);

            for (auto& e : feedbackEdges (edit))
                lines.add ("feedback " + e.from + " > " + e.to + " " + ptr (e.send) + " " + ptr (e.ret));

            for (auto& e : sidechainEdges (edit))
                lines.add ("sidechain " + e.first + " > " + e.second);

            return lines;
        };

        const auto kept = derived();
        memoryOf (edit).old = true;
        const auto fresh = derived();

        if (kept == fresh)
        {
            std::cerr << "[routing-check] ok after " << after << std::endl;
            return;
        }

        std::cerr << "[routing-check] STALE after " << after << "\n  kept:  " << kept.joinIntoString ("\n         ")
                  << "\n  fresh: " << fresh.joinIntoString ("\n         ") << std::endl;
        std::abort();
    }

    juce::Array<int> groupMembers (te::Edit& edit, const juce::String& id, bool nested)
    {
        // Groups that run into id (via nested groups)
        juce::StringArray inner { id };

        for (bool grew = nested; grew;)
        {
            grew = false;

            for (auto& g : groupIds (edit))
                if (! inner.contains (g))
                    for (auto& x : groupPathOf (edit, g).groups)
                        if (inner.contains (x))
                            { inner.add (g); grew = true; break; }
        }

        juce::Array<int> members;
        auto tracks = userTracks (edit);

        for (int i = 0; i < tracks.size(); ++i)
            if (laneGroupOf (*tracks[i]) == nullptr)
                for (auto& g : groupPathOf (edit, "t" + juce::String (i)).groups)
                    if (inner.contains (g))
                        { members.add (i); break; }

        return members;
    }

    namespace
    {
        juce::String feedbackErrorWith (const std::vector<FeedbackEdge>& fbEdges, const RouteNode& from, const RouteNode& to)
        {
            if (from.error.isNotEmpty())
                return from.error;

            if (to.error.isNotEmpty())
                return to.error;

            if (from.kind == "main")
                return "main has no output";

            if (to.kind != "plugin")
                return "feedback goes into a plugin";

            if (from.out != "audio" || to.in != "audio")
                return "feedback is audio only";

            if (findFeedback (fbEdges, from.id, to.id) != nullptr)
                return "already connected";

            return {};
        }
    }

    juce::String feedbackError (te::Edit& edit, const RouteNode& from, const RouteNode& to)
    {
        return feedbackErrorWith (feedbackEdges (edit), from, to);
    }

    juce::String connectFeedback (te::Edit& edit, const juce::String& fromId, const juce::String& toId,
                                  double level, double delayMs)
    {
        auto from = findRouteNode (edit, fromId);
        auto to = findRouteNode (edit, toId);

        if (auto err = feedbackError (edit, from, to); err.isNotEmpty())
            return err;

        if (level < 0.0 || level > 1.0)
            return "level must be 0..1";

        if (delayMs < 0.0 || delayMs > maxFeedbackDelayMs)
            return "delayMs must be 0.." + juce::String ((int) maxFeedbackDelayMs);

        auto key = juce::jmax (1, (int) edit.state.getProperty (nextFeedbackProp, 1));

        for (auto& e : feedbackEdges (edit))
            key = juce::jmax (key, (e.send != nullptr ? e.send->key.get() : e.ret->key.get()) + 1);

        edit.state.setProperty (nextFeedbackProp, key + 1, nullptr);

        juce::ValueTree sendState (te::IDs::PLUGIN);
        sendState.setProperty (te::IDs::type, FeedbackSendPlugin::xmlTypeName, nullptr);
        sendState.setProperty ("fbKey", key, nullptr);

        juce::ValueTree retState (te::IDs::PLUGIN);
        retState.setProperty (te::IDs::type, FeedbackReturnPlugin::xmlTypeName, nullptr);
        retState.setProperty ("fbKey", key, nullptr);
        retState.setProperty ("fbLevel", level, nullptr);
        retState.setProperty ("fbDelayMs", delayMs, nullptr);

        // Return directly behind the AuxReturn, before the plugin (rack); send
        // to the end of the chain of the source (after the fader, like the sends)
        to.track->pluginList.insertPlugin (retState, 1);
        from.track->pluginList.insertPlugin (sendState, -1);
        return {};
    }

    juce::String disconnectFeedback (te::Edit& edit, const juce::String& fromId, const juce::String& toId)
    {
        auto edges = feedbackEdges (edit);
        auto* e = findFeedback (edges, fromId, toId);

        if (e == nullptr)
            return "not connected";

        e->send->deleteFromParent();
        e->ret->deleteFromParent();
        return {};
    }

    juce::String setFeedback (te::Edit& edit, const juce::String& fromId, const juce::String& toId,
                              const juce::var& level, const juce::var& delayMs)
    {
        auto edges = feedbackEdges (edit);
        auto* e = findFeedback (edges, fromId, toId);

        if (e == nullptr)
            return "not connected";

        if (! level.isVoid() && ((double) level < 0.0 || (double) level > 1.0))
            return "level must be 0..1";

        if (! delayMs.isVoid() && ((double) delayMs < 0.0 || (double) delayMs > maxFeedbackDelayMs))
            return "delayMs must be 0.." + juce::String ((int) maxFeedbackDelayMs);

        if (! level.isVoid())
            e->ret->levelParam->setParameter ((float) (double) level, juce::sendNotification);

        if (! delayMs.isVoid())
            e->ret->delayParam->setParameter ((float) (double) delayMs, juce::sendNotification);

        return {};
    }

    te::AudioTrack* mainBusTrack (te::Edit& edit)
    {
        return trackWithRole (edit, "main");
    }

    juce::StringArray moduleIds (te::Edit& edit)
    {
        juce::StringArray ids;

        for (auto* m : moduleTracks (edit))
            ids.add ("p" + m->state.getProperty (moduleProp).toString());

        return ids;
    }

    std::vector<std::pair<juce::String, juce::String>> routingEdges (te::Edit& edit)
    {
        std::vector<std::pair<juce::String, juce::String>> out;

        for (auto& e : allEdges (edit))
            out.emplace_back (e.from, e.to);

        return out;
    }

    std::vector<std::pair<juce::String, juce::String>> routingFeedbackEdges (te::Edit& edit)
    {
        std::vector<std::pair<juce::String, juce::String>> out;

        for (auto& e : feedbackEdges (edit))
            if (e.send != nullptr && e.ret != nullptr)
                out.emplace_back (e.from, e.to);

        return out;
    }

    te::RackInstance* moduleRackOf (te::AudioTrack& moduleTrack)
    {
        return moduleRack (moduleTrack);
    }

    te::AuxSendPlugin* edgeSend (te::Edit& edit, const juce::String& fromId, const juce::String& toId)
    {
        auto from = findRouteNode (edit, fromId);
        auto to = findRouteNode (edit, toId);

        if (from.track == nullptr || to.error.isNotEmpty() || busOf (to) < 0)
            return nullptr;

        return sendTo (*from.track, busOf (to));
    }

    FeedbackReturnPlugin* feedbackReturn (te::Edit& edit, const juce::String& fromId, const juce::String& toId)
    {
        auto edges = feedbackEdges (edit);
        auto* e = findFeedback (edges, fromId, toId);
        return e != nullptr ? e->ret : nullptr;
    }

    juce::String moduleLink (te::AudioTrack& t)
    {
        return t.state.getProperty (linkProp).toString();
    }

    juce::Array<te::AudioTrack*> linkedModules (te::Edit& edit, const juce::String& id)
    {
        juce::Array<te::AudioTrack*> linked;
        auto* t = findModuleTrack (edit, id);

        if (t == nullptr || moduleLink (*t).isEmpty())
            return linked;

        for (auto* m : moduleTracks (edit))
            if (m != t && moduleLink (*m) == moduleLink (*t))
                linked.add (m);

        return linked;
    }

    juce::String linkPluginModule (te::Edit& edit, const juce::String& sourceId)
    {
        auto* src = findModuleTrack (edit, sourceId);
        auto* p = src != nullptr ? modulePlugin (*src) : nullptr;

        if (p == nullptr)
            return {};

        // Copy with fresh ids — same settings, own object
        p->flushPluginStateToValueTree();
        auto copy = p->state.createCopy();
        te::EditItemID::remapIDs (copy, nullptr, edit);

        if (moduleLink (*src).isEmpty())
            src->state.setProperty (linkProp, sourceId, nullptr);

        auto id = addPluginModule (edit, copy, src->state.getProperty (classProp).toString());

        if (auto* t = findModuleTrack (edit, id))
            t->state.setProperty (linkProp, moduleLink (*src), nullptr);

        return id;
    }

    // ---- Instrument layers -------------------------------------------------

    juce::StringArray LayerStack::ids() const
    {
        juce::StringArray out;

        for (auto& l : layers)
            out.add (l.id);

        return out;
    }

    juce::StringArray LayerStack::all() const
    {
        juce::StringArray out;

        for (auto& l : layers)
            out.addArray (l.modules);

        out.add (sum);
        return out;
    }

    std::vector<LayerStack> layerStacks (te::Edit& edit)
    {
        // Most songs have none: do not read the graph for that
        for (auto& id : moduleIds (edit))
            if (isLayerSum (edit, id))
                return allStacks (edit, allEdges (edit));

        return {};
    }

    std::optional<LayerStack> layerStackOf (te::Edit& edit, const juce::String& trackId)
    {
        return deriveChain (edit, allEdges (edit), feedbackEdges (edit), trackId).stack;
    }

    juce::StringArray instrumentsOf (te::Edit& edit, te::AudioTrack& track)
    {
        auto* group = laneGroupOf (track) != nullptr ? laneGroupOf (track) : &track;

        if (auto stack = layerStackOf (edit, trackNodeId (edit, *group)))
            return stack->ids();

        juce::String id;
        preChainFader (edit, *group, nullptr, &id);
        return id.isNotEmpty() ? juce::StringArray { id } : juce::StringArray();
    }

    std::vector<std::pair<juce::String, juce::String>> chainEdges (te::Edit& edit, const juce::String& start, const juce::StringArray& plugins)
    {
        std::vector<std::pair<juce::String, juce::String>> out;
        juce::String err;
        auto prev = start;

        for (auto& u : chainUnits (layerStacks (edit), plugins, err))
        {
            for (auto& in : u.in)
                out.push_back ({ prev, in });

            prev = u.out;
        }

        return out;
    }

    void addFreezeBypass (te::Edit& edit, te::AudioTrack& track, const juce::String& sumId)
    {
        auto st = auxState (te::AuxSendPlugin::xmlTypeName, busOf (findRouteNode (edit, sumId)));
        st.setProperty (freezeBypassProp, true, nullptr);

        if (auto p = track.pluginList.insertPlugin (st, -1))
            if (auto* send = dynamic_cast<te::AuxSendPlugin*> (p.get()))
                send->setGainDb (0.0f);
    }

    void removeFreezeBypass (te::AudioTrack& track)
    {
        for (auto* p : track.pluginList.getPlugins())
            if (p->state.hasProperty (freezeBypassProp))
            {
                p->deleteFromParent();
                return;
            }
    }

    juce::String setTrackChain (te::Edit& edit, int track, const juce::StringArray& plugins)
    {
        return setNodeChain (edit, "t" + juce::String (track), plugins);
    }

    // Chain of a track or a group (own chain of the submix)
    juce::String setNodeChain (te::Edit& edit, const juce::String& trackId, const juce::StringArray& wanted)
    {
        auto node = findRouteNode (edit, trackId);

        if (node.error.isNotEmpty())
            return node.error;

        if (node.kind != "track" && node.kind != "group")
            return "no such track";

        juce::StringArray unique;

        for (auto& p : wanted)
        {
            if (findModuleTrack (edit, p) == nullptr)
                return "no such plugin: " + p;

            if (unique.contains (p))
                return p + juce::String::fromUTF8 (" twice in the chain — link it instead");

            unique.add (p);
        }

        auto edges = allEdges (edit);
        auto old = deriveChain (edit, edges, feedbackEdges (edit), trackId);

        // Instrument layers count as one element, their inner edges stay
        const auto stacks = allStacks (edit, edges);
        juce::String unitError;
        const auto oldUnits = chainUnits (stacks, old.plugins, unitError);
        const auto units = chainUnits (stacks, wanted, unitError);

        if (unitError.isNotEmpty())
            return unitError;

        juce::StringArray plugins;

        for (auto& u : units)
            plugins.addArray (u.modules);

        // Modules of the new chain belong only to this track
        juce::StringArray own { trackId };
        own.addArray (old.plugins);
        own.addArray (plugins);

        for (auto& p : plugins)
            for (auto& in : inputsOf (edges, p))
                if (! own.contains (in))
                    return p + juce::String::fromUTF8 (" is shared — link it for this track instead");

        // Remove old chain edges and the outputs of the new chain modules
        // (with level, for rolling back)
        struct Saved { juce::String from, to; double level; bool send; };
        std::vector<Saved> removed;

        // Post-fader sends of the old last module move along to the new end
        // (kind and level stay), otherwise they would be lost or
        // hang before the fader
        std::vector<Saved> post;

        for (auto& to : old.postSends)
        {
            const auto from = old.plugins[old.plugins.size() - 1];
            post.push_back ({ from, to, edgeLevel (edit, from, to), isSendEdge (edit, from, to) });
        }

        auto drop = [&] (const juce::String& from, const juce::String& to)
        {
            for (auto& r : removed)
                if (r.from == from && r.to == to)
                    return;

            removed.push_back ({ from, to, edgeLevel (edit, from, to), isSendEdge (edit, from, to) });
            disconnectNodes (edit, from, to);
        };

        // Target of the new chain: where the old one ended. If it ran into a
        // shared module (master bus compressor), the new one ends there —
        // not on main (field test 1i: the drum chain from applyRecipe
        // bypassed master comp and limiter, +4.4 dBTP). Without an old chain the
        // head of the master chain, as for new tracks.
        // A group (submix) stays the end, like main.
        juce::String tail = old.toMain ? juce::String ("main") : old.toGroup.isNotEmpty() ? old.toGroup
                          : old.toMaster.isNotEmpty() ? old.toMaster : mainEntry (edit);

        if (! old.toMain && old.toGroup.isEmpty() && old.toMaster.isEmpty() && ! old.plugins.isEmpty())
        {
            const auto last = old.plugins[old.plugins.size() - 1];
            juce::StringArray ends;

            for (auto& o : outputsOf (edges, last))
                if (! isSendEdge (edit, last, o) && ! old.plugins.contains (o) && ! plugins.contains (o))
                    ends.add (o);

            if (ends.size() == 1)
                tail = ends[0];
        }

        if (plugins.contains (tail))
            tail = "main";

        juce::String prev = trackId;

        for (auto& u : oldUnits)
        {
            for (auto& in : u.in)
                drop (prev, in);

            prev = u.out;
        }

        if (old.toMain)
            drop (prev, "main");
        else if (tail != "main" && outputsOf (edges, prev).contains (tail) && ! isSendEdge (edit, prev, tail))
            drop (prev, tail);   // the track itself directly in the master input too: otherwise it runs twice

        for (auto& u : units)
            for (auto& o : outputsOf (edges, u.out))
                drop (u.out, o);

        for (auto& ps : post)
            drop (ps.from, ps.to);

        // Wire the new chain
        std::vector<std::pair<juce::String, juce::String>> made;
        std::vector<std::pair<juce::String, juce::String>> path;
        prev = trackId;

        for (auto& u : units)
        {
            for (auto& in : u.in)
                path.push_back ({ prev, in });

            prev = u.out;
        }

        path.push_back ({ prev, tail });
        juce::String err;

        for (auto& [from, to] : path)
        {
            if (err.isNotEmpty())
                break;

            if (targetsOf (edit, findRouteNode (edit, from)).contains (to))
                continue;

            err = connectNodes (edit, from, to);

            if (err.isEmpty())
                made.push_back ({ from, to });
            else
                err = from + " > " + to + ": " + err;
        }

        const auto end = plugins.isEmpty() ? trackId : plugins[plugins.size() - 1];

        for (auto& ps : post)
        {
            if (err.isNotEmpty())
                break;

            if (plugins.contains (ps.to) || targetsOf (edit, findRouteNode (edit, end)).contains (ps.to))
                continue;   // now part of the chain or already connected

            err = connectNodes (edit, end, ps.to, ps.level, ps.send);

            if (err.isEmpty())
                made.push_back ({ end, ps.to });
            else
                err = end + " > " + ps.to + ": " + err;
        }

        if (err.isNotEmpty())
        {
            for (auto& [f, t] : made)
                disconnectNodes (edit, f, t);

            for (auto& r : removed)
                connectNodes (edit, r.from, r.to, r.level, r.send);
        }

        return err;
    }

    void ensureRouting (te::Edit& edit)
    {
        unityMasterVolume (edit);   // every new and loaded edit
        ensureVoid (edit);
        ensureMain (edit);
        pruneFeedback (edit);
        pruneSidechains (edit);
        repairRackPluginIds (edit);
        syncFaders (edit);
        syncLayers (edit);
        syncClipChains (edit);

        auto version = (int) edit.state.getProperty (routingVersionProp, 0);

        if (version >= routingVersion)
            return;

        auto tracks = userTracks (edit);

        // v0 + v1: output to master was the edge to main — becomes a
        // send on the main bus, the output parks in the void track
        juce::Array<te::AudioTrack*> outputs;

        for (auto* t : tracks)
            if (laneGroupOf (*t) == nullptr)
                outputs.add (t);

        outputs.addArray (moduleTracks (edit));

        for (auto* t : outputs)
        {
            auto& out = t->getOutput();

            if (out.getDestinationTrack() == nullptr && ! out.outputsToNone())
            {
                parkOutput (edit, *t);

                if (sendTo (*t, mainBus) == nullptr)
                    addSend (*t, mainBus, 1.0);
            }
        }

        // v0: type per track from the old "has synth" (lane inherits from the
        // group), plugins of the group tracks -> module chain to main
        if (version < 1)
        {
            for (auto* t : tracks)
            {
                auto* group = laneGroupOf (*t);
                t->state.setProperty (typeProp, hasSynth (group != nullptr ? *group : *t) ? "midi" : "audio", nullptr);
            }

            for (auto* t : tracks)
            {
                juce::Array<te::Plugin::Ptr> chain;

                for (auto* p : t->pluginList.getPlugins())
                    if (! isInfrastructure (*p))
                        chain.add (p);

                // Lanes run into their group — its instrument sounds for them
                if (laneGroupOf (*t) != nullptr)
                {
                    for (auto& p : chain)
                        if (p->isSynth())
                            p->deleteFromParent();

                    continue;
                }

                auto id = trackNodeId (edit, *t);
                auto prev = id;

                for (auto& p : chain)
                {
                    // The plugin moves (state including parameters stays) —
                    // chain keeps the object alive, the cache finds it again via
                    // its state
                    auto cls = classOfPlugin (*p);
                    p->removeFromParent();

                    auto mod = addPluginModule (edit, p->state, cls);

                    if (mod.isEmpty())
                        continue;

                    if (connectNodes (edit, prev, mod).isEmpty())
                        prev = mod;
                }

                if (prev != id)
                {
                    connectNodes (edit, prev, "main");
                    disconnectNodes (edit, id, "main");
                }
                else if (isMidiTrack (*t))
                {
                    // MIDI without instrument did not sound before either
                    disconnectNodes (edit, id, "main");
                }
            }
        }

        // v1: modules without a rack get their rack wrap (dry/wet)
        for (auto* m : moduleTracks (edit))
            if (moduleRack (*m) == nullptr)
                if (auto* p = modulePlugin (*m))
                    wrapInRack (edit, *m, *p);

        edit.state.setProperty (routingVersionProp, routingVersion, nullptr);
    }

    // true = all cells, false = none, a list of ids = their rows and columns
    MatrixCells::MatrixCells (const juce::var& matrix) : given (! matrix.isVoid())
    {
        if (auto* ids = matrix.getArray())
            for (auto& id : *ids)
                of.add (id.toString());

        none = given && of.isEmpty() && (matrix.isArray() || ! (bool) matrix);
    }

    juce::var routingState (te::Edit& edit, bool compact, bool reasons, const MatrixCells& wanted)
    {
        juce::Array<juce::var> sources, plugins, edges, matrix, reasonRows;
        juce::StringArray rows, cols;
        auto tracks = userTracks (edit);

        for (int i = 0; i < tracks.size(); ++i)
        {
            if (laneGroupOf (*tracks[i]) != nullptr)
                continue;

            auto id = "t" + juce::String (i);
            rows.add (id);
            sources.add (resultObj (true, { { "id", id }, { "track", i },
                                            { "name", tracks[i]->getName() },
                                            { "signal", isMidiTrack (*tracks[i]) ? "midi" : "audio" } }));
        }

        for (auto* m : moduleTracks (edit))
        {
            auto id = "p" + m->state.getProperty (moduleProp).toString();
            auto cls = m->state.getProperty (classProp).toString();
            auto* p = modulePlugin (*m);
            juce::String format = "builtin";

            if (auto* ep = dynamic_cast<te::ExternalPlugin*> (p))
                format = ep->desc.pluginFormatName;

            rows.add (id);
            cols.add (id);
            auto entry = resultObj (true, { { "id", id },
                                            { "name", p != nullptr ? pluginDisplayName (*p) : m->getName() },
                                            { "label", moduleLabel (*m).isEmpty() ? juce::var() : juce::var (moduleLabel (*m)) },
                                            { "class", cls },
                                            { "in", classInput (cls) },
                                            { "out", classOutput (cls) },
                                            { "format", format },
                                            { "wet", cls == "midiFx" ? juce::var() : juce::var (moduleWet (*m)) },
                                            { "link", moduleLink (*m).isEmpty() ? juce::var() : juce::var (moduleLink (*m)) },
                                            { "sidechainInput", hasSidechainInput (*m) },
                                            { "master", (bool) m->state.getProperty (masterProp, false) },
                                            { "sidechain", sidechainOf (edit, *m).isEmpty() ? juce::var() : juce::var (sidechainOf (edit, *m)) },
                                            { "window", p != nullptr && pluginWindowOpen (*p) } });

            // Plugin sandbox: only for modules in the host process (without the switch the field is missing)
            if (auto sb = p != nullptr ? sandboxInfo (*p) : juce::var(); ! sb.isVoid())
                entry.getDynamicObject()->setProperty ("sandbox", sb);

            // Grouping per setting (pluginHosting), only where it applies (VST3, LV2, switch on)
            if (auto mode = p != nullptr ? pluginHostingMode (*p) : juce::String(); mode.isNotEmpty())
                entry.getDynamicObject()->setProperty ("hosting", mode);

            // Port, protocol and controller names of an external device
            if (auto* external = dynamic_cast<ExternalMidiPlugin*> (p))
                entry.getDynamicObject()->setProperty ("externalMidi", external->status());

            // Filter and level of an instrument layer (setLayer)
            if (auto* filter = layerFilterOf (*m))
            {
                auto* layer = new juce::DynamicObject();
                filter->getSettings().writeTo (*layer);
                entry.getDynamicObject()->setProperty ("layer", juce::var (layer));
            }

            plugins.add (entry);
        }

        // Groups (submix): buses like main, with names; rows and columns
        juce::Array<juce::var> groups;

        for (auto* g : groupTracks (edit))
        {
            auto id = nodeIdOf (edit, *g);
            juce::Array<juce::var> members;

            for (auto i : groupMembers (edit, id, false))
                members.add (i);

            rows.add (id);
            cols.add (id);
            groups.add (resultObj (true, { { "id", id }, { "name", moduleLabel (*g) }, { "members", members } }));
        }

        cols.add ("main");

        // Tracks as targets (input before fader and chain) — after main
        for (auto& r : rows)
            if (r.startsWithChar ('t'))
                cols.add (r);

        auto fbEdges = feedbackEdges (edit);
        auto scEdges = sidechainEdges (edit);

        // Read nodes, targets and reachability once instead of per cell: the
        // matrix has rows x columns cells (agent project with 28 modules:
        // ~1000), and per cell findRouteNode ran, a depth-first search over the
        // whole graph, and feedbackEdges over all tracks (~100 ms per state)
        std::map<juce::String, RouteNode> nodeCache;
        std::map<juce::String, juce::StringArray> targetCache;
        std::map<juce::String, std::set<juce::String>> reachCache;

        auto nodeFor = [&] (const juce::String& id) -> const RouteNode&
        {
            auto it = nodeCache.find (id);

            if (it == nodeCache.end())
                it = nodeCache.emplace (id, findRouteNode (edit, id)).first;

            return it->second;
        };

        auto targetsFor = [&] (const juce::String& id) -> const juce::StringArray&
        {
            auto it = targetCache.find (id);

            if (it == targetCache.end())
                it = targetCache.emplace (id, targetsOf (edit, nodeFor (id))).first;

            return it->second;
        };

        // like reaches: depth-first search, nodes with an error are not followed
        auto reachesCached = [&] (const juce::String& start, const juce::String& target)
        {
            auto it = reachCache.find (start);

            if (it == reachCache.end())
            {
                std::set<juce::String> seen;
                juce::StringArray todo { start };

                while (! todo.isEmpty())
                {
                    auto id = todo[todo.size() - 1];
                    todo.remove (todo.size() - 1);

                    if (! seen.insert (id).second)
                        continue;

                    if (nodeFor (id).error.isEmpty())
                        todo.addArray (targetsFor (id));

                    for (auto& [from, to] : scEdges)
                        if (from == id)
                            todo.add (to);
                }

                it = reachCache.emplace (start, std::move (seen)).first;
            }

            return it->second.count (target) > 0;
        };

        // Chains of the tracks and groups (Simple view)
        auto graph = allEdges (edit);
        auto chainOwners = sources;

        for (auto& g : groups)   // the own chain of a group
            chainOwners.add (resultObj (true, { { "id", g.getProperty ("id", {}) }, { "group", g.getProperty ("id", {}) } }));

        std::vector<Chain> ownChains;
        juce::StringArray inChains;   // a send into one of these takes it out of its chain (a second input)

        for (auto& src : chainOwners)
        {
            ownChains.push_back (deriveChain (edit, graph, fbEdges, src.getProperty ("id", {}).toString()));
            inChains.addArray (ownChains.back().plugins);
        }

        std::map<juce::String, juce::Array<juce::var>> sendTargets;   // per track and group: modules a new send may go to

        for (auto& from : rows)
        {
            auto fromNode = nodeFor (from);
            auto targets = targetsFor (from);
            juce::Array<juce::var> cells;

            for (auto& to : targets)
                edges.add (resultObj (true, { { "from", from }, { "to", to },
                                              { "level", edgeLevel (edit, from, to) },
                                              { "send", isSendEdge (edit, from, to) } }));

            // reasons (compact): the same reasons grouped per target —
            // allowed [ids], blocked {reason: [ids]}; existing edges
            // are in edges/feedback/sidechains (field test 1l: the matrix
            // of an agent project had 126 000 characters)
            struct Group { juce::Array<juce::var> allowed; juce::NamedValueSet blocked; };
            Group edgeG, fbG, scG;

            auto put = [] (Group& g, bool exists, const juce::String& reason, const juce::String& to)
            {
                if (exists)
                    return;

                if (reason.isEmpty())
                    g.allowed.add (to);
                else if (auto* arr = g.blocked.getVarPointer (juce::Identifier (reason)))
                    arr->append (to);
                else
                    g.blocked.set (juce::Identifier (reason), juce::Array<juce::var> { to });
            };

            for (auto& to : cols)
            {
                if (compact ? ! reasons : wanted.none)
                    break;

                if (! compact && ! wanted.covers (from, to))
                    continue;

                const auto& toNode = nodeFor (to);
                auto connected = targets.contains (to);
                auto reason = connected ? juce::String() : edgeErrorWith (fromNode, toNode, reachesCached);

                if (! connected && reason.isEmpty())
                    reason = trackInputError (edit, toNode);
                auto* fb = findFeedback (fbEdges, from, to);
                auto keyed = std::find (scEdges.begin(), scEdges.end(), std::make_pair (from, to)) != scEdges.end();

                if (compact)
                {
                    put (edgeG, connected, reason, to);
                    put (fbG, fb != nullptr, fb != nullptr ? juce::String() : feedbackErrorWith (fbEdges, fromNode, toNode), to);
                    put (scG, keyed, keyed ? juce::String() : sidechainError (edit, fromNode, toNode, reachesCached), to);
                    continue;
                }

                juce::var fbVar;

                if (fb != nullptr)
                    fbVar = resultObj (true, { { "level", roundLevel (fb->ret->levelParam->getCurrentValue()) },
                                               { "delayMs", roundLevel (fb->ret->delayParam->getCurrentValue()) } });

                cells.add (resultObj (true, { { "to", to }, { "connected", connected }, { "reason", reason },
                                              { "level", connected ? edgeLevel (edit, from, to) : 0.0 },
                                              { "feedback", fbVar },
                                              { "feedbackReason", fb != nullptr ? juce::String()
                                                                                : feedbackErrorWith (fbEdges, fromNode, toNode) } }));

                // Sidechain edge (key into the second input)
                auto* cell = cells.getReference (cells.size() - 1).getDynamicObject();
                cell->setProperty ("sidechain", keyed);
                cell->setProperty ("sidechainReason", keyed ? juce::String() : sidechainError (edit, fromNode, toNode, reachesCached));
            }

            if (wanted.given && (from.startsWithChar ('t') || from.startsWithChar ('g')))
                for (auto& p : plugins)
                {
                    auto to = p.getProperty ("id", {}).toString();

                    if (! inChains.contains (to) && ! targets.contains (to)
                        && edgeErrorWith (fromNode, nodeFor (to), reachesCached).isEmpty())
                        sendTargets[from].add (to);
                }

            if (! compact)
                matrix.add (resultObj (true, { { "from", from }, { "cells", cells } }));
            else if (reasons)
            {
                // leave out empty lists
                auto groupVar = [] (const Group& g)
                {
                    auto* o = new juce::DynamicObject();

                    if (! g.allowed.isEmpty())
                        o->setProperty ("allowed", g.allowed);

                    if (! g.blocked.isEmpty())
                    {
                        auto* b = new juce::DynamicObject();

                        for (auto& nv : g.blocked)
                            b->setProperty (nv.name, nv.value);

                        o->setProperty ("blocked", juce::var (b));
                    }

                    return juce::var (o);
                };

                auto row = groupVar (edgeG);
                row.getDynamicObject()->setProperty ("from", from);
                row.getDynamicObject()->setProperty ("feedback", groupVar (fbG));
                row.getDynamicObject()->setProperty ("sidechain", groupVar (scG));
                reasonRows.add (row);
            }
        }

        juce::Array<juce::var> feedback;

        for (auto& e : feedbackEdges (edit))
            if (e.send != nullptr && e.ret != nullptr)
                feedback.add (resultObj (true, { { "from", e.from }, { "to", e.to },
                                                 { "level", roundLevel (e.ret->levelParam->getCurrentValue()) },
                                                 { "delayMs", roundLevel (e.ret->delayParam->getCurrentValue()) },
                                                 { "minDelayMs", roundLevel (e.ret->minDelayMs()) } }));

        juce::Array<juce::var> sidechains;

        for (auto& [from, to] : scEdges)
            sidechains.add (resultObj (true, { { "from", from }, { "to", to } }));

        // Simple view: per track chain, sends and what only complex shows
        juce::Array<juce::var> chains;

        for (int i = 0; i < chainOwners.size(); ++i)
        {
            const auto& src = chainOwners.getReference (i);
            const auto& c = ownChains[(size_t) i];
            auto id = src.getProperty ("id", {}).toString();
            juce::Array<juce::var> chainPlugins, sends, complex;

            for (auto& p : c.plugins)
                chainPlugins.add (p);

            for (auto& to : c.sends)
                sends.add (resultObj (true, { { "to", to }, { "level", edgeLevel (edit, id, to) } }));

            for (auto& r : c.complex)
                complex.add (r);

            juce::Array<juce::var> postSends;

            for (auto& to : c.postSends)
            {
                const auto from = c.plugins[c.plugins.size() - 1];
                postSends.add (resultObj (true, { { "from", from }, { "to", to }, { "level", edgeLevel (edit, from, to) } }));
            }

            auto chain = resultObj (true, { { "id", id }, { "track", src.getProperty ("track", {}) },
                                            { "plugins", chainPlugins }, { "toMain", c.toMain },
                                            { "sends", sends }, { "postSends", postSends }, { "complex", complex } });

            // Instrument layers: which modules of plugins are one layer
            if (c.stack)
            {
                juce::Array<juce::var> layers;

                for (auto& l : c.stack->layers)
                {
                    juce::Array<juce::var> mods;

                    for (auto& m : l.modules)
                        mods.add (m);

                    layers.add (resultObj (true, { { "id", l.id }, { "plugins", mods } }));
                }

                chain.getDynamicObject()->setProperty ("stack", resultObj (true, { { "sum", c.stack->sum }, { "layers", layers } }));
            }

            if (wanted.given)
            {
                chain.getDynamicObject()->setProperty ("sendTargets", sendTargets[id]);

                // A MIDI track sends its sound from the end of its chain: the
                // track itself gives MIDI, no audio effect takes that. Not into
                // the master chain, that is an end, never a send (deriveChain)
                if (const auto last = c.plugins.isEmpty() ? juce::String() : c.plugins[c.plugins.size() - 1];
                    last.isNotEmpty() && nodeFor (id).out == "midi" && nodeFor (last).out == "audio")
                {
                    juce::Array<juce::var> post;

                    for (auto& p : plugins)
                    {
                        auto to = p.getProperty ("id", {}).toString();

                        if (! inChains.contains (to) && ! isMasterModule (edit, to) && ! targetsFor (last).contains (to)
                            && edgeErrorWith (nodeFor (last), nodeFor (to), reachesCached).isEmpty())
                            post.add (to);
                    }

                    chain.getDynamicObject()->setProperty ("postSendTargets", post);
                }
            }

            if (c.toMaster.isNotEmpty())
                chain.getDynamicObject()->setProperty ("toMaster", c.toMaster);

            if (c.toGroup.isNotEmpty())
                chain.getDynamicObject()->setProperty ("toGroup", c.toGroup);

            if (src.hasProperty ("group"))
            {
                chain.getDynamicObject()->removeProperty ("track");
                chain.getDynamicObject()->setProperty ("group", id);
            }

            chains.add (chain);
        }

        auto r = resultObj (true, { { "sources", sources }, { "plugins", plugins }, { "groups", groups },
                                    { "edges", edges }, { "feedback", feedback }, { "sidechains", sidechains },
                                    { "matrix", matrix },
                                    { "chains", chains } });

        if (compact || wanted.none)
            r.getDynamicObject()->removeProperty ("matrix");
        else if (! wanted.of.isEmpty())
            r.getDynamicObject()->setProperty ("matrixOf", wanted.of);   // the matrix has only their rows and columns

        if (compact && reasons)
            r.getDynamicObject()->setProperty ("reasons", reasonRows);

        return r;
    }
}
