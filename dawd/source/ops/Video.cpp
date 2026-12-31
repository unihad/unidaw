#include "Ops.h"
#include "../EngineHelpers.h"

// Video in the timeline (score to picture). unidaw holds no video decoder: the
// Flow UI plays the file in the browser (<video>, GET /video with byte
// ranges) and follows the playhead. The edit only stores where the file is
// and where frame 0 sits in song time (offset) — like the markers a child of
// edit.state, so undo, branches, treeOpen and the node files carry it.
// ffmpeg/ffprobe of the system (optional, called as a process, not
// bundled) read the frame rate, put the sound of the video on a track and
// build the sync test video. Decision 2026-12-05-video-im-browser.
namespace dawd
{
    namespace
    {
        const juce::Identifier videoType ("DAWDVIDEO"), fileProp ("file"), offsetProp ("offset"),
                               fpsProp ("fps"), durationProp ("duration"), widthProp ("width"),
                               heightProp ("height"), audioProp ("hasAudio");

        juce::ValueTree videoTree (te::Edit& edit)
        {
            return edit.state.getChildWithName (videoType);
        }

        // Tool on the PATH (ffmpeg, ffprobe) — or empty
        juce::String findTool (const juce::String& name)
        {
            juce::StringArray dirs;
            dirs.addTokens (juce::SystemStats::getEnvironmentVariable ("PATH", "/usr/bin:/bin"), ":", {});

            for (auto& d : dirs)
                if (auto f = juce::File (d).getChildFile (name); d.isNotEmpty() && f.existsAsFile())
                    return f.getFullPathName();

            return {};
        }

        // Runs a tool and waits (timeout in ms); false = not started, timeout
        // or exit code != 0. out holds stdout and stderr.
        bool runTool (const juce::StringArray& args, juce::String& out, int timeoutMs)
        {
            juce::ChildProcess p;

            if (! p.start (args, juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr))
            {
                out = "cannot start " + args[0];
                return false;
            }

            out = p.readAllProcessOutput();

            if (! p.waitForProcessToFinish (timeoutMs))
            {
                p.kill();
                out = args[0] + " timed out";
                return false;
            }

            return p.getExitCode() == 0;
        }

        juce::File mediaDirOf (DawdContext& ctx)
        {
            auto dir = ctx.tree ? ctx.tree->projectDir
                                : editFilePath (*ctx.edit).getParentDirectory();
            return dir.getChildFile ("media");
        }

        // Frame rate as a fraction ("30000/1001") → fps, 0 = unknown
        double parseRate (const juce::String& s)
        {
            auto num = s.upToFirstOccurrenceOf ("/", false, false).getDoubleValue();
            auto den = s.containsChar ('/') ? s.fromFirstOccurrenceOf ("/", false, false).getDoubleValue() : 1.0;
            return num > 0.0 && den > 0.0 ? num / den : 0.0;
        }

        // ffprobe: frame rate, length, size, sound. Without ffprobe the
        // fields stay away (the UI then reads length and size from the browser).
        // Error text = the file is no video ffprobe can read.
        juce::String probe (const juce::File& f, juce::ValueTree& v)
        {
            auto ffprobe = findTool ("ffprobe");

            if (ffprobe.isEmpty())
                return {};

            juce::String out;

            if (! runTool ({ ffprobe, "-v", "error", "-show_entries",
                             "stream=codec_type,avg_frame_rate,r_frame_rate,width,height:format=duration",
                             "-of", "json", f.getFullPathName() }, out, 20000))
                return "not a video file ffprobe can read: " + f.getFileName();

            auto j = juce::JSON::parse (out);
            bool video = false, audio = false;

            if (auto* streams = j.getProperty ("streams", {}).getArray())
                for (auto& s : *streams)
                {
                    auto type = s.getProperty ("codec_type", {}).toString();

                    if (type == "audio")
                        audio = true;

                    if (type != "video" || video)
                        continue;

                    video = true;
                    auto fps = parseRate (s.getProperty ("avg_frame_rate", {}).toString());

                    if (fps <= 0.0)
                        fps = parseRate (s.getProperty ("r_frame_rate", {}).toString());

                    if (fps > 0.0)
                        v.setProperty (fpsProp, std::round (fps * 1000.0) / 1000.0, nullptr);

                    v.setProperty (widthProp, (int) s.getProperty ("width", 0), nullptr);
                    v.setProperty (heightProp, (int) s.getProperty ("height", 0), nullptr);
                }

            if (! video)
                return "no video stream in " + f.getFileName();

            auto duration = j.getProperty ("format", {}).getProperty ("duration", {}).toString().getDoubleValue();

            if (duration > 0.0)
                v.setProperty (durationProp, std::round (duration * 1000.0) / 1000.0, nullptr);

            v.setProperty (audioProp, audio, nullptr);
            return {};
        }

