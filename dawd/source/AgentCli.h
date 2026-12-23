#pragma once

#include <juce_core/juce_core.h>

#include <atomic>
#include <thread>
#include <vector>

#include <sys/types.h>

// Local agent CLI as a chat partner in the Flow UI (ops/Agent.cpp): unidaw
// starts the agent CLI of the user (Claude Code, opencode) with the unidaw MCP
// server and passes messages in and the stream out — no API key in unidaw, the
// CLI brings its own login (ARCHITECTURE.md, section "Agent chat").
//
// Claude Code: one process per chat, `claude -p` with stream-json on stdin
// and stdout. opencode: one process per message, `opencode run --format
// json`; the next one continues the session with --session. A reader thread
// turns the stdout lines into chat events (text, tool, toolResult, done,
// exit) with a running seq; agentStatus {since} reads them on the message
// thread. The agent's own ops arrive through the MCP server over HTTP like
// those of any other agent.
namespace dawd
{
    struct AgentCliInfo
    {
        juce::String name;      // "claude", "opencode" — the address in agentStart
        juce::String title;     // shown in the UI
        juce::String path;      // empty = not installed
        juce::String install;   // how to install it (English, shown in the UI)
    };

    // Known CLIs, looked up in PATH and ~/.local/bin on every call
    std::vector<AgentCliInfo> detectAgentClis();

    struct AgentLaunch
    {
        juce::String cli;           // name of the CLI, also selects the stream format
        juce::StringArray argv;     // argv[0] = full path
        juce::File workDir, errFile;
        juce::StringPairArray env;  // added to the environment of unidaw
        // false: one process for the whole chat, messages on stdin.
        // true: one process per message — argv + [--session <id>] + message;
        // the first message of a session starts with firstPrefix.
        bool perMessage = false;
        juce::String firstPrefix;
    };

    class AgentCli
    {
    public:
        ~AgentCli();

        // Starts the chat (perMessage: the first process starts with the
        // first message); stderr goes to errFile. Returns the error ("" = started).
        juce::String start (const AgentLaunch& launch);
        // One user message; error if not running or still busy with the last one.
        // context (where the user asked from, e.g. the search): goes to the
        // CLI before the text, the user event carries it apart
        juce::String send (const juce::String& text, const juce::String& context = {});
        void stop();

        bool running() const { return perMessage ? active.load() : pid > 0 && ! ended.load(); }
        bool busy() const { return running() && isBusy.load(); }
        juce::String cliName() const { return name; }
        // Step of the chat: counts up with every message (over restarts of the
        // CLI, unique while unidaw runs); the ops of the agent belong to it
        int turn() const { return turnNo.load(); }
        juce::String sessionId();

        // Events with seq > since; next = seq to pass the next time
        juce::var eventsSince (int since, int& next);

        // A hint of unidaw in the chat (type "hint"; also while the CLI does
        // not run): the UI shows it with "Ask the producer" and "Dismiss"
        void hint (juce::DynamicObject* ev);
        // seq of the last hint (position carries it: the UI fetches the
        // chat when it changes, also with the Agent tab closed)
        int hintSeq() const { return hintSeqNo.load(); }

    private:
        juce::String spawn (const juce::StringArray& argv);   // fork + exec, sets pid, inFd, outFd
        void reap();                                           // joins the reader, closes the pipes
        void readLoop();
        void handleLine (const juce::String& line);
        void handleRunJson (const juce::var& j);               // opencode run --format json
        void addEvent (juce::DynamicObject* ev);

        AgentLaunch launch;
        bool perMessage = false;
        juce::String name;
        juce::File errLog;
        pid_t pid = -1;
        int inFd = -1, outFd = -1;
        std::thread reader;
        std::atomic<bool> ended { false }, isBusy { false }, stopping { false }, active { false };
        std::atomic<int> turnNo { 0 }, hintSeqNo { 0 };

        juce::CriticalSection lock;   // events, seq, session
        std::vector<juce::var> events;
        int seq = 0;
        juce::String session;
    };
}
