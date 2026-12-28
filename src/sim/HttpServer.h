#pragma once
// Minimal HTTP server for the host simulator (native build only).
//
// Serves the preview page (page.h, generated from index.html by page.py),
// the JSON state API consumed by that page, an SSE stream of frames and, when
// a ModuleStore is given, the lamp's own /module API (contract of the store).
// Single-threaded: serve() never blocks, broadcast() pushes one frame.
// Driven from sim/main.cpp: begin() once, then serve() + broadcast() per loop.
//
// Frame bytes come from a FrameGrabber installed by main.cpp — the server
// itself knows nothing about the LED driver. Until a grabber is installed,
// broadcast() is a no-op; the page and the state API work regardless.

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace sim { class ModuleStore; }

class HttpServer
{
public:
    static constexpr uint16_t kPixels = MATRIX_WIDTH * MATRIX_HEIGHT;

    // Fills out with kPixels RGB triplets in matrix order: row by row from
    // the bottom-left, as Frame::at(x, y) sees it.
    using FrameGrabber = std::function<void(uint8_t* out)>;

    bool begin(uint16_t port);
    void close();

    void setFrameGrabber(FrameGrabber grabber) { grabber_ = std::move(grabber); }

    // The lamp's module API on /module. The password guards it as on the lamp;
    // the simulator's own /api stays open.
    void setModules(sim::ModuleStore* store, const std::string& password);

    // Where the lamp's «Магазин» page finds the storefront.
    void setStoreUrl(const std::string& url) { storeUrl_ = url; }

    // A lamp whose WiFi gives out: the connection is cut half way through the
    // second piece of every file, or of the first file only.
    enum class Drop : uint8_t { Never, Once, Always };
    void setDrop(Drop drop) { drop_ = drop; }

    // Accepts connections and handles every request that has fully arrived.
    // Never blocks.
    void serve();

    // Pushes the current frame to all SSE clients. No-op without clients or
    // without a grabber.
    void broadcast();

private:
    // A request may arrive in pieces, or not at all: browsers open spare
    // connections. Each waits here without holding up the others.
    struct Connection
    {
        int fd;
        std::string in;
    };

    struct Request
    {
        bool post = false;
        std::string path; // without the query
        std::string query;
        std::string body; // as sent
    };

    static void reply(int fd, const char* status, const char* type, const std::string& body);
    static void noContent(int fd) { reply(fd, "204 No Content", "text/plain", ""); }
    static size_t expectedLength(const std::string& in);
    static Request parse(const std::string& in);
    // False while the rest of the request is still to come.
    bool serveConnection(Connection& c);
    // Takes over the connection: closes it, or keeps it as an SSE stream.
    void handleRequest(int fd, const Request& r);
    bool handleModules(int fd, const Request& r);
    std::string stateJson() const;

    int listener_ = -1;
    std::vector<Connection> waiting_;
    std::vector<int> streams_;
    FrameGrabber grabber_;
    sim::ModuleStore* modules_ = nullptr;
    uint32_t passwordHash_ = 0; // 0: no password, everything is allowed
    Drop drop_ = Drop::Never;
    std::string storeUrl_;
};
