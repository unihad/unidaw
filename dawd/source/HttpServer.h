#pragma once

#include <tracktion_engine/tracktion_engine.h>

#include <poll.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <functional>
#include <iostream>
#include <optional>
#include <string>
#include <thread>
#include <vector>

struct HttpReply
{
    juce::String contentType;
    std::string body;
    int status = 200;
    std::string headers;   // extra header lines, each ending in \r\n (Content-Range)
};

// Accepting and reading requests run on the server thread (one poll over
// the open connections) — handle sees the requests in the order they are
// complete (commands are put into the message queue there, the order stays
// as before); a connection that sends nothing holds no other one.
// handle returns a continuation that builds the response on its own thread per
// connection (wait for the message thread, read files).
// So the server answers GET /progress, /health or /audio while a
// long command (treeCheckout loads plugins) holds the message thread.
class HttpServer
{
public:
    using Reply = std::function<HttpReply()>;

    // Body as raw bytes: /upload carries binary files (audio), they must
    // not go through a UTF-8 conversion. /command decodes itself.
    // headers: the raw header lines (Range for /video)
    std::function<Reply (const juce::String& method, const juce::String& path, const std::string& body,
                         const std::string& headers)> handle;

    // Protection of the localhost API (ARCHITECTURE.md, Securing the localhost API):
    // Host only 127.0.0.1:<port>/localhost:<port> (against DNS rebinding),
    // Origin only the own UI or none (scripts, MCP), every POST with
    // the session token (Authorization: Bearer <token>)
    std::string token;
    juce::String tokenFile;   // only for the error message

    bool start (int listenPort)
    {
        port = listenPort;
        return socket.createListener (port, "127.0.0.1");
    }

    void run()
    {
        // Connections whose request is not complete yet, read with one poll
        // over all of them. Waiting for the bytes of one connection held every
        // other request: a client that connects and sends nothing (Chromium
        // opens spare connections, a stopped process) cost every request
        // behind it up to 10 s, a second one 20 s (2026-12-18).
        struct Pending
        {
            std::shared_ptr<juce::StreamingSocket> client;
            std::string request;
            juce::uint32 lastData;   // ms; 10 s without a byte: dropped
        };

        std::vector<Pending> pending;

        while (! quit)
        {
            std::vector<pollfd> fds { { socket.getRawSocketHandle(), POLLIN, 0 } };

            for (auto& p : pending)
                fds.push_back ({ p.client->getRawSocketHandle(), POLLIN, 0 });

            // Short timeout: stop() only sets quit and closes the listener
            if (::poll (fds.data(), (nfds_t) fds.size(), 200) < 0 && errno != EINTR)
                break;

            if (quit)
                break;

            const auto now = juce::Time::getMillisecondCounter();
            std::vector<Pending> waiting;

            // In accept order: requests that are complete in the same round
            // reach handle in the order their connections came
            for (size_t i = 0; i < pending.size(); ++i)
            {
                auto& p = pending[i];

                if (fds[i + 1].revents != 0)
                {
                    char buffer[65536];
                    auto n = p.client->read (buffer, (int) sizeof (buffer), false);

                    if (n <= 0)   // closed or failed before the request was complete
                        continue;

                    p.request.append (buffer, (size_t) n);
                    p.lastData = now;

                    if (complete (p.request))
                    {
                        respond (p.client, toReply (p.request));
                        continue;
                    }
                }

                if (now - p.lastData < 10000)
                    waiting.push_back (std::move (p));
            }

            pending = std::move (waiting);

            if (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL))
                break;

            if (fds[0].revents & POLLIN)
            {
                std::shared_ptr<juce::StreamingSocket> client (socket.waitForNextConnection());

                if (client == nullptr)
                    break;

                pending.push_back ({ client, {}, now });
            }
        }
    }

    // Running responses have up to waitMs time (a command that still waits
    // for the ended message thread does not come back)
    void stop (int waitMs = 3000)
    {
        quit = true;
        socket.close();

        for (int i = 0; i < waitMs / 10 && *active > 0; ++i)
            std::this_thread::sleep_for (std::chrono::milliseconds (10));
    }

