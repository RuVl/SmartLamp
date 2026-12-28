#include <atomic>
#include <chrono>
#include <cstdio>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "app/Lamp.h"
#include "sim/hal/SimFrame.h"

#include "HttpServer.h"

namespace
{
    constexpr int kFrameMs = 1000 / 60;
    constexpr uint16_t kDefaultPort = 8266;
    std::atomic_bool is_running{true};

    void sigint(int)
    {
        is_running = false;
    }

    uint32_t nowMs()
    {
        using namespace std::chrono;
        static const auto start = steady_clock::now();
        return uint32_t(duration_cast<milliseconds>(steady_clock::now() - start).count());
    }
}

// A port, so a second simulator, from another checkout, can run beside the
// first; then "new" for a lamp out of the box, showing its network and password.
int main(int argc, char** argv)
{
    signal(SIGINT, sigint);
    signal(SIGTERM, sigint);
    // A browser closing the SSE stream must not kill the simulator: with
    // SIGPIPE ignored, write() to a dead socket fails with EPIPE and
    // HttpServer::broadcast() drops the client on the next frame.
    signal(SIGPIPE, SIG_IGN);

    app::lamp().begin();

    const long port = argc > 1 ? strtol(argv[1], nullptr, 10) : kDefaultPort;
    if (port <= 0 || port > 65535)
    {
        fprintf(stderr, "usage: %s [port [new]]\n", argv[0]);
        return 2;
    }
    HttpServer http;
    if (!http.begin(uint16_t(port)))
    {
        fprintf(stderr, "sim: cannot listen on %ld\n", port);
        return 1;
    }
    if (argc > 2 && strcmp(argv[2], "new") == 0)
        app::lamp().guide(app::Scene::Setup, "lamp-a4f2", "k7mtax3w");
    http.setFrameGrabber([](uint8_t* out) { hal::simSnapshot(out, app::lamp().indexMap()); });

    while (is_running)
    {
        const uint32_t now = nowMs();

        app::lamp().tick(now);
        app::lamp().render(now);

        http.serve();
        http.broadcast();

        std::this_thread::sleep_for(std::chrono::milliseconds(kFrameMs));
    }

    http.close();
    return 0;
}
