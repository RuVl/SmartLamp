#pragma once
// How many visitors the web server lets in at once.
//
// A browser opens a connection for every file of the page, each of them holds
// up to 3 KB until it is closed, and the lamp has some 25 KB for all of them.
// Two or three pages opened together used to take the lot: the panel's page was
// lost for want of memory, and a connection the server had no 336 bytes for
// restarted the lamp - AsyncWebServer aborts it through a path that hands lwIP
// a connection already freed (exception 9 in AsyncClient::_s_recv).
//
// So the door is watched before the memory is taken. With no room the lamp does
// not answer the request to connect; the browser repeats it by itself a second
// later, and the page is late instead of broken. Only the listener's backlog
// changes, lwIP does the rest. An answer of 503 would cost the memory there is
// none of, and a file refused leaves the page without its script.

#include <Arduino.h>
#include <ESPAsyncTCP.h>
#include <ESPAsyncWebServer.h>

extern "C"
{
#include <lwip/tcp.h>
    extern struct tcp_pcb* tcp_active_pcbs;
}

namespace net
{
    class Door
    {
    public:
        // Requests being answered at once, the sockets of open pages apart.
        static constexpr uint8_t kVisitors = 5;
        // What one of them holds at most: the request and its headers, the
        // server's buffer and lwIP's copy of the segments on their way.
        static constexpr size_t kVisitorHeap = 3072;
        // Stays free for MQTT, the radio and whoever is inside already.
        static constexpr size_t kReserve = 6144;

        Door(AsyncWebServer& server, AsyncWebSocket& sockets) : server_(server), sockets_(sockets) {}

        void begin() { listener().onClient(enter, this); }

        // From loop(), and after everybody who came in.
        void watch()
        {
            static_assert(TCP_LISTEN_BACKLOG, "without the backlog the door cannot be closed");
            auto* l = reinterpret_cast<tcp_pcb_listen*>(listener().*(&Listener::_pcb));
            if (l == nullptr) return; // the server is stopped

            size_t inside = 0;
            size_t unserved = 0; // nothing sent yet: their memory is still to be taken
            for (const tcp_pcb* p = tcp_active_pcbs; p != nullptr; p = p->next)
            {
                // FIN_WAIT_2: all is sent and freed, the other side has yet to
                // hang up. A slow one may take 20 s.
                if (p->local_port != kPort || p->state == FIN_WAIT_2) continue;
                ++inside;
                if (p->state <= ESTABLISHED && p->snd_queuelen == 0) ++unserved;
            }
            // The sockets of open pages are quiet most of the time. More than
            // the server keeps are of phones that have gone, yet to be missed.
            const size_t pages = std::min<size_t>(sockets_.count(), DEFAULT_MAX_WS_CLIENTS);
            inside -= std::min(inside, pages);
            unserved -= std::min(unserved, pages);

            const size_t need = kReserve + unserved * kVisitorHeap;
            const size_t heap = ESP.getFreeHeap();
            const size_t room = heap > need ? (heap - need) / kVisitorHeap : 0;
            const size_t places = inside < kVisitors ? std::min(room, kVisitors - inside) : 0;
            // The backlog counts those still shaking hands, and so does the list.
            l->backlog = uint8_t(places + l->accepts_pending);
        }

        // Hangs up on those who hold memory and take nothing: a phone that left
        // the network with a page half loaded, whose last bytes lwIP would
        // repeat for minutes, and a client that has stopped reading, which
        // could keep its place for ever. Call from loop().
        void sweep()
        {
            for (tcp_pcb* p = tcp_active_pcbs; p != nullptr; p = p->next)
            {
                if (p->local_port != kPort) continue;
                const bool closed = p->state == FIN_WAIT_1 || p->state == CLOSING || p->state == LAST_ACK;
                if (!(closed && p->nrtx >= kRepeats) && p->persist_backoff < kProbes) continue;
                tcp_abort(p);
                return; // the list has changed; the next one waits for the next frame
            }
        }

    private:
        static constexpr uint16_t kPort = 80;
        // Each comes to some 5 s: repeats without an answer, and questions
        // whether the other side has room again (lwIP asks after 1.5, 3, 6 s).
        static constexpr uint8_t kRepeats = 3;
        static constexpr uint8_t kProbes = 3;
        // A request cannot be read in less.
        static constexpr size_t kLeast = 2048;

        // The listening socket is protected in both classes.
        struct Server : AsyncWebServer
        {
            using AsyncWebServer::_server;
        };
        struct Listener : AsyncServer
        {
            using AsyncServer::_pcb;
        };
        AsyncServer& listener() { return server_.*(&Server::_server); }

        // AsyncWebServer::_onClientConnect, with a way out that is safe.
        static void enter(void* self, AsyncClient* c)
        {
            if (c == nullptr) return;
            Door& door = *static_cast<Door*>(self);
            c->setRxTimeout(ASYNCWEBSERVER_HTTP_RX_TIMEOUT);
            if (ESP.getFreeHeap() < kLeast || !AsyncWebServerRequest::create(&door.server_, c))
            {
                c->close(true); // not abort(): see the top of this file
                delete c;
            }
            door.watch();
        }

        AsyncWebServer& server_;
        AsyncWebSocket& sockets_;
    };
}