private:
    void respond (std::shared_ptr<juce::StreamingSocket> client, Reply reply)
    {
        if (! reply)
            return;

        auto count = active;
        ++*count;
        std::thread ([count, client, reply]
        {
            auto r = reply();
            // no-store: Firefox otherwise stored every POST response as its own
            // cache entry — the UI polls ~14x/s, after days 400,000
            // entries (2.2 GB), the cache thread ran full all the time and
            // held up every request of the page (2026-10-20)
            auto statusLine = r.status == 401 ? std::string ("401 Unauthorized")
                            : r.status == 403 ? std::string ("403 Forbidden")
                            : r.status == 206 ? std::string ("206 Partial Content")
                            : r.status == 416 ? std::string ("416 Range Not Satisfiable")
                            : std::string ("200 OK");
            auto head = "HTTP/1.1 " + statusLine + "\r\nContent-Type: " + r.contentType.toStdString()
                        + "\r\nContent-Length: " + std::to_string (r.body.size())
                        + "\r\nCache-Control: no-store"
                        + "\r\n" + r.headers
                        + "Connection: close\r\n\r\n";

            if (sendAll (*client, head))
                sendAll (*client, r.body);

            --*count;
        }).detach();
    }

    // All bytes, or false once the client is gone. The socket does not block
    // (JUCE sets that in read), so one write takes only what fits into the
    // buffer of the kernel: a reply of 14 MB arrived cut off (2026-12-28).
    // No time limit: a client on this machine may pause (a browser that has
    // buffered enough audio), and poll returns when its connection closes.
    static bool sendAll (juce::StreamingSocket& client, const std::string& data)
    {
        for (size_t sent = 0; sent < data.size();)
        {
            auto n = client.write (data.data() + sent, (int) std::min (data.size() - sent, (size_t) 1 << 20));

            if (n >= 0)
            {
                sent += (size_t) n;
                continue;
            }

            if (errno == EINTR)
                continue;

            if (errno != EAGAIN && errno != EWOULDBLOCK)
                return false;

            pollfd fd { client.getRawSocketHandle(), POLLOUT, 0 };

            if (::poll (&fd, 1, -1) < 0 && errno != EINTR)
                return false;
        }

        return true;
    }

    // Header and body (Content-Length) are there
    static bool complete (const std::string& request)
    {
        auto headerEnd = request.find ("\r\n\r\n");
        return headerEnd != std::string::npos
            && request.size() >= headerEnd + 4 + contentLength (request.substr (0, headerEnd));
    }

    Reply toReply (const std::string& request)
    {
        auto headerEnd = request.find ("\r\n\r\n");
        auto bodyLength = contentLength (request.substr (0, headerEnd));
        auto body = request.substr (headerEnd + 4, bodyLength);
        auto firstLineEnd = request.find ("\r\n");
        auto firstLine = request.substr (0, firstLineEnd);
        auto space = firstLine.find (' ');
        auto pathEnd = firstLine.find (' ', space + 1);
        auto method = firstLine.substr (0, space);
        auto path = firstLine.substr (space + 1, pathEnd - space - 1);
        auto headers = request.substr (firstLineEnd, headerEnd - firstLineEnd);

        if (auto refusal = refuse (method, headers))
        {
            std::cerr << "[server] refused " << method << " " << path << ": " << refusal->body << "\n";
            return [r = *refusal] { return r; };
        }

        return handle (juce::String (method.c_str()), juce::String (path.c_str()), body, headers);
    }

    // Rejection or nothing — before every route, also before GET /ui (the page
    // carries the token)
    std::optional<HttpReply> refuse (const std::string& method, const std::string& headers) const
    {
        auto fail = [] (int status, const juce::String& error)
        {
            auto o = new juce::DynamicObject();
            o->setProperty ("ok", false);
            o->setProperty ("error", error);
            return HttpReply { "application/json", juce::JSON::toString (juce::var (o), true).toStdString(), status };
        };

        const auto p = std::to_string (port);
        auto host = header (headers, "host");

        if (! host || (*host != "127.0.0.1:" + p && lower (*host) != "localhost:" + p))
            return fail (403, "forbidden host: unidaw answers only to Host 127.0.0.1:" + juce::String (port)
                                  + " or localhost:" + juce::String (port));

        auto origin = header (headers, "origin");

        if (origin && *origin != "http://127.0.0.1:" + p && lower (*origin) != "http://localhost:" + p)
            return fail (403, "forbidden origin: only the unidaw UI (http://127.0.0.1:" + juce::String (port)
                                  + ") or no Origin (scripts, MCP)");

        if (method == "POST")
        {
            auto auth = header (headers, "authorization");
            const std::string prefix = "Bearer ";

            if (token.empty() || ! auth || auth->compare (0, prefix.size(), prefix) != 0
                || ! sameToken (auth->substr (prefix.size()), token))
                return fail (401, "missing or wrong token: send the header Authorization: Bearer <token>, "
                                  "the token is in " + tokenFile + " (or UNIDAW_TOKEN)");
        }

        return std::nullopt;
    }

    // Comparison without early exit (run time reveals no position)
    static bool sameToken (const std::string& a, const std::string& b)
    {
        if (a.size() != b.size())
            return false;

        unsigned char diff = 0;

        for (size_t i = 0; i < a.size(); ++i)
            diff |= (unsigned char) (a[i] ^ b[i]);

        return diff == 0;
    }

    static std::string lower (std::string s)
    {
        std::transform (s.begin(), s.end(), s.begin(), [] (unsigned char c) { return (char) std::tolower (c); });
        return s;
    }

public:
    // Value of the first header name (lower case), without surrounding whitespace
    static std::optional<std::string> header (const std::string& headers, const std::string& name)
    {
        size_t pos = 0;

        while (pos < headers.size())
        {
            auto end = headers.find ("\r\n", pos);

            if (end == std::string::npos)
                end = headers.size();

            auto line = headers.substr (pos, end - pos);
            auto colon = line.find (':');

            if (colon != std::string::npos && lower (line.substr (0, colon)) == name)
            {
                auto v = line.substr (colon + 1);
                auto b = v.find_first_not_of (" \t");
                auto e = v.find_last_not_of (" \t");
                return b == std::string::npos ? std::string() : v.substr (b, e - b + 1);
            }

            pos = end + 2;
        }

        return std::nullopt;
    }

private:
    // Header names are case-insensitive (Node fetch sends content-length)
    static size_t contentLength (const std::string& headers)
    {
        std::string lower (headers);
        std::transform (lower.begin(), lower.end(), lower.begin(), [] (unsigned char c) { return (char) std::tolower (c); });
        auto pos = lower.find ("content-length:");

        if (pos == std::string::npos)
            return 0;

        return (size_t) std::stoul (headers.substr (pos + 15));
    }

    juce::StreamingSocket socket;
    int port = 0;
    std::atomic<bool> quit { false };
    // Response threads that are still writing (shared: a thread can
    // outlive the server if stop does not wait for it)
    std::shared_ptr<std::atomic<int>> active = std::make_shared<std::atomic<int>> (0);
};
