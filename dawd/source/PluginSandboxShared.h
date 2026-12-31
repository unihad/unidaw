#pragma once

// Shared memory between dawd (proxy) and the plugin host
// process (dawd --plugin-host). Both sides are the same binary — the
// layout is therefore byte-for-byte equal (PositionInfo is copied raw).
//
// One memfd per plugin instance:
//  - RT channel: rtRequest/rtDone (futex), block header, audio in place,
//    MIDI there and back. dawd writes the block, increments rtRequest,
//    wakes the host and waits with a deadline for rtDone == rtRequest.
//  - Control channel: ctlRequest/ctlDone (futex), op, JSON text and blob in the
//    data area at the end (sparse: only written pages use RAM).
//  - Parameters: value + counter per parameter. dawd writes them from any
//    thread without a message; the host takes over changed values before every
//    block and before every control call that reads the state.
//  - Return path (phase 2): what the plugin reports itself (editor, own
//    modulation, output parameters in the block, new names) the host writes
//    as value + counter per parameter, gesture counter and infoSeq; every
//    report increments hostEvents. dawd polls this on the message thread
//    (timer and before every op), without a message and without waiting.
//  - Window (phase 2): the host reports position and click on close.

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <linux/futex.h>
#include <sys/syscall.h>
#include <type_traits>
#include <unistd.h>

namespace dawd::sandbox
{
    constexpr uint32_t shmMagic = 0x44535842;   // "DSXB"
    constexpr uint32_t shmVersion = 4;   // 3: host process for several instances (memfd via socket)
                                         // 4: outBase (report knows the dawd value, phase 4)
    constexpr int maxChannels = 32;
    constexpr int maxFrames = 8192;              // the proxy splits larger blocks
    constexpr int maxParams = 16384;
    constexpr size_t midiBytes = 256 * 1024;
    constexpr size_t controlBytes = 64u * 1024 * 1024;   // state/JSON per call

    enum class Op : uint32_t
    {
        none = 0,
        load,            // {desc, rate, block} -> description, buses, parameters, programs
        prepare,         // {rate, block, nonRealtime} -> {latency}
        release,
        getState,        // -> Blob
        setState,        // Blob -> {values, latency, program}
        setProgram,      // {index} -> {values, program}
        getText,         // {index, value} -> {text}
        getValueForText, // {index, text} -> {value}
        quit,
        info,            // -> names/units, values, programs, latency (after infoSeq)
        setProgramName,  // {index, name} -> {programs}
        setLayout,       // {inputs, outputs, apply} -> {supported}
        openWindow,      // {title, x, y} -> {} (editor in the host process)
        moveWindow,      // {x, y}
        closeWindow,
        editParam,       // {index, value}: control like the plugin's UI (--window-sim)
        hasEditor        // -> {hasEditor}; only on request: JUCE creates a view for this with VST3,
                         // LSP ends the process doing so without a display
    };

    enum RtFlags : uint32_t
    {
        rtNonRealtime = 1u << 0,
        rtBypassed    = 1u << 1,
        rtReset       = 1u << 2,
        rtHasPosition = 1u << 3
    };

    static_assert (std::is_trivially_copyable_v<juce::AudioPlayHead::PositionInfo>);
    static_assert (std::atomic<uint32_t>::is_always_lock_free);
    static_assert (std::atomic<float>::is_always_lock_free);

    struct alignas (64) Word
    {
        std::atomic<uint32_t> v { 0 };
    };

    struct Shm
    {
        uint32_t magic = 0, version = 0;
        std::atomic<int32_t> hostPid { 0 };
        std::atomic<uint32_t> hostReady { 0 };

        Word rtRequest, rtDone, ctlRequest, ctlDone;

