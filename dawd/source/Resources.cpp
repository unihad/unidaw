#include "Resources.h"

#include <cstdlib>
#include <climits>
#include <sys/stat.h>
#include <unistd.h>

namespace dawd
{
    juce::File resourceDir (const juce::String& name)
    {
        // JUCE resolves links (e.g. /usr/local/bin/dawd) to the real location
        auto exeDir = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getParentDirectory();

        auto dataHome = juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile (".local/share");

        if (auto* xdg = std::getenv ("XDG_DATA_HOME"); xdg != nullptr && juce::File::isAbsolutePath (xdg))
            dataHome = juce::File (xdg);

        const juce::File candidates[] = { exeDir.getChildFile (name),
                                          exeDir.getParentDirectory().getChildFile ("share/unidaw").getChildFile (name),
                                          dataHome.getChildFile ("unidaw").getChildFile (name) };

        for (auto& dir : candidates)
            if (dir.isDirectory())
                return dir;

        return candidates[2];
    }

    namespace
    {
        // Written once in main() before the HTTP server starts, read only after
        struct BinaryId { std::string path; dev_t dev = 0; ino_t ino = 0; timespec mtime {}; bool known = false; };
        BinaryId startBinary;
    }

    void rememberBinary()
    {
        char buf[PATH_MAX];
        auto n = readlink ("/proc/self/exe", buf, sizeof (buf) - 1);
        struct stat st {};

        if (n <= 0)
            return;

        buf[n] = 0;

        if (stat (buf, &st) != 0)
            return;

        startBinary = { buf, st.st_dev, st.st_ino, st.st_mtim, true };
    }

    bool binaryReplaced()
    {
        if (! startBinary.known)
            return false;

        struct stat st {};

        if (stat (startBinary.path.c_str(), &st) != 0)
            return true;   // deleted

        return st.st_dev != startBinary.dev || st.st_ino != startBinary.ino
            || st.st_mtim.tv_sec != startBinary.mtime.tv_sec || st.st_mtim.tv_nsec != startBinary.mtime.tv_nsec;
    }
}
