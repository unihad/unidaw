#pragma once

#include <juce_graphics/juce_graphics.h>

#include <array>
#include <atomic>
#include <mutex>

// Display of the Ableton Push 2 (960 x 160 pixels over its own USB bulk
// interface, not MIDI). Facts from the public "Push 2 MIDI and Display
// Interface Manual" (rev. 1.1, chapter "Display Interface"): vendor 0x2982,
// product 0x1967, interface 0, bulk endpoint 0x01; a frame is a 16-byte
// header and 160 lines of 2048 bytes (960 pixels of 16 bit, blue in the high
// 5 bits, red in the low 5 bits, little endian, then 128 filler bytes), each
// XORed with the pattern E7 F3 E7 FF; without a frame for 2 s the display
// turns black. unidaw talks to the device through the Linux usbfs
// (/dev/bus/usb), without a USB library — it needs write access to the
// device node (udev rule dawd/udev/60-unidaw-push2.rules). No code of others.
namespace dawd
{
    // What the display shows: the selected track, the mode (Mix or the
    // module and page in Device), the transport, name and value over each
    // of the eight encoders, the tracks of the buttons under the display
    struct Push2DisplayContent
    {
        juce::String track, title, transport;      // transport: "PLAY" | "REC" | "STOP"
        std::array<juce::String, 8> names, values, tracks;
        int focus = -1;                            // encoder touched or turned (0..7)
        int selected = -1;                         // selected track among the 8 below

        bool operator== (const Push2DisplayContent& o) const
        {
            return track == o.track && title == o.title && transport == o.transport && names == o.names
                && values == o.values && tracks == o.tracks && focus == o.focus && selected == o.selected;
        }

        bool operator!= (const Push2DisplayContent& o) const { return ! operator== (o); }
    };

    constexpr int push2DisplayWidth = 960, push2DisplayHeight = 160;
    constexpr int push2LineBytes = 2048;           // 1920 bytes of pixels + 128 filler

    // The picture (960 x 160, RGB)
    juce::Image push2RenderDisplay (const Push2DisplayContent&);

    // The 16 bytes before every frame
    const std::array<juce::uint8, 16>& push2FrameHeader();

    // Pixels of the picture as the device reads them: 160 x 2048 bytes,
    // BGR565 little endian with filler, XORed (without the header)
    juce::MemoryBlock push2EncodeFrame (const juce::Image&);

    // The device on USB: finds it, claims interface 0 and writes frames
    // from a thread of its own (a frame is 320 KB, the write blocks)
    class Push2Usb : private juce::Thread
    {
    public:
        Push2Usb();
        ~Push2Usb() override;

        // Look for the device and open it; false with error() when it is
        // there but cannot be used (permission, busy). Not found = false, ""
        bool open();
        void close();
        bool isOpen() const { return fd >= 0 && ! failed; }
        bool lost() const { return fd >= 0 && failed; }   // a write failed (unplugged)
        juce::String error() const;
        juce::String path() const;
        int framesSent() const { return sent.load(); }

        // Hand over the next frame (encoded); an older one not yet sent is dropped
        void send (juce::MemoryBlock frame);

    private:
        void run() override;
        bool write (const void* data, size_t size);

        int fd = -1;
        std::atomic<bool> failed { false };
        std::atomic<int> sent { 0 };
        mutable std::mutex lock;
        juce::String err, devPath;
        juce::MemoryBlock next;
        bool hasNext = false;
    };
}
