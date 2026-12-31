#pragma once

#include <juce_core/juce_core.h>

#include <atomic>
#include <deque>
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
// turns the stdout lines into chat events (text, tool, toolResult, delivered,
// done, exit) with a running seq; agentStatus {since} reads them on the message
// thread. send may run on any thread: agentSend does not wait for the message
// thread (ops/Agent.cpp, agentSendDirect). A message sent while the agent works waits: Claude Code takes it in
// at its next tool result (or starts the next step with it), for opencode
// unidaw keeps it and starts the next process with it. The agent's own ops arrive through the MCP server over HTTP like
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
        // Continue the last conversation if it was with this CLI (canResume);
        // false: a new one
        bool resume = false;
    };

    class AgentCli
    {
    public:
        ~AgentCli();

        // Starts the chat (perMessage: the first process starts with the
        // first message); stderr goes to errFile. Returns the error ("" = started).
        juce::String start (const AgentLaunch& launch);
        struct Sent
        {
            juce::String error;     // "" = sent
            int message = 0;        // number of the message: user, delivered and done events name it
            bool waiting = false;   // the agent works: it has not read the message yet
            int since = 0;          // seq before its user event
            int turn = 0;           // its step of the chat (0 while it waits)
        };

        // One user message; error if not running. While the agent works the
        // message waits: a "delivered" event says when the agent got it, in
        // the running step or in the next one.
        // context (where the user asked from, e.g. the search): goes to the
        // CLI before the text, the user event carries it apart
        // notes (the decisions of the project): goes before both, also apart
        // sendId (chosen by the sender, also in the user event): a second send
        // with the same one passes nothing on and returns the first answer
        Sent send (const juce::String& text, const juce::String& context = {}, const juce::String& notes = {},
                   const juce::String& sendId = {});
        void stop();

        bool running() const { return perMessage ? active.load() : pid > 0 && ! ended.load(); }
        bool busy() const { return running() && isBusy.load(); }
        juce::String cliName() const { const juce::ScopedLock sl (lock); return name; }
        // Step of the chat: from a message to the end of the work on it, with the
        // messages that reached the agent meanwhile. Counts up over restarts of
        // the CLI, unique while unidaw runs; the ops of the agent belong to it
        int turn() const { return turnNo.load(); }
        juce::String sessionId();
        // The last conversation was with this CLI and has a message: a start
        // with resume continues it, also after stop or a crash
        bool canResume (const juce::String& cli);

        // Events with seq > since; next = seq to pass the next time
        juce::var eventsSince (int since, int& next);

        // A hint of unidaw in the chat (type "hint"; also while the CLI does
        // not run): the UI shows it with "Ask the producer" and "Dismiss"
        void hint (juce::DynamicObject* ev);
        // seq of the last hint (position carries it: the UI fetches the
        // chat when it changes, also with the Agent tab closed)
        int hintSeq() const { return hintSeqNo.load(); }
        // Takes the hint with this seq out of the chat for good ("Dismiss");
        // false = no such hint
        bool dismissHint (int hintSeq);

    private:
        juce::String spawn (const juce::StringArray& argv);   // fork + exec, sets pid, inFd, outFd
        void reap();                                           // joins the reader, closes the pipes
        struct Message
        {
            int id = 0;
            juce::String uuid;   // Claude Code repeats it when the agent gets the message
            juce::String body;   // what goes to the CLI (context and text)
        };

        juce::String spawnMessage (const juce::String& body);  // perMessage: the process for one message
        bool writeMessage (const Message& m);                  // Claude Code: one line on stdin
        void beginStep();                                      // the next turn, without messages yet
        void deliver (const Message& m);                       // a waiting message reached the agent in this step
        void endStep (juce::DynamicObject* done);              // done event with the messages of the step
        void readLoop();
        bool readProcess();
        void handleLine (const juce::String& line);
        void handleRunJson (const juce::var& j);               // opencode run --format json
        void addEvent (juce::DynamicObject* ev);

        AgentLaunch launch;
        std::atomic<bool> perMessage { false };
        juce::String name;
        juce::File errLog;
        std::atomic<pid_t> pid { -1 };
        int inFd = -1, outFd = -1;
        std::thread reader;
        std::atomic<bool> ended { false }, isBusy { false }, stopping { false }, active { false };
        std::atomic<int> turnNo { 0 }, hintSeqNo { 0 };

        // One start, send or stop at a time: pid, pipes, reader, launch, sentIds.
        // Taken before lock, never by the reader thread
        juce::CriticalSection callLock;
        std::deque<std::pair<juce::String, Sent>> sentIds;   // the last sendIds with their answer

        // events, seq, session, talked, resumeUnproven, name, waiting, stepMessages; also held where a
        // step begins or ends (caller and reader thread)
        juce::CriticalSection lock;
        std::vector<Message> waiting;           // sent, not read by the agent yet
        juce::Array<juce::var> stepMessages;    // numbers of the messages of the running step
        int messageNo = 0;
        std::vector<juce::var> events;
        int seq = 0;
        juce::String session;                   // kept after the end: the next start continues it
        bool talked = false;                    // the session has a message (the CLI keeps no empty one)
        bool resumeUnproven = false;            // started with resume, the CLI has not opened the session yet
    };
}
