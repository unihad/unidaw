#include "Presets.h"
#include "EngineHelpers.h"
#include "PluginSettings.h"

namespace dawd
{
    namespace
    {
        juce::String pluginNameOf (te::Plugin& p)
        {
            if (auto* ep = dynamic_cast<te::ExternalPlugin*> (&p))
                return ep->desc.name;

            return p.getName();
        }

        juce::String safeName (const juce::String& s)
        {
            return juce::File::createLegalFileName (s).trim();
        }

        juce::File home()
        {
            return juce::File::getSpecialLocation (juce::File::userHomeDirectory);
        }

        // Collect preset files under root; category = first subfolder
        void collectFiles (const juce::File& root, const juce::String& pattern, std::vector<PresetEntry>& out)
        {
            if (! root.isDirectory())
                return;

            for (const auto& entry : juce::RangedDirectoryIterator (root, true, pattern, juce::File::findFiles))
            {
                auto f = entry.getFile();
                auto rel = f.getRelativePathFrom (root).replaceCharacter ('\\', '/');
                PresetEntry e;
                e.name = f.getFileNameWithoutExtension();
                e.category = rel.containsChar ('/') ? rel.upToFirstOccurrenceOf ("/", false, false) : juce::String();
                e.source = f.hasFileExtension ("dawdpreset") ? "dawd" : "file";
                e.file = f;
                out.push_back (e);
            }
        }

        bool isSurgeSynth (te::Plugin& p)
        {
            auto n = pluginNameOf (p);
            return n.startsWithIgnoreCase ("Surge XT") && ! n.containsIgnoreCase ("Effects");
        }

        juce::String applyState (te::Plugin& p, const juce::MemoryBlock& state)
        {
            auto* ep = dynamic_cast<te::ExternalPlugin*> (&p);

            if (ep == nullptr || ep->getAudioPluginInstance() == nullptr)
                return "plugin is not loaded";

            ep->getAudioPluginInstance()->setStateInformation (state.getData(), (int) state.getSize());
            ep->flushPluginStateToValueTree();
            return {};
        }

        // LV2 plugins built with JUCE (Surge XT) keep their state as Base64 text
        // in the property "<plugin URI>:StateString" of the Turtle text the
        // host reads and writes — put the patch there, the rest stays
        juce::String applyLv2StateString (te::ExternalPlugin& ep, const juce::MemoryBlock& raw)
        {
            auto* pi = ep.getAudioPluginInstance();

            if (pi == nullptr)
                return "plugin is not loaded";

            juce::MemoryBlock current;
            pi->getStateInformation (current);
            const std::string text (static_cast<const char*> (current.getData()), current.getSize());
            const std::string key (":StateString> \"");
            const auto at = text.find (key);
            const auto from = at + key.size();
            const auto to = at == std::string::npos ? at : text.find ('"', from);

            if (to == std::string::npos)
                return "cannot load this preset into the LV2 version of " + ep.desc.name + " (use the VST3 version, format: \"VST3\")";

            const auto state = text.substr (0, from) + raw.toBase64Encoding().toStdString() + text.substr (to);
            return applyState (ep, juce::MemoryBlock (state.data(), state.size()));
        }

        // Raw state of the component (Surge patch, u-he h2p): JUCE's
        // VST3 host expects its XML wrapper (IComponent), the LV2 host its
        // Turtle text, others the block
        juce::String applyComponentState (te::Plugin& p, const juce::MemoryBlock& raw)
        {
            auto* ep = dynamic_cast<te::ExternalPlugin*> (&p);

            if (ep != nullptr && ep->desc.pluginFormatName == "LV2")
                return applyLv2StateString (*ep, raw);

            if (ep == nullptr || ep->desc.pluginFormatName != "VST3")
                return applyState (p, raw);

            juce::XmlElement state ("VST3PluginState");
            state.createNewChildElement ("IComponent")->addTextElement (raw.toBase64Encoding());
            juce::MemoryBlock blob;
            juce::AudioProcessor::copyXmlToBinary (state, blob);
            return applyState (p, blob);
        }

        bool isUhe (te::Plugin& p)
        {
            auto* ep = dynamic_cast<te::ExternalPlugin*> (&p);
            return ep != nullptr && ep->desc.manufacturerName.containsIgnoreCase ("u-he");
        }

