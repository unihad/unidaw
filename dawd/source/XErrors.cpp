// Log X errors instead of exiting.
//
// JUCE sets its X error handler (and XInitThreads) only for a
// JUCEApplication: XWindowSystem::XWindowSystem() asks
// JUCEApplicationBase::isStandaloneApp() (juce_XWindowSystem_linux.cpp).
// dawd, plugin host and scan child start with ScopedJuceInitialiser_GUI —
// without an own handler every X error ended the process (default handler
// of Xlib: message, exit 1), e.g. BadAtom from XWindowSystem::isHidden without
// _NET_WM_STATE (window manager without EWMH) or BadWindow from an editor.
// JUCE itself checks the return of such calls (isHidden: "not
// hidden") — continuing is what a JUCEApplication does.
//
// Access to Xlib as in JUCE (juce_gui_extra.cpp, juce_opengl.cpp …):
// JUCE_GUI_BASICS_INCLUDE_XHEADERS exposes X11Symbols, JUCE loads libX11
// at run time (dlopen) — dawd links nothing new. Own file because
// the X headers bring macros like None/Bool/Status.
#define JUCE_GUI_BASICS_INCLUDE_XHEADERS 1
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_events/native/juce_EventLoopInternal_linux.h>

#include <cstdlib>
#include <iostream>
#include <map>
#include <mutex>
#include <string>
#include <unistd.h>

namespace dawd
{
    namespace
    {
        // Like X11ErrorHandling::errorHandler in JUCE (there only with
        // JUCE_DEBUG_XERRORS and DBG, so silent in release): error and
        // request text from the Xlib error database — local, without
        // a request to the server (a handler must not make one).
        // The same error often comes in series (BadAtom from isHidden on every
        // move: ~200 in 5 s): logged the 1st, 10th, 100th … time.
        int onXError (::Display* display, XErrorEvent* event)
        {
            static std::mutex lock;
            static std::map<std::pair<int, int>, long> counts;   // (error, request) -> count
            long n;

            {
                const std::lock_guard<std::mutex> l (lock);
                n = ++counts[{ (int) event->error_code, (int) event->request_code }];
            }

            auto p = n;

            while (p % 10 == 0)
                p /= 10;

            if (p != 1)   // not 1, 10, 100 …
                return 0;

            char errorStr[64] = {}, requestStr[64] = {};

            if (auto* x = juce::X11Symbols::getInstanceWithoutCreating())
            {
                x->xGetErrorText (display, event->error_code, errorStr, 64);
                x->xGetErrorDatabaseText (display, "XRequest", juce::String (event->request_code).toUTF8(),
                                          "Unknown", requestStr, 64);
            }

            std::cerr << "[x11 " << ::getpid() << "] X error: " << errorStr << " (code " << (int) event->error_code
                      << "), request " << requestStr << " (" << (int) event->request_code << "), ignored"
                      << (n > 1 ? " (" + std::to_string (n) + " times)" : std::string()) << "\n";
            return 0;
        }
    }

    void installXErrorHandler()
    {
        // Without DISPLAY dawd opens no windows (displayError) — then everything
        // stays as before, libX11 is not loaded (test suite: empty DISPLAY)
        auto* d = std::getenv ("DISPLAY");

        if (d == nullptr || *d == 0)
            return;

        auto* x = juce::X11Symbols::getInstance();

        if (! x->loadAllSymbols())
            return;

        // Like XWindowSystem for a JUCEApplication: first XInitThreads, then
        // the handlers — before the first Xlib call (JUCE opens the display
        // only at the first window). libX11 1.8.13 (here) calls XInitThreads
        // itself already on load (gdb: breakpoint in XInitThreads from
        // _dl_init); the second call then only returns True.
        x->xInitThreads();
        x->xSetErrorHandler (onXError);

        // IO errors (connection to the X server gone) stay with the Xlib
        // default: message "XIO: fatal IO error …", exit 1. JUCE cannot
        // reconnect (XWindowSystem keeps the dead display) and ends
        // a JUCEApplication too (ioErrorHandler: "connection to X server
        // broken, terminating"); the service restarts with Restart=on-failure.
    }

    void dispatchQueuedXEvents()
    {
        auto* ws = juce::XWindowSystem::getInstanceWithoutCreating();
        auto* x = juce::X11Symbols::getInstanceWithoutCreating();
        auto* display = ws != nullptr ? ws->getDisplay() : nullptr;

        if (x == nullptr || display == nullptr)
            return;

        // QueuedAlready: only look at the queue, without a request to the
        // server; then the same path as with a readable connection
        if (x->xEventsQueued (display, QueuedAlready) > 0)
            juce::LinuxEventLoopInternal::invokeEventLoopCallbackForFd (x->xConnectionNumber (display));
    }
}