        // Sync test video: frame number as text and as 12 bit blocks on top
        // (white = 1, highest bit left — machine-readable), a white flash
        // on the first frame of every second and a 1 kHz beep of 40 ms at
        // the same time (like a sync pop)
        juce::String makeTestPattern (DawdContext& ctx, int seconds, int fps, juce::File& out)
        {
            auto ffmpeg = findTool ("ffmpeg");

            if (ffmpeg.isEmpty())
                return "ffmpeg not found: install ffmpeg to build the sync test video";

            auto dir = mediaDirOf (ctx);

            if (! dir.isDirectory() && ! dir.createDirectory().wasOk())
                return "cannot create media dir";

            out = dir.getChildFile ("sync-test-" + juce::String (fps) + "fps-" + juce::String (seconds) + "s.webm");

            if (out.existsAsFile())
                return {};

            juce::String video = "color=c=0x303030:s=640x360:r=" + juce::String (fps) + ":d=" + juce::String (seconds);

            for (int k = 0; k < 12; ++k)
                video << ",drawbox=x=" << (11 - k) * 640 / 12 << ":y=0:w=52:h=30:c=white:t=fill:enable='mod(floor(n/"
                      << (1 << k) << "),2)'";

            video << ",drawbox=x=0:y=30:w=640:h=330:c=white:t=fill:enable='lt(mod(n," << fps << "),1)'";
            const auto text = ",drawtext=text='%{eif\\:n\\:d}':x=(w-tw)/2:y=150:fontsize=72:fontcolor=0x909090";
            const auto audio = "aevalsrc='if(lt(mod(t\\,1)\\,0.04)\\,0.5*sin(2*PI*1000*t)\\,0)':s=48000:d=" + juce::String (seconds);
            auto tmp = out.getSiblingFile (out.getFileNameWithoutExtension() + ".part.webm");
            juce::String log;

            // drawtext needs a font (fontconfig): without one the blocks and
            // the flash stay
            for (auto withText : { true, false })
            {
                if (runTool ({ ffmpeg, "-loglevel", "error", "-y", "-f", "lavfi", "-i", video + (withText ? text : ""),
                               "-f", "lavfi", "-i", audio, "-c:v", "libvpx", "-b:v", "600k", "-g", juce::String (fps),
                               "-c:a", "libvorbis", "-shortest", tmp.getFullPathName() }, log, 120000))
                    return tmp.moveFileTo (out) ? juce::String() : "cannot write " + out.getFileName();
            }

            tmp.deleteFile();
            return "ffmpeg could not build the sync test video: " + log.trim().substring (0, 300);
        }
    }

    juce::var videoState (te::Edit& edit)
    {
        auto v = videoTree (edit);

        if (! v.isValid())
            return {};

        auto o = new juce::DynamicObject();
        auto file = v.getProperty (fileProp).toString();
        o->setProperty ("file", file);
        o->setProperty ("offset", (double) v.getProperty (offsetProp, 0.0));

        // Loaded from the project file every property is text: numbers and the
        // bool go out as such
        for (auto id : { fpsProp, durationProp })
            if (v.hasProperty (id))
                o->setProperty (id, (double) v.getProperty (id));

        for (auto id : { widthProp, heightProp })
            if (v.hasProperty (id))
                o->setProperty (id, (int) v.getProperty (id));

        if (v.hasProperty (audioProp))
            o->setProperty (audioProp, (bool) v.getProperty (audioProp));

        if (! juce::File (file).existsAsFile())
            o->setProperty ("missing", true);

        return juce::var (o);
    }

