#include "Push2Display.h"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <linux/usbdevice_fs.h>
#include <sys/ioctl.h>
#include <unistd.h>

// Push 2 display (Push2Display.h). Facts of the interface from the public
// manual of the maker, chapter "Display Interface"; no code of others.
namespace dawd
{
    namespace
    {
        constexpr int vendorId = 0x2982, productId = 0x1967;
        constexpr unsigned int bulkEndpoint = 0x01, displayInterface = 0;
        constexpr size_t chunk = 16384;                // host buffer per write (the manual: e.g. 16 KB)
        const juce::uint8 xorPattern[4] = { 0xE7, 0xF3, 0xE7, 0xFF };

        // Columns of 120 px: one per encoder above and per button below
        constexpr int column = push2DisplayWidth / 8;

        const juce::Colour background { 0xff000000 };
        const juce::Colour text { 0xffffffff };
        const juce::Colour dim { 0xff8c8c8c };
        const juce::Colour focusFill { 0xff1d3f73 };   // encoder in use
        const juce::Colour selectedFill { 0xffe6e6e6 };
        const juce::Colour play { 0xff2fbf4a };
        const juce::Colour rec { 0xffe0342c };

        juce::Font font (float size, bool bold)
        {
            return juce::Font (juce::FontOptions (size, bold ? juce::Font::bold : juce::Font::plain));
        }

        juce::String readSys (const juce::File& dir, const char* name)
        {
            return dir.getChildFile (name).loadFileAsString().trim();
        }
    }

    juce::Image push2RenderDisplay (const Push2DisplayContent& d)
    {
        juce::Image img (juce::Image::RGB, push2DisplayWidth, push2DisplayHeight, true, juce::SoftwareImageType());
        juce::Graphics g (img);
        g.fillAll (background);

        // Top: track, mode/module, transport
        g.setColour (text);
        g.setFont (font (22.0f, true));
        g.drawText (d.track, 8, 2, 400, 28, juce::Justification::centredLeft, true);
        g.setColour (dim);
        g.setFont (font (18.0f, false));
        g.drawText (d.title, 420, 2, 400, 28, juce::Justification::centredLeft, true);

        const auto tc = d.transport == "PLAY" ? play : d.transport == "REC" ? rec : dim;
        g.setColour (tc);
        g.setFont (font (18.0f, true));
        g.drawText (d.transport, 830, 2, 122, 28, juce::Justification::centredRight, false);
        g.setColour (dim.withAlpha (0.5f));
        g.fillRect (0, 32, push2DisplayWidth, 1);

        // Middle: name and value over each encoder
        for (int i = 0; i < 8; ++i)
        {
            const int x = i * column;

            if (i == d.focus)
            {
                g.setColour (focusFill);
                g.fillRect (x + 2, 36, column - 4, 88);
            }

            g.setColour (dim);
            g.setFont (font (16.0f, false));
            g.drawFittedText (d.names[(size_t) i], x + 4, 40, column - 8, 36, juce::Justification::centred, 2, 0.8f);
            g.setColour (text);
            g.setFont (font (20.0f, true));
            g.drawFittedText (d.values[(size_t) i], x + 4, 80, column - 8, 40, juce::Justification::centred, 2, 0.7f);
        }

        // Bottom: the tracks of the buttons under the display
        g.setColour (dim.withAlpha (0.5f));
        g.fillRect (0, 128, push2DisplayWidth, 1);

        for (int i = 0; i < 8; ++i)
        {
            const int x = i * column;

            if (d.tracks[(size_t) i].isEmpty())
                continue;

            if (i == d.selected)
            {
                g.setColour (selectedFill);
                g.fillRect (x + 2, 131, column - 4, 27);
            }

            g.setColour (i == d.selected ? background : text);
            g.setFont (font (16.0f, i == d.selected));
            g.drawText (d.tracks[(size_t) i], x + 6, 131, column - 12, 27, juce::Justification::centred, true);
        }

        return img;
    }