        // RT block: dawd -> host
        struct alignas (64) Rt
        {
            int32_t numSamples = 0;
            int32_t numChannels = 0;
            uint32_t flags = 0;
            uint32_t midiInBytes = 0;
            juce::AudioPlayHead::PositionInfo position;
            // host -> dawd
            uint32_t midiOutBytes = 0;
            int32_t latency = 0;
            int64_t dspNs = 0;          // Compute time in the host (measurement)
        } rt;

        // Control channel
        struct alignas (64) Ctl
        {
            Op op = Op::none;
            uint32_t ok = 0;
            uint32_t jsonBytes = 0;
            uint64_t blobBytes = 0;
        } ctl;

        // Parameters dawd -> host; paramApplied = the counter the host
        // took over last (not equal to paramSeq: dawd value still pending)
        std::atomic<uint32_t> paramSeq[maxParams];
        std::atomic<float> paramValue[maxParams];
        std::atomic<uint32_t> paramApplied[maxParams];

        // Return path host -> dawd: what the plugin reports itself
        Word hostEvents;
        std::atomic<uint32_t> infoSeq { 0 };          // names/programs changed
        std::atomic<uint32_t> outSeq[maxParams];
        std::atomic<float> outValue[maxParams];
        // paramApplied at the time of the report: if paramSeq has moved on since,
        // dawd set a new value afterwards — the report is outdated (e.g.
        // LV2 reports all old values from the ports on prepare/setState, before
        // the host takes over the pending dawd value)
        std::atomic<uint32_t> outBase[maxParams];
        std::atomic<uint32_t> gestureBegin[maxParams];
        std::atomic<uint32_t> gestureEnd[maxParams];

        // Editor window in the host: position including title bar (as soon as the frame
        // is known) and clicks on close
        std::atomic<uint32_t> windowMoves { 0 }, windowCloseRequests { 0 };
        std::atomic<int32_t> windowX { 0 }, windowY { 0 };

        float audio[maxChannels][maxFrames];
        uint8_t midiIn[midiBytes];
        uint8_t midiOut[midiBytes];
    };

    constexpr size_t shmSize = sizeof (Shm) + controlBytes;

    inline uint8_t* controlData (Shm* s)   { return reinterpret_cast<uint8_t*> (s) + sizeof (Shm); }

    inline int64_t nowNs()
    {
        timespec t;
        clock_gettime (CLOCK_MONOTONIC, &t);
        return (int64_t) t.tv_sec * 1000000000LL + t.tv_nsec;
    }

    // Cross-process: no FUTEX_PRIVATE_FLAG
    inline void futexWait (std::atomic<uint32_t>& a, uint32_t expected, int64_t timeoutNs)
    {
        timespec ts { (time_t) (timeoutNs / 1000000000LL), (long) (timeoutNs % 1000000000LL) };
        syscall (SYS_futex, reinterpret_cast<uint32_t*> (&a), FUTEX_WAIT, expected, &ts, nullptr, 0);
    }

    // Host reports something (value, gesture, info, window) — dawd polls
    inline void bumpHostEvents (Shm* s)
    {
        s->hostEvents.v.fetch_add (1, std::memory_order_release);
    }

    inline void futexWake (std::atomic<uint32_t>& a)
    {
        syscall (SYS_futex, reinterpret_cast<uint32_t*> (&a), FUTEX_WAKE, 1, nullptr, nullptr, 0);
    }

    // Waits until a == target, at most until deadlineNs (nowNs time)
    inline bool waitUntilEquals (std::atomic<uint32_t>& a, uint32_t target, int64_t deadlineNs)
    {
        for (;;)
        {
            auto v = a.load (std::memory_order_acquire);

            if (v == target)
                return true;

            auto left = deadlineNs - nowNs();

            if (left <= 0)
                return false;

            futexWait (a, v, left);
        }
    }

    // Waits until a != seen, at most timeoutNs; returns the value
    inline uint32_t waitForChange (std::atomic<uint32_t>& a, uint32_t seen, int64_t timeoutNs)
    {
        auto v = a.load (std::memory_order_acquire);

        if (v == seen)
        {
            futexWait (a, seen, timeoutNs);
            v = a.load (std::memory_order_acquire);
        }

        return v;
    }