        std::vector<float> paramValues (te::Plugin& p)
        {
            std::vector<float> v;

            if (auto* ep = dynamic_cast<te::ExternalPlugin*> (&p); ep != nullptr && ep->getAudioPluginInstance() != nullptr)
            {
                for (auto* prm : ep->getAudioPluginInstance()->getParameters())
                    v.push_back (prm->getValue());
            }
            else
            {
                for (auto* prm : p.getAutomatableParameters())
                    v.push_back (prm->getCurrentNormalisedValue());
            }

            return v;
        }

        // A silent block through the plugin (only if it is prepared):
        // Surge XT loads a patch only in the next audio block
        void processSilentBlock (te::Plugin& p)
        {
            auto* ep = dynamic_cast<te::ExternalPlugin*> (&p);
            auto* pi = ep != nullptr ? ep->getAudioPluginInstance() : nullptr;

            if (pi == nullptr || pi->getSampleRate() <= 0.0 || pi->getBlockSize() <= 0)
                return;

            const int chans = juce::jmax (1, pi->getTotalNumInputChannels(), pi->getTotalNumOutputChannels());
            const int n = juce::jmin (pi->getBlockSize(), 256);
            juce::AudioBuffer<float> buf (chans, n);
            buf.clear();
            te::MidiMessageArray midi;
            ep->applyToBuffer (te::PluginRenderContext (&buf, 0, n, &midi, 0.0, te::TimeRange(), false, false, false, false));
        }

        // Load the program that is already the current one: the engine
        // (ExternalPlugin::setCurrentProgram) skips it, parameters changed
        // since then would stay
        void reloadCurrentProgram (te::ExternalPlugin& ep)
        {
            auto* pi = ep.getAudioPluginInstance();

            if (pi == nullptr)
                return;

            const int program = pi->getCurrentProgram();

            // LV2 applies the preset every time. VST3 plugins skip the
            // current program themselves (JUCE wrapper): go through a
            // neighbour, with a block in between — otherwise the plugin
            // only sees the last value of its program parameter
            if (ep.desc.pluginFormatName != "LV2" && pi->getNumPrograms() > 1)
            {
                pi->setCurrentProgram (program > 0 ? program - 1 : 1);
                settlePluginNow (ep);
                processSilentBlock (ep);
            }

            pi->setCurrentProgram (program);
            ep.changed();
            ep.refreshParameterValues();
        }

        bool isDexed (te::Plugin& p)
        {
            return dynamic_cast<te::ExternalPlugin*> (&p) != nullptr && pluginNameOf (p).equalsIgnoreCase ("Dexed");
        }

        // DX7 bank (cartridge): F0 43 0n 09 20 00, 32 packed voices of
        // 128 bytes each, checksum, F7 — the name of each voice is in bytes 118..127
        bool readDx7Bank (const juce::File& f, juce::MemoryBlock& mb)
        {
            if (! f.loadFileAsData (mb) || mb.getSize() < 4104)
                return false;

            auto* d = static_cast<const juce::uint8*> (mb.getData());

            if (d[0] != 0xF0 || d[1] != 0x43 || d[3] != 0x09 || d[4] != 0x20 || d[5] != 0x00)
                return false;

            mb.setSize (4104);
            return true;
        }

        juce::StringArray dx7VoiceNames (const juce::MemoryBlock& bank)
        {
            juce::StringArray names;
            auto* d = static_cast<const juce::uint8*> (bank.getData());

            for (int v = 0; v < 32; ++v)
            {
                juce::String n;

                for (int i = 0; i < 10; ++i)
                {
                    // DX7 character set as Dexed shows it: 92 (yen) -> Y,
                    // 126 -> >, 127 -> <
                    auto c = (int) (d[6 + v * 128 + 118 + i] & 0x7f);
                    c = c == 92 ? 'Y' : c == 126 ? '>' : c == 127 ? '<' : c;
                    n << juce::String::charToString ((juce::juce_wchar) (c >= 32 && c < 127 ? c : ' '));
                }

                names.add (n.trim());
            }

            return names;
        }