    juce::ValueTree videoCopy (te::Edit& edit)
    {
        auto v = videoTree (edit);
        return v.isValid() ? v.createCopy() : juce::ValueTree();
    }

    void putVideo (te::Edit& edit, juce::ValueTree v, double shift)
    {
        if (! v.isValid())
            return;

        v.setProperty (offsetProp, std::round (((double) v.getProperty (offsetProp, 0.0) + shift) * 1.0e6) / 1.0e6, nullptr);

        if (auto old = videoTree (edit); old.isValid())
            edit.state.removeChild (old, nullptr);

        edit.state.appendChild (v, nullptr);
    }

    // setVideo {file, offset?} attaches a video (offset = song time of
    // frame 0, may be negative: the video starts before the song);
    // {offset} alone moves it; {testPattern: true, seconds?, fps?} builds
    // the sync test video in media/ and attaches it; {clear: true} removes it.
    juce::var opSetVideo (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        const bool clear = (bool) cmd.getProperty ("clear", false);
        const bool pattern = (bool) cmd.getProperty ("testPattern", false);
        const bool hasFile = cmd.hasProperty ("file");
        const bool hasOffset = cmd.hasProperty ("offset");

        if ((int) clear + (int) pattern + (int) hasFile > 1)
            return resultObj (false, { { "error", "one of file, testPattern or clear" } });

        auto old = videoTree (edit);

        if (clear)
        {
            if (! old.isValid())
                return resultObj (false, { { "error", "no video" } });

            edit.state.removeChild (old, nullptr);
            saveCurrentEdit (ctx);
            auto params = new juce::DynamicObject();
            params->setProperty ("clear", true);
            recordNodeAction (ctx, "collect", "setVideo", juce::var (params), {}, true);
            return resultObj (true, { { "video", juce::var() } });
        }

        if (! pattern && ! hasFile && ! hasOffset)
            return resultObj (false, { { "error", "nothing to set (file, offset, testPattern or clear)" } });

        double offset = old.isValid() ? (double) old.getProperty (offsetProp, 0.0) : 0.0;

        if (hasOffset)
        {
            auto o = cmd.getProperty ("offset", {});

            if (! (o.isDouble() || o.isInt() || o.isInt64()) || ! std::isfinite ((double) o))
                return resultObj (false, { { "error", "offset must be a number (seconds)" } });

            offset = std::round ((double) o * 1.0e6) / 1.0e6;
        }

        juce::ValueTree v;

        if (pattern || hasFile)
        {
            juce::File f;

            if (pattern)
            {
                const int seconds = (int) cmd.getProperty ("seconds", 16);
                const int fps = (int) cmd.getProperty ("fps", 25);

                if (seconds < 1 || seconds > 600)
                    return resultObj (false, { { "error", "seconds must be 1..600" } });

                if (! juce::Array<int> { 24, 25, 30, 50, 60 }.contains (fps))
                    return resultObj (false, { { "error", "fps must be 24, 25, 30, 50 or 60" } });

                if (auto err = makeTestPattern (ctx, seconds, fps, f); err.isNotEmpty())
                    return resultObj (false, { { "error", err } });
            }
            else
            {
                f = juce::File (cmd.getProperty ("file", {}).toString());

                if (! juce::File::isAbsolutePath (cmd.getProperty ("file", {}).toString()) || ! f.existsAsFile())
                    return resultObj (false, { { "error", "no such file: " + cmd.getProperty ("file", {}).toString() } });
            }

            v = juce::ValueTree (videoType);
            v.setProperty (fileProp, f.getFullPathName(), nullptr);

            if (auto err = probe (f, v); err.isNotEmpty())
                return resultObj (false, { { "error", err } });
        }
        else
        {
            if (! old.isValid())
                return resultObj (false, { { "error", "no video: attach one with file first" } });

            v = old.createCopy();
        }

        v.setProperty (offsetProp, offset, nullptr);

        if (old.isValid())
            edit.state.removeChild (old, nullptr);

        edit.state.appendChild (v, nullptr);
        saveCurrentEdit (ctx);

        // One action for the video (coalesce): dragging the offset books
        // the last value, not every step
        auto params = new juce::DynamicObject();
        params->setProperty ("file", v.getProperty (fileProp));
        params->setProperty ("offset", offset);
        recordNodeAction (ctx, "collect", "setVideo", juce::var (params), {}, true);

        return resultObj (true, { { "video", videoState (edit) } });
    }