    // Control payload: JSON text, followed by a blob (state). false = too large
    inline bool writeControl (Shm* s, const juce::var& json, const void* blob, size_t blobBytes)
    {
        auto text = juce::JSON::toString (json, true).toStdString();

        if (text.size() + blobBytes > controlBytes)
            return false;

        auto* d = controlData (s);
        std::memcpy (d, text.data(), text.size());

        if (blobBytes > 0)
            std::memcpy (d + text.size(), blob, blobBytes);

        s->ctl.jsonBytes = (uint32_t) text.size();
        s->ctl.blobBytes = blobBytes;
        return true;
    }

    inline juce::var readControl (Shm* s, juce::MemoryBlock* blob)
    {
        auto jsonBytes = std::min<size_t> (s->ctl.jsonBytes, controlBytes);
        auto blobBytes = std::min<size_t> (s->ctl.blobBytes, controlBytes - jsonBytes);
        auto* d = controlData (s);

        if (blob != nullptr)
            blob->replaceAll (d + jsonBytes, blobBytes);

        return juce::JSON::parse (juce::String::fromUTF8 ((const char*) d, (int) jsonBytes));
    }

    // Bus layout in the control channel: {inputs, outputs}, per bus the channel types
    // (empty = bus off)
    inline juce::var layoutVar (const juce::AudioProcessor::BusesLayout& l, bool isInput)
    {
        juce::Array<juce::var> buses;

        for (auto& set : isInput ? l.inputBuses : l.outputBuses)
        {
            juce::Array<juce::var> types;

            for (auto t : set.getChannelTypes())
                types.add ((int) t);

            buses.add (types);
        }

        return buses;
    }

    inline juce::AudioProcessor::BusesLayout layoutFrom (const juce::var& args)
    {
        juce::AudioProcessor::BusesLayout l;

        for (auto isInput : { true, false })
            if (auto* a = args.getProperty (isInput ? "inputs" : "outputs", {}).getArray())
                for (auto& b : *a)
                {
                    juce::Array<juce::AudioChannelSet::ChannelType> t;

                    if (auto* ts = b.getArray())
                        for (auto& v : *ts)
                            t.add ((juce::AudioChannelSet::ChannelType) (int) v);

                    (isInput ? l.inputBuses : l.outputBuses).add (juce::AudioChannelSet::channelSetWithChannels (t));
                }

        return l;
    }

    // MIDI in memory: [int32 position][uint16 length][bytes], aligned to 4
    inline uint32_t writeMidi (uint8_t* dest, size_t capacity, const juce::MidiBuffer& midi, int start, int length, int offset)
    {
        size_t pos = 0;

        for (const auto m : midi)
        {
            if (m.samplePosition < start || m.samplePosition >= start + length)
                continue;

            auto need = (size_t) ((6 + m.numBytes + 3) & ~3);

            if (pos + need > capacity)
                break;

            int32_t at = m.samplePosition - start + offset;
            uint16_t n = (uint16_t) m.numBytes;
            std::memcpy (dest + pos, &at, 4);
            std::memcpy (dest + pos + 4, &n, 2);
            std::memcpy (dest + pos + 6, m.data, (size_t) m.numBytes);
            pos += need;
        }

        return (uint32_t) pos;
    }

    inline void readMidi (const uint8_t* src, uint32_t bytes, juce::MidiBuffer& out, int offset)
    {
        size_t pos = 0;

        while (pos + 6 <= bytes)
        {
            int32_t at;
            uint16_t n;
            std::memcpy (&at, src + pos, 4);
            std::memcpy (&n, src + pos + 4, 2);

            if (pos + 6 + n > bytes)
                break;

            out.addEvent (src + pos + 6, (int) n, at + offset);
            pos += (size_t) ((6 + n + 3) & ~3);
        }
    }
}
