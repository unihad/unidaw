#pragma once

#include <juce_core/juce_core.h>

// Bundled resources (ui, kits, models, plugin-profiles, recipes)
// relative to the binary instead of via paths into the source folder — so dawd
// also runs on other machines and in the AppImage. Search order:
//   1. <folder of the binary>/<name>      (build folder: CMake creates
//                                           links into the source folder there;
//                                           portable folder)
//   2. <folder of the binary>/../share/unidaw/<name>   (install, AppImage)
//   3. $XDG_DATA_HOME/unidaw/<name>, else ~/.local/share/unidaw/<name>
//                                          (user folder, e.g. models)
// If the folder is missing everywhere, the user folder is returned (the
// user can create it there). --ui and --recipes still override this.
namespace dawd
{
    juce::File resourceDir (const juce::String& name);

    // Identity of the running binary (/proc/self/exe: device, inode,
    // mtime), noted once at start. The UI, test projects and guides are
    // read at runtime, the binary only at start: after a rebuild without
    // a restart the page offers ops the old binary does not know.
    // binaryReplaced() is true once the file at that path is another one
    // or gone (GET /health, GET /progress, state).
    void rememberBinary();
    bool binaryReplaced();
}