    // addVideoAudio {name?}: the sound of the video as an audio clip on a
    // new track (default "Video audio"), at the song time of the video
    // (offset; a negative offset cuts the start). ffmpeg writes
    // media/<video>-audio.wav once; the clip goes in like addClip.
    juce::var opAddVideoAudio (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        auto v = videoTree (edit);

        if (! v.isValid())
            return resultObj (false, { { "error", "no video: attach one with setVideo first" } });

        auto video = juce::File (v.getProperty (fileProp).toString());

        if (! video.existsAsFile())
            return resultObj (false, { { "error", "video file missing: " + video.getFullPathName() } });

        if (v.hasProperty (audioProp) && ! (bool) v.getProperty (audioProp))
            return resultObj (false, { { "error", "the video has no sound" } });

        auto name = cmd.getProperty ("name", "Video audio").toString().trim();
        const auto tracks = userTracks (edit);

        if (auto err = checkTrackName (edit, (int) tracks.size(), name); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        auto ffmpeg = findTool ("ffmpeg");

        if (ffmpeg.isEmpty())
            return resultObj (false, { { "error", "ffmpeg not found: install ffmpeg to take the sound of a video" } });

        const double offset = (double) v.getProperty (offsetProp, 0.0);
        const double cut = juce::jmax (0.0, -offset);
        const double start = juce::jmax (0.0, offset);
        auto secs = sortedSections (edit);
        te::MarkerClip* section = nullptr;

        for (auto* s : secs)
            if (s->getPosition().getStart().inSeconds() <= start + 1.0e-6)
                section = s;

        if (section == nullptr)
            return resultObj (false, { { "error", "no section: add a section first" } });

        auto dir = mediaDirOf (ctx);

        if (! dir.isDirectory() && ! dir.createDirectory().wasOk())
            return resultObj (false, { { "error", "cannot create media dir" } });

        auto wav = dir.getChildFile (video.getFileNameWithoutExtension() + "-audio"
                                     + (cut > 0.0 ? "-from-" + juce::String (juce::roundToInt (cut * 1000.0)) + "ms" : juce::String())
                                     + ".wav");

        // Once per video (and cut): a clip may already play the file
        if (! wav.existsAsFile() || wav.getLastModificationTime() < video.getLastModificationTime())
        {
            auto tmp = wav.getSiblingFile (wav.getFileNameWithoutExtension() + ".part.wav");
            juce::StringArray args { ffmpeg, "-loglevel", "error", "-y" };

            if (cut > 0.0)
                args.addArray ({ "-ss", juce::String (cut, 6) });

            args.addArray ({ "-i", video.getFullPathName(), "-vn", "-map", "0:a:0", "-c:a", "pcm_s24le", tmp.getFullPathName() });
            juce::String log;

            if (! runTool (args, log, 600000) || ! tmp.moveFileTo (wav))
            {
                tmp.deleteFile();
                return resultObj (false, { { "error", "ffmpeg could not take the sound: " + log.trim().substring (0, 300) } });
            }
        }

        auto add = new juce::DynamicObject();
        add->setProperty ("track", -1);
        add->setProperty ("file", wav.getFullPathName());
        add->setProperty ("section", section->getName());
        add->setProperty ("start", start - section->getPosition().getStart().inSeconds());
        auto res = opAddClip (ctx, juce::var (add));

        if (! (bool) res.getProperty ("ok", false))
            return res;

        const int group = (int) res.getProperty ("laneOf", -1);
        renameTrack (edit, group, name);
        saveCurrentEdit (ctx);
        res.getDynamicObject()->setProperty ("trackName", name);
        res.getDynamicObject()->setProperty ("file", wav.getFullPathName());
        return res;
    }
}