    const std::array<juce::uint8, 16>& push2FrameHeader()
    {
        static const std::array<juce::uint8, 16> h { 0xFF, 0xCC, 0xAA, 0x88, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
        return h;
    }

    juce::MemoryBlock push2EncodeFrame (const juce::Image& img)
    {
        juce::MemoryBlock mb ((size_t) push2LineBytes * push2DisplayHeight, true);
        auto* out = static_cast<juce::uint8*> (mb.getData());
        const juce::Image::BitmapData px (img, juce::Image::BitmapData::readOnly);

        for (int y = 0; y < push2DisplayHeight; ++y)
        {
            auto* line = out + (size_t) y * push2LineBytes;

            for (int x = 0; x < push2DisplayWidth && x < px.width && y < px.height; ++x)
            {
                const auto c = px.getPixelColour (x, y);
                const auto v = (juce::uint16) (((c.getBlue() >> 3) << 11) | ((c.getGreen() >> 2) << 5) | (c.getRed() >> 3));
                line[x * 2] = (juce::uint8) (v & 0xff);
                line[x * 2 + 1] = (juce::uint8) (v >> 8);
            }

            for (int i = 0; i < push2LineBytes; ++i)
                line[i] ^= xorPattern[i % 4];
        }

        return mb;
    }

    //==========================================================================
    Push2Usb::Push2Usb() : juce::Thread ("dawd push2 display") {}

    Push2Usb::~Push2Usb() { close(); }

    juce::String Push2Usb::error() const
    {
        std::lock_guard<std::mutex> l (lock);
        return err;
    }

    juce::String Push2Usb::path() const
    {
        std::lock_guard<std::mutex> l (lock);
        return devPath;
    }

    bool Push2Usb::open()
    {
        close();

        // The device in sysfs: idVendor/idProduct, bus and device number
        juce::File found;

        for (auto& dir : juce::File ("/sys/bus/usb/devices").findChildFiles (juce::File::findDirectories, false))
            if (readSys (dir, "idVendor").getHexValue32() == vendorId && readSys (dir, "idProduct").getHexValue32() == productId)
                { found = dir; break; }

        if (found == juce::File())
        {
            std::lock_guard<std::mutex> l (lock);
            err = {};
            devPath = {};
            return false;
        }

        const auto node = juce::String::formatted ("/dev/bus/usb/%03d/%03d",
                                                   readSys (found, "busnum").getIntValue(),
                                                   readSys (found, "devnum").getIntValue());
        const int f = ::open (node.toRawUTF8(), O_RDWR | O_CLOEXEC);
        juce::String e;

        if (f < 0)
            e = errno == EACCES ? "no permission for " + node + " (install the udev rule 60-unidaw-push2.rules and plug Push 2 in again)"
                                : "cannot open " + node + ": " + juce::String (std::strerror (errno));
        else
        {
            unsigned int iface = displayInterface;

            if (::ioctl (f, USBDEVFS_CLAIMINTERFACE, &iface) < 0)
            {
                e = "cannot claim the display interface of " + node + ": " + juce::String (std::strerror (errno));
                ::close (f);
            }
        }

        {
            std::lock_guard<std::mutex> l (lock);
            err = e;
            devPath = node;
        }

        if (e.isNotEmpty())
            return false;

        fd = f;
        failed = false;
        std::cerr << "[push2] display: " << node << "\n";
        startThread();
        return true;
    }

    void Push2Usb::close()
    {
        signalThreadShouldExit();
        notify();
        stopThread (3000);

        if (fd >= 0)
        {
            unsigned int iface = displayInterface;
            ::ioctl (fd, USBDEVFS_RELEASEINTERFACE, &iface);
            ::close (fd);
            fd = -1;
        }

        std::lock_guard<std::mutex> l (lock);
        hasNext = false;
        next.reset();
    }

    void Push2Usb::send (juce::MemoryBlock frame)
    {
        if (! isOpen())
            return;

        {
            std::lock_guard<std::mutex> l (lock);
            next = std::move (frame);
            hasNext = true;
        }

        notify();
    }

    bool Push2Usb::write (const void* data, size_t size)
    {
        auto* p = static_cast<const juce::uint8*> (data);

        for (size_t done = 0; done < size;)
        {
            const auto n = std::min (chunk, size - done);
            usbdevfs_bulktransfer t {};
            t.ep = bulkEndpoint;
            t.len = (unsigned int) n;
            t.timeout = 1000;
            t.data = const_cast<juce::uint8*> (p + done);

            if (::ioctl (fd, USBDEVFS_BULK, &t) < 0)
            {
                std::lock_guard<std::mutex> l (lock);
                err = juce::String ("display write failed: ") + juce::String (std::strerror (errno));
                return false;
            }

            done += n;
        }

        return true;
    }

    void Push2Usb::run()
    {
        while (! threadShouldExit())
        {
            juce::MemoryBlock frame;
            {
                std::lock_guard<std::mutex> l (lock);

                if (hasNext)
                {
                    frame = std::move (next);
                    hasNext = false;
                }
            }

            if (frame.isEmpty())
            {
                wait (500);
                continue;
            }

            const auto& h = push2FrameHeader();

            if (! write (h.data(), h.size()) || ! write (frame.getData(), frame.getSize()))
            {
                failed = true;   // unplugged: the control looks for the device again
                std::cerr << "[push2] " << error() << "\n";
                return;
            }

            ++sent;
        }
    }
}