        // Unpack voice v of the bank (VMEM, 128 bytes packed) into Dexed's edit buffer
        // (VCED, 155 bytes) — like Dexed's Cartridge::unpackProgram
        void unpackDx7Voice (const juce::MemoryBlock& bank, int v, juce::uint8* out)
        {
            auto* b = static_cast<const juce::uint8*> (bank.getData()) + 6 + v * 128;

            for (int op = 0; op < 6; ++op)
            {
                auto* in = b + op * 17;
                auto* o = out + op * 21;

                for (int i = 0; i < 11; ++i)
                    o[i] = in[i] & 0x7f;                // EG rates/levels, breakpoint, depths

                o[11] = in[11] & 3;                      // curve left
                o[12] = (in[11] >> 2) & 3;               // curve right
                o[13] = in[12] & 7;                      // Rate Scaling
                o[14] = in[13] & 3;                      // Amp Mod Sens
                o[15] = (in[13] >> 2) & 7;               // Key Velocity Sens
                o[16] = in[14] & 0x7f;                   // Output Level
                o[17] = in[15] & 1;                      // oscillator mode
                o[18] = (in[15] >> 1) & 0x1f;            // Coarse
                o[19] = in[16] & 0x7f;                   // Fine
                o[20] = (in[12] >> 3) & 0x0f;            // Detune
            }

            for (int i = 0; i < 8; ++i)
                out[126 + i] = b[102 + i] & 0x7f;        // pitch EG

            out[134] = b[110] & 0x1f;                    // algorithm
            out[135] = b[111] & 7;                       // Feedback
            out[136] = (b[111] >> 3) & 1;                // Osc Key Sync
            out[137] = b[112] & 0x7f;                    // LFO Speed
            out[138] = b[113] & 0x7f;                    // LFO Delay
            out[139] = b[114] & 0x7f;                    // LFO PM Depth
            out[140] = b[115] & 0x7f;                    // LFO AM Depth
            out[141] = b[116] & 1;                       // LFO Key Sync
            out[142] = (b[116] >> 1) & 7;                // LFO Wave
            out[143] = (b[116] >> 4) & 7;                // LFO PM Sens
            out[144] = b[117] & 0x7f;                    // Transpose

            for (int i = 0; i < 10; ++i)
                out[145 + i] = b[118 + i] & 0x7f;        // Name
        }

        // Cartridges as presets: category = cartridge, name = voice,
        // program = voice 0..31
        void collectDx7Banks (const juce::File& root, std::vector<PresetEntry>& out)
        {
            if (! root.isDirectory())
                return;

            for (const auto& entry : juce::RangedDirectoryIterator (root, true, "*.syx", juce::File::findFiles))
            {
                juce::MemoryBlock bank;

                if (! readDx7Bank (entry.getFile(), bank))
                    continue;

                auto names = dx7VoiceNames (bank);

                for (int v = 0; v < 32; ++v)
                {
                    PresetEntry e;
                    e.name = names[v].isNotEmpty() ? names[v] : "Voice " + juce::String (v + 1);
                    e.category = entry.getFile().getFileNameWithoutExtension();
                    e.source = "file";
                    e.file = entry.getFile();
                    e.program = v;
                    out.push_back (e);
                }
            }
        }

        // Dexed: replace the cartridge in the state (dexedState/dexedBlob, attribute
        // sysex — stored as base64:sysex), then select the voice. Without a
        // file: a voice of the cartridge that is loaded (= program)
        juce::String loadDx7Voice (te::ExternalPlugin& ep, const juce::File& f, int voice)
        {
            const bool ownBank = f == juce::File();
            juce::MemoryBlock bank;

            if (! ownBank && ! readDx7Bank (f, bank))
                return "not a DX7 cartridge (32 voices): " + f.getFileName();

            if (voice < 0 || voice > 31)
                return "program must be 0..31 (voice of the cartridge)";

            if (ep.desc.pluginFormatName != "VST3" || ep.getAudioPluginInstance() == nullptr)
                return "DX7 cartridges load into Dexed VST3 only";

            juce::MemoryBlock blob;
            ep.getAudioPluginInstance()->getStateInformation (blob);
            auto xml = juce::AudioProcessor::getXmlFromBinary (blob.getData(), (int) blob.getSize());
            juce::MemoryBlock comp;

            if (xml == nullptr || xml->getChildByName ("IComponent") == nullptr
                || ! comp.fromBase64Encoding (xml->getChildByName ("IComponent")->getAllSubText()))
                return "cannot read the Dexed state";

            auto dexed = juce::AudioProcessor::getXmlFromBinary (comp.getData(), (int) comp.getSize());
            auto* cart = dexed != nullptr ? dexed->getChildByName ("dexedBlob") : nullptr;
            juce::String sysexAttr;

            if (cart != nullptr)
                for (auto name : { "base64:sysex", "sysex" })
                    if (cart->hasAttribute (name))
                        sysexAttr = name;

            // Write the value back as read (with or without "base64:" in front)
            auto text = sysexAttr.isNotEmpty() ? cart->getStringAttribute (sysexAttr) : juce::String();
            auto prefix = text.startsWith ("base64:") ? juce::String ("base64:") : juce::String();
            juce::MemoryBlock old;

            if (sysexAttr.isEmpty() || ! old.fromBase64Encoding (text.substring (prefix.length())) || old.getSize() != 4104)
                return "unexpected Dexed state";

            if (ownBank)
                bank = old;
            else
                cart->setAttribute (sysexAttr, prefix + bank.toBase64Encoding());

            // Fill the edit buffer (program, 161 bytes: voice + operator switches) with
            // the voice — without it Dexed discards the whole
            // state; a program change via the host would not arrive without
            // running audio
            juce::String programAttr;

            for (auto name : { "base64:program", "program" })
                if (cart->hasAttribute (name))
                    programAttr = name;

            auto ptext = programAttr.isNotEmpty() ? cart->getStringAttribute (programAttr) : juce::String();
            auto pprefix = ptext.startsWith ("base64:") ? juce::String ("base64:") : juce::String();
            juce::MemoryBlock pgm;

            if (programAttr.isEmpty() || ! pgm.fromBase64Encoding (ptext.substring (pprefix.length())) || pgm.getSize() < 155)
                return "unexpected Dexed state";

            unpackDx7Voice (bank, voice, static_cast<juce::uint8*> (pgm.getData()));
            cart->setAttribute (programAttr, pprefix + pgm.toBase64Encoding());
            dexed->setAttribute ("currentProgram", voice);

            // A program change switches all six operators on
            if (ownBank)
                dexed->setAttribute ("opSwitch", "111111");

            juce::MemoryBlock raw;
            juce::AudioProcessor::copyXmlToBinary (*dexed, raw);
            juce::XmlElement state ("VST3PluginState");
            state.createNewChildElement ("IComponent")->addTextElement (raw.toBase64Encoding());

            if (auto* ctl = xml->getChildByName ("IEditController"))
                state.addChildElement (new juce::XmlElement (*ctl));

            juce::MemoryBlock wrapped;
            juce::AudioProcessor::copyXmlToBinary (state, wrapped);

            return applyState (ep, wrapped);
        }
    }

    juce::String setPluginFile (te::Plugin& p, const juce::File& file, juce::String& kind)
    {
        auto* ep = dynamic_cast<te::ExternalPlugin*> (&p);

        if (ep == nullptr || ep->getAudioPluginInstance() == nullptr)
            return "plugin has no file setting";

        if (! ep->desc.name.equalsIgnoreCase ("sfizz") || ep->desc.pluginFormatName != "VST3")
            return juce::String::fromUTF8 ("plugin has no file setting (supported: sfizz VST3 — .sfz)");

        if (! file.hasFileExtension ("sfz"))
            return "sfizz needs an .sfz file";

        // Get the component state from the host's XML wrapper
        juce::MemoryBlock blob;
        ep->getAudioPluginInstance()->getStateInformation (blob);
        auto xml = juce::AudioProcessor::getXmlFromBinary (blob.getData(), (int) blob.getSize());
        juce::MemoryBlock comp;

        if (xml == nullptr || xml->getChildByName ("IComponent") == nullptr
            || ! comp.fromBase64Encoding (xml->getChildByName ("IComponent")->getAllSubText()))
            return "cannot read the sfizz state";

        // SfizzVstState: uint64 version, then the path as Str8 (int32 length
        // incl. null, characters), rest unchanged (volume, voices …)
        auto* d = static_cast<const char*> (comp.getData());

        if (comp.getSize() < 12)
            return "unexpected sfizz state";

        auto n = (size_t) juce::ByteOrder::littleEndianInt (d + 8);

        if (12 + n > comp.getSize())
            return "unexpected sfizz state";

        auto path = file.getFullPathName();
        juce::MemoryBlock out (d, 8);
        auto len = (juce::uint32) path.getNumBytesAsUTF8() + 1;
        auto le = juce::ByteOrder::swapIfBigEndian (len);
        out.append (&le, 4);
        out.append (path.toRawUTF8(), len);
        out.append (d + 12 + n, comp.getSize() - 12 - n);

        juce::XmlElement state ("VST3PluginState");
        state.createNewChildElement ("IComponent")->addTextElement (out.toBase64Encoding());

        if (auto* ctl = xml->getChildByName ("IEditController"))
            state.addChildElement (new juce::XmlElement (*ctl));

        juce::MemoryBlock wrapped;
        juce::AudioProcessor::copyXmlToBinary (state, wrapped);
        kind = "sfz";

        if (auto err = applyState (p, wrapped); err.isNotEmpty())
            return err;

        for (int i = 0; i < 5; ++i)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);

        ep->flushPluginStateToValueTree();
        return {};
    }

    juce::File dawdPresetDir (DawdContext& ctx, te::Plugin& p)
    {
        return ctx.configDir.getChildFile ("presets").getChildFile (safeName (pluginNameOf (p)));
    }

    std::vector<PresetEntry> presetsFor (DawdContext& ctx, te::Plugin& p)
    {
        std::vector<PresetEntry> out;
        collectFiles (dawdPresetDir (ctx, p), "*.dawdpreset", out);

        if (auto* ep = dynamic_cast<te::ExternalPlugin*> (&p))
        {
            // Programs only if there really is a list with names (many
            // plugins report one "Default", u-he 128 empty "Program N")
            std::vector<PresetEntry> programs;
            bool named = false;

            if (ep->getNumPrograms() > 1)
                for (int i = 0; i < ep->getNumPrograms(); ++i)
                {
                    PresetEntry e;
                    e.name = ep->getProgramName (i).trim();
                    e.source = "program";
                    e.program = i;
                    named = named || ! (e.name.isEmpty() || e.name.matchesWildcard ("Program *", true)
                                        || e.name.equalsIgnoreCase ("Default") || e.name.containsOnly ("0123456789 "));

                    if (e.name.isNotEmpty())
                        programs.push_back (e);
                }

            if (named)
                out.insert (out.end(), programs.begin(), programs.end());

            // u-he: presets as .h2p under ~/.u-he/<Plugin>/Presets|UserPresets/<Plugin>
            if (isUhe (p))
                for (auto sub : { "Presets", "UserPresets" })
                    collectFiles (home().getChildFile (".u-he").getChildFile (ep->desc.name).getChildFile (sub)
                                      .getChildFile (ep->desc.name), "*.h2p", out);

            if (ep->desc.pluginFormatName == "VST3")
                for (auto root : { home().getChildFile (".vst3/presets"), juce::File ("/usr/share/vst3/presets"),
                                   juce::File ("/usr/local/share/vst3/presets") })
                    collectFiles (root.getChildFile (safeName (ep->desc.manufacturerName)).getChildFile (safeName (ep->desc.name)),
                                  "*.vstpreset", out);
        }

        if (isSurgeSynth (p))
            for (auto base : { home().getChildFile (".local/share/surge-xt"), juce::File ("/usr/share/surge-xt"),
                               juce::File ("/usr/local/share/surge-xt") })
                for (auto sub : { "patches_factory", "patches_3rdparty" })
                    collectFiles (base.getChildFile (sub), "*.fxp", out);

        if (isSurgeSynth (p))
            collectFiles (home().getChildFile ("Documents/Surge XT/Patches"), "*.fxp", out);

        // Dexed: DX7 cartridges as presets (category = cartridge)
        if (isDexed (p))
            for (auto root : { home().getChildFile (".local/share/DigitalSuburban/Dexed/Cartridges"),
                               home().getChildFile ("Documents/DigitalSuburban/Dexed/Cartridges") })
                collectDx7Banks (root, out);

        // sfizz: SFZ instruments as "presets" (category = folder)
        if (pluginNameOf (p).equalsIgnoreCase ("sfizz"))
            for (auto root : { home().getChildFile ("sfz"), home().getChildFile (".local/share/sfz"),
                               home().getChildFile ("Documents/SFZ") })
                collectFiles (root, "*.sfz", out);

        // Own ones first, then programs (in their order), then files
        // by category and name — stable for offset paging
        auto rank = [] (const PresetEntry& e) { return e.source == "dawd" ? 0 : e.source == "program" ? 1 : 2; };
        std::stable_sort (out.begin(), out.end(), [&] (const PresetEntry& a, const PresetEntry& b)
        {
            if (rank (a) != rank (b))
                return rank (a) < rank (b);

            if (a.source == "program")
                return a.program < b.program;

            if (int c = a.category.compareIgnoreCase (b.category); c != 0)
                return c < 0;

            return a.name.compareIgnoreCase (b.name) < 0;
        });

        return out;
    }

    bool matchesCatalogPath (const juce::File& f, const juce::String& path)
    {
        if (path.isEmpty() || f == juce::File())
            return false;

        if (juce::File::isAbsolutePath (path))
            return f == juce::File (path);

        return f.getFullPathName().replaceCharacter ('\\', '/').endsWith ("/" + path);
    }

    juce::String loadPresetEntry (DawdContext& ctx, te::Plugin& p, const PresetEntry& entry, int& changed, bool* stateChanged)
    {
        // Entry from a catalog with a relative path: look for the installed file
        auto e = entry;

        if (e.source != "program" && e.file == juce::File() && e.catalogPath.isNotEmpty())
        {
            for (auto& x : presetsFor (ctx, p))
                if (matchesCatalogPath (x.file, e.catalogPath))
                {
                    e.file = x.file;
                    break;
                }

            if (e.file == juce::File())
                return "preset file not installed: " + e.catalogPath;
        }

        auto before = paramValues (p);
        auto stateOf = [&p]
        {
            juce::MemoryBlock mb;

            if (auto* ep = dynamic_cast<te::ExternalPlugin*> (&p); ep != nullptr && ep->getAudioPluginInstance() != nullptr)
                ep->getAudioPluginInstance()->getStateInformation (mb);

            return mb;
        };
        auto stateBefore = stateOf();
        juce::String err;

        if (e.source == "program")
        {
            auto* ep = dynamic_cast<te::ExternalPlugin*> (&p);

            if (ep == nullptr || e.program < 0 || e.program >= ep->getNumPrograms())
                return "no such program";

            // Dexed 1.0 drops every program change for up to 2 s after its state
            // was restored (undo, treeOpen, a cartridge voice) — write the
            // voice into the state instead. The blocks before it bring
            // parameters just set into that state. Other state formats
            // (Dexed 1.1, which has no such lock): the normal way
            if (isDexed (p))
            {
                settlePluginNow (p);
                processSilentBlock (p);
            }

            if (isDexed (p) && loadDx7Voice (*ep, {}, e.program).isEmpty())
            {
                ep->changed();
                ep->refreshParameterValues();
            }
            else if (e.program == ep->getCurrentProgram())
                reloadCurrentProgram (*ep);
            else
                ep->setCurrentProgram (e.program, true);

            ep->flushPluginStateToValueTree();
        }
        else if (e.file.hasFileExtension ("dawdpreset"))
        {
            auto xml = juce::XmlDocument::parse (e.file);

            if (xml == nullptr || ! xml->hasTagName ("DAWDPRESET"))
                return "not a dawd preset: " + e.file.getFileName();

            if (xml->getStringAttribute ("plugin") != pluginNameOf (p))
                return "preset is for " + xml->getStringAttribute ("plugin") + ", not " + pluginNameOf (p);

            if (auto* ep = dynamic_cast<te::ExternalPlugin*> (&p))
            {
                // The state of one format says nothing to the other: the
                // plugin would drop it without a word
                if (auto format = xml->getStringAttribute ("format"); format.isNotEmpty() && format != ep->desc.pluginFormatName)
                    return "preset was saved with the " + format + " version of " + pluginNameOf (p)
                             + ", this module is " + ep->desc.pluginFormatName;

                juce::MemoryBlock mb;

                if (! mb.fromBase64Encoding (xml->getAllSubText().trim()))
                    return "broken preset: " + e.file.getFileName();

                err = applyState (*ep, mb);
            }
            else if (auto* child = xml->getFirstChildElement())
            {
                auto tree = juce::ValueTree::fromXml (*child);

                if (! tree.isValid())
                    return "broken preset: " + e.file.getFileName();

                // The id stays that of the plugin: Sampler & co. copy all
                // properties on restore, also the id from the preset —
                // the rack connections then pointed nowhere, and after
                // the next load of the edit the module was silent
                // (field test 1i: drums silent after every node change)
                tree.setProperty (te::IDs::id, p.state.getProperty (te::IDs::id), nullptr);
                p.restorePluginStateFromValueTree (tree);
            }
            else
                return "broken preset: " + e.file.getFileName();
        }
        else if (e.file.hasFileExtension ("vstpreset"))
        {
            auto* ep = dynamic_cast<te::ExternalPlugin*> (&p);
            juce::MemoryBlock mb;

            if (ep == nullptr || ep->getAudioPluginInstance() == nullptr || ! e.file.loadFileAsData (mb))
                return "cannot read " + e.file.getFileName();

            if (ep->desc.pluginFormatName != "VST3")
                return "a .vstpreset loads into the VST3 version only, this module is " + ep->desc.pluginFormatName;

            // .vstpreset: 'VST3', version, class id (32), offset of the
            // chunk list (int64 LE); there 'List', count, per entry id,
            // offset, size. 'Comp' = state of the component, 'Cont' = of the
            // controller — JUCE's VST3 host takes both as XML state
            auto* d = static_cast<const char*> (mb.getData());
            auto size = (juce::int64) mb.getSize();

            if (size < 48 || juce::String (d, 4) != "VST3")
                return "not a vstpreset: " + e.file.getFileName();

            auto listAt = (juce::int64) juce::ByteOrder::littleEndianInt64 (d + 40);

            if (listAt < 48 || listAt + 8 > size || juce::String (d + listAt, 4) != "List")
                return "broken vstpreset: " + e.file.getFileName();

            auto count = (int) juce::ByteOrder::littleEndianInt (d + listAt + 4);
            juce::XmlElement state ("VST3PluginState");

            for (int i = 0; i < count; ++i)
            {
                auto at = listAt + 8 + (juce::int64) i * 20;

                if (at + 20 > size)
                    return "broken vstpreset: " + e.file.getFileName();

                auto id = juce::String (d + at, 4);
                auto off = (juce::int64) juce::ByteOrder::littleEndianInt64 (d + at + 4);
                auto len = (juce::int64) juce::ByteOrder::littleEndianInt64 (d + at + 12);

                if (off < 0 || len < 0 || off + len > size)
                    return "broken vstpreset: " + e.file.getFileName();

                if (id == "Comp" || id == "Cont")
                    state.createNewChildElement (id == "Comp" ? "IComponent" : "IEditController")
                        ->addTextElement (juce::MemoryBlock (d + off, (size_t) len).toBase64Encoding());
            }

            if (state.getChildByName ("IComponent") == nullptr)
                return "vstpreset without component state: " + e.file.getFileName();

            juce::MemoryBlock blob;
            juce::AudioProcessor::copyXmlToBinary (state, blob);
            err = applyState (p, blob);
        }
        else if (e.file.hasFileExtension ("fxp") && isSurgeSynth (p))
        {
            // fxChunkSetCustom: 56 byte header ('CcnK', size, 'FPCh', …,
            // name[28]), then the length (big endian) and the patch itself —
            // exactly the state that Surge XT takes as plugin state
            juce::MemoryBlock mb;

            if (! e.file.loadFileAsData (mb) || mb.getSize() < 60)
                return "cannot read " + e.file.getFileName();

            auto* d = static_cast<const char*> (mb.getData());

            if (juce::String (d, 4) != "CcnK" || juce::String (d + 8, 4) != "FPCh")
                return "not a chunk preset: " + e.file.getFileName();

            auto size = (size_t) juce::ByteOrder::bigEndianInt (d + 56);

            if (size == 0 || 60 + size > mb.getSize())
                return "broken preset: " + e.file.getFileName();

            err = applyComponentState (p, juce::MemoryBlock (d + 60, size));
        }
        else if (e.file.hasFileExtension ("sfz"))
        {
            juce::String kind;
            err = setPluginFile (p, e.file, kind);
        }
        else if (e.file.hasFileExtension ("syx") && isDexed (p))
        {
            err = loadDx7Voice (*dynamic_cast<te::ExternalPlugin*> (&p), e.file, juce::jmax (0, e.program));
        }
        else if (e.file.hasFileExtension ("h2p") && isUhe (p))
        {
            // u-he stores "#pgm=<file>" and the preset text as state
            juce::MemoryBlock mb;
            juce::MemoryBlock text;

            if (! e.file.loadFileAsData (text))
                return "cannot read " + e.file.getFileName();

            auto head = "#pgm=" + e.file.getFileName() + "\n";
            mb.append (head.toRawUTF8(), head.getNumBytesAsUTF8());
            mb.append (text.getData(), text.getSize());
            err = applyComponentState (p, mb);
        }
        else
            return "cannot load " + e.file.getFileName() + " into " + pluginNameOf (p);

        if (err.isNotEmpty())
            return err;

        // Plugins report the new values partly asynchronously (VST3: component
        // -> controller -> host) — run the message loop briefly until
        // nothing happens any more, so that listParameters and the edit file show the
        // loaded state
        // Surge XT loads the patch only in the next audio block once the
        // engine has run, and reports the values afterwards via a timer —
        // wait up to 1 s for the first change (field test 1c:
        // changedParameters 0 although the sound changed), after that only
        // until nothing comes for three rounds
        //
        // If the engine is not computing the plugin right now (transport stopped),
        // the patch never arrives — after 100 ms without a change send silent blocks
        // through (applyToBuffer locks against the audio thread); Surge reports the
        // values to the host only in a later block
        //
        // Surge XT does not report the values of the new patch at all (VST3: the
        // controller was synced on setState before the block loaded the
        // patch) — without a graph give blocks at once and sync the controller
        // (settlePluginNow), with a graph every 100 ms as long as
        // nothing shows (2026-10-27)
        settlePluginNow (p);
        auto after = paramValues (p);
        int stable = 0;

        for (int i = 0; i < 50; ++i)
        {
            if (i >= 5 && i < 30 && after == before)
                processSilentBlock (p);

            if (i % 5 == 4 && after == before)
                syncPluginParameters (p);

            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
            auto now = paramValues (p);
            stable = now == after ? stable + 1 : 0;
            after = now;

            if (stable >= 3 && after != before)
                break;
        }

        if (auto* ep = dynamic_cast<te::ExternalPlugin*> (&p))
            ep->flushPluginStateToValueTree();

        changed = 0;

        for (size_t i = 0; i < juce::jmin (before.size(), after.size()); ++i)
            if (std::abs (before[i] - after[i]) > 1.0e-4f)
                ++changed;

        if (stateChanged != nullptr)
            *stateChanged = changed > 0 || stateOf() != stateBefore;

        return {};
    }

    int resetKnobsOutsidePreset (te::Plugin& p, const juce::var& params)
    {
        if (! isDexed (p))
            return 0;

        // Start values of a fresh Dexed. Measured 2026-12-23: neither a program
        // nor a cartridge voice sets these (only a program sets the OP switches)
        static const std::pair<const char*, float> knobs[] {
            { "Cutoff", 1.0f }, { "Resonance", 0.0f }, { "Output", 1.0f },
            { "MASTER TUNE ADJ", 0.5f }, { "MonoMode", 0.0f },
            { "OP1 SWITCH", 1.0f }, { "OP2 SWITCH", 1.0f }, { "OP3 SWITCH", 1.0f },
            { "OP4 SWITCH", 1.0f }, { "OP5 SWITCH", 1.0f }, { "OP6 SWITCH", 1.0f }
        };
        int moved = 0;

        for (auto& [name, value] : knobs)
        {
            if (params.hasProperty (name))
                continue;

            if (auto* prm = findParameter (p, name);
                prm != nullptr && std::abs (prm->getCurrentNormalisedValue() - value) > 1.0e-4f)
            {
                prm->setNormalisedParameter (value, juce::sendNotification);
                ++moved;
            }
        }

        return moved;
    }

    juce::String writePresetFile (te::Plugin& p, const juce::String& name, const juce::File& file)
    {
        juce::XmlElement xml ("DAWDPRESET");
        xml.setAttribute ("plugin", pluginNameOf (p));
        xml.setAttribute ("name", name);

        if (auto* ep = dynamic_cast<te::ExternalPlugin*> (&p))
        {
            if (ep->getAudioPluginInstance() == nullptr)
                return "plugin is not loaded";

            xml.setAttribute ("format", ep->desc.pluginFormatName);
            juce::MemoryBlock mb;
            ep->getAudioPluginInstance()->getStateInformation (mb);
            xml.addTextElement (mb.toBase64Encoding());
        }
        else
        {
            p.flushPluginStateToValueTree();
            xml.setAttribute ("format", "builtin");

            if (auto state = p.state.createXml())
                xml.addChildElement (state.release());
        }

        if (! xml.writeTo (file))
            return "cannot write " + file.getFullPathName();

        return {};
    }

    juce::String savePresetFile (DawdContext& ctx, te::Plugin& p, const juce::String& name,
                                 const juce::String& category, juce::File& file)
    {
        if (safeName (name).isEmpty())
            return "need a name";

        auto dir = dawdPresetDir (ctx, p);

        if (category.isNotEmpty())
            dir = dir.getChildFile (safeName (category));

        if (! dir.createDirectory())
            return "cannot create " + dir.getFullPathName();

        file = dir.getChildFile (safeName (name) + ".dawdpreset");
        return writePresetFile (p, name, file);
    }
}
